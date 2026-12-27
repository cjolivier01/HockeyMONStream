#include "src/apps/hstream-ui/CameraExperimentDialog.h"
#include "hstream/src/libs/recording/Database.h"
#include "src/apps/hstream-ui/CameraControlSpecs.h"
#include "src/apps/hstream-ui/CameraExperimentCaptureTest.h"
#include "src/apps/hstream-ui/CameraExperimentPreviewWorker.h"
#include "src/apps/hstream-ui/CameraExperimentTime.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QScopeGuard>
#include <QtCore/QTemporaryDir>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtGui/QImage>
#include <QtGui/QImageReader>
#include <QtGui/QMouseEvent>
#include <QtGui/QWheelEvent>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDoubleSpinBox>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QProgressBar>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QSizeGrip>
#include <QtWidgets/QSlider>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QTabBar>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QToolButton>

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/tracking/PlayTrackerRuntimeControls.h"

#include <yaml-cpp/yaml.h>

#include <array>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <functional>
#include <future>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

template <typename T>
T* widget(CameraExperimentDialog& dialog, const char* name) {
  auto* result = dialog.findChild<T*>(name);
  if (!result)
    throw std::runtime_error(std::string("Missing experiment widget: ") + name);
  return result;
}

// Each parameter uses the main window's widget for that id, so a test reads
// and writes runtime units rather than one particular widget's scale. Slider
// positions are the stored x10/x100 domain; the other three hold runtime
// units directly.
int control_divisor(const QString& id) {
  const auto zero = [](const QString&) { return 0; };
  std::vector<CameraSliderSpec> all = tracking_control_specs(zero);
  for (const auto& group : {motion_control_specs(zero), role_filter_control_specs(zero), player_control_specs(zero)})
    all.insert(all.end(), group.begin(), group.end());
  for (const CameraSliderSpec& spec : all)
    if (id == QString::fromLatin1(spec.id))
      return spec.divisor;
  throw std::runtime_error(("Unknown camera control " + id).toStdString());
}

// The widget the override check box enables; a slider sits inside the row
// that carries its reading and endpoints. The kind is checked against the
// shared table, so this still fails if a control is rebuilt as another
// widget -- which is the regression the whole arrangement exists to prevent.
QWidget* control_field(QWidget& root, const QString& id) {
  const QString name = "experimentValue_" + id;
  const CameraControlPresentation& presentation = CameraControlPresentationFor(id.toStdString());
  QWidget* field = nullptr;
  switch (presentation.widget) {
    case CameraControlWidget::kSlider:
      field = root.findChild<QSlider*>(name);
      break;
    case CameraControlWidget::kToggle:
      field = root.findChild<QCheckBox*>(name);
      break;
    case CameraControlWidget::kCount:
      field = root.findChild<QSpinBox*>(name);
      break;
    case CameraControlWidget::kPercent:
      field = root.findChild<QDoubleSpinBox*>(name);
      break;
  }
  if (!field)
    throw std::runtime_error(
        ("Camera control " + id + " is not the widget its shared presentation names").toStdString());
  return field;
}

double control_value(QWidget& root, const QString& id) {
  QWidget* field = control_field(root, id);
  if (auto* slider = qobject_cast<QSlider*>(field))
    return slider->value() / static_cast<double>(control_divisor(id));
  if (auto* count = qobject_cast<QSpinBox*>(field))
    return count->value();
  if (auto* percent = qobject_cast<QDoubleSpinBox*>(field))
    return percent->value();
  return qobject_cast<QCheckBox*>(field)->isChecked() ? 1 : 0;
}

void set_control_value(QWidget& root, const QString& id, double value) {
  const QString name = "experimentValue_" + id;
  if (auto* slider = root.findChild<QSlider*>(name)) {
    const int stored = static_cast<int>(std::llround(value * control_divisor(id)));
    // A spin box used to clamp, so a write outside the control's range failed
    // the following read-back. Keep that: widening here would make an
    // out-of-range write look like it succeeded.
    if (stored < slider->minimum() || stored > slider->maximum())
      throw std::runtime_error(("Camera control " + id + " cannot hold " + QString::number(value)).toStdString());
    slider->setValue(stored);
  } else if (auto* count = root.findChild<QSpinBox*>(name)) {
    count->setValue(static_cast<int>(std::llround(value)));
  } else if (auto* percent = root.findChild<QDoubleSpinBox*>(name)) {
    percent->setValue(value);
  } else if (auto* toggle = root.findChild<QCheckBox*>(name)) {
    toggle->setChecked(value != 0);
  } else {
    throw std::runtime_error(("Missing experiment widget: experimentValue_" + id).toStdString());
  }
}

// Every parameter row has to fit the panel it is in. The other assertions
// reach the reading and endpoint labels through findChild, which succeeds
// just as well when they are scrolled out of sight -- and a value and a
// maximum the reader cannot see is the misreading this all exists to stop.
bool control_rows_fit() {
  CameraExperimentDialog dialog({}, nullptr, {{"Ignore_Referees", 1}, {"Ignore_Goalies", 1}});
  dialog.show();
  QCoreApplication::processEvents();
  bool fits = true;
  auto* tabs = widget<QTabWidget>(dialog, "experimentControlTabs");
  for (int index = 0; index < tabs->count(); ++index) {
    tabs->setCurrentIndex(index);
    QCoreApplication::processEvents();
    auto* scroll = qobject_cast<QScrollArea*>(tabs->widget(index));
    if (!scroll)
      continue;
    const std::string tab = tabs->tabText(index).toStdString();
    auto* bar = scroll->horizontalScrollBar();
    if (bar && bar->isVisible() && bar->maximum() > bar->minimum()) {
      std::cerr << "Camera experiment tab " << tab << " scrolls sideways, hiding its readings and maxima\n";
      fits = false;
    }
    const int right = scroll->viewport()->mapToGlobal(QPoint(scroll->viewport()->width(), 0)).x();
    for (QLabel* label : scroll->findChildren<QLabel*>()) {
      const QString name = label->objectName();
      if (!name.startsWith("experimentReading_") && !name.startsWith("experimentMaximum_"))
        continue;
      const int edge = label->mapToGlobal(QPoint(label->width(), 0)).x();
      if (edge > right) {
        std::cerr << "Camera experiment " << name.toStdString() << " sits " << (edge - right) << " px past the " << tab
                  << " panel\n";
        fits = false;
      }
    }
  }
  return fits;
}

// A parameter explains itself on its check box and on the widget that edits it: a slider sits
// inside a row of its own, and the slider is where the pointer and a screen reader land.
bool controls_explain_themselves() {
  CameraExperimentDialog dialog;
  const auto unused = [](const char*) { return 0; };
  for (const auto& group :
       {tracking_control_specs(unused),
        motion_control_specs(unused),
        role_filter_control_specs(unused),
        player_control_specs(unused)}) {
    for (const auto& spec : group) {
      if (!spec.runtime_key)
        continue;
      const QByteArray id(spec.id);
      const QString help = widget<QCheckBox>(dialog, ("experimentOverride_" + id).constData())->toolTip();
      const QWidget* field = control_field(dialog, QString::fromLatin1(spec.id));
      if (!help.startsWith(QString::fromLatin1(CameraControlPresentationFor(spec.id).description)) ||
          field->toolTip() != help || field->accessibleDescription() != help) {
        std::cerr << "Camera experiment control " << spec.id << " does not carry its row's help\n";
        return false;
      }
    }
  }
  return true;
}

QJsonObject camera_capture_geometry(CameraExperimentDialog& dialog) {
  QJsonObject geometry, visibility;
  for (const auto& [key, name] :
       {std::make_pair("preview", "experimentVideoTarget"),
        std::make_pair("timeline", "experimentCameraPlot"),
        std::make_pair("control_tabs", "experimentControlTabs")}) {
    auto* control = widget<QWidget>(dialog, name);
    const QPoint origin = control->mapTo(&dialog, QPoint());
    geometry.insert(key, QJsonArray{origin.x(), origin.y(), control->width(), control->height()});
    visibility.insert(key, control->isVisible());
  }
  geometry.insert("geometry_visibility", visibility);
  return geometry;
}

bool wait_until(const std::function<bool()>& ready, int timeout_ms = 60000) {
  QElapsedTimer timer;
  timer.start();
  while (timer.elapsed() < timeout_ms) {
    QCoreApplication::processEvents();
    if (ready())
      return true;
    QThread::msleep(20);
  }
  return false;
}

// A wider dialog shares its width between the preview and the controls by one rule from the moment it
// opens: each keeps the share the dialog opens with, 1,024 px to 390 px, and the controls never go under
// their 390 px. A newly opened dialog used to give its first widening wholly to the preview, and shared
// in proportion only once the preview had been maximized and restored.
bool wider_dialog_shares_its_width() {
  CameraExperimentDialog dialog;
  dialog.show();
  QCoreApplication::processEvents();
  auto* controls = widget<QWidget>(dialog, "experimentControlsPanel");
  auto* splitter = controls ? qobject_cast<QSplitter*>(controls->parentWidget()) : nullptr;
  auto* focus = widget<QToolButton>(dialog, "maximizeCameraExperimentPreviewButton");
  if (!splitter || !focus) {
    std::cerr << "The Camera experiments dialog has no splitter around its controls, or no preview maximize button\n";
    return false;
  }
  const auto panes = [&] {
    QCoreApplication::processEvents();
    return splitter->sizes();
  };
  // The controls' share of the two panes by the rule, to the pixel Qt rounds to: within two.
  const auto follows = [](const char* when, const QList<int>& sizes) {
    const int both = sizes.value(0) + sizes.value(1);
    const int share = std::max(390, qRound(both * 390.0 / 1414.0));
    if (sizes.size() == 2 && std::abs(sizes.at(1) - share) <= 2)
      return true;
    std::cerr << "Camera experiments, " << when << ": preview " << sizes.value(0) << " px and controls "
              << sizes.value(1) << " px, where the controls' share of " << both << " px is " << share << " px\n";
    return false;
  };
  const QSize size = dialog.size();
  const QList<int> opened = panes();
  if (!follows("as it opens", opened))
    return false;
  dialog.resize(size + QSize(100, 0));
  const QList<int> wider = panes();
  if (wider.value(0) + wider.value(1) != opened.value(0) + opened.value(1) + 100 ||
      wider.value(1) - opened.value(1) < 20 || !follows("newly opened and 100 px wider", wider)) {
    std::cerr << "A newly opened Camera experiments dialog must share its first widening: of 100 px the controls took "
              << wider.value(1) - opened.value(1) << " and the preview " << wider.value(0) - opened.value(0) << '\n';
    return false;
  }
  // The preview maximized and restored: the widths it had, and the same rule for the next widening.
  focus->click();
  if (!wait_until([&] { return !controls->isVisible(); }, 2000)) {
    std::cerr << "Maximizing the Camera preview did not hide the controls\n";
    return false;
  }
  focus->click();
  if (!wait_until([&] { return controls->isVisible(); }, 2000) || panes() != wider) {
    const QList<int> restored = panes();
    std::cerr << "Restoring the Camera preview must bring back the widths it had: " << restored.value(0) << ", "
              << restored.value(1) << " where they were " << wider.value(0) << ", " << wider.value(1) << '\n';
    return false;
  }
  dialog.resize(size + QSize(200, 0));
  const QList<int> widest = panes();
  if (widest.value(1) - wider.value(1) < 20 ||
      !follows("200 px wider, after the preview was maximized and restored", widest))
    return false;
  // Narrowed to the width it opens with: the widths it opens with, to the pixel a share rounds to.
  dialog.resize(size);
  const QList<int> narrowed = panes();
  if (narrowed.size() != 2 || std::abs(narrowed.at(0) - opened.value(0)) > 1 ||
      std::abs(narrowed.at(1) - opened.value(1)) > 1) {
    std::cerr << "Narrowed to its opening width the Camera experiments dialog must have its opening widths: "
              << narrowed.value(0) << ", " << narrowed.value(1) << " where it opened with " << opened.value(0) << ", "
              << opened.value(1) << '\n';
    return false;
  }
  return true;
}

bool apply_trial(CameraExperimentDialog& dialog) {
  auto* comparison = widget<QComboBox>(dialog, "experimentComparison");
  const int count = comparison->count();
  widget<QPushButton>(dialog, "experimentApply")->click();
  return wait_until(
      [&] { return comparison->count() > count && widget<QPushButton>(dialog, "experimentPrepare")->isEnabled(); });
}

bool edit_trial(CameraExperimentDialog& dialog) {
  auto* enabled = widget<QCheckBox>(dialog, "experimentOverride_Follower_Box_Scale_x100");
  enabled->setChecked(!enabled->isChecked());
  return apply_trial(dialog);
}

bool live_tuning_preview(const QStringList& args) {
  if (args.size() != 5)
    return false;
  CameraExperimentDialog dialog;
  dialog.show();
  widget<QLineEdit>(dialog, "experimentManifest")->setText(args[2]);
  widget<QComboBox>(dialog, "experimentSourceMode")->setCurrentIndex(1);
  widget<QLineEdit>(dialog, "experimentMedia")->setText(args[3]);
  widget<QDoubleSpinBox>(dialog, "experimentIn")->setValue(3);
  widget<QDoubleSpinBox>(dialog, "experimentDuration")->setValue(8);
  widget<QCheckBox>(dialog, "experimentUncropped")->setChecked(true);
  auto* play = widget<QPushButton>(dialog, "experimentPlay");
  auto* timeline = widget<QSlider>(dialog, "experimentTimeline");
  auto* views = widget<QComboBox>(dialog, "experimentComparison");
  auto* screenshot = widget<QPushButton>(dialog, "experimentScreenshot");
  auto* status = widget<QLabel>(dialog, "experimentStatus");
  play->click();
  if (!wait_until([&] { return screenshot->isEnabled() && timeline->value() >= 5; })) {
    std::cerr << status->text().toStdString() << '\n';
    return false;
  }
  const int before = timeline->value(), previous_views = views->count();
  auto* enabled = widget<QCheckBox>(dialog, "experimentOverride_Follower_Box_Scale_x100");
  enabled->setChecked(true);
  set_control_value(dialog, "Follower_Box_Scale_x100", 1.1);
  set_control_value(dialog, "Follower_Box_Scale_x100", 1.9);
  auto* apply = widget<QPushButton>(dialog, "experimentApply");
  if (!apply->isEnabled() || wait_until([&] { return views->count() != previous_views; }, 400)) {
    std::cerr << "Camera edits applied before Apply was clicked\n";
    return false;
  }
  apply->click();
  bool moved_back = false;
  if (!wait_until([&] {
        moved_back |= timeline->value() < before;
        return views->count() > previous_views && screenshot->isEnabled();
      }) ||
      moved_back || views->count() != previous_views + 1 || play->text() != "Pause") {
    std::cerr << "Live tuning restarted playback, failed to coalesce, or lost the preview: "
              << status->text().toStdString() << '\n';
    return false;
  }
  play->click();
  if (!wait_until([&] { return play->text() != "Pause" && screenshot->isEnabled(); }))
    return false;
  const int held = timeline->value(), paused_views = views->count();
  const QString prior_frame = widget<QLabel>(dialog, "experimentFrameStatus")->text();
  set_control_value(dialog, "Follower_Box_Scale_x100", 1.05);
  set_control_value(dialog, "Follower_Box_Scale_x100", 1.9);
  if (apply->isEnabled() || !screenshot->isEnabled())
    return false;
  set_control_value(dialog, "Follower_Box_Scale_x100", 1.05);
  if (widget<QPushButton>(dialog, "experimentSave")->isEnabled() || screenshot->isEnabled()) {
    std::cerr << "Pending edits left Save or Screenshot enabled\n";
    return false;
  }
  apply->click();
  if (!wait_until([&] { return views->count() > paused_views && screenshot->isEnabled(); }) ||
      timeline->value() != held || play->text() == "Pause" ||
      widget<QLabel>(dialog, "experimentFrameStatus")->text() == prior_frame) {
    std::cerr << "Paused tuning did not change framing at the same inspected frame: " << held << " -> "
              << timeline->value() << "\n"
              << prior_frame.toStdString() << "\n"
              << widget<QLabel>(dialog, "experimentFrameStatus")->text().toStdString() << '\n';
    return false;
  }
  QDir().mkpath(args[4]);
  QString error;
  if (!dialog.captureScreenshot(QDir(args[4]).filePath("camera-live-scale.png"), &error)) {
    std::cerr << error.toStdString() << '\n';
    return false;
  }
  auto* preview_tabs = widget<QTabBar>(dialog, "experimentPreviewTabs");
  auto* video = widget<QWidget>(dialog, "experimentVideoTarget");
  const auto target = video->winId();
  const QImage program_capture(QDir(args[4]).filePath("camera-live-scale.png"));
  const double capture_scale = double(program_capture.width()) / dialog.width();
  const QPoint video_origin = video->mapTo(&dialog, QPoint());
  const QRect video_rect(
      qRound(video_origin.x() * capture_scale),
      qRound(video_origin.y() * capture_scale),
      qRound(video->width() * capture_scale),
      qRound(video->height() * capture_scale));
  const QImage program = program_capture.copy(video_rect);
  preview_tabs->setCurrentIndex(1);
  if (!wait_until([&] { return screenshot->isEnabled(); }) || timeline->value() != held || play->text() == "Pause" ||
      video->winId() != target || control_value(dialog, "Follower_Box_Scale_x100") != 1.05 ||
      views->count() != paused_views + 1)
    return false;
  const auto stitched_path = QDir(args[4]).filePath("camera-stitched.png");
  if (!dialog.captureScreenshot(stitched_path, &error) || QImage(stitched_path).copy(video_rect) == program)
    return false;
  preview_tabs->setCurrentIndex(0);
  if (!wait_until([&] { return screenshot->isEnabled(); }) || timeline->value() != held || play->text() == "Pause")
    return false;
  const auto restored_path = QDir(args[4]).filePath("camera-program-restored.png");
  if (!dialog.captureScreenshot(restored_path, &error) || QImage(restored_path).copy(video_rect) != program)
    return false;
  play->click();
  if (!wait_until([&] { return timeline->value() > held && preview_tabs->isEnabled(); }))
    return false;
  const int switching_frame = timeline->value();
  preview_tabs->setCurrentIndex(1);
  if (!wait_until([&] { return screenshot->isEnabled(); }) || play->text() != "Pause" ||
      timeline->value() < switching_frame)
    return false;
  // A pending edit must never reopen a preview after Stop.
  set_control_value(dialog, "Follower_Box_Scale_x100", 1.2);
  widget<QPushButton>(dialog, "experimentStopPreview")->click();
  if (!wait_until([&] { return widget<QPushButton>(dialog, "experimentPrepare")->isEnabled(); }))
    return false;
  if (wait_until([&] { return play->text() == "Pause" || screenshot->isEnabled(); }, 500))
    return false;
  auto* confirmed = widget<QCheckBox>(dialog, "experimentUncropped");
  confirmed->setChecked(false);
  const int stopped_views = views->count();
  set_control_value(dialog, "Follower_Box_Scale_x100", 1.3);
  if (wait_until([&] { return views->count() != stopped_views; }, 300))
    return false;
  confirmed->setChecked(true);
  if (!apply->isEnabled() || wait_until([&] { return views->count() != stopped_views; }, 300))
    return false;
  apply->click();
  if (!wait_until([&] { return views->count() > stopped_views; }) || play->text() != "Play preview") {
    std::cerr << "Reconfirmation lost pending camera edits or reopened the preview\n";
    return false;
  }
  std::cout << "PASS: Apply batches scale edits, preserve playing position, refresh paused framing, and respect Stop\n";
  return true;
}

bool save_trial_dialog(QPushButton* button, const QString& path, bool accept) {
  bool seen = false, handled = false;
  QTimer poll, deadline;
  QObject::connect(&poll, &QTimer::timeout, [&] {
    auto* chooser = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
    if (!chooser || seen)
      return;
    seen = true;
    if (chooser->acceptMode() != QFileDialog::AcceptSave) {
      chooser->reject();
      return;
    }
    if (accept) {
      chooser->selectFile(path);
      handled = QMetaObject::invokeMethod(chooser, "accept", Qt::DirectConnection);
    } else {
      chooser->reject();
      handled = true;
    }
  });
  deadline.setSingleShot(true);
  QObject::connect(&deadline, &QTimer::timeout, [&] {
    handled = false;
    if (auto* modal = qobject_cast<QDialog*>(QApplication::activeModalWidget()))
      modal->reject();
  });
  poll.start(10);
  deadline.start(5000);
  button->click();
  return seen && handled;
}

bool close_save_probe(CameraExperimentDialog& dialog, const QString& path, const QString& expected_path) {
  const QFileInfo destination(path);
  const QDir parent = destination.dir();
  const QStringList partial_pattern{destination.fileName() + ".tmp-*"};
  auto* save = widget<QPushButton>(dialog, "experimentSave");
  auto* cancel = widget<QPushButton>(dialog, "experimentCancel");
  const QString selected_trial = widget<QComboBox>(dialog, "experimentComparison")->currentText();
  if (QFileInfo::exists(path) || !parent.entryList(partial_pattern, QDir::Files).isEmpty() ||
      !save_trial_dialog(save, path, true))
    throw std::runtime_error("Cannot start the independent Close-during-Save probe");
  const bool admitted = !save->isEnabled() && cancel->isEnabled() && cancel->text() == "Cancel saving";
  QElapsedTimer elapsed;
  elapsed.start();
  QStringList partials;
  while (elapsed.elapsed() < 60000) {
    QCoreApplication::processEvents();
    partials = parent.entryList(partial_pattern, QDir::Files);
    if (!partials.isEmpty() || save->isEnabled() || QFileInfo::exists(path))
      break;
    QThread::msleep(1);
  }
  const bool committed_before_close = QFileInfo::exists(path);
  const bool pending_before_close = !save->isEnabled();
  if (!pending_before_close && !committed_before_close)
    throw std::runtime_error("Save ended without an output before the Close probe could act");
  const bool uncommitted_output_observed = !partials.isEmpty() && !committed_before_close;
  const qint64 before_close_ms = elapsed.elapsed();
  dialog.reject();
  const bool visible_closing = dialog.isVisible();
  if (pending_before_close && !visible_closing)
    throw std::runtime_error("Close did not remain visible while its Save future was outstanding");
  if (!wait_until([&] { return !dialog.isVisible(); }, 60000))
    throw std::runtime_error("Close-during-Save did not drain background work");
  QElapsedTimer retired;
  retired.start();
  while (retired.elapsed() < 100) {
    QCoreApplication::processEvents();
    if (dialog.isVisible())
      throw std::runtime_error("A late Save completion reopened Camera");
    QThread::msleep(1);
  }
  if (!parent.entryList(partial_pattern, QDir::Files).isEmpty())
    throw std::runtime_error("Close-during-Save retained a partial output");
  if (widget<QComboBox>(dialog, "experimentComparison")->currentText() != selected_trial)
    throw std::runtime_error("Close-during-Save changed the selected trial");
  const bool committed = QFileInfo::exists(path);
  if (committed) {
    const auto digest = [](const QString& source) {
      QFile file(source);
      if (!file.open(QIODevice::ReadOnly) || file.size() > 128 * 1024 * 1024)
        throw std::runtime_error("Close/Save output is unavailable or too large");
      QCryptographicHash hash(QCryptographicHash::Sha256);
      if (!hash.addData(&file))
        throw std::runtime_error("Cannot verify committed Close/Save output");
      return hash.result();
    };
    if (digest(path) != digest(expected_path))
      throw std::runtime_error("A Save committed during Close but differs from the prepared trial");
  }
  camera_capture_test::write_json(
      path + ".close.json",
      {{"ui_save_admitted", admitted},
       {"outstanding_ui_future_before_close", pending_before_close},
       {"temporary_outputs_observed", QJsonArray::fromStringList(partials)},
       {"uncommitted_output_observed", uncommitted_output_observed},
       {"committed_before_close", committed_before_close},
       {"visible_while_closing", visible_closing},
       {"committed_after_close", committed},
       {"partial_output_remaining", false},
       {"late_reopen", false},
       {"wait_before_close_ms", before_close_ms},
       {"serialization_boundary", "unrun: no serializer barrier; UI admission is not evidence of active serialization"},
       {"output_boundary",
        uncommitted_output_observed ? "observed temporary output before Close; commit may race"
                                    : "unrun: no uncommitted output observed before Close"},
       {"outcome", committed ? "committed result validated" : "no committed or partial output"}});
  std::cout << "Close Save: " << (committed ? "validated committed result" : "no output")
            << "; uncommitted temporary output observed=" << uncommitted_output_observed
            << "; active serialization boundary UNRUN (no barrier)\n";
  return true;
}

bool screenshot_export_inventory() {
  namespace fs = std::filesystem;
  QTemporaryDir temporary;
  if (!temporary.isValid())
    return false;
  const fs::path root(temporary.path().toStdString());
  const auto game = root / "real/Game";
  const auto alias = root / "alias/Game";
  const auto external = root / "external";
  fs::create_directories(game / "nested");
  fs::create_directories(alias.parent_path());
  fs::create_directories(external);
  fs::create_directory_symlink(game, alias);
  CameraExperimentDialog dialog(QString::fromStdString(alias.string()));
  dialog.show();
  QCoreApplication::processEvents();
  const auto capture = [&](const fs::path& path) {
    QString error;
    if (!dialog.captureScreenshot(QString::fromStdString(path.string()), &error)) {
      std::cerr << "Screenshot export failed: " << error.toStdString() << '\n';
      return false;
    }
    return !QImage(QString::fromStdString(path.string())).isNull();
  };
  const auto manifest = [&] { return YAML::LoadFile((game / "_hockeymon/manifest.json").string()); };
  const auto inventoried = [&](const std::string& path, const std::string& role) {
    for (const auto& entry : manifest()["files"])
      if (entry["path"].as<std::string>() == path)
        return entry["role"].as<std::string>() == role && entry["kind"].as<std::string>() == "file" &&
            entry["size_bytes"].as<uint64_t>() == fs::file_size(game / path);
    std::cerr << "Screenshot export is missing from game inventory: " << path << '\n';
    return false;
  };
  // File choosers may return the physical filename while the selected game is
  // an alias. The screenshot must still belong to that game's inventory.
  if (!capture(game / "physical.png") || !inventoried("physical.png", "published"))
    return false;
  widget<QLineEdit>(dialog, "experimentGameDirectory")->setText(QString::fromStdString(game.string()));
  if (!capture(game / "nested/../parent.png") || !inventoried("parent.png", "published"))
    return false;
  fs::create_directories(game / "_hockeymon/exports");
  fs::create_directory_symlink(game / "_hockeymon/exports", game / "private-export");
  if (!capture(game / "private-export/private.png") || !inventoried("_hockeymon/exports/private.png", "saved-state"))
    return false;
  fs::create_directory_symlink(external, game / "external-export");
  const auto before_external = YAML::Dump(manifest());
  if (!capture(game / "external-export/outside.png") || !fs::is_regular_file(external / "outside.png") ||
      YAML::Dump(manifest()) != before_external) {
    std::cerr << "Export through an external directory alias changed game inventory\n";
    return false;
  }
  // A vanished selected game is reported after the screenshot is saved; no
  // filesystem exception may escape the same capture path used by the Qt slot.
  widget<QLineEdit>(dialog, "experimentGameDirectory")->setText(QString::fromStdString((root / "missing").string()));
  QString error;
  const auto saved = external / "missing-game.png";
  if (dialog.captureScreenshot(QString::fromStdString(saved.string()), &error) ||
      !error.contains("Screenshot saved, but game inventory failed") || !fs::is_regular_file(saved))
    return false;
  return true;
}

// Prepare a real session from a recording with camera and track rows but no
// native replay inputs, which is what an ordinary HockeyMON archive looks
// like. Everything here is plain SQL, so it runs in //... rather than only
// under the manual --confirmation fixture.
bool recorded_only_preparation() {
  QTemporaryDir temporary;
  if (!temporary.isValid())
    return false;
  const QString path = temporary.filePath("game_telemetry-1.db");
  {
    QFile empty(path);
    if (!empty.open(QIODevice::WriteOnly))
      return false;
  }
  {
    hm::recording::Database db(path.toStdString(), true);
    db.Exec(hm::recording::Schema());
    hm::recording::Statement run(
        db.get(),
        "INSERT INTO runs(run_id,game_id,started_utc,producer,source_config,effective_config,completed) "
        "VALUES('run-recorded','game','2026-12-08T00:00:00Z','hm','{}',?,1)");
    run.Bind(1, std::string("rink: {camera: {fixed_edge_rotation_angle: [4, 6]}}\n"));
    run.Execute();
    hm::recording::Statement event(
        db.get(),
        "INSERT INTO config_events(run_id,event_id,sample_boundary,kind,key,value,artifact_name,artifact_contents) "
        "VALUES('run-recorded',1,1,'run-configuration','startup','','run-config.yaml',?)");
    event.Bind(
        1,
        std::string(
            "game: {videos: {left: [left.mp4], right: [right.mp4]}}\n"
            "rink: {camera: {fixed_edge_rotation_angle: [4, 6]}}\n"));
    event.Execute();
    hm::recording::Statement geometry(
        db.get(),
        "INSERT INTO geometries(run_id,geometry_id,width,height,coordinate_space,revision,mask_to_tracking) "
        "VALUES('run-recorded',1,1280,720,'original_stitched_pixels',?,'[[1,0,0],[0,1,0]]')");
    geometry.Bind(1, std::string(64, 'b'));
    geometry.Execute();
    std::string frames =
        "INSERT INTO frames(run_id,sample_id,source_id,source_frame,decoded_source_id,decoded_sequence,pts_ns,ntp_ns,"
        "seek_epoch,reset_epoch,geometry_id,detection_count,track_count) VALUES ";
    std::string cameras = "INSERT INTO cameras(run_id,sample_id,role,left,top,width,height) VALUES ";
    std::string tracks =
        "INSERT INTO tracks(run_id,sample_id,ordinal,tracking_id,left,top,width,height,score,class_id,"
        "attributes_json) VALUES ";
    for (int sample = 1; sample <= 12; ++sample) {
      const long long pts = 100000000LL * sample;
      frames += (sample > 1 ? "," : "") + std::string("('run-recorded',") + std::to_string(sample) + ",0," +
          std::to_string(sample - 1) + ",NULL,NULL," + std::to_string(pts) + ",NULL,0,0,1,0,0)";
      cameras += (sample > 1 ? "," : "") + std::string("('run-recorded',") + std::to_string(sample) +
          ",'program',10,20,600,300),('run-recorded'," + std::to_string(sample) + ",'fast',20,30,200,100)";
      // Recorded-only replay draws players from these rows rather than from
      // a recomputed snapshot, so the fixture carries one per sample.
      tracks += (sample > 1 ? "," : "") + std::string("('run-recorded',") + std::to_string(sample) + ",0,'17'," +
          std::to_string(40 + sample) + ",60,30,40,0.9,0,'{}')";
    }
    hm::recording::Statement(db.get(), frames).Execute();
    hm::recording::Statement(db.get(), cameras).Execute();
    hm::recording::Statement(db.get(), tracks).Execute();
  }
  CameraExperimentDialog dialog;
  dialog.show();
  widget<QLineEdit>(dialog, "experimentManifest")->setText(path);
  widget<QDoubleSpinBox>(dialog, "experimentDuration")->setValue(1);
  auto* trajectory = widget<QComboBox>(dialog, "experimentTrajectoryMode");
  auto* prepare = widget<QPushButton>(dialog, "experimentPrepare");
  auto* comparison = widget<QComboBox>(dialog, "experimentComparison");
  auto* trial_controls = widget<QTabWidget>(dialog, "experimentControlTabs");
  auto* save = widget<QPushButton>(dialog, "experimentSave");
  // Current code + current config needs native replay inputs this recording
  // does not have, so it must say so rather than prepare something else.
  trajectory->setCurrentIndex(0);
  prepare->click();
  if (!wait_until([&] { return prepare->isEnabled(); }))
    return false;
  // Assert the refusal, not just the absence of views: comparison starts
  // empty, so a count of zero would also hold if the click did nothing.
  if (!widget<QLabel>(dialog, "experimentStatus")->text().contains("native checkpoint is required") ||
      comparison->count() != 0) {
    std::cerr << "A recording without native replay inputs produced current-config views\n";
    return false;
  }
  widget<QCheckBox>(dialog, "experimentRinkAware")->setChecked(true);
  trajectory->setCurrentIndex(1);
  prepare->click();
  if (!wait_until([&] { return prepare->isEnabled() && comparison->count() == 1; })) {
    std::cerr << "Recorded telemetry did not prepare a session from archived camera rows\n";
    return false;
  }
  if (comparison->currentText() != "Recorded original") {
    std::cerr << "Recorded telemetry exposed a view other than the archived one\n";
    return false;
  }
  QString capture_error;
  if (!dialog.captureScreenshot(temporary.filePath("recorded-only.png"), &capture_error)) {
    std::cerr << "Internal rink availability changes left recorded-only edits pending: " << capture_error.toStdString()
              << '\n';
    return false;
  }
  if (trial_controls->isEnabled() || save->isEnabled() ||
      widget<QCheckBox>(dialog, "experimentDrawPlayTracking")->isEnabled()) {
    std::cerr << "Recorded telemetry left trial controls enabled\n";
    return false;
  }
  std::cout << "PASS: recorded telemetry prepares without native replay inputs and disables trials\n";
  return true;
}

bool recording_version_controls() {
  QTemporaryDir temporary;
  if (!temporary.isValid())
    return false;
  const QString game = temporary.filePath("game");
  if (!QDir().mkpath(game))
    return false;
  const auto publish = [&](int generation,
                           const QString& run,
                           const QString& label = QString(),
                           const QString& extension = ".db") {
    const QString database =
        QDir(game).filePath(QString("game_telemetry%1-%2%3").arg(label).arg(generation).arg(extension));
    QFile empty(database);
    if (!empty.open(QIODevice::WriteOnly))
      throw std::runtime_error("Cannot create dialog recording fixture");
    empty.close();
    hm::recording::Database db(database.toStdString(), true);
    db.Exec(hm::recording::Schema());
    hm::recording::Statement insert(
        db.get(),
        "INSERT INTO runs(run_id,game_id,started_utc,producer,source_config,effective_config,completed) "
        "VALUES(?,?,?,?,?,?,1)");
    insert.Bind(1, run.toStdString());
    insert.Bind(2, "game");
    insert.Bind(3, "2026-12-08T00:00:00Z");
    insert.Bind(4, "hstream");
    insert.Bind(5, "{}");
    insert.Bind(6, "{}");
    insert.Execute();
    QFile video(QDir(game).filePath(QString("game-stitched_output-with-audio%1-%2.mp4").arg(label).arg(generation)));
    if (!video.open(QIODevice::WriteOnly) || video.write("video") != 5)
      throw std::runtime_error("Cannot create dialog archive fixture");
  };
  publish(2, "run-two");
  publish(10, "run-ten");
  publish(12, "run-planned", "--lookahead");
  publish(14, "run-sqlite3", "", ".sqlite3");
  publish(11, "run-incomplete");
  {
    const QString path = QDir(game).filePath("game_telemetry-11.db");
    hm::recording::Database db(path.toStdString(), true);
    db.Exec("UPDATE runs SET completed=0");
  }
  CameraExperimentDialog dialog(game);
  auto* version = widget<QComboBox>(dialog, "experimentRecordingVersion");
  auto* mode = widget<QComboBox>(dialog, "experimentTrajectoryMode");
  auto* manifest = widget<QLineEdit>(dialog, "experimentManifest");
  auto* panorama = widget<QLineEdit>(dialog, "experimentMedia");
  auto* run = widget<QComboBox>(dialog, "experimentRunId");
  auto* confirmed = widget<QCheckBox>(dialog, "experimentUncropped");
  if (!version->isEnabled() || version->currentText() != "Latest unplanned (14)" || version->count() != 6 ||
      !manifest->text().endsWith("game_telemetry-14.sqlite3") || !panorama->text().endsWith("-14.mp4") ||
      run->currentData().toString() != "run-sqlite3" || !mode->isEnabled() ||
      mode->currentText() != "Current code + current config") {
    std::cerr << "Camera recording Latest did not bind the exact newest unplanned completed generation\n";
    return false;
  }
  int planned_index = -1, old_index = -1;
  for (int index = 0; index < version->count(); ++index) {
    if (version->itemText(index).startsWith("Version 12 · Lookahead"))
      planned_index = index;
    if (version->itemText(index).startsWith("Version 2 ·"))
      old_index = index;
  }
  if (planned_index < 0 || old_index < 0)
    return false;
  version->setCurrentIndex(planned_index);
  if (!manifest->text().endsWith("game_telemetry--lookahead-12.db") || !panorama->text().endsWith("--lookahead-12.mp4") ||
      run->currentData().toString() != "run-planned") {
    std::cerr << "A planned generation was not explicitly selectable with its complete media binding\n";
    return false;
  }
  version->setCurrentIndex(0);
  if (!manifest->text().endsWith("game_telemetry-14.sqlite3"))
    return false;
  const QString sqlite3_path = manifest->text();
  auto* prepare = widget<QPushButton>(dialog, "experimentPrepare");
  auto* status = widget<QLabel>(dialog, "experimentStatus");
  const auto refuses_changed_recording = [&] {
    status->clear();
    prepare->click();
    return status->text().contains("recording changed");
  };
  {
    hm::recording::Database db(sqlite3_path.toStdString(), true);
    db.Exec(
        "INSERT INTO runs(run_id,game_id,started_utc,producer,source_config,effective_config,completed) "
        "SELECT 'run-away','other',started_utc,producer,source_config,effective_config,completed FROM runs");
  }
  if (!refuses_changed_recording()) {
    std::cerr << "Latest accepted a single-game recording after another game was merged into it\n";
    return false;
  }
  {
    hm::recording::Database db(sqlite3_path.toStdString(), true);
    db.Exec("DELETE FROM runs WHERE run_id='run-away'");
  }
  const QString duplicate = QDir(game).filePath("game_telemetry--second-14.db");
  if (!QFile::copy(sqlite3_path, duplicate) || !refuses_changed_recording() || !QFile::remove(duplicate)) {
    std::cerr << "Latest allowed a generation that became ambiguous before preparation\n";
    return false;
  }
  QFile::remove(sqlite3_path);
  publish(14, "replacement-run", "", ".sqlite3");
  if (!refuses_changed_recording()) {
    std::cerr << "A replaced recording did not stop before preparation\n";
    return false;
  }
  QFile::remove(sqlite3_path);
  publish(14, "run-sqlite3", "", ".sqlite3");
  version->setCurrentIndex(0);
  confirmed->setChecked(true);
  version->setCurrentIndex(old_index);
  if (version->currentText().startsWith("Latest") || !manifest->text().endsWith("game_telemetry-2.db") ||
      !panorama->text().endsWith("-2.mp4") || run->currentData().toString() != "run-two" || confirmed->isChecked()) {
    std::cerr << "Selecting an old recording did not replace its complete media binding\n";
    return false;
  }
  mode->setCurrentIndex(1);
  if (mode->currentText() != "Recorded telemetry")
    return false;
  manifest->setText(temporary.filePath("custom.db"));
  if (version->currentText() != "Custom recording") {
    std::cerr << "A manual recording did not leave published-version selection\n";
    return false;
  }
  return true;
}

bool recording_run_selection() {
  QTemporaryDir temporary;
  if (!temporary.isValid())
    return false;
  const QString game = temporary.filePath("game");
  if (!QDir().mkpath(game))
    return false;
  const QString path = QDir(game).filePath("game_telemetry-2.db");
  QFile empty(path);
  if (!empty.open(QIODevice::WriteOnly))
    return false;
  empty.close();
  {
    hm::recording::Database db(path.toStdString(), true);
    db.Exec(hm::recording::Schema());
    for (const auto* row : {"run-a,2026-12-08T00:00:00Z", "run-b,2026-12-08T00:01:00Z"}) {
      const QStringList fields = QString::fromLatin1(row).split(',');
      hm::recording::Statement insert(
          db.get(),
          "INSERT INTO runs(run_id,game_id,started_utc,producer,source_config,effective_config,completed) "
          "VALUES(?,?,?,?,?,?,1)");
      insert.Bind(1, fields[0].toStdString());
      insert.Bind(2, "game");
      insert.Bind(3, fields[1].toStdString());
      insert.Bind(4, "hstream");
      insert.Bind(5, "{}");
      insert.Bind(6, "{}");
      insert.Execute();
    }
  }
  CameraExperimentDialog dialog(game);
  auto* version = widget<QComboBox>(dialog, "experimentRecordingVersion");
  auto* manifest = widget<QLineEdit>(dialog, "experimentManifest");
  auto* run = widget<QComboBox>(dialog, "experimentRunId");
  int run_a_version = -1, run_b_version = -1;
  for (int index = 0; index < version->count(); ++index) {
    if (!version->itemData(index).isValid())
      continue;
    version->setCurrentIndex(index);
    if (manifest->text() != path)
      continue;
    if (run->currentData().toString() == "run-a")
      run_a_version = index;
    if (run->currentData().toString() == "run-b")
      run_b_version = index;
  }
  if (run_a_version < 0 || run_b_version < 0)
    return false;
  version->setCurrentIndex(run_a_version);
  run->setCurrentIndex(run->findData("run-b"));
  if (version->currentIndex() != run_b_version) {
    std::cerr << "Choosing another completed run left its recording version bound to the old run\n";
    return false;
  }
  widget<QComboBox>(dialog, "experimentTrajectoryMode")->setCurrentIndex(1);
  auto* prepare = widget<QPushButton>(dialog, "experimentPrepare");
  if (!prepare->isEnabled())
    return false;
  prepare->click();
  if (!widget<QLabel>(dialog, "experimentStatus")->text().contains("Preparing historical state")) {
    std::cerr << "A deliberate run change did not pass recording identity validation\n";
    return false;
  }
  return true;
}

bool recording_suffix_fallback() {
  QTemporaryDir temporary;
  if (!temporary.isValid())
    return false;
  const QString game = temporary.filePath("game");
  if (!QDir().mkpath(game))
    return false;
  const QString path = QDir(game).filePath("hstream_telemetry.sqlite3");
  QFile empty(path);
  if (!empty.open(QIODevice::WriteOnly))
    return false;
  empty.close();
  hm::recording::Database db(path.toStdString(), true);
  db.Exec(hm::recording::Schema());
  hm::recording::Statement insert(
      db.get(),
      "INSERT INTO runs(run_id,game_id,started_utc,producer,source_config,effective_config,completed) "
      "VALUES(?,?,?,?,?,?,1)");
  insert.Bind(1, "legacy-sqlite3");
  insert.Bind(2, "game");
  insert.Bind(3, "2026-12-08T00:00:00Z");
  insert.Bind(4, "hstream");
  insert.Bind(5, "{}");
  insert.Bind(6, "{}");
  insert.Execute();
  CameraExperimentDialog dialog(game);
  auto* manifest = widget<QLineEdit>(dialog, "experimentManifest");
  auto* run = widget<QComboBox>(dialog, "experimentRunId");
  auto* mode = widget<QComboBox>(dialog, "experimentTrajectoryMode");
  if (manifest->text() != path || run->currentData().toString() != "legacy-sqlite3" || !mode->isEnabled())
    return false;
  db.Exec(
      "INSERT INTO runs(run_id,game_id,started_utc,producer,source_config,effective_config,completed) "
      "SELECT 'another-run','other',started_utc,producer,source_config,effective_config,completed FROM runs");
  CameraExperimentDialog merged(game);
  if (!widget<QLineEdit>(merged, "experimentManifest")->text().isEmpty())
    return false;
  db.Exec("DELETE FROM runs WHERE game_id='game'");
  if (!QFile::copy(path, QDir(game).filePath("game_telemetry--lookahead-8.sqlite3")))
    return false;
  CameraExperimentDialog foreign(game);
  return widget<QLineEdit>(foreign, "experimentManifest")->text().isEmpty();
}

bool legacy_source_controls() {
  QTemporaryDir directory;
  if (!directory.isValid())
    return false;
  CameraExperimentDialog dialog;
  auto* manifest = widget<QLineEdit>(dialog, "experimentManifest");
  auto* arena = widget<QLineEdit>(dialog, "experimentLegacyArena");
  auto* config = widget<QLineEdit>(dialog, "experimentLegacyConfig");
  auto* prepare = widget<QPushButton>(dialog, "experimentPrepare");
  auto* status = widget<QLabel>(dialog, "experimentStatus");
  auto* trajectory = widget<QComboBox>(dialog, "experimentTrajectoryMode");
  trajectory->setCurrentIndex(1);
  manifest->clear();
  if (arena->isEnabled() || config->isEnabled())
    return false;
  const QString legacy = directory.filePath("hstream_telemetry.json");
  manifest->setText(legacy);
  if (!arena->isEnabled() || !config->isEnabled() || trajectory->isEnabled() || trajectory->currentIndex() != 0)
    return false;
  arena->setText("unfinished arena draft");
  config->setText(directory.filePath("historical.yaml"));
  for (const QString& extension : {QString("db"), QString("sqlite"), QString("sqlite3")}) {
    manifest->setText(directory.filePath("recording." + extension));
    if (arena->isEnabled() || config->isEnabled() || !trajectory->isEnabled()) {
      std::cerr << "SQLite recording exposes unused Legacy controls or disables trajectory selection\n";
      return false;
    }
    prepare->click();
    // The missing database must reach native preparation, rather than fail
    // immediately on the unrelated retained arena draft.
    if (prepare->isEnabled() || !wait_until([&] { return prepare->isEnabled(); }, 5000) ||
        status->text().contains("Historical arena")) {
      std::cerr << "SQLite preparation validated an irrelevant Legacy arena\n";
      return false;
    }
  }
  manifest->setText(legacy);
  if (!arena->isEnabled() || !config->isEnabled() || arena->text() != "unfinished arena draft" ||
      config->text() != directory.filePath("historical.yaml")) {
    std::cerr << "Switching recording kinds lost the Legacy drafts\n";
    return false;
  }
  prepare->click();
  if (!prepare->isEnabled() || !status->text().contains("Historical arena")) {
    std::cerr << "Legacy preparation skipped its arena validation\n";
    return false;
  }
  return true;
}

bool smoke() {
  for (const auto& [nanoseconds, expected] : std::vector<std::pair<std::uint64_t, QString>>{
           {0, "00:00.00"},
           {1175230000000ULL, "19:35.23"},
           {1175234999999ULL, "19:35.23"},
           {1175235000000ULL, "19:35.24"},
           {59995000000ULL, "01:00.00"},
           {3723450000000ULL, "01:02:03.45"}}) {
    const QString actual = hm::ui::format_camera_experiment_video_time(nanoseconds);
    if (actual != expected) {
      std::cerr << "Camera video time formatting failed: " << actual.toStdString() << " != " << expected.toStdString()
                << '\n';
      return false;
    }
  }
  // Two rectangles of a real clip whose size lies within a single-precision rounding step of a
  // printed boundary: the height 4425.550048828125 and the width 8830.449951171875. Subtracted in
  // single precision they printed 4425.5 and 8830.5.
  for (const auto& [box, expected] : std::vector<std::pair<std::array<float, 4>, QString>>{
           {{4811.5f, 1.683349609375f, 12679.125f, 4427.2333984375f}, QString::fromUtf8("(4811.5, 1.7) 7867.6×4425.6")},
           {{3187.852783203125f, 0.0f, 12018.302734375f, 4967.125f},
            QString::fromUtf8("(3187.9, 0.0) 8830.4×4967.1")}}) {
    const QString actual = hm::ui::format_camera_experiment_program_box(box[0], box[1], box[2], box[3]);
    if (actual != expected) {
      std::cerr << "Camera Program rectangle formatting failed: " << actual.toStdString()
                << " != " << expected.toStdString() << '\n';
      return false;
    }
  }
  CameraExperimentDialog first({}, nullptr, {}, 420000);
  CameraExperimentDialog second;
  auto* playback_start = widget<QDoubleSpinBox>(first, "experimentPlaybackStart");
  auto* start_offset = widget<QDoubleSpinBox>(first, "experimentIn");
  if (playback_start->value() != 420 || playback_start->text() != "00:07:00") {
    std::cerr << "Camera experiment did not inherit Playback start\n";
    return false;
  }
  for (const auto& [text, seconds] :
       std::vector<std::pair<QString, double>>{{"90:23", 5423}, {"12.125", 12.125}, {"01:02:03.5", 3723.5}}) {
    start_offset->findChild<QLineEdit*>()->setText(text);
    start_offset->interpretText();
    if (start_offset->value() != seconds) {
      std::cerr << "Camera experiment rejected an abbreviated offset\n";
      return false;
    }
  }
  start_offset->findChild<QLineEdit*>()->setText("-1");
  start_offset->interpretText();
  if (start_offset->value() < 0)
    return false;
  playback_start->setValue(600);
  if (widget<QDoubleSpinBox>(second, "experimentPlaybackStart")->value() != 0) {
    std::cerr << "Camera experiment playback origin leaked to another dialog\n";
    return false;
  }
  first.show();
  QCoreApplication::processEvents();
  auto* rink_aware = widget<QCheckBox>(first, "experimentRinkAware");
  if (!rink_aware || rink_aware->isEnabled() || rink_aware->isChecked())
    return false;
  start_offset->setFocus();
  const double before_scroll = start_offset->value();
  const QPoint local = start_offset->rect().center();
  QWheelEvent wheel(
      local,
      start_offset->mapToGlobal(local),
      {},
      QPoint(0, 120),
      Qt::NoButton,
      Qt::NoModifier,
      Qt::NoScrollPhase,
      false);
  QApplication::sendEvent(start_offset, &wheel);
  if (start_offset->value() != before_scroll) {
    std::cerr << "Wheel input changed a focused experiment value\n";
    return false;
  }
  auto* maximize_window = widget<QToolButton>(first, "maximizeCameraExperimentWindowButton");
  const auto usable_geometry = [&] {
    auto* plot = widget<QWidget>(first, "experimentCameraPlot");
    auto* pane = widget<QWidget>(first, "experimentControlsPanel");
    auto* target = widget<QWidget>(first, "experimentVideoTarget");
    const QPoint preview_at = target->mapTo(&first, QPoint());
    const QPoint controls_at = pane->mapTo(&first, QPoint());
    const bool usable = plot->isVisible() && pane->isVisible() && plot->height() >= 190 && pane->width() >= 390 &&
        target->width() >= 480 && target->height() >= 270 && controls_at.x() >= preview_at.x() + target->width();
    if (!usable)
      std::cerr << "Camera plot/pane/preview geometry is unusable: plot=" << plot->width() << 'x' << plot->height()
                << " pane=" << pane->width() << 'x' << pane->height() << " preview=" << target->width() << 'x'
                << target->height() << '\n';
    return usable;
  };
  if (!usable_geometry())
    return false;
  auto* resize_grip = first.findChild<QSizeGrip*>();
  if (!first.windowFlags().testFlag(Qt::WindowMaximizeButtonHint) || !first.isSizeGripEnabled() || !resize_grip ||
      !resize_grip->isVisible()) {
    std::cerr << "Camera experiments window must support maximize and resize\n";
    return false;
  }
  const QSize resized = first.size() + QSize(80, 60);
  first.resize(resized);
  if (!wait_until([&] { return first.size() == resized; }, 2000)) {
    std::cerr << "Camera experiments window did not resize: requested " << resized.width() << 'x' << resized.height()
              << ", got " << first.width() << 'x' << first.height() << '\n';
    return false;
  }
  if (!usable_geometry())
    return false;
  maximize_window->click();
  if (!wait_until([&] { return first.isMaximized() && maximize_window->text() == "Restore window"; }, 2000)) {
    std::cerr << "Camera experiments window did not maximize\n";
    return false;
  }
  if (!usable_geometry())
    return false;
  maximize_window->click();
  if (!wait_until([&] { return !first.isMaximized() && maximize_window->text() == "Maximize window"; }, 2000)) {
    std::cerr << "Camera experiments window did not restore\n";
    return false;
  }
  if (!usable_geometry())
    return false;
  auto* preview_focus = widget<QToolButton>(first, "maximizeCameraExperimentPreviewButton");
  auto* preview_stop = widget<QPushButton>(first, "experimentStopPreview");
  auto* realtime = widget<QCheckBox>(first, "experimentRealtimePlayback");
  if (!realtime || !realtime->isEnabled() || !realtime->isChecked()) {
    std::cerr << "Camera preview should expose its existing normal-speed default\n";
    return false;
  }
  realtime->setChecked(false);
  if (!widget<QCheckBox>(second, "experimentRealtimePlayback")->isChecked())
    return false;
  for (const char* name : {"experimentDrawPlayers", "experimentDrawPlayTracking"}) {
    widget<QCheckBox>(first, name)->setChecked(true);
    if (widget<QCheckBox>(second, name)->isChecked())
      return false;
  }
  if (widget<QCheckBox>(first, "experimentDrawRinkMask")->isEnabled())
    return false;
  // Every plot drawing is switchable before anything is prepared, starts in its
  // documented state, explains itself, and belongs to one dialog. Repaint in
  // both states too: an unprepared plot has no frames to draw, which is the
  // case every empty-run guard in paintEvent has to survive.
  auto* camera_plot = widget<QWidget>(first, "experimentCameraPlot");
  for (const auto& [name, on_by_default] : std::vector<std::pair<const char*, bool>>{
           {"experimentPlotLayer_Recorded", true},
           {"experimentPlotLayer_Program", true},
           {"experimentPlotLayer_Crop", true},
           {"experimentPlotLayer_Fast", false},
           {"experimentPlotLayer_Players", false},
           {"experimentPlotLayer_Cluster", false},
           {"experimentPlotLayer_Breakaway", true}}) {
    auto* toggle = widget<QCheckBox>(first, name);
    if (!toggle->isEnabled() || toggle->isChecked() != on_by_default || toggle->toolTip().isEmpty()) {
      std::cerr << "Camera plot layer is unusable or starts in the wrong state: " << name << '\n';
      return false;
    }
    toggle->setChecked(!on_by_default);
    if (widget<QCheckBox>(second, name)->isChecked() != on_by_default) {
      std::cerr << "Camera plot layer leaked to another dialog: " << name << '\n';
      return false;
    }
    if (camera_plot->grab().isNull()) {
      std::cerr << "Camera plot did not paint with layer flipped: " << name << '\n';
      return false;
    }
    toggle->setChecked(on_by_default);
    if (camera_plot->grab().isNull()) {
      std::cerr << "Camera plot did not paint with layer restored: " << name << '\n';
      return false;
    }
  }
  auto* controls_panel = widget<QWidget>(first, "experimentControlsPanel");
  auto* plot_panel = widget<QWidget>(first, "experimentCameraPlotPanel");
  auto* video = widget<QWidget>(first, "experimentVideoTarget");
  const WId original_target = video->winId();
  if (!preview_focus->text().isEmpty() || preview_focus->accessibleName() != "Maximize preview")
    return false;
  preview_focus->click();
  QCoreApplication::processEvents();
  if (controls_panel->isVisible() || plot_panel->isVisible() || preview_focus->accessibleName() != "Restore preview" ||
      video->winId() != original_target || !preview_stop->isEnabled()) {
    std::cerr << "Camera preview did not focus while retaining its GPU target\n";
    return false;
  }
  const auto hidden_before = camera_capture_geometry(first);
  auto* hidden_tabs = widget<QTabWidget>(first, "experimentControlTabs");
  hidden_tabs->resize(hidden_tabs->size() + QSize(0, 17));
  const auto hidden_after = camera_capture_geometry(first);
  if (hidden_before.value("control_tabs") == hidden_after.value("control_tabs") ||
      camera_capture_test::capture_identity(hidden_before) != camera_capture_test::capture_identity(hidden_after)) {
    std::cerr << "Hidden Camera layout invalidated the presented capture identity\n";
    return false;
  }
  const QSize visible_size = video->size();
  video->resize(visible_size + QSize(10, 0));
  if (camera_capture_test::capture_identity(hidden_after) ==
      camera_capture_test::capture_identity(camera_capture_geometry(first))) {
    std::cerr << "Visible Camera geometry escaped the capture identity fence\n";
    return false;
  }
  video->resize(visible_size);
  preview_stop->click();
  QCoreApplication::processEvents();
  if (!controls_panel->isVisible() || !plot_panel->isVisible() ||
      preview_focus->accessibleName() != "Maximize preview") {
    std::cerr << "Stopping camera preview did not restore its layout\n";
    return false;
  }
  if (camera_capture_test::capture_identity(hidden_after) ==
      camera_capture_test::capture_identity(camera_capture_geometry(first)))
    return false; // Restoring visibility is itself a different presented layout.
  auto* first_override = widget<QCheckBox>(first, "experimentOverride_Max_Speed_X_x10");
  QWidget* first_value = control_field(first, "Max_Speed_X_x10");
  if (first_value->isEnabled() || !first.findChild<QPushButton*>("experimentApply"))
    return false;
  first_override->setChecked(true);
  set_control_value(first, "Max_Speed_X_x10", 3.5);
  if (!first_value->isEnabled() || widget<QCheckBox>(second, "experimentOverride_Max_Speed_X_x10")->isChecked())
    return false;
  widget<QLineEdit>(first, "experimentManifest")->setText("/missing/hstream_telemetry.json");
  auto* initial_play = widget<QPushButton>(first, "experimentPlay");
  if (!initial_play->isEnabled()) {
    std::cerr << "Play was unavailable before historical preparation\n";
    return false;
  }
  initial_play->click();
  if (!widget<QProgressBar>(first, "experimentProgress")->isVisible() ||
      widget<QTabWidget>(first, "experimentControlTabs")->isEnabled() ||
      widget<QLineEdit>(first, "experimentManifest")->isEnabled() ||
      !widget<QPushButton>(first, "experimentCancel")->isEnabled())
    return false;
  if (!wait_until([&]() { return widget<QPushButton>(first, "experimentPrepare")->isEnabled(); }, 5000))
    return false;
  if (widget<QLabel>(first, "experimentStatus")->text().contains("Historical start ready"))
    return false;
  CameraExperimentDialog seeded(
      {},
      nullptr,
      {{"Ignore_Largest_Count", 1},
       {"Max_Speed_X_x10", 35},
       {"Stop_Delay_Cooldown_Frames", 90},
       {"Oversized_Player_Percent", 1234.567890123},
       {"Apply_To_Fast_Box", 1},
       {"Apply_To_Follower_Box", 0}});
  if (control_value(seeded, "Ignore_Largest_Count") != 1 ||
      !widget<QCheckBox>(seeded, "experimentOverride_Ignore_Largest_Count")->isChecked() ||
      control_value(seeded, "Max_Speed_X_x10") != 3.5 || control_value(seeded, "Stop_Delay_Cooldown_Frames") != 90 ||
      control_value(seeded, "Oversized_Player_Percent") != 1234.567890123 ||
      !widget<QCheckBox>(seeded, "experimentFastBox")->isChecked() ||
      widget<QCheckBox>(seeded, "experimentFollowerBox")->isChecked())
    return false;
  CameraExperimentDialog roles({}, nullptr, {{"Ignore_Referees", 1}, {"Ignore_Goalies", 0}});
  auto* preview_tabs = widget<QTabBar>(roles, "experimentPreviewTabs");
  if (preview_tabs->count() != 2 || preview_tabs->tabText(0) != "Program" || preview_tabs->tabText(1) != "Stitched" ||
      preview_tabs->tabIcon(0).isNull() || preview_tabs->tabIcon(1).isNull())
    return false;
  for (int tab : {1, 0}) {
    preview_tabs->setCurrentIndex(tab);
    for (const auto& [id, expected] : std::map<QString, double>{{"Ignore_Referees", 1}, {"Ignore_Goalies", 0}}) {
      if (!roles.findChild<QCheckBox*>("experimentOverride_" + id)->isChecked() || control_value(roles, id) != expected)
        return false;
    }
  }
  CameraExperimentDialog small_percentage({}, nullptr, {{"Oversized_Player_Percent", 0.004}});
  if (control_value(small_percentage, "Oversized_Player_Percent") != 0.004)
    return false;
  // The percentage a dialog with no main window opens at need not be whole:
  // the main window's own field and the published contract both carry the raw
  // double, so nothing in this path may truncate it. This pins the resolver;
  // the widget reads the same map through Impl::resolved_defaults, and
  // exercising that end would need an HM_CONFIG_ROOT fixture this test has no
  // other use for.
  {
    const auto baseline = hm::baseline_config::load();
    if (!baseline.ok())
      return false;
    auto fractional = YAML::Clone(baseline->values);
    fractional["rink"]["tracking"]["cam_oversized_percent"] = 175.5;
    const auto resolved = hm::tracking::ReadCameraExperimentControlDefaults(fractional);
    if (!resolved.ok() || resolved->at("Oversized_Player_Percent") != 175.5) {
      std::cerr << "A fractional configured percentage did not survive resolution\n";
      return false;
    }
  }
  // A dialog opened without supplied controls starts at the configured
  // camera, so compare against its own starting value rather than a literal:
  // one dialog's edit must not reach another.
  const double independent_start = control_value(second, "Ignore_Largest_Count");
  set_control_value(seeded, "Ignore_Largest_Count", 3);
  if (control_value(second, "Ignore_Largest_Count") != independent_start || independent_start == 3)
    return false;
  second.show();
  widget<QLineEdit>(second, "experimentManifest")->setText("/missing/hstream_telemetry.json");
  widget<QPushButton>(second, "experimentPrepare")->click();
  second.reject();
  if (!second.isVisible() || !wait_until([&] { return !second.isVisible(); }, 5000))
    return false;
  return true;
}

bool responsive_worker() {
  CameraExperimentPreviewWorker worker;
  worker.Close();
  if (worker.Poll().busy)
    return false;
  std::promise<void> entered, release;
  auto started = entered.get_future();
  const auto released = release.get_future().share();
  worker.Submit([&entered, released](auto&, auto* error) {
    entered.set_value();
    released.wait_for(std::chrono::seconds(5));
    *error = "stale operation failure";
    return false;
  });
  if (!wait_until([&] { return started.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }, 1000)) {
    release.set_value();
    return false;
  }
  int heartbeat = 0;
  QTimer timer;
  QObject::connect(&timer, &QTimer::timeout, [&] { ++heartbeat; });
  timer.start(10);
  if (!wait_until([&] { return heartbeat >= 5; }, 500) || !worker.Poll().busy) {
    release.set_value();
    return false;
  }
  std::atomic<bool> obsolete_ran{false};
  worker.Submit([&](auto&, auto*) {
    obsolete_ran = true;
    return true;
  });
  QElapsedTimer elapsed;
  elapsed.start();
  worker.Close();
  const bool responsive = elapsed.elapsed() < 500 && worker.Poll().busy;
  release.set_value();
  if (!responsive || !wait_until([&] { return !worker.Poll().busy; }, 2000) || obsolete_ran ||
      !worker.Poll().error.empty() || worker.Poll().open)
    return false;
  worker.Submit([](auto&, auto* error) {
    *error = "visible failure";
    return false;
  });
  if (!wait_until([&] { return !worker.Poll().busy; }, 2000) || worker.Poll().error != "visible failure")
    return false;
  for (int i = 0; i < 100; ++i)
    worker.RequestRedraw();
  if (wait_until(
          [&] {
            const auto state = worker.Poll();
            return state.error != "visible failure" || state.busy || state.open;
          },
          150))
    return false;
  for (int attempt = 0; attempt < 2; ++attempt) {
    worker.Submit([](auto& preview, auto* error) { return preview.Resume(error); });
    if (!wait_until(
            [&] {
              const auto state = worker.Poll();
              return !state.busy && !state.open && state.error == "No retained preview is available to resume.";
            },
            2000))
      return false;
  }
  return true;
}

bool require_confirmation(CameraExperimentDialog& dialog) {
  auto* confirmed = widget<QCheckBox>(dialog, "experimentUncropped");
  auto* comparison = widget<QComboBox>(dialog, "experimentComparison");
  auto* enabled = widget<QCheckBox>(dialog, "experimentOverride_Follower_Box_Scale_x100");
  const int count = comparison->count();
  const bool was_enabled = enabled->isChecked();
  confirmed->setChecked(false);
  enabled->setChecked(!was_enabled);
  enabled->setChecked(was_enabled);
  if (wait_until([&] { return comparison->count() != count; }, 350)) {
    std::cerr << "Unconfirmed control edits created a trial\n";
    return false;
  }
  confirmed->setChecked(true);
  return true;
}

bool play_before_prepare_uses_baseline(const QString& manifest) {
  CameraExperimentDialog dialog;
  dialog.show();
  widget<QLineEdit>(dialog, "experimentManifest")->setText(manifest);
  widget<QDoubleSpinBox>(dialog, "experimentDuration")->setValue(1);
  widget<QCheckBox>(dialog, "experimentUncropped")->setChecked(true);
  auto* prepare = widget<QPushButton>(dialog, "experimentPrepare");
  auto* comparison = widget<QComboBox>(dialog, "experimentComparison");
  widget<QPushButton>(dialog, "experimentPlay")->click();
  if (!wait_until([&] { return prepare->isEnabled(); }) || comparison->count() != 2 ||
      comparison->itemText(0) != "Recorded original" || comparison->itemText(1) != "Recomputed baseline" ||
      comparison->currentText() != "Recomputed baseline" ||
      !widget<QLabel>(dialog, "experimentStatus")->text().contains("Video preview requires an X11 display")) {
    std::cerr << "Play before Prepare did not play the recomputed baseline without a current-config trial\n";
    return false;
  }
  return true;
}

bool confirmation(const QString& manifest) {
  {
    CameraExperimentDialog edited;
    edited.show();
    widget<QLineEdit>(edited, "experimentManifest")->setText(manifest);
    widget<QDoubleSpinBox>(edited, "experimentDuration")->setValue(1);
    widget<QCheckBox>(edited, "experimentOverride_Follower_Box_Scale_x100")->setChecked(true);
    set_control_value(edited, "Follower_Box_Scale_x100", 1.8);
    widget<QCheckBox>(edited, "experimentUncropped")->setChecked(true);
    widget<QPushButton>(edited, "experimentPrepare")->click();
    if (!wait_until([&] { return widget<QComboBox>(edited, "experimentComparison")->count() == 3; })) {
      std::cerr << "Preparation dropped explicit camera edits: "
                << widget<QLabel>(edited, "experimentStatus")->text().toStdString() << '\n';
      return false;
    }
  }
  if ((manifest.endsWith(".db") || manifest.endsWith(".sqlite")) && !play_before_prepare_uses_baseline(manifest))
    return false;
  CameraExperimentDialog dialog;
  dialog.show();
  widget<QLineEdit>(dialog, "experimentManifest")->setText(manifest);
  if (manifest.endsWith(".db") || manifest.endsWith(".sqlite")) {
    // Retained Legacy drafts must not prevent a valid database preparation.
    widget<QLineEdit>(dialog, "experimentLegacyArena")->setText("unfinished arena draft");
    widget<QLineEdit>(dialog, "experimentLegacyConfig")->setText("/missing/historical.yaml");
  }
  widget<QDoubleSpinBox>(dialog, "experimentDuration")->setValue(1);
  auto* prepare = widget<QPushButton>(dialog, "experimentPrepare");
  auto* trial_controls = widget<QTabWidget>(dialog, "experimentControlTabs");
  prepare->click();
  if (!wait_until([&]() { return prepare->isEnabled(); }) || !trial_controls->isEnabled() ||
      !require_confirmation(dialog))
    return false;
  if (manifest.endsWith(".db") || manifest.endsWith(".sqlite")) {
    widget<QLineEdit>(dialog, "experimentTrialName")->setText("Current code + current config");
    widget<QPushButton>(dialog, "experimentApply")->click();
    if (!wait_until([&]() {
          return prepare->isEnabled() && widget<QComboBox>(dialog, "experimentComparison")->count() == 3;
        }) ||
        widget<QComboBox>(dialog, "experimentComparison")->currentText() != "Current code + current config") {
      std::cerr << "Source confirmation did not create the default current-config trial\n";
      return false;
    }
    widget<QLineEdit>(dialog, "experimentLegacyArena")->clear();
    widget<QLineEdit>(dialog, "experimentLegacyConfig")->clear();
    if (!trial_controls->isEnabled()) {
      std::cerr << "Inactive Legacy drafts invalidated the prepared database\n";
      return false;
    }
  }
  if (!edit_trial(dialog))
    return false;
  if (!wait_until([&]() { return prepare->isEnabled(); }) ||
      widget<QComboBox>(dialog, "experimentComparison")->count() !=
          ((manifest.endsWith(".db") || manifest.endsWith(".sqlite")) ? 4 : 3) ||
      widget<QLineEdit>(dialog, "experimentTrialName")->text() !=
          ((manifest.endsWith(".db") || manifest.endsWith(".sqlite")) ? "Trial 3" : "Trial 2")) {
    std::cerr << "Confirming the source did not allow the next trial to be calculated\n";
    return false;
  }
  auto* save = widget<QPushButton>(dialog, "experimentSave");
  auto* confirmed = widget<QCheckBox>(dialog, "experimentUncropped");
  auto* comparison = widget<QComboBox>(dialog, "experimentComparison");
  if (!save->isEnabled())
    return false;
  confirmed->setChecked(false);
  comparison->setCurrentIndex(0);
  comparison->setCurrentIndex(2);
  if (!wait_until([&] { return prepare->isEnabled(); }) || save->isEnabled()) {
    std::cerr << "Revoking source confirmation left the existing trial saveable\n";
    return false;
  }
  confirmed->setChecked(true);
  if (!wait_until([&] { return save->isEnabled(); })) {
    std::cerr << "Restoring source confirmation did not enable the existing trial\n";
    return false;
  }
  if (manifest.endsWith(".db") || manifest.endsWith(".sqlite")) {
    widget<QComboBox>(dialog, "experimentTrajectoryMode")->setCurrentIndex(1);
    prepare->click();
    if (!wait_until([&] { return prepare->isEnabled(); }) || comparison->count() != 1 ||
        comparison->currentText() != "Recorded original" || trial_controls->isEnabled() || save->isEnabled() ||
        widget<QCheckBox>(dialog, "experimentDrawPlayTracking")->isEnabled()) {
      std::cerr << "Recorded telemetry exposed native replay controls or comparisons\n";
      return false;
    }
  }
  std::cout << "PASS: confirmation gates trial creation and saving, including revocation and reselection\n";
  return true;
}

// Exercise the real dense serializer without requiring a video renderer. This
// isolates Save/Cancel/Close responsiveness from compositor and decoder checks.
bool save_trial_workflow(QStringList args) {
  const bool observe_close = args.removeAll("--close-during-save") > 0;
  if (args.size() != 7 || !QDir().mkpath(args[3])) {
    std::cerr << "Usage: --save-trial MANIFEST ARTIFACT_DIR DURATION ARENA CONFIG\n";
    return false;
  }
  CameraExperimentDialog dialog;
  dialog.show();
  widget<QLineEdit>(dialog, "experimentManifest")->setText(args[2]);
  widget<QDoubleSpinBox>(dialog, "experimentDuration")->setValue(args[4].toDouble());
  widget<QLineEdit>(dialog, "experimentLegacyArena")->setText(args[5]);
  widget<QLineEdit>(dialog, "experimentLegacyConfig")->setText(args[6]);
  widget<QCheckBox>(dialog, "experimentUncropped")->setChecked(true);
  auto* prepare = widget<QPushButton>(dialog, "experimentPrepare");
  auto* trial_controls = widget<QTabWidget>(dialog, "experimentControlTabs");
  auto* save = widget<QPushButton>(dialog, "experimentSave");
  auto* cancel = widget<QPushButton>(dialog, "experimentCancel");
  auto* status = widget<QLabel>(dialog, "experimentStatus");
  auto* comparison = widget<QComboBox>(dialog, "experimentComparison");
  prepare->click();
  if (!wait_until([&] { return prepare->isEnabled(); }) || !trial_controls->isEnabled()) {
    std::cerr << "Save fixture preparation failed: " << status->text().toStdString() << '\n';
    return false;
  }
  if (!edit_trial(dialog))
    return false;
  if (!wait_until([&] { return save->isEnabled(); }))
    return false;
  const int frames = widget<QSlider>(dialog, "experimentTimeline")->maximum() + 1;
  const QString trial = comparison->currentText();
  QElapsedTimer heartbeat;
  heartbeat.start();
  qint64 longest_gap = 0;
  QTimer responsiveness;
  QObject::connect(
      &responsiveness, &QTimer::timeout, [&] { longest_gap = std::max(longest_gap, heartbeat.restart()); });
  responsiveness.start(10);
  const auto path = [&](const char* name) { return QDir(args[3]).absoluteFilePath(name); };
  if (!save_trial_dialog(save, path("chooser-cancelled.yaml"), false) ||
      QFileInfo::exists(path("chooser-cancelled.yaml")) || !save->isEnabled())
    return false;
  if (!save_trial_dialog(save, path("cancelled.yaml"), true) || save->isEnabled() || !cancel->isEnabled() ||
      cancel->text() != "Cancel saving")
    return false;
  cancel->click();
  if (!wait_until([&] { return save->isEnabled(); }) || QFileInfo::exists(path("cancelled.yaml")) ||
      !status->text().contains("Saving cancelled") || comparison->currentText() != trial)
    return false;
  if (!save_trial_dialog(save, path("saved.yaml"), true) || !wait_until([&] { return save->isEnabled(); }) ||
      !QFileInfo::exists(path("saved.yaml")) || !status->text().contains("Trial saved without a video binding"))
    return false;
  if (observe_close) {
    if (!close_save_probe(dialog, path("closed.yaml"), path("saved.yaml")))
      return false;
  } else {
    if (!save_trial_dialog(save, path("closed.yaml"), true) || save->isEnabled())
      return false;
    dialog.reject();
    if (!wait_until([&] { return !dialog.isVisible(); }) || QFileInfo::exists(path("closed.yaml")))
      return false;
  }
  responsiveness.stop();
  longest_gap = std::max(longest_gap, heartbeat.elapsed());
  const auto exported = YAML::LoadFile(path("saved.yaml").toStdString());
  const bool intact = exported["schema"].as<std::string>() == "hstream-camera-experiment-v1" &&
      exported["name"].as<std::string>() == trial.toStdString() &&
      exported["frames"].size() == static_cast<std::size_t>(frames) &&
      exported["media"]["kind"].as<std::string>() == "none";
  std::cout << "Save/Cancel/Close: " << frames << " frames; longest UI heartbeat gap: " << longest_gap << " ms\n";
  return intact && longest_gap < 1000;
}

bool rink_comparison(const QStringList& args) {
  const QString mode = args.value(8, "anticipate");
  if ((args.size() != 8 && args.size() != 9) ||
      (mode != "anticipate" && mode != "goals" && mode != "zoom" && mode != "combined")) {
    std::cerr << "Usage: --rink-comparison RECORDING.db GAME_DIRECTORY ARTIFACT_DIR OFFSET DURATION PLAYBACK_START "
                 "[anticipate|goals|zoom|combined]\n";
    return false;
  }
  if (!QDir().mkpath(args[4]))
    return false;
  CameraExperimentDialog dialog(args[3], nullptr, {}, std::llround(args[7].toDouble() * 1000));
  dialog.setWindowFlag(Qt::WindowTransparentForInput);
  dialog.setAttribute(Qt::WA_ShowWithoutActivating);
  dialog.show();
  widget<QLineEdit>(dialog, "experimentManifest")->setText(args[2]);
  widget<QComboBox>(dialog, "experimentSourceMode")->setCurrentIndex(0);
  widget<QLineEdit>(dialog, "experimentGameDirectory")->setText(args[3]);
  widget<QDoubleSpinBox>(dialog, "experimentIn")->setValue(args[5].toDouble());
  widget<QDoubleSpinBox>(dialog, "experimentDuration")->setValue(args[6].toDouble());
  widget<QDoubleSpinBox>(dialog, "experimentVideoOrigin")->setValue(args[5].toDouble());
  widget<QCheckBox>(dialog, "experimentUncropped")->setChecked(true);
  widget<QCheckBox>(dialog, "experimentLoop")->setChecked(false);
  auto* prepare = widget<QPushButton>(dialog, "experimentPrepare");
  auto* trial_controls = widget<QTabWidget>(dialog, "experimentControlTabs");
  auto* status = widget<QLabel>(dialog, "experimentStatus");
  prepare->click();
  if (!wait_until([&] { return prepare->isEnabled(); }, 60000) || !trial_controls->isEnabled()) {
    std::cerr << "Prepare failed: " << status->text().toStdString() << '\n';
    return false;
  }
  auto* enabled = widget<QCheckBox>(dialog, "experimentRinkAware");
  if (!enabled->isEnabled()) {
    std::cerr << widget<QLabel>(dialog, "experimentRinkStatus")->text().toStdString() << '\n';
    return false;
  }
  enabled->setChecked(true);
  const bool combined = mode == "combined";
  auto* anticipate = widget<QCheckBox>(dialog, "experimentRinkAnticipate");
  auto* goals = widget<QCheckBox>(dialog, "experimentRinkGoals");
  auto* zoom = widget<QCheckBox>(dialog, "experimentRinkZoom");
  anticipate->setChecked(combined || mode == "anticipate");
  goals->setChecked(combined || mode == "goals");
  zoom->setChecked(combined || mode == "zoom");
  if (!enabled->isChecked() || anticipate->isChecked() != (combined || mode == "anticipate") ||
      goals->isChecked() != (combined || mode == "goals") || zoom->isChecked() != (combined || mode == "zoom"))
    return false;
  std::cout << "Rink comparison mode: " << mode.toStdString() << '\n';
  auto* views = widget<QComboBox>(dialog, "experimentComparison");
  // Prepare may have already appended a current-config trial.
  const int native_view = views->count();
  const int rink_view = native_view + 1;
  widget<QTabWidget>(dialog, "experimentControlTabs")->setCurrentIndex(3);
  widget<QLineEdit>(dialog, "experimentTrialName")->setText("Rink-aware framing");
  if (!apply_trial(dialog))
    return false;
  widget<QPushButton>(dialog, "experimentPlay")->click();
  auto* screenshot = widget<QPushButton>(dialog, "experimentScreenshot");
  if (!wait_until([&] { return screenshot->isEnabled() || status->styleSheet().contains("#b42318"); }, 60000) ||
      !screenshot->isEnabled()) {
    std::cerr << "Trial preview failed: " << status->text().toStdString() << '\n';
    return false;
  }
  auto* play = widget<QPushButton>(dialog, "experimentPlay");
  auto* timeline = widget<QSlider>(dialog, "experimentTimeline");
  auto* target = widget<QWidget>(dialog, "experimentVideoTarget");
  auto* label = widget<QLabel>(dialog, "experimentFrameStatus");
  // Exercise moving playback for both trajectories before matched stills.
  if (views->count() != rink_view + 1 || !views->itemText(native_view).endsWith(" · native") ||
      !views->itemText(rink_view).endsWith(" · rink-aware")) {
    std::cerr << "Apply did not append the native and rink-aware comparison views\n";
    return false;
  }
  for (int view : {rink_view, native_view}) {
    views->setCurrentIndex(view);
    if (!wait_until([&] { return screenshot->isEnabled(); }, 60000))
      return false;
    const int first = timeline->value();
    if (play->text() != "Pause")
      play->click();
    if (!wait_until([&] { return screenshot->isEnabled() && timeline->value() > first + 60; }, 60000)) {
      std::cerr << "Comparison playback made no progress: " << status->text().toStdString() << '\n';
      return false;
    }
    play->click();
    if (!wait_until([&] { return trial_controls->isEnabled(); }, 60000))
      return false;
  }
  // Revisit the beginning after the quarter points to check the warmup
  // samples in both trajectories after a backward seek.
  const int last = timeline->maximum();
  for (int frame : {last / 4, last / 2, last * 3 / 4, 0, 7, 8}) {
    for (int view : {native_view, rink_view}) {
      const int inspected = timeline->value();
      views->setCurrentIndex(view);
      if (!wait_until([&] { return screenshot->isEnabled(); }, 60000))
        return false;
      if (timeline->value() != inspected) {
        std::cerr << "Switching paused A/B views changed the inspected sample\n";
        return false;
      }
      timeline->setValue(frame);
      QMetaObject::invokeMethod(timeline, "sliderReleased", Qt::DirectConnection);
      if (!wait_until([&] { return screenshot->isEnabled() || status->styleSheet().contains("#b42318"); }, 60000) ||
          !screenshot->isEnabled() || timeline->value() != frame)
        return false;
      QString error;
      const QString sample = frame <= 8 ? QString("sample-%1").arg(frame)
          : frame == last / 4           ? "1"
          : frame == last / 2           ? "2"
                                        : "3";
      const QString name = QString("%1-%2").arg(view == native_view ? "baseline" : "rink", sample);
      const QString path = QDir(args[4]).filePath(name + ".png");
      if (!dialog.captureScreenshot(path, &error)) {
        std::cerr << error.toStdString() << '\n';
        return false;
      }
      const QImage screenshot_image(path);
      const double scale = double(screenshot_image.width()) / dialog.width();
      const QPoint origin = target->mapTo(&dialog, QPoint());
      const QImage image = screenshot_image.copy(QRect(
          qRound(origin.x() * scale),
          qRound(origin.y() * scale),
          qRound(target->width() * scale),
          qRound(target->height() * scale)));
      const QSize fitted = QSize(1280, 720).scaled(image.size(), Qt::KeepAspectRatio);
      const QRect video_rect(
          (image.width() - fitted.width()) / 2,
          (image.height() - fitted.height()) / 2,
          fitted.width(),
          fitted.height());
      if (!image.copy(video_rect).save(QDir(args[4]).filePath(name + "-video.png")))
        return false;
      std::cout << name.toStdString() << ": " << label->text().toStdString() << '\n';
    }
  }
  widget<QPushButton>(dialog, "experimentStopPreview")->click();
  std::cout << "PASS: rink-aware trial, moving A/B playback, exact-sample native GPU comparisons\n";
  return true;
}

QJsonObject camera_control_snapshot(CameraExperimentDialog& dialog) {
  QJsonArray controls;
  const auto unused = [](const char*) { return 0; };
  for (const auto& group :
       {tracking_control_specs(unused),
        motion_control_specs(unused),
        role_filter_control_specs(unused),
        player_control_specs(unused)}) {
    for (const auto& spec : group) {
      if (!spec.runtime_key)
        continue;
      const QByteArray id(spec.id);
      const double value = control_value(dialog, QString::fromLatin1(spec.id));
      QWidget* field = control_field(dialog, QString::fromLatin1(spec.id));
      auto* enabled = widget<QCheckBox>(dialog, ("experimentOverride_" + id).constData());
      controls.append(
          QJsonObject{
              {"id", spec.id},
              {"raw_value", value * spec.divisor},
              {"value", value},
              {"divisor", spec.divisor},
              {"override_checked", enabled->isChecked()},
              {"override_enabled", enabled->isEnabled()},
              {"value_enabled", field->isEnabled()}});
    }
  }
  return {
      {"controls", controls},
      {"fast", widget<QCheckBox>(dialog, "experimentFastBox")->isChecked()},
      {"follower", widget<QCheckBox>(dialog, "experimentFollowerBox")->isChecked()},
      {"playback_start_ms", widget<QDoubleSpinBox>(dialog, "experimentPlaybackStart")->value() * 1000}};
}

int confirmed_camera_frame(CameraExperimentDialog& dialog) {
  return camera_capture_test::confirmed_frame(
      widget<QLabel>(dialog, "experimentFrameStatus")->text(),
      widget<QSlider>(dialog, "experimentTimeline")->maximum() + 1,
      widget<QPushButton>(dialog, "experimentScreenshot")->isEnabled());
}

bool e2e(const QStringList& raw_args) {
  QStringList args;
  // Optional test-driver probes leave ordinary e2e coverage unchanged.
  int requested_overlay_frame = -1, expected_frame_count = -1;
  QList<int> exact_seek_frames;
  QString handshake_directory, control_snapshot_path;
  bool close_during_save = false;
  for (const QString& argument : raw_args) {
    const auto parse_nonnegative = [](const QString& value) {
      bool valid = false;
      const int number = value.toInt(&valid);
      if (!valid || number < 0)
        throw std::runtime_error("Expected a nonnegative test frame/count");
      return number;
    };
    if (argument.startsWith("--capture-handshake-dir="))
      handshake_directory = argument.mid(QString("--capture-handshake-dir=").size());
    else if (argument.startsWith("--control-snapshot="))
      control_snapshot_path = argument.mid(QString("--control-snapshot=").size());
    else if (argument == "--close-during-save")
      close_during_save = true;
    else if (argument.startsWith("--overlay-frame="))
      requested_overlay_frame = parse_nonnegative(argument.mid(QString("--overlay-frame=").size()));
    else if (argument.startsWith("--expect-frame-count="))
      expected_frame_count = parse_nonnegative(argument.mid(QString("--expect-frame-count=").size()));
    else if (argument.startsWith("--exact-seek-frames=")) {
      for (const QString& value : argument.mid(QString("--exact-seek-frames=").size()).split(','))
        exact_seek_frames.append(parse_nonnegative(value));
    } else
      args.append(argument);
  }
  if (args.size() < 8) {
    std::cerr
        << "Usage: --e2e MANIFEST PANORAMA ARTIFACT_DIR OFFSET DURATION VIDEO_OFFSET [ARENA] [CONFIG] [PLAYBACK_START] [--overlay-frame=N] [--exact-seek-frames=N,...] [--expect-frame-count=N] [--capture-handshake-dir=DIR] [--control-snapshot=JSON] [--close-during-save]\n";
    return false;
  }
  const QString artifacts = args[4];
  if (!QDir().mkpath(artifacts))
    return false;
  camera_capture_test::Handshake handshake(handshake_directory);
  const auto initial = control_snapshot_path.isEmpty() ? camera_capture_test::Controls{}
                                                       : camera_capture_test::read_controls(control_snapshot_path);
  const qint64 playback_ms = args.size() > 10 ? std::llround(args[10].toDouble() * 1000) : initial.playback_start_ms;
  if (!control_snapshot_path.isEmpty() && playback_ms != initial.playback_start_ms)
    throw std::runtime_error("Positional Playback start differs from the supplied control snapshot");
  QElapsedTimer heartbeat;
  heartbeat.start();
  qint64 longest_gap = 0;
  QTimer responsiveness;
  const auto record_heartbeat = [&] { longest_gap = std::max(longest_gap, heartbeat.restart()); };
  QObject::connect(&responsiveness, &QTimer::timeout, record_heartbeat);
  responsiveness.start(10);
  CameraExperimentDialog dialog(QFileInfo(args[2]).absolutePath(), nullptr, initial.values, playback_ms);
  const auto constructor_controls = camera_control_snapshot(dialog);
  if (constructor_controls.value("playback_start_ms").toDouble() != playback_ms)
    throw std::runtime_error("The supplied Playback start cannot be represented by the Camera control");
  for (const auto& target :
       {std::make_pair("Apply_To_Fast_Box", "fast"), std::make_pair("Apply_To_Follower_Box", "follower")}) {
    const auto supplied = initial.values.find(target.first);
    if (supplied != initial.values.end() &&
        constructor_controls.value(target.second).toBool() != (supplied->second != 0))
      throw std::runtime_error("Camera did not inherit the supplied target choice");
  }
  for (const auto& item : constructor_controls.value("controls").toArray()) {
    const auto actual = item.toObject();
    const auto supplied = initial.values.find(actual.value("id").toString());
    if (supplied != initial.values.end() &&
        (!actual.value("override_checked").toBool() ||
         std::abs(actual.value("raw_value").toDouble() - supplied->second) >
             1e-12 * std::max(1.0, std::abs(supplied->second))))
      throw std::runtime_error("The initial control snapshot cannot be represented without changing its raw value");
  }
  camera_capture_test::write_json(
      QDir(artifacts).filePath("control-context-initial.json"),
      {{"supplied_path", control_snapshot_path},
       {"complete_applicable_map", initial.complete},
       {"actual", constructor_controls}});
  // The GPU test shares the desktop; only its synthetic clicks should seek.
  dialog.setWindowFlag(Qt::WindowTransparentForInput);
  dialog.setAttribute(Qt::WA_ShowWithoutActivating);
  dialog.show();
  widget<QLineEdit>(dialog, "experimentManifest")->setText(args[2]);
  widget<QLineEdit>(dialog, "experimentMedia")->setText(args[3]);
  if (QFileInfo(args[3]).isDir()) {
    widget<QComboBox>(dialog, "experimentSourceMode")->setCurrentIndex(0);
    widget<QLineEdit>(dialog, "experimentGameDirectory")->setText(args[3]);
  } else {
    widget<QComboBox>(dialog, "experimentSourceMode")->setCurrentIndex(1);
  }
  widget<QDoubleSpinBox>(dialog, "experimentIn")->setValue(args[5].toDouble());
  widget<QDoubleSpinBox>(dialog, "experimentDuration")->setValue(args[6].toDouble());
  widget<QDoubleSpinBox>(dialog, "experimentVideoOrigin")->setValue(args[7].toDouble());
  widget<QCheckBox>(dialog, "experimentUncropped")->setChecked(true);
  if (args.size() > 8)
    widget<QLineEdit>(dialog, "experimentLegacyArena")->setText(args[8]);
  if (args.size() > 9)
    widget<QLineEdit>(dialog, "experimentLegacyConfig")->setText(args[9]);
  auto* prepare = widget<QPushButton>(dialog, "experimentPrepare");
  auto* trial_controls = widget<QTabWidget>(dialog, "experimentControlTabs");
  auto* status = widget<QLabel>(dialog, "experimentStatus");
  auto* play = widget<QPushButton>(dialog, "experimentPlay");
  auto* comparison = widget<QComboBox>(dialog, "experimentComparison");
  auto* screenshot = widget<QPushButton>(dialog, "experimentScreenshot");
  auto* plot = widget<QWidget>(dialog, "experimentCameraPlot");
  const QImage unprepared_plot = plot->grab().toImage();
  bool automatic_playing = false;
  play->click();
  if (!wait_until([&]() {
        automatic_playing = automatic_playing || play->text() == "Pause";
        return (automatic_playing && screenshot->isEnabled() && comparison->count() == 2) ||
            status->styleSheet().contains("#b42318");
      }) ||
      !screenshot->isEnabled() || comparison->currentIndex() != 1 || unprepared_plot == plot->grab().toImage()) {
    std::cerr << "Play did not prepare, redraw the trajectory plot and start the baseline preview: "
              << status->text().toStdString() << '\n';
    return false;
  }
  if (play->text() == "Pause")
    play->click();
  if (!wait_until([&]() { return prepare->isEnabled() && trial_controls->isEnabled(); }) || play->text() == "Pause") {
    std::cerr << "Pausing the automatically prepared preview did not restore trial controls\n";
    return false;
  }
  const auto check_resume_cadence = [&](const char* context, qint64 measurement_ms) {
    // This source-rate bound assumes video and telemetry cadences match. The
    // unequal-rate mode has its own exact decoded-image/end checks below.
    if (args.contains("--unequal-cadence"))
      return true;
    auto* resume_timeline = widget<QSlider>(dialog, "experimentTimeline");
    bool duration_ok = false;
    const double duration = args[6].toDouble(&duration_ok);
    const double rate = (resume_timeline->maximum() + 1) / duration;
    if (!duration_ok || !std::isfinite(duration) || duration <= 0 || !std::isfinite(rate) || rate <= 0) {
      std::cerr << "Resume cadence needs a finite, positive recording duration\n";
      return false;
    }
    auto* repeat = widget<QCheckBox>(dialog, "experimentLoop");
    const bool restore_repeat = repeat->isChecked();
    repeat->setChecked(false);
    const auto repeat_guard = qScopeGuard([&] { repeat->setChecked(restore_repeat); });
    // A freshly prerolled graph can begin with decoder latency. Let normal
    // playback catch up before measuring the effects of this Pause.
    play->click();
    QElapsedTimer warmup;
    warmup.start();
    while (warmup.elapsed() < 1000) {
      QCoreApplication::processEvents();
      QThread::msleep(2);
    }
    play->click();
    if (!wait_until([&] { return play->text() == "Resume preview"; })) {
      std::cerr << "Could not establish steady playback before the Resume cadence check\n";
      return false;
    }
    QElapsedTimer settle;
    settle.start();
    while (settle.elapsed() < 200) {
      QCoreApplication::processEvents();
      QThread::msleep(2);
    }
    const int pause_started = resume_timeline->value();
    QElapsedTimer pause_timer;
    pause_timer.start();
    while (pause_timer.elapsed() < 2000) {
      QCoreApplication::processEvents();
      QThread::msleep(2);
    }
    const int resume_start_frame = resume_timeline->value();
    if (resume_start_frame != pause_started) {
      std::cerr << "Paused playback advanced before Resume\n";
      return false;
    }
    QElapsedTimer resumed;
    resumed.start();
    play->click();
    int previous = resume_start_frame;
    long advanced = 0;
    std::optional<int> first_jump;
    bool backwards = false;
    while (resumed.elapsed() < measurement_ms) {
      QCoreApplication::processEvents();
      const int current = resume_timeline->value();
      if (current != previous) {
        const int delta = current - previous;
        if (delta > 0)
          advanced += delta;
        else
          backwards = true;
        if (!first_jump)
          first_jump = delta;
        previous = current;
      }
      QThread::msleep(2);
    }
    const double expected = rate * measurement_ms / 1000.0;
    const long minimum = std::max(1L, static_cast<long>(std::floor(expected * 0.25)));
    const long maximum = static_cast<long>(std::ceil(expected * 1.25 + 2));
    std::cout << "Resume cadence " << context << ": paused_frame=" << resume_start_frame << " advanced=" << advanced
              << " first_jump=" << first_jump.value_or(0) << " allowed=" << minimum << ".." << maximum << '\n';
    if (backwards || advanced < minimum || advanced > maximum || play->text() != "Pause") {
      std::cerr << "Resume advanced outside the source-rate bound after two seconds paused\n";
      return false;
    }
    play->click();
    if (!wait_until([&] { return play->text() == "Resume preview"; })) {
      std::cerr << "Could not pause after the Resume cadence check\n";
      return false;
    }
    return true;
  };
  if (!check_resume_cadence("automatic preview", 1000))
    return false;
  if (!require_confirmation(dialog))
    return false;
  for (auto* control : dialog.findChildren<QCheckBox*>())
    if (control->objectName().startsWith("experimentOverride_"))
      control->setChecked(false);
  widget<QCheckBox>(dialog, "experimentFastBox")->setChecked(false);
  widget<QCheckBox>(dialog, "experimentFollowerBox")->setChecked(true);
  widget<QCheckBox>(dialog, "experimentOverride_Max_Speed_X_x10")->setChecked(true);
  set_control_value(dialog, "Max_Speed_X_x10", 1.5);
  widget<QCheckBox>(dialog, "experimentOverride_Max_Accel_X_x10")->setChecked(true);
  set_control_value(dialog, "Max_Accel_X_x10", 0.2);
  widget<QLineEdit>(dialog, "experimentTrialName")->setText("A · slower pan");
  camera_capture_test::write_json(
      QDir(artifacts).filePath("control-context-trial.json"), camera_control_snapshot(dialog));
  if (!apply_trial(dialog))
    return false;
  if (!widget<QTabWidget>(dialog, "experimentControlTabs")->isEnabled())
    return false;
  if (play->text() != "Pause")
    play->click();
  if (!wait_until([&]() {
        return (comparison->count() == 3 && screenshot->isEnabled()) || status->styleSheet().contains("#b42318");
      }) ||
      !screenshot->isEnabled()) {
    std::cerr << "Trial preview failed: " << status->text().toStdString() << '\n';
    return false;
  }
  std::optional<YAML::Node> reference_trial;
  QString reference_sha256, reference_path;
  if (handshake.enabled()) {
    // A real, separate Save binds the trial's exact immutable sample/PTS rows
    // without adding an accessor or GPU-generation claim to production code.
    reference_path = QDir(artifacts).absoluteFilePath("capture-reference-trial.yaml");
    auto* reference_save = widget<QPushButton>(dialog, "experimentSave");
    auto* reference_play = widget<QPushButton>(dialog, "experimentPlay");
    if (reference_play->text() == "Pause")
      reference_play->click();
    if (!wait_until([&] {
          return reference_play->text() != "Pause" && reference_save->isEnabled() &&
              confirmed_camera_frame(dialog) >= 0;
        }))
      throw std::runtime_error("Capture reference Save did not reach a confirmed paused frame");
    const int paused_reference_frame = confirmed_camera_frame(dialog);
    if (QFileInfo::exists(reference_path) || !save_trial_dialog(reference_save, reference_path, true) ||
        !wait_until([&] { return reference_save->isEnabled(); }) || !QFileInfo::exists(reference_path))
      throw std::runtime_error("Could not save the independent capture reference trial");
    QFile reference_file(reference_path);
    if (!reference_file.open(QIODevice::ReadOnly) || reference_file.size() > 128 * 1024 * 1024)
      throw std::runtime_error("Capture reference trial is unavailable or too large");
    QCryptographicHash digest(QCryptographicHash::Sha256);
    if (!digest.addData(&reference_file))
      throw std::runtime_error("Could not hash the capture reference trial");
    reference_sha256 = QString::fromLatin1(digest.result().toHex());
    reference_trial.emplace(YAML::LoadFile(reference_path.toStdString()));
    if ((*reference_trial)["schema"].as<std::string>() != "hstream-camera-experiment-v1" ||
        (*reference_trial)["frames"].size() !=
            static_cast<std::size_t>(widget<QSlider>(dialog, "experimentTimeline")->maximum() + 1))
      throw std::runtime_error("Capture reference trial differs from the prepared sample range");
    heartbeat.restart(); // Parsing/hash work is test-only; the real Save was measured.
    reference_play->click();
    if (!wait_until([&] {
          const int frame = confirmed_camera_frame(dialog);
          return reference_play->text() == "Pause" && frame >= 0 && frame != paused_reference_frame;
        }))
      throw std::runtime_error("Capture reference Save did not resume verified frame progress");
    camera_capture_test::write_json(
        QDir(artifacts).filePath("capture-reference-playback.json"),
        {{"paused_frame", paused_reference_frame},
         {"resumed_frame", confirmed_camera_frame(dialog)},
         {"playing_after_save", reference_play->text() == "Pause"},
         {"save_enabled_after_resume", reference_save->isEnabled()}});
  }
  const auto observation = [&] {
    const QPoint origin = dialog.mapToGlobal(QPoint());
    const int confirmed = confirmed_camera_frame(dialog);
    const auto geometry = camera_capture_geometry(dialog);
    QJsonArray scroll;
    for (auto* bar : dialog.findChildren<QScrollBar*>())
      scroll.append(
          QJsonObject{
              {"name", bar->objectName()},
              {"orientation", int(bar->orientation())},
              {"value", bar->value()},
              {"maximum", bar->maximum()}});
    QJsonObject value{
        {"device_pixel_ratio", dialog.devicePixelRatioF()},
        {"dialog_global_origin", QJsonArray{origin.x(), origin.y()}},
        {"dialog_size", QJsonArray{dialog.width(), dialog.height()}},
        {"preview", geometry.value("preview")},
        {"timeline", geometry.value("timeline")},
        {"control_tabs", geometry.value("control_tabs")},
        {"geometry_visibility", geometry.value("geometry_visibility")},
        {"tab", widget<QTabWidget>(dialog, "experimentControlTabs")->currentIndex()},
        {"controls", camera_control_snapshot(dialog)},
        {"scroll", scroll},
        {"view", comparison->currentIndex()},
        {"view_name", comparison->currentText()},
        {"manifest", widget<QLineEdit>(dialog, "experimentManifest")->text()},
        {"media", widget<QLineEdit>(dialog, "experimentMedia")->text()},
        {"playing", widget<QPushButton>(dialog, "experimentPlay")->text() == "Pause"},
        {"requested_index", widget<QSlider>(dialog, "experimentTimeline")->value()},
        {"confirmed_index", confirmed},
        {"frame_label", widget<QLabel>(dialog, "experimentFrameStatus")->text()},
        {"screenshot_ready", screenshot->isEnabled()}};
    for (const char* name : {"experimentDrawPlayers", "experimentDrawPlayTracking", "experimentDrawRinkMask"})
      value.insert(name, widget<QCheckBox>(dialog, name)->isChecked());
    QJsonObject layers;
    for (auto* toggle : dialog.findChildren<QCheckBox*>())
      if (toggle->objectName().startsWith("experimentPlotLayer_"))
        layers.insert(toggle->objectName(), toggle->isChecked());
    value.insert("plot_layers", layers);
    if (reference_trial && confirmed >= 0) {
      const auto row = (*reference_trial)["frames"][confirmed];
      value.insert("trial_sample_id", QString::number(row["sample_id"].as<uint64_t>()));
      value.insert("trial_pts_ns", QString::number(row["pts_ns"].as<uint64_t>()));
    }
    return value;
  };
  const auto capture_identity = camera_capture_test::capture_identity;
  const auto stable_observation = [&] { return capture_identity(observation()); };
  const auto capture = [&](const char* name, bool handoff = true) {
    QJsonObject before;
    if (handshake.enabled() && handoff) {
      QJsonObject prior;
      if (!wait_until(
              [&] {
                const auto now = stable_observation();
                const bool stable = !prior.isEmpty() && now == prior && confirmed_camera_frame(dialog) >= 0;
                prior = now;
                return stable;
              },
              2000))
        throw std::runtime_error("Camera capture state did not settle");
      before = observation();
      if (!before.value("playing").toBool() && before.value("requested_index") != before.value("confirmed_index"))
        throw std::runtime_error("Paused requested and Poll-confirmed frames differ");
      handshake.begin(
          QFileInfo(QString::fromLatin1(name)).completeBaseName().toLower(),
          {{"state", before}, {"image", QDir(artifacts).absoluteFilePath(name)}});
    }
    // GPU readback plus full-dialog PNG encoding is an explicit test-driver
    // operation. Count any application gap before it, then exclude only that
    // synchronous capture from the playback responsiveness measurement.
    record_heartbeat();
    QElapsedTimer screenshot_time;
    screenshot_time.start();
    QString error;
    const bool captured = dialog.captureScreenshot(QDir(artifacts).filePath(name), &error);
    heartbeat.restart();
    if (!captured) {
      std::cerr << error.toStdString() << '\n';
      return false;
    }
    const QSize pixels = QImageReader(QDir(artifacts).filePath(name)).size();
    QJsonObject geometry{
        {"device_pixel_ratio", dialog.devicePixelRatioF()},
        {"dialog_size", QJsonArray{dialog.width(), dialog.height()}},
        {"minimum_size", QJsonArray{dialog.minimumWidth(), dialog.minimumHeight()}},
        {"image_size", QJsonArray{pixels.width(), pixels.height()}}};
    const auto captured_geometry = camera_capture_geometry(dialog);
    for (auto entry = captured_geometry.begin(); entry != captured_geometry.end(); ++entry)
      geometry.insert(entry.key(), entry.value());
    const auto after = observation();
    geometry.insert("before_capture", before);
    geometry.insert("after_capture", after);
    geometry.insert("synchronous_capture_ms", screenshot_time.elapsed());
    camera_capture_test::write_json(QDir(artifacts).filePath(QString(name) + ".geometry.json"), geometry);
    std::cout << "Test screenshot " << name << " took " << screenshot_time.elapsed() << " ms\n";
    if (handshake.enabled() && handoff) {
      if (capture_identity(before) != capture_identity(after))
        throw std::runtime_error("Camera checkpoint identity changed during internal capture");
      geometry.insert("reference_trial", reference_path);
      geometry.insert("reference_sha256", reference_sha256);
      geometry.insert("image", QDir(artifacts).absoluteFilePath(name));
      geometry.insert(
          "frame_evidence",
          "Poll-derived UI label/readiness plus immutable trial sample/PTS; no GPU-generation receipt");
      geometry.insert(
          "motion_scope",
          before.value("playing").toBool()
              ? "Playing capture records an observed frame interval; compositor frame identity requires independent review"
              : "Paused index and geometry remain stable through the acknowledged external capture");
      const QString phase = QFileInfo(QString::fromLatin1(name)).completeBaseName().toLower();
      handshake.checkpoint(phase, geometry, stable_observation);
      camera_capture_test::write_json(QDir(artifacts).filePath(phase + ".after-ack.json"), observation());
    }
    return true;
  };
  // Require visible frame progress before using screenshots as playback evidence.
  auto* realtime = widget<QCheckBox>(dialog, "experimentRealtimePlayback");
  if (play->text() == "Pause" && realtime->isEnabled()) {
    std::cerr << "Playback pacing must be locked while the preview is playing\n";
    return false;
  }
  auto* control_tabs = widget<QTabWidget>(dialog, "experimentControlTabs");
  QWidget* tuning_value = control_field(dialog, "Max_Speed_X_x10");
  if (play->text() == "Pause" &&
      (!control_tabs->isEnabled() || !trial_controls->isEnabled() || !tuning_value->isEnabled())) {
    std::cerr << "Tracking controls must remain editable during looping playback\n";
    return false;
  }
  const QString first_frame = widget<QLabel>(dialog, "experimentFrameStatus")->text();
  if (!wait_until(
          [&]() {
            return widget<QLabel>(dialog, "experimentFrameStatus")->text() != first_frame && screenshot->isEnabled();
          },
          10000)) {
    std::cerr << "Video made no presented-frame progress: " << status->text().toStdString() << '\n';
    return false;
  }
  if (handshake.enabled() && !args.contains("--unequal-cadence")) {
    const QSize normal = dialog.size();
    const auto playing_capture = [&](const char* phase) {
      QElapsedTimer settling;
      settling.start();
      if (!wait_until(
              [&] { return settling.elapsed() >= 200 && screenshot->isEnabled() && play->text() == "Pause"; }, 5000))
        throw std::runtime_error("Playing Camera geometry did not settle with a ready frame");
      return capture(phase);
    };
    if (!playing_capture("playing-normal.png"))
      return false;
    dialog.resize(normal + QSize(100, 80));
    if (!playing_capture("playing-resized.png"))
      return false;
    dialog.resize(normal);
    if (!playing_capture("playing-resize-restored.png"))
      return false;
    auto* focus = widget<QToolButton>(dialog, "maximizeCameraExperimentPreviewButton");
    focus->click();
    if (!playing_capture("playing-preview-maximized.png"))
      return false;
    focus->click();
    if (!playing_capture("playing-preview-restored.png"))
      return false;
    auto* maximize = widget<QToolButton>(dialog, "maximizeCameraExperimentWindowButton");
    maximize->click();
    if (!playing_capture("playing-window-maximized.png"))
      return false;
    maximize->click();
    if (!playing_capture("playing-window-restored.png"))
      return false;
  }
  if (args.contains("--unequal-cadence")) {
    auto* timeline = widget<QSlider>(dialog, "experimentTimeline");
    int previous = timeline->value();
    if (!wait_until(
            [&] {
              const int current = timeline->value();
              const bool wrapped = previous > timeline->maximum() / 2 && current < previous;
              previous = current;
              return wrapped;
            },
            15000)) {
      std::cerr << "Unequal-cadence replay did not loop on its actual final decoded image\n";
      return false;
    }
    widget<QCheckBox>(dialog, "experimentLoop")->setChecked(false);
    if (!wait_until([&] { return play->text() != "Pause" && screenshot->isEnabled(); }, 15000) ||
        timeline->value() >= timeline->maximum() || status->styleSheet().contains("#b42318") ||
        !capture("unequal-cadence-end.png")) {
      std::cerr << "Unequal-cadence replay did not pause at its actual final image: " << status->text().toStdString()
                << '\n';
      return false;
    }
    timeline->setValue(timeline->maximum());
    QMetaObject::invokeMethod(timeline, "sliderReleased", Qt::DirectConnection);
    if (!wait_until([&] { return status->text().contains("No matching frame was presented"); }, 20000) ||
        play->text() == "Pause") {
      std::cerr << "A seek to a missing telemetry sample did not fail visibly within its deadline\n";
      return false;
    }
    dialog.reject();
    std::cout
        << "PASS: unequal-cadence repeat and end pause use actual decoded images; missing-sample seek fails bounded\n";
    return true;
  }
  const auto pause_resume_geometry = [&] {
    QList<QRect> result;
    for (const char* name :
         {"experimentVideoTarget",
          "experimentPlay",
          "experimentProgress",
          "experimentActivity",
          "experimentCameraPlotPanel",
          "experimentControlTabs",
          "experimentStatus"}) {
      auto* control = widget<QWidget>(dialog, name);
      result.push_back(QRect(control->mapTo(&dialog, QPoint()), control->size()));
    }
    result.push_back(QRect(QPoint(), dialog.size()));
    return result;
  };
  QList<QList<QRect>> pause_resume_geometries;
  if (play->text() == "Pause") {
    pause_resume_geometries.push_back(pause_resume_geometry());
    play->click();
  }
  if (!wait_until([&] { return realtime->isEnabled() && play->text() == "Resume preview"; }, 60000)) {
    std::cerr << "Pause did not produce a resumable preview\n";
    return false;
  }
  if (!widget<QProgressBar>(dialog, "experimentProgress")->isVisible() ||
      widget<QProgressBar>(dialog, "experimentProgress")->maximum() != 1 ||
      !widget<QLabel>(dialog, "experimentActivity")->isVisible()) {
    std::cerr << "Pause did not retain static progress and activity rows\n";
    return false;
  }
  pause_resume_geometries.push_back(pause_resume_geometry());
  play->click();
  if (!wait_until([&] { return play->text() == "Pause" && screenshot->isEnabled(); }, 60000)) {
    std::cerr << "Resume did not continue the retained preview\n";
    return false;
  }
  pause_resume_geometries.push_back(pause_resume_geometry());
  play->click();
  if (!wait_until([&] { return realtime->isEnabled() && play->text() == "Resume preview"; }, 60000)) {
    std::cerr << "A resumed preview could not be paused again\n";
    return false;
  }
  pause_resume_geometries.push_back(pause_resume_geometry());
  play->click();
  if (!wait_until([&] { return play->text() == "Pause" && screenshot->isEnabled(); }, 60000)) {
    std::cerr << "The second Resume did not continue the retained preview\n";
    return false;
  }
  pause_resume_geometries.push_back(pause_resume_geometry());
  play->click();
  if (!wait_until([&] { return realtime->isEnabled() && play->text() == "Resume preview"; }, 60000)) {
    std::cerr << "A second resumed preview could not be paused again\n";
    return false;
  }
  pause_resume_geometries.push_back(pause_resume_geometry());
  for (const auto& geometry : pause_resume_geometries) {
    if (geometry == pause_resume_geometries.front())
      continue;
    std::cerr << "Pause/Resume changed Camera Experiments geometry\n";
    for (const auto& expected : pause_resume_geometries.front())
      std::cerr << "  expected " << expected.x() << ',' << expected.y() << ' ' << expected.width() << 'x'
                << expected.height() << '\n';
    for (const auto& actual : geometry)
      std::cerr << "  actual   " << actual.x() << ',' << actual.y() << ' ' << actual.width() << 'x' << actual.height()
                << '\n';
    return false;
  }
  widget<QTabWidget>(dialog, "experimentControlTabs")->setCurrentIndex(1);
  auto* timeline = widget<QSlider>(dialog, "experimentTimeline");
  auto* target = widget<QWidget>(dialog, "experimentVideoTarget");
  if (handshake.enabled() && requested_overlay_frame >= 0) {
    if (requested_overlay_frame > timeline->maximum())
      throw std::runtime_error("Paused geometry frame is outside the prepared range");
    timeline->setValue(requested_overlay_frame);
    QMetaObject::invokeMethod(timeline, "sliderReleased", Qt::DirectConnection);
    if (!wait_until([&] { return confirmed_camera_frame(dialog) == requested_overlay_frame; }))
      throw std::runtime_error("Paused geometry did not confirm the fixed overlay frame");
  }
  // Inspect the GPU front buffer: QWidget::grab omits native video, and X11
  // screen grabs can be black when this display is locked or composited.
  const auto visible_preview = [&](const char* phase) {
    QElapsedTimer settle;
    settle.start();
    const auto has_visible_video = [&](const QString& name) {
      const QImage screenshot_image(QDir(artifacts).filePath(name));
      const double scale = double(screenshot_image.width()) / dialog.width();
      const QPoint origin = target->mapTo(&dialog, QPoint(0, 0));
      const QImage image = screenshot_image.copy(QRect(
          qRound(origin.x() * scale),
          qRound(origin.y() * scale),
          qRound(target->width() * scale),
          qRound(target->height() * scale)));
      int bright = 0, samples = 0;
      for (int y = 0; y < image.height(); y += 8)
        for (int x = 0; x < image.width(); x += 8) {
          bright += qGray(image.pixel(x, y)) > 32;
          ++samples;
        }
      return samples > 0 && bright > samples / 10;
    };
    if (handshake.enabled()) {
      // Every synchronous readback in handoff mode has a pre-capture marker.
      // A black captured frame fails; do not hide it behind unobserved retries.
      const QString name = QString::fromLatin1(phase) + ".png";
      return wait_until([&] { return settle.elapsed() >= 200 && screenshot->isEnabled(); }, 5000) &&
          capture(name.toUtf8().constData()) && has_visible_video(name);
    }
    int attempt = 0;
    if (wait_until(
            [&] {
              if (settle.elapsed() < 200 || !screenshot->isEnabled())
                return false;
              const QString probe = QString("%1-probe-%2.png").arg(phase).arg(++attempt);
              if (!capture(probe.toUtf8().constData(), false))
                return false;
              return has_visible_video(probe);
            },
            5000))
      return capture((QString::fromLatin1(phase) + ".png").toUtf8().constData());
    std::cerr << "Native preview lost its image after " << phase << '\n';
    capture("failed-dialog.png", false);
    return false;
  };
  if (!visible_preview("paused-normal"))
    return false;
  const int paused_frame = timeline->value();
  const QSize normal_size = dialog.size();
  for (int i = 0; i < 2; ++i) {
    dialog.resize(i == 0 ? normal_size + QSize(100, 80) : normal_size);
    if (!visible_preview(i == 0 ? "paused-resized" : "paused-resize-restored") || timeline->value() != paused_frame)
      return false;
  }
  auto* focus = widget<QToolButton>(dialog, "maximizeCameraExperimentPreviewButton");
  for (int i = 0; i < 2; ++i) {
    focus->click();
    if (!visible_preview(i == 0 ? "paused-preview-maximized" : "paused-preview-restored") ||
        timeline->value() != paused_frame)
      return false;
  }
  auto* maximize = widget<QToolButton>(dialog, "maximizeCameraExperimentWindowButton");
  for (int i = 0; i < 2; ++i) {
    maximize->click();
    if (!visible_preview(i == 0 ? "paused-window-maximized" : "paused-window-restored") ||
        timeline->value() != paused_frame)
      return false;
  }
  int plot_seek_sequence = 0;
  const auto click_plot_frame = [&](int frame) {
    const QPointF position(14.0 + (plot->width() - 28.0) * frame / timeline->maximum(), plot->height() / 2.0);
    QMouseEvent press(
        QEvent::MouseButtonPress,
        position,
        plot->mapToGlobal(position),
        Qt::LeftButton,
        Qt::LeftButton,
        Qt::NoModifier);
    QApplication::sendEvent(plot, &press);
    QMouseEvent release(
        QEvent::MouseButtonRelease,
        position,
        plot->mapToGlobal(position),
        Qt::LeftButton,
        Qt::NoButton,
        Qt::NoModifier);
    QApplication::sendEvent(plot, &release);
    if (!wait_until([&] { return screenshot->isEnabled() || status->styleSheet().contains("#b42318"); }) ||
        !screenshot->isEnabled() || timeline->value() != frame || play->text() == "Pause") {
      std::cerr << "Visual timeline did not seek and pause at frame " << frame << ": " << status->text().toStdString()
                << '\n';
      return false;
    }
    return visible_preview(camera_capture_test::seek_phase(frame, ++plot_seek_sequence).toUtf8().constData());
  };
  if (plot->accessibleName() != "Visual timeline")
    return false;
  const int comparison_frame = timeline->maximum() / 2;
  const int overlay_frame = requested_overlay_frame >= 0 ? requested_overlay_frame : comparison_frame;
  if ((expected_frame_count >= 0 && timeline->maximum() != expected_frame_count - 1) ||
      overlay_frame > timeline->maximum()) {
    std::cerr << "Requested test range does not match prepared frame count " << timeline->maximum() + 1 << '\n';
    return false;
  }
  for (const int frame : exact_seek_frames) {
    if (frame > timeline->maximum()) {
      std::cerr << "Requested exact seek frame outside prepared range: " << frame << '\n';
      return false;
    }
  }
  for (const int frame : {0, timeline->maximum(), comparison_frame})
    if (!click_plot_frame(frame))
      return false;
  play->click();
  if (!wait_until([&] { return screenshot->isEnabled() && timeline->value() > comparison_frame; }, 60000)) {
    std::cerr << "Play did not resume from the visual timeline selection\n";
    return false;
  }
  if (!click_plot_frame(comparison_frame)) // Clicking during playback also pauses on the requested frame.
    return false;
  if (!check_resume_cadence("paused plot seek", 500))
    return false;
  auto seek_frame = [&](int frame) {
    timeline->setValue(frame);
    QMetaObject::invokeMethod(timeline, "sliderReleased", Qt::DirectConnection);
    const auto presented_frame = [&] {
      // The slider was set by this test. Require the separately published
      // native preview frame label as well as completed screenshot readiness.
      const QString expected = QString("frame %1 / %2").arg(frame + 1).arg(timeline->maximum() + 1);
      return screenshot->isEnabled() && timeline->value() == frame &&
          widget<QLabel>(dialog, "experimentFrameStatus")->text().split("  ·  ").value(3) == expected;
    };
    return wait_until([&]() { return presented_frame() || status->styleSheet().contains("#b42318"); }, 60000) &&
        presented_frame();
  };
  for (const int frame : exact_seek_frames) {
    if (!seek_frame(frame) || play->text() == "Pause") {
      std::cerr << "Exact seek failed at frame " << frame << ": " << status->text().toStdString() << '\n';
      return false;
    }
    std::cout << "Exact seek acknowledged frame " << frame << " / " << timeline->maximum() + 1 << ": "
              << widget<QLabel>(dialog, "experimentFrameStatus")->text().toStdString() << '\n';
    if (!capture(QString("exact-seek-%1.png").arg(frame).toUtf8().constData()))
      return false;
  }
  // Dense ranges cannot identify every frame through plot pixel coordinates.
  // Use the existing exact slider command for the opt-in overlay frame.
  if (!seek_frame(overlay_frame)) {
    std::cerr << "Overlay comparison seek failed: " << status->text().toStdString() << '\n';
    return false;
  }
  if (!capture("experiment-trial-a.png"))
    return false;
  // Change one layer at a time on the same paused frame. Compare only GPU
  // preview pixels, so checkbox painting cannot satisfy the drawing check.
  const QRect logical_rect(target->mapTo(&dialog, QPoint(0, 0)), target->size());
  const QImage clean_capture(QDir(artifacts).filePath("experiment-trial-a.png"));
  const double sx = double(clean_capture.width()) / dialog.width();
  const double sy = double(clean_capture.height()) / dialog.height();
  const QRect video_rect(
      qRound(logical_rect.x() * sx),
      qRound(logical_rect.y() * sy),
      qRound(logical_rect.width() * sx),
      qRound(logical_rect.height() * sy));
  const QImage clean = clean_capture.copy(video_rect);
  for (const char* name : {"experimentDrawPlayers", "experimentDrawPlayTracking", "experimentDrawRinkMask"}) {
    auto* toggle = widget<QCheckBox>(dialog, name);
    if (!toggle->isEnabled()) {
      if (std::string(name) == "experimentDrawRinkMask" && !args[2].endsWith(".db"))
        continue; // Legacy CSV contains no historical mask.
      std::cerr << "Missing prepared drawing: " << name << '\n';
      return false;
    }
    toggle->setChecked(true);
    if (!wait_until([&] { return screenshot->isEnabled(); }))
      return false;
    const QString path = QDir(artifacts).filePath(QString::fromLatin1(name) + ".png");
    if (!capture((QString::fromLatin1(name) + ".png").toUtf8().constData()))
      return false;
    QElapsedTimer comparison_time;
    comparison_time.start();
    const QImage drawn = QImage(path).copy(video_rect);
    int different = 0;
    for (int y = 0; y < clean.height(); ++y)
      for (int x = 0; x < clean.width(); ++x)
        different += clean.pixel(x, y) != drawn.pixel(x, y);
    std::cout << "Test overlay pixel comparison " << name << " took " << comparison_time.elapsed() << " ms\n";
    if (different < 50 || timeline->value() != overlay_frame) {
      std::cerr << "Paused overlay did not draw on the same GPU frame: " << name << " changed=" << different << '\n';
      return false;
    }
    std::cout << name << " changed " << different << " preview pixels on paused frame " << overlay_frame << '\n';
    toggle->setChecked(false);
    if (!wait_until([&] { return screenshot->isEnabled(); }))
      return false;
  }
  // The plot paints on the CPU, so its layers can be checked directly: flipping
  // one must change what the plot draws on the same paused frame.
  if (handshake.enabled()) {
    std::vector<std::pair<QCheckBox*, bool>> previous;
    for (auto* toggle : dialog.findChildren<QCheckBox*>())
      if (toggle->objectName().startsWith("experimentPlotLayer_")) {
        previous.emplace_back(toggle, toggle->isChecked());
        toggle->setChecked(true);
      }
    if (!capture("plot-all-layers.png"))
      return false;
    for (const auto& [toggle, checked] : previous)
      toggle->setChecked(false);
    if (!capture("plot-no-layers.png"))
      return false;
    for (const auto& [toggle, checked] : previous)
      toggle->setChecked(checked);
  }
  for (const char* name :
       {"experimentPlotLayer_Recorded",
        "experimentPlotLayer_Program",
        "experimentPlotLayer_Crop",
        "experimentPlotLayer_Fast",
        "experimentPlotLayer_Players",
        "experimentPlotLayer_Cluster",
        "experimentPlotLayer_Breakaway"}) {
    auto* toggle = widget<QCheckBox>(dialog, name);
    const QImage before = plot->grab().toImage();
    toggle->toggle();
    QCoreApplication::processEvents();
    const QImage after = plot->grab().toImage();
    if (handshake.enabled()) {
      const QString phase = "plot-layer-" + QString::fromLatin1(name).section('_', -1).toLower() +
          (toggle->isChecked() ? "-on.png" : "-off.png");
      if (!capture(phase.toUtf8().constData()))
        return false;
    }
    toggle->toggle();
    int different = 0;
    for (int y = 0; y < before.height(); ++y)
      for (int x = 0; x < before.width(); ++x)
        different += before.pixel(x, y) != after.pixel(x, y);
    std::cout << name << " changed " << different << " plot pixels\n";
    // Program center and crop width exist on every prepared frame. The rest
    // depend on what the clip contains, so their counts are only reported.
    const std::string layer(name);
    if (different == 0 && (layer == "experimentPlotLayer_Program" || layer == "experimentPlotLayer_Crop")) {
      std::cerr << "Camera plot layer drew nothing: " << name << '\n';
      return false;
    }
  }
  const QString before_step = widget<QLabel>(dialog, "experimentFrameStatus")->text();
  widget<QPushButton>(dialog, "experimentNext")->click();
  if (!wait_until(
          [&]() {
            return screenshot->isEnabled() && widget<QLabel>(dialog, "experimentFrameStatus")->text() != before_step;
          },
          60000)) {
    std::cerr << "Paused frame step failed: " << status->text().toStdString() << '\n';
    return false;
  }
  comparison->setCurrentIndex(0);
  if (!seek_frame(overlay_frame) || !capture("experiment-original.png"))
    return false;
  // Require actual native presented-frame progress after Play, followed by an
  // end-to-start transition and several fresh wrapped frames. A Play bug that
  // restarts at zero must not satisfy the automatic-repeat check.
  const auto acknowledged_frame = [&] {
    const QString label = widget<QLabel>(dialog, "experimentFrameStatus")->text().split("  ·  ").value(3);
    const QStringList parts = label.mid(6).split(" / ");
    bool frame_ok = false, count_ok = false;
    const int frame = parts.value(0).toInt(&frame_ok) - 1;
    const int count = parts.value(1).toInt(&count_ok);
    return label.startsWith("frame ") && frame_ok && count_ok && count == timeline->maximum() + 1 && frame >= 0 &&
            frame < count && screenshot->isEnabled()
        ? frame
        : -1;
  };
  const double duration = args[6].toDouble();
  if (!std::isfinite(duration) || duration <= 0)
    return false;
  const double rate = (timeline->maximum() + 1) / duration;
  const int tail_span = std::max(3, std::min(timeline->maximum() / 3, int(std::ceil(rate * 3))));
  const int tail_start = timeline->maximum() - tail_span;
  const int near_end = timeline->maximum() - std::max(2, int(std::ceil(rate / 4)));
  const int wrapped_limit = std::min(timeline->maximum() / 3, int(std::ceil(rate * 2)));
  comparison->setCurrentIndex(2);
  if (!seek_frame(tail_start))
    return false;
  int prior_frame = tail_start, tail_frames = 0, wrapped_frames = 0;
  bool wrapped = false, invalid_repeat = false;
  play->click();
  const bool repeated = wait_until(
      [&] {
        if (status->styleSheet().contains("#b42318"))
          return true;
        const int frame = acknowledged_frame();
        if (frame < 0 || frame == prior_frame || play->text() != "Pause")
          return false;
        std::cout << "Repeat presented frame " << frame << " / " << timeline->maximum() + 1 << '\n';
        if (!wrapped) {
          if (frame > prior_frame && frame > tail_start)
            ++tail_frames;
          else if (frame < prior_frame && tail_frames >= 3 && prior_frame >= near_end && frame <= wrapped_limit) {
            wrapped = true;
            wrapped_frames = 1;
          } else
            invalid_repeat = true;
        } else if (frame > prior_frame && frame <= wrapped_limit)
          ++wrapped_frames;
        else
          invalid_repeat = true;
        prior_frame = frame;
        return invalid_repeat || wrapped_frames >= 3;
      },
      60000);
  if (!repeated || invalid_repeat || wrapped_frames < 3 || status->styleSheet().contains("#b42318")) {
    std::cerr << "Range repeat did not present a verified tail-to-wrap sequence: tail=" << tail_frames
              << " wrapped=" << wrapped_frames << ": " << status->text().toStdString() << '\n';
    return false;
  }
  play->click();
  if (!wait_until([&] { return play->text() != "Pause" && acknowledged_frame() >= 0; }, 60000) ||
      !capture("loop-held-frame.png")) {
    std::cerr << "Repeat Pause did not retain an acknowledged native frame\n";
    return false;
  }
  widget<QCheckBox>(dialog, "experimentLoop")->setChecked(false);
  if (!seek_frame(timeline->maximum() - 6))
    return false;
  play->click();
  if (!wait_until(
          [&]() {
            return (acknowledged_frame() == timeline->maximum() && play->text() != "Pause" &&
                    screenshot->isEnabled()) ||
                status->styleSheet().contains("#b42318");
          },
          60000) ||
      acknowledged_frame() != timeline->maximum() || !screenshot->isEnabled()) {
    std::cerr << "End-of-range pause failed: " << status->text().toStdString() << '\n';
    return false;
  }
  auto* save = widget<QPushButton>(dialog, "experimentSave");
  if (handshake.enabled() && !capture("end-paused.png"))
    return false;
  if (!save->isEnabled()) {
    std::cerr << "Prepared candidate cannot be saved\n";
    return false;
  }
  const QString saved_path = QDir(artifacts).absoluteFilePath("saved-camera-trial.yaml");
  if (QFileInfo::exists(saved_path) || !save_trial_dialog(save, saved_path, false) || QFileInfo::exists(saved_path) ||
      !save->isEnabled()) {
    std::cerr << "Cancelling Save changed the prepared trial or created a file\n";
    return false;
  }
  const QString cancelled_path = QDir(artifacts).absoluteFilePath("cancelled-camera-trial.yaml");
  auto* cancel_save = widget<QPushButton>(dialog, "experimentCancel");
  if (!save_trial_dialog(save, cancelled_path, true) || save->isEnabled() || !cancel_save->isEnabled() ||
      cancel_save->text() != "Cancel saving") {
    std::cerr << "An active Save must leave cancellation available\n";
    return false;
  }
  cancel_save->click();
  if (!wait_until([&] { return save->isEnabled(); }) || QFileInfo::exists(cancelled_path) ||
      !status->text().contains("Saving cancelled") || comparison->currentText() != "A · slower pan") {
    std::cerr << "Cancelling an active Save lost the prepared trial: " << status->text().toStdString() << '\n';
    return false;
  }
  record_heartbeat();
  QElapsedTimer save_time;
  save_time.start();
  const bool saved = save_trial_dialog(save, saved_path, true);
  record_heartbeat();
  std::cout << "Trial Save action took " << save_time.elapsed() << " ms\n";
  if (!saved || !wait_until([&] { return save->isEnabled() || status->styleSheet().contains("#b42318"); }) ||
      !QFileInfo::exists(saved_path) || status->styleSheet().contains("#b42318") || !status->text().contains("saved")) {
    std::cerr << "Save trial failed: " << status->text().toStdString() << '\n';
    return false;
  }
  // Parsing the exported evidence is test work; the actual Save above remains
  // inside the UI responsiveness measurement.
  const YAML::Node exported = YAML::LoadFile(saved_path.toStdString());
  const auto tuning = exported["tuning"]["play-tracker"]["hstream-runtime-tuning"];
  if (exported["schema"].as<std::string>() != "hstream-camera-experiment-v1" ||
      exported["name"].as<std::string>() != "A · slower pan" ||
      exported["frames"].size() != static_cast<std::size_t>(timeline->maximum() + 1) ||
      tuning["max-speed-x"].as<double>() != 1.5 || std::abs(tuning["max-accel-x"].as<double>() - 0.2) > 1e-7 ||
      tuning.size() != 2 || exported["tuning"]["play-tracker"]["hstream-apply-to-fast-box"].as<bool>() ||
      !exported["tuning"]["play-tracker"]["hstream-apply-to-follower-box"].as<bool>() ||
      exported["media"]["kind"].as<std::string>() != (QFileInfo(args[3]).isDir() ? "original-cameras" : "panorama") ||
      exported["frames"][0]["pts_ns"].as<uint64_t>() != exported["in_pts_ns"].as<uint64_t>() ||
      exported["frames"][exported["frames"].size() - 1]["pts_ns"].as<uint64_t>() >=
          exported["out_pts_ns"].as<uint64_t>()) {
    std::cerr << "Saved trial does not retain the selected native range and tuning\n";
    return false;
  }
  if (reference_trial && YAML::Dump(*reference_trial) != YAML::Dump(exported))
    throw std::runtime_error("Final trial Save differs from the immutable capture reference");
  heartbeat.restart();
  widget<QPushButton>(dialog, "experimentStopPreview")->click();
  if (!wait_until([&] { return play->isEnabled(); }) || !click_plot_frame(comparison_frame))
    return false;
  if (handshake.enabled() && !capture("reopened-preview.png"))
    return false;
  if (close_during_save) {
    const bool closed =
        close_save_probe(dialog, QDir(artifacts).absoluteFilePath("closed-camera-trial.yaml"), saved_path);
    std::cout << "PASS: separate Close/Save lifecycle probe; stale-source Save invalidation UNRUN in this option\n";
    return closed;
  }
  auto* in = widget<QDoubleSpinBox>(dialog, "experimentIn");
  in->setValue(in->value() + 1);
  if (!in->isEnabled()) {
    std::cerr << "Stopping preview interrupted editing the recording range\n";
    return false;
  }
  if (save->isEnabled()) {
    std::cerr << "Changing the range left an old candidate saveable with a different media binding\n";
    return false;
  }
  comparison->setCurrentIndex(0);
  comparison->setCurrentIndex(2);
  if (save->isEnabled()) {
    std::cerr << "Selecting an old candidate enabled Save before the new range was prepared\n";
    return false;
  }
  // A failed preparation retains the old candidate for inspection. It must
  // not make that candidate saveable using the edited recording or range.
  widget<QLineEdit>(dialog, "experimentManifest")->setText("/missing/hstream_telemetry.json");
  prepare->click();
  if (!wait_until([&]() { return prepare->isEnabled(); }, 5000) || save->isEnabled()) {
    std::cerr << "Failed preparation re-enabled Save for a stale candidate\n";
    return false;
  }
  std::cout
      << "PASS: Play-triggered historical preparation and plot redraw, parameter trial, actual GPU playback, visible paused resize/maximize, visual timeline seek/resume, paused frame step, original comparison, range loop, end pause, screenshots, trial Save/Cancel, stale trial save invalidation\n";
  std::cout << "Longest UI heartbeat gap: " << longest_gap << " ms\n";
  if (longest_gap > 1000) {
    std::cerr << "Experiment blocked the UI event loop for more than one second\n";
    return false;
  }
  return true;
}

} // namespace

int main(int argc, char** argv) {
  // Qt's default 800px offscreen screen cannot fit the native 480px preview
  // beside the 390px controls pane. Give CPU geometry checks a real desktop
  // allocation; explicit caller platform configurations remain authoritative.
  QTemporaryDir offscreen;
  if (qgetenv("QT_QPA_PLATFORM") == "offscreen") {
    if (!offscreen.isValid())
      return 1;
    const QString configuration = offscreen.filePath("screen.json");
    camera_capture_test::write_json(
        configuration,
        {{"screens",
          QJsonArray{QJsonObject{
              {"name", "camera-test"},
              {"width", 1920},
              {"height", 1400},
              {"logicalDpi", 96},
              {"devicePixelRatio", 1}}}}});
    qputenv("QT_QPA_PLATFORM", "offscreen:configfile=" + QFile::encodeName(configuration));
  }
  QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
  QApplication app(argc, argv);
  try {
    if (app.arguments().size() == 3 && app.arguments()[1] == "--layout-screenshot") {
      CameraExperimentDialog dialog({}, nullptr, {{"Ignore_Referees", 1}, {"Ignore_Goalies", 1}});
      dialog.show();
      auto* tabs = widget<QTabWidget>(dialog, "experimentControlTabs");
      tabs->setCurrentIndex(2);
      QCoreApplication::processEvents();
      return dialog.grab().save(app.arguments()[2]) ? 0 : 1;
    }
    if (app.arguments().contains("--capture-driver-test"))
      return camera_capture_test::tests() ? 0 : 1;
    if (app.arguments().contains("--wider-dialog"))
      return wider_dialog_shares_its_width() ? 0 : 1;
    if (app.arguments().contains("--live-tuning"))
      return live_tuning_preview(app.arguments()) ? 0 : 1;
    if (app.arguments().contains("--save-trial"))
      return save_trial_workflow(app.arguments()) ? 0 : 1;
    if (app.arguments().contains("--rink-comparison"))
      return rink_comparison(app.arguments()) ? 0 : 1;
    if (app.arguments().contains("--e2e"))
      return e2e(app.arguments()) ? 0 : 1;
    if (app.arguments().size() == 3 && app.arguments()[1] == "--confirmation")
      return confirmation(app.arguments()[2]) ? 0 : 1;
    return camera_capture_test::tests() && recording_version_controls() && recording_run_selection() &&
            recording_suffix_fallback() && recorded_only_preparation() && legacy_source_controls() &&
            control_rows_fit() && wider_dialog_shares_its_width() && controls_explain_themselves() && smoke() &&
            screenshot_export_inventory() && responsive_worker()
        ? 0
        : 1;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
