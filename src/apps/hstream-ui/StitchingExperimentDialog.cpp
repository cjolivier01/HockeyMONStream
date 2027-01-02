#include "src/apps/hstream-ui/StitchingExperimentDialog.h"
#include "hstream/src/libs/common/RuntimeControlConfig.h"
#include "hstream/src/libs/stitching/AutoInputLens.h"
#include "src/apps/hstream-ui/ActionIcons.h"
#include "src/apps/hstream-ui/AnsiLogFormat.h"
#include "src/apps/hstream-ui/CalibrationFrameView.h"
#include "src/apps/hstream-ui/CameraChapterWarning.h"
#include "src/apps/hstream-ui/CameraOpticsWidget.h"
#include "src/apps/hstream-ui/InputLensWidget.h"
#include "src/apps/hstream-ui/LogTextEdit.h"
#include "src/apps/hstream-ui/MatchEditorDialog.h"
#include "src/apps/hstream-ui/NativePreviewSurface.h"
#include "src/apps/hstream-ui/PreviewDialogWindow.h"
#include "src/apps/hstream-ui/StitchingStillPreview.h"
#include "src/apps/hstream-ui/SupervisedProcess.h"

#include "hstream/src/libs/common/GameOperationOwner.h"
#include "src/apps/hstream-ui/ClusterPreferences.h"
#include "src/apps/hstream-ui/ExperimentTaskRuntime.h"
#include "src/apps/hstream-ui/StitchingExperimentBackend.h"
#include "src/apps/hstream-ui/StitchingExperimentStore.h"
#include "src/apps/hstream-ui/StitchingWorkflow.h"

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/UserConfig.h"
#include "hstream/src/libs/common/utils.h"
#include "hstream/src/libs/stitching/CalibrationMatches.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/PlayerFrameSelection.h"
#include "hstream/src/libs/stitching/TransactionState.h"
#include "src/apps/hstream-ui/StitchingExperimentDefaults.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QDebug>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QPointer>
#include <QtCore/QProcess>
#include <QtCore/QRegularExpression>
#include <QtCore/QScopeGuard>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QSignalBlocker>
#include <QtCore/QTemporaryDir>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtCore/QUuid>
#include <QtGui/QCloseEvent>
#include <QtGui/QGuiApplication>
#include <QtGui/QImageReader>
#include <QtGui/QKeyEvent>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QResizeEvent>
#include <QtGui/QShortcut>
#include <QtGui/QTextCursor>
#include <QtGui/QTextDocument>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QGroupBox>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QProgressBar>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QTabBar>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QTableWidget>
#include <QtWidgets/QTimeEdit>
#include <QtWidgets/QToolButton>
#include <QtWidgets/QVBoxLayout>

#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <utility>
#include <vector>

#ifdef Q_OS_UNIX
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace {

void insert_log_output(LogTextEdit* log, QString text) {
  text.replace("\r\n", "\n");
  text.replace('\r', '\n');
  const bool dark = log->palette().color(QPalette::Base).lightness() < 128;
  log->editLog([&] {
    QTextCursor cursor(log->document());
    cursor.movePosition(QTextCursor::End);
    const auto lines = text.split('\n');
    for (int index = 0; index < lines.size(); ++index) {
      if (index != 0)
        cursor.insertBlock();
      cursor.insertHtml("<span style=\"white-space:pre-wrap\">" + hm::ui::ansi_to_html(lines[index], dark) + "</span>");
      cursor.setCharFormat(QTextCharFormat());
    }
  });
}

void add_image_navigation(QVBoxLayout* layout, CalibrationFrameView* view) {
  auto* controls = new QHBoxLayout();
  const auto add = [&](const char* name, const char* label, ActionIcon icon, auto method) {
    auto* button = new QToolButton(view->parentWidget());
    button->setObjectName(view->objectName() + name);
    button->setIcon(action_icon(icon));
    button->setText(label);
    button->setToolTip(label);
    button->setAccessibleName(label);
    QObject::connect(button, &QToolButton::clicked, view, method);
    controls->addWidget(button);
  };
  add("ZoomOut", "Zoom out", ActionIcon::ZoomOut, &CalibrationFrameView::zoomOut);
  add("ZoomIn", "Zoom in", ActionIcon::ZoomIn, &CalibrationFrameView::zoomIn);
  add("ActualSize", "Actual size (1:1)", ActionIcon::ActualSize, &CalibrationFrameView::actualSize);
  add("Fit", "Fit image", ActionIcon::Fit, &CalibrationFrameView::fitImage);
  controls->addStretch();
  layout->addLayout(controls);
}

// Shared by the Inspect tooltip and its click-time refusal.
constexpr char kWorkspaceInUseTip[] = "This candidate's workspace is in use; inspect it once that work finishes.";

constexpr char kStitchedPreviewOptions[] =
    "pipeline.streammux.batch-size=2,pipeline.streammux.sync-inputs=0,"
    "pipeline.streammux.batched-push-timeout=2147483647,pipeline.streammux.frame-num-reset-on-stream-reset=0,"
    "pipeline.streammux.frame-num-reset-on-eos=0,pipeline.hmstitcher.show=0";

class StitchingExperimentVideoTarget : public hm::ui::NativePreviewSurface {
 public:
  explicit StitchingExperimentVideoTarget(QWidget* parent) : NativePreviewSurface(parent) {
    if (QGuiApplication::platformName() == "xcb") {
      setAttribute(Qt::WA_NativeWindow);
      setAttribute(Qt::WA_PaintOnScreen);
      setAttribute(Qt::WA_NoSystemBackground);
    }
    setMinimumSize(320, 180);
    QSizePolicy policy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    policy.setRetainSizeWhenHidden(true);
    setSizePolicy(policy);
    QPalette background = palette();
    background.setColor(QPalette::Window, Qt::black);
    setPalette(background);
    setAutoFillBackground(QGuiApplication::platformName() != "xcb");
  }

  void set_renderer_active(bool active) {
    wait.expect(active);
    // Qt owns idle pixels. While the runner owns the native target, keep its
    // frames out of the backing store without replacing the window's XID.
    const bool direct = active && QGuiApplication::platformName() == "xcb";
    setAttribute(Qt::WA_PaintOnScreen, direct);
    setAttribute(Qt::WA_NoSystemBackground, direct);
    setAutoFillBackground(!active);
    update();
  }

  QPaintEngine* paintEngine() const override {
    return testAttribute(Qt::WA_PaintOnScreen) ? nullptr : QWidget::paintEngine();
  }

  std::function<void()> toggle_focus;

 protected:
  void mouseDoubleClickEvent(QMouseEvent* event) override {
    if (event->button() == Qt::LeftButton && toggle_focus) {
      toggle_focus();
      event->accept();
      return;
    }
    QWidget::mouseDoubleClickEvent(event);
  }
};

class SelectedFrameCoverage : public QWidget {
 public:
  explicit SelectedFrameCoverage(QWidget* parent) : QWidget(parent) {
    setMinimumSize(240, 135);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  }
  void set_coverage(const std::vector<uint16_t>& cells) {
    cells_ = cells;
    update();
  }

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter painter(this);
    constexpr unsigned columns = kStitchingExperimentCoverageColumns;
    constexpr unsigned rows = kStitchingExperimentCoverageRows;
    const double cell_width = static_cast<double>(width()) / columns;
    const double cell_height = static_cast<double>(height()) / rows;
    painter.fillRect(rect(), QColor("#f3f4f6"));
    for (const uint16_t value : cells_) {
      if (value >= kStitchingExperimentCoverageColors.size() * columns * rows)
        continue;
      const unsigned band = value / (columns * rows);
      const unsigned cell = value % (columns * rows);
      painter.fillRect(
          QRectF(
              (cell % columns + static_cast<double>(band) / 3) * cell_width,
              cell / columns * cell_height,
              cell_width / 3,
              cell_height),
          QColor(kStitchingExperimentCoverageColors[band]));
    }
    painter.setPen(QColor("#d1d5db"));
    for (unsigned column = 0; column <= columns; ++column)
      painter.drawLine(QPointF(column * cell_width, 0), QPointF(column * cell_width, height()));
    for (unsigned row = 0; row <= rows; ++row)
      painter.drawLine(QPointF(0, row * cell_height), QPointF(width(), row * cell_height));
  }

 private:
  std::vector<uint16_t> cells_;
};

QString exact_frame_time(uint64_t nanoseconds) {
  const uint64_t seconds = nanoseconds / 1000000000ULL;
  return QString("%1:%2:%3.%4")
      .arg(seconds / 3600, 2, 10, QLatin1Char('0'))
      .arg(seconds / 60 % 60, 2, 10, QLatin1Char('0'))
      .arg(seconds % 60, 2, 10, QLatin1Char('0'))
      .arg(nanoseconds % 1000000000ULL, 9, 10, QLatin1Char('0'));
}

QString format_time(const QTime& time) {
  return time.msec() == 0 ? time.toString("HH:mm:ss") : time.toString("HH:mm:ss.zzz");
}

std::optional<QTime> parse_time(const QString& value) {
  QTime parsed = QTime::fromString(value.trimmed(), "HH:mm:ss.zzz");
  if (!parsed.isValid())
    parsed = QTime::fromString(value.trimmed(), "HH:mm:ss");
  return parsed.isValid() ? std::optional<QTime>(parsed) : std::nullopt;
}

void merge_feature_map(YAML::Node target, const YAML::Node& layer) {
  for (const auto& entry : layer) {
    const std::string key = entry.first.as<std::string>();
    if (entry.second.IsMap() && target[key].IsMap())
      merge_feature_map(target[key], entry.second);
    else
      target[key] = YAML::Clone(entry.second);
  }
}

// Resolve only the two canonical feature settings needed by this editor. The
// runner continues to own the remaining configuration and native properties.
void overlay_feature_settings(YAML::Node& effective, const YAML::Node& layer) {
  const YAML::Node stitching = layer && layer.IsMap() ? layer["stitching"] : YAML::Node();
  if (!stitching || stitching.IsNull())
    return;
  if (!stitching.IsMap())
    throw std::runtime_error("stitching must be a configuration map");
  for (const char* key :
       {"control_point_matcher",
        "control_point_resolution",
        "control_point_selection",
        "control_point_filtering",
        "camera_configs",
        "camera_config",
        "camera_fov",
        "input_lens",
        "input_cameras",
        "input_start_times",
        "auto_input_lens_frozen",
        "camera_automation"}) {
    if (stitching[key]) {
      if (std::string(key) != "input_start_times" && stitching[key].IsMap() && effective["stitching"][key].IsMap())
        merge_feature_map(effective["stitching"][key], stitching[key]);
      else
        effective["stitching"][key] = YAML::Clone(stitching[key]);
    }
  }
  hm::stitching::PreserveLegacyInputLensSelection(effective, layer);
}

hm::stitching::ControlPointMatcher feature_matcher(const YAML::Node& config, const YAML::Node& baseline = {}) {
  const auto matcher = hm::stitching::resolve_control_point_matcher(config, baseline);
  if (!matcher.ok())
    throw std::runtime_error(matcher.status().ToString());
  return *matcher;
}

QString fixed_feature_size(hm::stitching::ControlPointMatcher matcher) {
  using hm::stitching::ControlPointMatcher;
  switch (matcher) {
    case ControlPointMatcher::kAkazeHamming:
      return "1920 px maximum";
    case ControlPointMatcher::kLoFTR:
      return "1600 px maximum";
    case ControlPointMatcher::kDeDoDeLightGlue:
      return "1024 × 576";
    case ControlPointMatcher::kSuperPointLightGlue:
      return {};
  }
  return {};
}

std::optional<std::vector<int>> parse_positive_list(
    const QString& text,
    int minimum,
    int maximum,
    const QString& label,
    QString* error) {
  std::vector<int> values;
  std::set<int> unique;
  for (const QString& item : text.split(',', Qt::SkipEmptyParts)) {
    bool ok = false;
    const int value = item.trimmed().toInt(&ok);
    if (!ok || value < minimum || value > maximum) {
      *error = QString("%1 must be comma-separated integers from %2 through %3, not ‘%4’.")
                   .arg(label)
                   .arg(minimum)
                   .arg(maximum)
                   .arg(item.trimmed());
      return std::nullopt;
    }
    if (unique.insert(value).second)
      values.push_back(value);
  }
  if (values.empty()) {
    *error = "Enter at least one value.";
    return std::nullopt;
  }
  return values;
}

std::optional<std::vector<QString>> parse_time_list(const QString& text, QString* error) {
  std::vector<QString> values;
  std::set<QString> unique;
  for (const QString& item : text.split(',', Qt::SkipEmptyParts)) {
    QString normalized;
    try {
      const auto ns = hm::stitch_frame_time_to_nanoseconds(item.trimmed().toStdString());
      normalized = (ns < 0 ? QString("-") : QString()) + format_time(QTime(0, 0).addMSecs(std::abs(ns) / 1000000));
    } catch (const std::exception&) {
      *error = QString("Invalid first calibration frame ‘%1’; use [-]HH:MM:SS[.mmm].").arg(item.trimmed());
      return std::nullopt;
    }
    if (unique.insert(normalized).second)
      values.push_back(normalized);
  }
  if (values.empty()) {
    *error = "Enter at least one start frame time.";
    return std::nullopt;
  }
  return values;
}

std::optional<std::vector<std::array<double, 3>>> parse_rotations(const QString& text, QString* error) {
  std::vector<std::array<double, 3>> values;
  for (const QString& item : text.split(',', Qt::SkipEmptyParts)) {
    const QStringList pair = item.trimmed().split('/');
    bool pitch_ok = false;
    bool roll_ok = false;
    const double pitch = pair.value(0).trimmed().toDouble(&pitch_ok);
    const double roll = pair.value(1).trimmed().toDouble(&roll_ok);
    if (pair.size() != 2 || !pitch_ok || !roll_ok || !std::isfinite(pitch) || !std::isfinite(roll) || pitch < -180 ||
        pitch > 180 || roll < -180 || roll > 180) {
      *error = QString("Invalid rink rotation ‘%1’; use pitch/roll pairs such as 0/0,-1.5/0.5.").arg(item.trimmed());
      return std::nullopt;
    }
    const std::array<double, 3> rotation{0.0, pitch, roll};
    if (std::find(values.begin(), values.end(), rotation) == values.end())
      values.push_back(rotation);
  }
  if (values.empty()) {
    *error = "Enter at least one pitch/roll pair.";
    return std::nullopt;
  }
  return values;
}

struct ExperimentSessionInspection {
  std::vector<int> pidfds;
  bool unverified{false};

  ~ExperimentSessionInspection() {
#ifdef Q_OS_UNIX
    for (int descriptor : pidfds)
      ::close(descriptor);
#endif
  }
  ExperimentSessionInspection() = default;
  ExperimentSessionInspection(ExperimentSessionInspection&& other) noexcept : unverified(other.unverified) {
    pidfds.swap(other.pidfds);
  }
  ExperimentSessionInspection& operator=(ExperimentSessionInspection&&) = delete;
  ExperimentSessionInspection(const ExperimentSessionInspection&) = delete;
  ExperimentSessionInspection& operator=(const ExperimentSessionInspection&) = delete;
};

ExperimentSessionInspection inspect_experiment_session(qint64 session_id, const QString& token) {
  ExperimentSessionInspection inspection;
  if (session_id == 0 && token.isEmpty())
    return inspection;
#if defined(Q_OS_UNIX) && defined(SYS_pidfd_open) && defined(SYS_pidfd_send_signal)
  if (session_id <= 0 || token.isEmpty()) {
    inspection.unverified = true;
    return inspection;
  }
  QDir proc("/proc");
  if (!proc.exists() || !proc.isReadable()) {
    inspection.unverified = true;
    return inspection;
  }
  const QByteArray expected = "HSTREAM_EXPERIMENT_PROCESS_TOKEN=" + token.toUtf8();
  const QStringList entries = proc.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::NoSort);
  // Our own PID must be visible even when there are no experiment processes.
  if (!entries.contains(QString::number(::getpid())))
    inspection.unverified = true;
  for (const QString& entry : entries) {
    bool numeric = false;
    const qint64 parsed = entry.toLongLong(&numeric);
    if (!numeric || parsed <= 0)
      continue;
    const pid_t pid = static_cast<pid_t>(parsed);
    const int pidfd = static_cast<int>(::syscall(SYS_pidfd_open, pid, 0));
    if (pidfd < 0) {
      if (errno != ESRCH)
        inspection.unverified = true;
      continue;
    }
    const pid_t observed_session = ::getsid(pid);
    if (observed_session != static_cast<pid_t>(session_id)) {
      if (observed_session < 0 && errno != ESRCH)
        inspection.unverified = true;
      ::close(pidfd);
      continue;
    }
    QFile environment(QString("/proc/%1/environ").arg(entry));
    if (!environment.open(QIODevice::ReadOnly)) {
      if (::syscall(SYS_pidfd_send_signal, pidfd, 0, nullptr, 0) == 0 || errno != ESRCH)
        inspection.unverified = true;
      ::close(pidfd);
      continue;
    }
    const QList<QByteArray> variables = environment.readAll().split('\0');
    if (::syscall(SYS_pidfd_send_signal, pidfd, 0, nullptr, 0) != 0) {
      if (errno != ESRCH)
        inspection.unverified = true;
      ::close(pidfd);
      continue;
    }
    if (environment.error() != QFileDevice::NoError) {
      inspection.unverified = true;
      ::close(pidfd);
      continue;
    }
    if (!variables.contains(expected)) {
      ::close(pidfd);
      continue;
    }
    inspection.pidfds.push_back(pidfd);
  }
#else
  (void)session_id;
  (void)token;
  inspection.unverified = session_id > 0 || !token.isEmpty();
#endif
  return inspection;
}

bool experiment_session_alive(qint64 session_id, const QString& token) {
  ExperimentSessionInspection inspection = inspect_experiment_session(session_id, token);
  return inspection.unverified || !inspection.pidfds.empty();
}

bool signal_experiment_session(qint64 session_id, const QString& token, int signal) {
  ExperimentSessionInspection inspection = inspect_experiment_session(session_id, token);
  bool signalled = false;
  for (int pidfd : inspection.pidfds) {
#if defined(Q_OS_UNIX) && defined(SYS_pidfd_send_signal)
    signalled = ::syscall(SYS_pidfd_send_signal, pidfd, signal, nullptr, 0) == 0 || signalled;
#else
    (void)pidfd;
    (void)signal;
#endif
  }
  return signalled;
}

void interrupt_process(QProcess* process, qint64 session_id, const QString& token) {
  if (process && hm::ui::HasSupervisedProcess(*process)) {
    (void)hm::ui::SignalSupervisedProcess(*process, SIGINT);
    return;
  }
  const bool signalled = signal_experiment_session(session_id, token, SIGINT);
  if (!signalled && process && process->state() != QProcess::NotRunning)
    process->terminate();
}

void kill_process(QProcess* process, qint64 session_id, const QString& token) {
  if (process && hm::ui::HasSupervisedProcess(*process)) {
    (void)hm::ui::SignalSupervisedProcess(*process, SIGKILL);
    return;
  }
  (void)signal_experiment_session(session_id, token, SIGKILL);
  if (process && process->state() != QProcess::NotRunning)
    process->kill();
}

// Read only bounded metadata here. Store publication revalidates workspace
// ownership, count and anchor; source/input validation stays on the reuse worker.
absl::StatusOr<std::string> recover_selection_fingerprint(
    const StitchingExperimentStore& store,
    const StitchingExperimentWorkspace& workspace) {
  auto directory = hm::stitching::PinnedDirectory::Open(store.game_directory, "experiment game");
  if (!directory.ok())
    return directory.status();
  for (const auto& component : workspace.game_directory.lexically_relative(store.game_directory)) {
    auto child = directory->OpenChild(component.string(), "saved experiment directory");
    if (!child.ok())
      return child.status();
    if (!child->has_value())
      return absl::NotFoundError("Saved experiment directory is missing");
    *directory = std::move(**child);
  }
  auto text = hm::stitching::read_bounded_regular_file_no_follow(
      directory->path() / "_hockeymon/config.yaml", 4 * 1024 * 1024, "saved experiment config");
  if (!text.ok())
    return text.status();
  try {
    const YAML::Node config = YAML::Load(*text);
    const YAML::Node calibration = config["hstream_ui"]["stitching_calibration"];
    if (!calibration.IsMap() || calibration["invalidation_id"].as<std::string>("") != workspace.invalidation_id ||
        calibration["control_points"].as<int>(0) != workspace.settings.control_points ||
        calibration["frame_count"].as<int>(0) != workspace.settings.frame_count ||
        config["stitching"]["calibration_frame_count"].as<int>(0) != workspace.settings.frame_count)
      return absl::FailedPreconditionError("Saved experiment owner or settings changed");
    const YAML::Node selection = config["stitching"]["calibration_frame_selection"];
    const YAML::Node inputs = config["stitching"]["calibration_frame_inputs_fingerprint"];
    if (!selection && !inputs)
      return std::string();
    auto plan = hm::stitching::ParsePlayerFrameSelectionPlan(selection);
    if (!plan.ok())
      return plan.status();
    if (inputs && (!inputs.IsScalar() || inputs.as<std::string>() != plan->fingerprint))
      return absl::FailedPreconditionError("Saved frame inputs do not match their selection");
    return plan->fingerprint;
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError("Invalid saved experiment config: " + std::string(error.what()));
  }
}

} // namespace

struct StitchingExperimentDialog::Impl {
  enum class CandidatePhase { kCalibration, kScan };

  struct Candidate {
    StitchingExperimentSettings settings;
    std::optional<StitchingExperimentWorkspace> workspace;
    int sequence{0};
    int row{-1};
    int baseline_sequence{0};
    int selection_owner_sequence{0};
    std::string saved_selection_fingerprint;
    int scan_duration_seconds{60};
    bool requires_ice_mask{false};
    CandidatePhase phase{CandidatePhase::kCalibration};
    bool has_selected_frames{false};
    bool selection_reuse_blocked{false};
    bool complete{false};
    bool queued{true};
    bool main_calibration{false};
    std::optional<StoredStitchingExperiment> stored;
    QString reservation_token;
    QString failure;
    QString process_output_tail;
    // Only additions made in this dialog suppress repeated Add requests. Saved
    // rows remain input owners, while a reopened matrix may intentionally rerun.
    QByteArray requested_config_revision;
    // Unlike Add deduplication, source provenance survives reopening so a new
    // player scan cannot borrow a baseline from different camera settings.
    QByteArray source_config_revision;
  };

  StitchingExperimentDialog* dialog;
  QString game_directory;
  QString runner;
  QString working_directory;
  QString pipeline_config;
  QProcessEnvironment environment;
  StitchingExperimentSettings initial_settings;
  std::function<void()> selection_applied;
  QLineEdit* control_points{nullptr};
  QLineEdit* frame_counts{nullptr};
  QLineEdit* start_frames{nullptr};
  QComboBox* control_point_selection{nullptr};
  QComboBox* control_point_resolution{nullptr};
  QCheckBox* epipolar_ransac{nullptr};
  QCheckBox* homography_consistency{nullptr};
  QComboBox* control_point_matcher{nullptr};
  YAML::Node feature_defaults;
  QString feature_settings_error;
  InputLensWidget* input_lens{nullptr};
  QComboBox* camera_configuration{nullptr};
  std::vector<hm::stitching::StitchCameraConfiguration> camera_configurations;
  QCheckBox* camera_auto_fov{nullptr};
  hm::stitching::AutoInputLensResult camera_result;
  std::vector<CameraOpticsWidget*> camera_editors;
  std::vector<CameraSourceStartWidget*> camera_start_editors;
  QGroupBox* camera_metadata_group{nullptr};
  QLabel* camera_metadata_status{nullptr};
  QGroupBox* camera_fov_group{nullptr};
  QLabel* camera_fov_status{nullptr};
  QDoubleSpinBox* camera_vertical_fov{nullptr};
  std::function<void(bool)> refresh_camera;
  QDoubleSpinBox* camera_horizontal_fov{nullptr};
  hm::stitching::StitchCameraSelection camera_settings;
  bool feature_size_selectable{false};
  QCheckBox* shared_rotation{nullptr};
  QLineEdit* rotations{nullptr};
  QCheckBox* prefer_player_frames{nullptr};
  QSpinBox* scan_duration{nullptr};
  QPushButton* add_to_batch{nullptr};
  QPushButton* remove_from_batch{nullptr};
  QPushButton* clear_batch{nullptr};
  QPushButton* start_batch{nullptr};
  QPushButton* cancel{nullptr};
  StitchingWorkflow* workflow{nullptr};
  QString local_operation_token;
  QTimer* operation_poll{nullptr};
  QTableWidget* table{nullptr};
  StitchingExperimentVideoTarget* video{nullptr};
  QTimeEdit* preview_start{nullptr};
  QSpinBox* preview_duration{nullptr};
  int scan_interval_ms{0};
  int shutdown_timeout_ms{0};
  QComboBox* blend_mode{nullptr};
  QDoubleSpinBox* blend_feather{nullptr};
  QWidget* blend_feather_row{nullptr};
  QString initial_blend_mode;
  QString blend_settings_error;
  double initial_blend_feather{0.05};
  QCheckBox* loop{nullptr};
  QPushButton* preview{nullptr};
  QPushButton* stop_preview{nullptr};
  PreviewFocusButton* expand_preview{nullptr};
  QSplitter* splitter{nullptr};
  QTabWidget* view_tabs{nullptr};
  bool select_attached_workflow{true};
  bool restoring_candidates{false};
  std::vector<QWidget*> preview_focus_siblings;
  QList<int> normal_splitter_sizes;
  bool preview_focused{false};
  QPushButton* apply{nullptr};
  QPushButton* inspect_frames{nullptr};
  QPushButton* view_runner_log{nullptr};
  QPushButton* close_button{nullptr};
  QLabel* status{nullptr};
  QLabel* cache_location{nullptr};
  QProgressBar* progress{nullptr};
  LogTextEdit* log{nullptr};
  std::unique_ptr<QTemporaryDir> session;
  struct QueueAvailability {
    int queued = 0;
    bool retryable = false;
    bool operator==(const QueueAvailability& other) const {
      return queued == other.queued && retryable == other.retryable;
    }
  };
  std::optional<QueueAvailability> observed_queue;
  std::optional<std::array<int64_t, 5>> observed_index;
  std::optional<StitchingExperimentStore> store;
  // Histories kept aside because they could not be used. Discard never reaches them.
  QStringList kept_histories;
  QString store_error;
  std::vector<Candidate> candidates;
  std::unique_ptr<QProcess> calibration_process;
  std::unique_ptr<QProcess> preview_process;
  QThread* promotion_worker{nullptr};
  QThread* preparation_worker{nullptr};
  qint64 calibration_process_group{0};
  qint64 preview_process_group{0};
  QString calibration_process_token;
  QString preview_process_token;
  std::optional<uint64_t> calibration_shutdown_ticket;
  std::optional<uint64_t> preview_shutdown_ticket;
  uint64_t next_shutdown_ticket{0};
  int pending_group_shutdowns{0};
  int next_candidate_sequence{0};
  int running_candidate{-1};
  int batch_only_row{-1};
  QString open_editor_after_candidate;
  bool batch_started{false};
  bool batch_active{false};
  bool local_after_workflows{false};
  bool cancelling{false};
  bool stopping_preview{false};
  bool closing{false};
  bool close_prompt_active{false};
  bool close_after_workflow{false};
  bool close_cancel_sent{false};
  bool results_applied{false};
  bool candidate_completion_pending{false};
  bool preview_completion_pending{false};
  bool preview_replay_pending{false};
  bool current_candidate_workspace_unsafe{false};
  bool session_retained{false};
  int pending_candidate_row{-1};
  uint64_t process_generation{0};
  int pending_candidate_exit_code{-1};
  QProcess::ExitStatus pending_candidate_exit_status{QProcess::CrashExit};
  QString pending_candidate_startup_error;
  int preview_candidate_row{-1};
  StitchingStillPreview* still_preview{nullptr};
  bool close_completion_scheduled{false};
  int pending_dialog_result{QDialog::Rejected};

  explicit Impl(StitchingExperimentDialog* owner) : dialog(owner) {}

  absl::StatusOr<QString> owned_workflow() const {
    const auto owner = hm::game_operation::Inspect(game_directory.toStdString());
    if (!owner.ok())
      return owner.status();
    if (!owner->has_value() || (**owner).kind != "workflow")
      return QString();
    std::error_code error;
    const auto game = std::filesystem::canonical(game_directory.toStdString(), error);
    if (error || (**owner).workflow_directory != (game / "_hockeymon/workflows" / (**owner).id).string())
      return absl::FailedPreconditionError("The workflow owner has an invalid game directory");
    return QString::fromStdString((**owner).id);
  }

  bool local_cleanup_unconfirmed() const {
    if (local_operation_token.isEmpty())
      return false;
    const auto stopped = hm::game_operation::LocalChildrenStopped(local_operation_token.toStdString());
    return !stopped.ok() || !*stopped;
  }

  bool claim_local_operation() {
    observed_index.reset();
    observed_queue.reset();
    if (!local_operation_token.isEmpty()) {
      if (local_cleanup_unconfirmed()) {
        show_status("Previous experiment cleanup has no verified supervisor receipt; retaining ownership.", true);
        return false;
      }
      return true;
    }
    auto lock = hm::game_operation::Lock::Acquire(game_directory.toStdString(), false);
    if (!lock.ok()) {
      show_status(QString::fromStdString(lock.status().ToString()), true);
      return false;
    }
    const auto token = hm::game_operation::NewToken();
    if (!token.ok()) {
      show_status(QString::fromStdString(token.status().ToString()), true);
      return false;
    }
    auto owner = hm::game_operation::LocalOwner("experiment", *token, *token);
    const auto claimed = (*lock)->Claim(owner);
    if (!claimed.ok()) {
      show_status(QString::fromStdString(claimed.ToString()), true);
      return false;
    }
    local_operation_token = QString::fromStdString(*token);
    hm::game_operation::RegisterAuthorization(game_directory.toStdString(), *token);
    const auto proof = hm::game_operation::EnableSupervisedChildProof(*token);
    if (!proof.ok()) {
      show_status(QString::fromStdString(proof.ToString()), true);
      return false;
    }
    environment.insert("HSTREAM_GAME_OPERATION_GAME", game_directory);
    environment.insert("HSTREAM_GAME_OPERATION_TOKEN", local_operation_token);
    operation_poll->start();
    return true;
  }

  bool release_local_operation() {
    if (local_operation_token.isEmpty())
      return true;
    if (batch_active || calibration_process || preview_process || preparation_worker || promotion_worker ||
        candidate_completion_pending || preview_completion_pending || pending_group_shutdowns ||
        calibration_shutdown_ticket || preview_shutdown_ticket)
      return false;
    const auto released =
        hm::game_operation::ReleaseLocal(game_directory.toStdString(), local_operation_token.toStdString(), true);
    if (!released.ok()) {
      show_status("Waiting for experiment descendants to stop: " + QString::fromStdString(released.ToString()), true);
      return false;
    }
    local_operation_token.clear();
    environment.remove("HSTREAM_GAME_OPERATION_GAME");
    environment.remove("HSTREAM_GAME_OPERATION_TOKEN");
    operation_poll->stop();
    return true;
  }

  // Catalog links name the original session workspace even when a workflow
  // has adopted its frames or result in a separate attempt directory.
  std::string catalog_key(const StoredStitchingExperiment& record) const {
    return record.workspace.game_directory.lexically_relative(store->directory).generic_string();
  }

  QString candidate_key(const Candidate& candidate) const {
    return store && candidate.stored ? QString::fromStdString(catalog_key(*candidate.stored)) : QString();
  }

  int row_for_key(const QString& key) const {
    const auto found = std::find_if(
        candidates.begin(), candidates.end(), [&](const Candidate& item) { return candidate_key(item) == key; });
    return found == candidates.end() ? -1 : found->row;
  }

  void workflow_snapshot(const QJsonObject& snapshot) {
    if (select_attached_workflow && workflow && !workflow->workflowId().isEmpty()) {
      select_attached_workflow = false;
      if (workflow->active())
        view_tabs->setCurrentIndex(1);
    }
    if (!store || batch_active || calibration_process || preview_process || preparation_worker || promotion_worker)
      return;
    batch_started = true;
    const auto catalog = LoadStitchingExperimentStore(*store);
    if (!catalog.ok()) {
      show_status(QString::fromStdString(catalog.status().ToString()), true);
      update_controls();
      return;
    }
    std::map<QString, QJsonObject> stages;
    int complete = 0;
    const auto nodes = snapshot.value("nodes").toArray();
    for (const auto& value : nodes) {
      const auto node = value.toObject();
      const auto state = node.value("state").toString();
      if (state == "succeeded" || state == "reused" || state == "failed" || state == "unavailable" ||
          state == "blocked" || state == "cancelled")
        ++complete;
      const auto key = node.value("candidate_id").toString();
      const auto kind = node.value("kind").toString();
      if (!stages.count(key) || kind == "experiment-run" || kind == "experiment-baseline")
        stages[key] = node;
    }
    for (auto& candidate : candidates) {
      const auto key = candidate_key(candidate);
      if (key.isEmpty() || !stages.count(key))
        continue;
      for (const auto& record : catalog->experiments) {
        if (QString::fromStdString(catalog_key(record)) != key)
          continue;
        candidate.stored = record;
        candidate.workspace = ResolvedStitchingExperimentWorkspace(record);
        candidate.complete = record.state == "complete" && !record.artifact_generation_id.empty();
        candidate.has_selected_frames = !record.selection_fingerprint.empty();
        candidate.selection_reuse_blocked = (!record.process_token.empty() || record.process_session_id != 0) ||
            (record.workflow_active && !candidate.complete && !record.selection_workspace);
        candidate.queued = record.state == "queued" && record.workflow_id.empty();
        candidate.failure = QString::fromStdString(record.failure);
        break;
      }
      if (stages.count(key)) {
        const auto node = stages.at(key);
        table->item(candidate.row, 5)->setText(node.value("state").toString());
        table->item(candidate.row, 5)->setToolTip(node.value("reason").toString());
      }
    }
    progress->setRange(0, nodes.size());
    progress->setFormat("%v / %m stages finished");
    progress->setValue(complete);
    update_controls();
  }

  void submit_workflow(bool exporting) {
    if (!store || !workflow || (exporting && !workflow->selected()) || preparation_worker || promotion_worker ||
        preview_process || calibration_process)
      return;
    const auto catalog = LoadStitchingExperimentStore(*store);
    if (!catalog.ok()) {
      show_status(QString::fromStdString(catalog.status().ToString()), true);
      return;
    }
    if (!release_local_operation())
      return;
    if (exporting)
      workflow->exportBatch(*store, *catalog);
    else {
      select_attached_workflow = false;
      view_tabs->setCurrentIndex(1);
      const int row = table->currentRow();
      workflow->selectCandidate(
          row >= 0 && row < static_cast<int>(candidates.size()) ? candidate_key(candidates[row]) : QString());
      workflow->start(*store, *catalog);
    }
    update_controls();
  }

  void set_preview_focus(bool focused) {
    if (focused == preview_focused)
      return;
    // Keep the native target and its XID intact. Unmap it only while the
    // surrounding layout settles, just as the main UI's preview focus does.
    const bool remap_video = video->isVisible();
    if (remap_video)
      video->hide();
    if (focused)
      normal_splitter_sizes = splitter->sizes();
    preview_focused = focused;
    for (QWidget* sibling : preview_focus_siblings)
      sibling->setVisible(!focused);
    expand_preview->setFocused(focused);
    dialog->layout()->activate();
    if (!focused)
      splitter->setSizes(normal_splitter_sizes);
    QApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
    if (remap_video) {
      video->show();
      video->raise();
    }
  }

  QStringList base_arguments(const Candidate& candidate) const {
    QStringList args{
        "-g",
        QString::fromStdString(candidate.workspace->game_id),
        "--enable-sources=URI-MULTIPLE",
        "--stitching-calibration-only",
        "-c",
        pipeline_config,
        QString("--options=%1").arg(kStitchedPreviewOptions),
        QString("--options=stitching.control_point_selection=%1")
            .arg(QString::fromStdString(candidate.workspace->settings.control_point_selection.value_or("legacy"))),
    };
    // Preparation and player scans construct the stitcher too. Pass the chosen supported mode
    // there as well so an inherited offline-only mode cannot prevent the candidate from running.
    if (const QString blend = blend_options(); !blend.isEmpty())
      args << QString("--options=%1").arg(blend);
    return args;
  }

  QString selected_blend_mode() const {
    return blend_mode ? blend_mode->currentData().toString() : QString();
  }

  // Seam blend is a stitcher property, not a calibration input, so it never invalidates a
  // candidate. Comparing two blends on one calibration costs a re-render and nothing else.
  QString blend_options() const {
    const QString mode = selected_blend_mode();
    if (mode.isEmpty())
      return {};
    QStringList options{QString("stitching.blend_mode=%1").arg(mode)};
    if (mode == "alpha" && blend_feather)
      options << QString("stitching.blend_feather_fraction=%1").arg(blend_feather->value());
    return options.join(',');
  }

  // Only an actual change is promoted. The combo starts on whatever the game already has, so a
  // candidate chosen without touching it must not rewrite the operator's seam blend.
  std::optional<StitchingExperimentBlend> promoted_blend() const {
    const QString mode = selected_blend_mode();
    if (mode.isEmpty())
      return std::nullopt;
    const bool feather_changed = mode == "alpha" && blend_feather && blend_feather->value() != initial_blend_feather;
    if (mode == initial_blend_mode && !feather_changed)
      return std::nullopt;
    StitchingExperimentBlend blend;
    blend.mode = mode.toStdString();
    if (mode == "alpha" && blend_feather)
      blend.feather_fraction = blend_feather->value();
    return blend;
  }

  QProcessEnvironment candidate_environment(const Candidate& candidate) const {
    QProcessEnvironment result = environment;
    // These belong only to a particular calibration process. Inheriting them
    // into a scan or preview can trigger cleanup or a calibration rewind.
    for (const char* name :
         {"HSTREAM_CALIBRATION_PENDING", "HSTREAM_CALIBRATION_START_STAGE", "HSTREAM_CALIBRATION_INVALIDATION_ID"})
      result.remove(name);
    result.insert("HM_GAME_DIR", QString::fromStdString(candidate.workspace->root.string()));
    result.insert("HM_OUTPUT_WORK_DIR", QString::fromStdString((candidate.workspace->root / "runner-output").string()));
    result.insert("HM_MAX_CONTROL_POINTS", QString::number(candidate.settings.control_points));
    result.insert("HM_STITCH_CALIBRATION_FRAME_COUNT", QString::number(candidate.settings.frame_count));
    result.insert("HSTREAM_RENDER_AUDIO_MUTED", "1");
    return result;
  }

  void show_status(const QString& message, bool error = false) {
    status->setText(message);
    status->setStyleSheet(error ? "color:#b42318;" : "color:#475467;");
  }

  static std::pair<QString, QString> frame_selection_policy(const Candidate& candidate) {
    if (candidate.settings.frame_count == 1) {
      return {
          "Anchor only",
          "One-frame calibration uses the reference pair; no additional player-rich frames are selected."};
    }
    const bool frozen = candidate.has_selected_frames || !candidate.saved_selection_fingerprint.empty() ||
        (candidate.stored && !candidate.stored->selection_fingerprint.empty());
    const bool scan_planned =
        candidate.baseline_sequence != 0 || (candidate.stored && !candidate.stored->baseline_workspace_key.empty());
    const bool workflow_owned = candidate.stored && candidate.stored->workflow_active;
    // The reuse fence also covers ordinary workflow ownership. That lock does
    // not invalidate saved inputs; unverified failures and local process intent
    // still retain the unavailable warning. Admission continues using the fence.
    const bool workflow_lock_only = workflow_owned && candidate.stored->process_token.empty() &&
        candidate.stored->process_session_id == 0 && candidate.stored->failure.empty() &&
        candidate.stored->state != "failed" && candidate.stored->state != "quarantined";
    if ((candidate.selection_reuse_blocked && !workflow_lock_only) ||
        (candidate.main_calibration && !candidate.failure.isEmpty())) {
      return {
          frozen || scan_planned ? "Player-rich (unavailable)" : "Unconfirmed",
          "Saved frame inputs or process ownership could not be verified. See this candidate's status."};
    }
    if (frozen) {
      return {
          "Player-rich (saved)",
          QString(
              "This saved frame selection is retained for this candidate; no new player scan is needed. "
              "Changing the checkbox does not replace saved frames.") +
              (workflow_owned ? " The active workflow owns this candidate until its stages and cleanup finish." : "")};
    }
    if (scan_planned || candidate.selection_owner_sequence != 0) {
      return {
          !candidate.queued && !candidate.failure.isEmpty() && !workflow_lock_only ? "Player-rich (unavailable)"
                                                                                   : "Player-rich (pending)",
          "This candidate requests a player-rich selection from its baseline scan or shared frame owner, "
          "but no selection has been frozen in this candidate yet."};
    }
    return {
        candidate.requires_ice_mask ? "Ordinary (baseline)" : "Ordinary",
        candidate.requires_ice_mask
            ? "Uses ordinary frame spacing to prepare the baseline and rink mask for the separate player scan."
            : "Uses ordinary frame spacing. This candidate has no player-rich selection or pending player scan."};
  }

  static bool removable_candidate(const Candidate& candidate) {
    return !candidate.main_calibration &&
        (candidate.complete || candidate.queued || !candidate.failure.isEmpty() ||
         (candidate.stored && candidate.stored->state == "frozen"));
  }

  static bool retryable_record(const StoredStitchingExperiment& row) {
    return !row.workflow_active && row.process_session_id == 0 && row.process_token.empty() &&
        row.state != "quarantined" && (row.state == "failed" || row.state == "frozen" || !row.workflow_id.empty());
  }

  static bool retryable_candidate(const Candidate& candidate) {
    return !candidate.main_calibration && !candidate.complete && !candidate.queued && candidate.workspace &&
        candidate.stored && !candidate.selection_reuse_blocked && retryable_record(*candidate.stored);
  }

  bool store_directory_missing() const {
    struct stat info{};
    return ::lstat(store->directory.c_str(), &info) != 0 && errno == ENOENT;
  }

  void set_observed_queue(std::optional<QueueAvailability> availability) {
    if (availability == observed_queue)
      return;
    observed_queue = availability;
    update_controls();
  }

  void observe_queue_availability() {
    if (!store || !store_error.isEmpty() || !dialog->isVisible() || !local_operation_token.isEmpty() ||
        (workflow && (workflow->active() || workflow->busy())) || closing)
      return;
    // index.yaml is atomically replaced. A stat also observes remote NFS
    // publications, which do not generate local filesystem watcher events.
    struct stat stamp{};
    if (::lstat((store->directory / "index.yaml").c_str(), &stamp) != 0) {
      if (errno == ENOENT && store_directory_missing()) {
        observed_index.reset();
        set_observed_queue(QueueAvailability{});
      }
      return;
    }
    if (!S_ISREG(stamp.st_mode))
      return;
    const std::array<int64_t, 5> revision{
        int64_t(stamp.st_dev), int64_t(stamp.st_ino), stamp.st_size, stamp.st_mtim.tv_sec, stamp.st_mtim.tv_nsec};
    if (observed_index == revision)
      return;
    auto catalog = LoadStitchingExperimentStore(*store, /*advisory=*/true);
    if (!catalog.ok())
      return;
    std::map<std::string, const Candidate*> known;
    for (const auto& candidate : candidates)
      if (candidate.stored)
        known.emplace(catalog_key(*candidate.stored), &candidate);
    QueueAvailability availability;
    bool changed = known.size() != catalog->experiments.size();
    for (const auto& record : catalog->experiments) {
      const auto local = known.find(catalog_key(record));
      if (local != known.end() && local->second->stored->revision == record.revision) {
        availability.queued += local->second->queued;
        availability.retryable |= retryable_candidate(*local->second);
      } else {
        changed = true;
        availability.queued += record.state == "queued" && record.workflow_id.empty();
        availability.retryable |= record.state != "complete" && retryable_record(record);
      }
    }
    observed_index = revision;
    set_observed_queue(changed ? std::make_optional(availability) : std::nullopt);
  }

  void update_controls() {
    for (const Candidate& candidate : candidates) {
      auto* item = table->item(candidate.row, 6);
      if (!item)
        continue;
      const auto [label, description] = frame_selection_policy(candidate);
      if (item->text() != label)
        item->setText(label);
      if (item->toolTip() != description)
        item->setToolTip(description);
    }
    const bool previewing = preview_process && preview_process->state() != QProcess::NotRunning;
    // QProcess can finish before the session fence and queued completion have
    // released its workspace. Keep admissions closed through that interval.
    const bool preview_owned = preview_session_owned();
    const bool promoting = promotion_worker != nullptr || preparation_worker != nullptr;
    const bool stopping = close_after_workflow || pending_group_shutdowns > 0 || candidate_completion_pending ||
        preview_completion_pending;
    const int row = table->currentRow();
    const bool selected = row >= 0 && row < static_cast<int>(candidates.size()) && candidates[row].complete &&
        !candidates[row].selection_reuse_blocked;
    const bool selected_removable =
        row >= 0 && row < static_cast<int>(candidates.size()) && removable_candidate(candidates[row]);
    const bool remote = workflow && workflow->active();
    const bool workflow_busy = workflow && workflow->busy();
    const bool cleanup_unconfirmed = local_cleanup_unconfirmed();
    const bool active_batch = batch_active || remote || workflow_busy;
    if (auto* matrix = dialog->findChild<QScrollArea*>("stitchExperimentMatrixScroll")) {
      matrix->setMinimumHeight(remote ? 80 : 200);
      matrix->setMaximumHeight(remote ? 120 : 440);
    }
    const bool editing_batch = store && store_error.isEmpty() && !cleanup_unconfirmed && !workflow_busy && !remote &&
        !active_batch && !preview_owned && !promoting && !stopping && !closing;
    const auto queued_count = observed_queue
        ? observed_queue->queued
        : std::count_if(candidates.begin(), candidates.end(), [](const Candidate& item) { return item.queued; });
    const bool retryable = observed_queue ? observed_queue->retryable
                                          : std::any_of(candidates.begin(), candidates.end(), retryable_candidate);
    add_to_batch->setEnabled(editing_batch && feature_settings_error.isEmpty() && queued_count < 64);
    remove_from_batch->setEnabled(
        store && !cleanup_unconfirmed && !active_batch && !preview_owned && !promoting && !stopping && !closing &&
        selected_removable);
    clear_batch->setEnabled(
        store && !cleanup_unconfirmed && !active_batch && !preview_owned && !promoting && !stopping && !closing &&
        (!candidates.empty() || !store_error.isEmpty()));
    start_batch->setEnabled(editing_batch && (queued_count > 0 || retryable));
    start_batch->setToolTip(
        "Run queued candidates and retry unfinished candidates still in this list. Successful stages are reused.");
    cancel->setEnabled((batch_active || remote) && !workflow_busy && !closing && !close_after_workflow);
    close_button->setText(close_after_workflow ? "Waiting for cleanup…" : "Close");
    close_button->setEnabled(!closing && !close_after_workflow);
    view_tabs->setTabEnabled(0, !closing && !close_after_workflow);
    // Choosing a row starts nothing but the saved still's bounded read, which
    // the fence below keeps off a workspace in use. Browsing finished
    // candidates stays available while the batch calibrates a different one.
    table->setEnabled(!closing && !close_after_workflow);
    if (workflow) {
      QStringList keys;
      for (const auto& candidate : candidates)
        if (!candidate_key(candidate).isEmpty())
          keys.append(candidate_key(candidate));
      workflow->setCandidates(keys);
      workflow->setEditingEnabled(editing_batch, queued_count > 0);
    }
    const bool managed_view = workflow && !workflow->workflowId().isEmpty();
    log->setVisible(!managed_view || !log->document()->isEmpty());
    log->setMaximumHeight(managed_view ? 130 : QWIDGETSIZE_MAX);
    preview->setEnabled(can_preview_selected(cleanup_unconfirmed));
    stop_preview->setEnabled(previewing && !closing);
    apply->setEnabled(can_apply_selected() && !closing);
    const bool selection_busy =
        row >= 0 && row < static_cast<int>(candidates.size()) && local_work_owns_workspace(candidates[row]);
    const bool inspectable_row =
        row >= 0 && row < static_cast<int>(candidates.size()) && candidate_has_inspection(candidates[row]);
    inspect_frames->setEnabled(
        inspectable_row && (remote || !workflow_busy) && !selection_busy && !closing && !close_after_workflow);
    inspect_frames->setToolTip(
        row < 0                            ? "Select a candidate to inspect the frames it calibrated from."
            : !inspectable_row             ? "This candidate has no retained calibration frames to inspect."
            : !inspect_frames->isEnabled() ? kWorkspaceInUseTip
                                           : "Show the exact camera pairs, source times and matches used by the "
                                             "selected candidate.");
    // Retained output is a bounded file read and takes no game locks, so it
    // stays available for finished rows and for the candidate running now.
    // Its viewer is application-modal, though, so keep it out of states whose
    // only way forward is a control it would cover: playback that Stop has to
    // reach, a forced shutdown, and the workers that close this dialog or
    // replace its rows underneath.
    view_runner_log->setEnabled(
        row >= 0 && row < static_cast<int>(candidates.size()) && candidates[row].workspace &&
        QFileInfo::exists(
            QString::fromStdString((candidates[row].workspace->game_directory / "runner.log").string())) &&
        !promotion_worker && !preparation_worker && !preview_owned && pending_group_shutdowns == 0 && !closing &&
        !close_after_workflow);
    if (workflow && workflow->hasSelection())
      view_runner_log->setEnabled(!closing);
    shared_rotation->setEnabled(editing_batch);
    rotations->setEnabled(editing_batch && !shared_rotation->isChecked());
    prefer_player_frames->setEnabled(editing_batch);
    scan_duration->setEnabled(editing_batch && prefer_player_frames->isChecked());
    control_point_matcher->setEnabled(editing_batch && feature_settings_error.isEmpty());
    camera_configuration->setEnabled(editing_batch && feature_settings_error.isEmpty());
    input_lens->setEnabled(editing_batch && feature_settings_error.isEmpty());
    camera_horizontal_fov->setEnabled(editing_batch && feature_settings_error.isEmpty());
    camera_vertical_fov->setEnabled(editing_batch && feature_settings_error.isEmpty());
    camera_auto_fov->setEnabled(editing_batch && feature_settings_error.isEmpty());
    for (auto* editor : camera_editors)
      editor->setEnabled(editing_batch && feature_settings_error.isEmpty());
    for (auto* editor : camera_start_editors)
      editor->setEnabled(editing_batch && feature_settings_error.isEmpty());
    control_point_resolution->setEnabled(editing_batch && feature_settings_error.isEmpty() && feature_size_selectable);
    control_point_selection->setEnabled(editing_batch && feature_settings_error.isEmpty());
    epipolar_ransac->setEnabled(editing_batch && feature_settings_error.isEmpty());
    homography_consistency->setEnabled(editing_batch && feature_settings_error.isEmpty());
    for (QWidget* input : std::array<QWidget*, 3>{control_points, frame_counts, start_frames})
      input->setEnabled(editing_batch);
    progress->setVisible(batch_started);
    if (still_preview) {
      // The still paints over the preview video widget, so any owned playback
      // excludes it. A local batch only excludes the workspaces it writes.
      const bool idle = selected && candidates[row].workspace && !preview_owned && !remote && !workflow_busy &&
          !selection_busy && !close_after_workflow && !closing;
      still_preview->setSource(
          idle ? QString::fromStdString(candidates[row].workspace->game_directory.string()) : QString(),
          idle && candidates[row].stored ? QString::fromStdString(candidates[row].stored->artifact_generation_id)
                                         : QString());
    }
  }

  bool candidate_has_inspection(const Candidate& candidate) const {
    if (!candidate.workspace || candidate.selection_reuse_blocked)
      return false;
    return candidate.has_selected_frames ||
        QFileInfo::exists(
               QString::fromStdString((candidate.workspace->game_directory / "_hockeymon/calibration-frame-inspection" /
                                       candidate.workspace->invalidation_id / "frames.yaml")
                                          .string()));
  }

  // Inspection opens a candidate's own game directory under that game's config
  // transaction lock, which waits and recovers interrupted journals. The saved
  // still reads the same directory with nonblocking locks only. Keep both out
  // of every workspace this dialog's own work can still write — and only this
  // dialog's work: a remote workflow or a second hstream process holding that
  // lock is invisible here, which is why the main calibration is excluded
  // outright below rather than reasoned about.
  // Playback this dialog still owns, including the window where the process
  // has exited but its session fence has not released.
  bool preview_session_owned() const {
    return preview_process != nullptr || preview_completion_pending || preview_shutdown_ticket.has_value();
  }

  bool local_work_owns_workspace(const Candidate& candidate) const {
    // Workers and shutdown accounting are not narrowed to one workspace. An
    // owned preview excludes every row, not just the one playing: the inspector
    // offers match editing, which claims this dialog's whole operation.
    if (preparation_worker || promotion_worker || candidate_completion_pending || preview_session_owned() ||
        pending_group_shutdowns > 0)
      return true;
    // batch_active spans the whole queue: launch_next_candidate() clears it
    // with calibration_process when the last candidate retires.
    if (!batch_active)
      return false;
    // Parking the UI thread on a lock would also stall the batch's own output
    // draining and shutdown timers, and the main calibration's workspace is
    // the selected game itself — the one directory another hstream process can
    // be holding without this dialog knowing. Idle inspection still allows it,
    // as it always has.
    if (candidate.main_calibration)
      return true;
    if (candidate.queued || candidate.row == running_candidate)
      return true;
    // Queued and running candidates scan and copy frames inside their baseline
    // and selection owner, so those workspaces are written too. A zero link is
    // "no baseline"/"no owner" and names nobody.
    return std::any_of(candidates.begin(), candidates.end(), [&candidate, this](const Candidate& user) {
      if (!user.queued && user.row != running_candidate)
        return false;
      return (user.baseline_sequence != 0 && user.baseline_sequence == candidate.sequence) ||
          (user.selection_owner_sequence != 0 && user.selection_owner_sequence == candidate.sequence);
    });
  }

  // The one condition both the Play button and start_preview() consult, so a
  // double-click cannot reach further than the button would. Cleanup is passed
  // in because local_cleanup_unconfirmed() walks this operation's receipts:
  // update_controls() already has the answer, and start_preview() lets
  // claim_local_operation() check and report that case for itself.
  bool can_preview_selected(bool cleanup_unconfirmed) const {
    const int row = table->currentRow();
    return row >= 0 && row < static_cast<int>(candidates.size()) && candidates[row].complete &&
        !candidates[row].main_calibration && !candidates[row].selection_reuse_blocked && !cleanup_unconfirmed &&
        !batch_active && !(workflow && (workflow->active() || workflow->busy())) && !promotion_worker &&
        !preparation_worker && !preview_process && !preview_completion_pending &&
        !preview_shutdown_ticket.has_value() && pending_group_shutdowns == 0 && !candidate_completion_pending &&
        !close_after_workflow && !closing;
  }

  bool can_apply_selected() const {
    const int row = table->currentRow();
    return row >= 0 && row < static_cast<int>(candidates.size()) && candidates[row].complete &&
        !candidates[row].main_calibration && candidates[row].workspace && !candidates[row].selection_reuse_blocked &&
        !local_cleanup_unconfirmed() && !batch_active && !(workflow && (workflow->active() || workflow->busy())) &&
        !promotion_worker && !preparation_worker && !preview_process && pending_group_shutdowns == 0 &&
        !candidate_completion_pending && !preview_completion_pending;
  }

  StoredStitchingExperiment candidate_record(const Candidate& candidate, const std::string& state) const {
    StoredStitchingExperiment saved = candidate.stored.value_or(StoredStitchingExperiment{});
    if (!candidate.stored)
      saved.workspace = *candidate.workspace;
    saved.state = state;
    saved.requires_ice_mask = candidate.requires_ice_mask;
    saved.failure = candidate.failure.toStdString();
    saved.reservation_token = candidate.reservation_token.toStdString();
    if (!candidate.stored) {
      saved.sequence = candidate.sequence;
      saved.baseline_sequence = candidate.baseline_sequence;
      saved.selection_owner_sequence = candidate.selection_owner_sequence;
      saved.saved_selection_fingerprint = candidate.saved_selection_fingerprint;
      saved.source_config_revision = candidate.source_config_revision.toHex().toStdString();
      saved.scan_duration_seconds = candidate.scan_duration_seconds;
    }
    return saved;
  }

  bool ensure_session() {
    if (session && session->isValid())
      return true;
    const QString sessions = QString::fromStdString((store->directory / "sessions").string());
    if (!QDir().mkpath(sessions)) {
      show_status("Could not create the persistent experiment session directory.", true);
      return false;
    }
    session = std::make_unique<QTemporaryDir>(sessions + "/session-XXXXXX");
    session->setAutoRemove(false);
    if (!session->isValid()) {
      show_status("Could not create a private stitching experiment directory.", true);
      session.reset();
      return false;
    }
    return true;
  }

  void prepare_queued_candidates(int first_row) {
    if (!claim_local_operation())
      return;
    struct Result {
      std::vector<Candidate> rows;
      absl::Status status;
    };
    auto result = std::make_shared<Result>();
    result->rows.assign(candidates.begin() + first_row, candidates.end());
    const auto source_game = game_directory.toStdString();
    const auto session_root = session->path().toStdString();
    const auto persistent = *store;
    std::map<int, std::string> workspace_keys;
    std::map<int, std::pair<QByteArray, bool>> source_snapshots;
    for (const Candidate& candidate : candidates) {
      if (candidate.workspace && candidate.stored) {
        workspace_keys[candidate.sequence] = catalog_key(*candidate.stored);
        source_snapshots[candidate.sequence] = {candidate.source_config_revision, candidate.has_selected_frames};
      }
    }
    QThread* worker =
        QThread::create([result, source_game, session_root, persistent, workspace_keys, source_snapshots]() mutable {
          for (Candidate& candidate : result->rows) {
            if (!result->status.ok()) {
              candidate.failure = "Unavailable: an earlier queued workspace could not be prepared";
              candidate.queued = false;
              continue;
            }
            if ((candidate.baseline_sequence && !workspace_keys.count(candidate.baseline_sequence)) ||
                (candidate.selection_owner_sequence && candidate.selection_owner_sequence != candidate.sequence &&
                 !workspace_keys.count(candidate.selection_owner_sequence))) {
              result->status = absl::FailedPreconditionError("A queued candidate dependency was not durably prepared");
              candidate.failure = QString::fromStdString(result->status.ToString());
              candidate.queued = false;
              continue;
            }
            const auto workspace = [&]() -> absl::StatusOr<StitchingExperimentWorkspace> {
              // Keep the revision and the backend's config read on one protected
              // snapshot, then release the config lock before catalog publication.
              auto lock = hm::stitching::GameConfigTransactionLock::Acquire(source_game);
              if (!lock.ok())
                return lock.status();
              auto snapshot = hm::stitching::read_bounded_regular_file_no_follow(
                  std::filesystem::path(source_game) / "_hockeymon/config.yaml", 4 * 1024 * 1024, "source game config");
              if (!snapshot.ok())
                return snapshot.status();
              candidate.source_config_revision =
                  QCryptographicHash::hash(QByteArray::fromStdString(*snapshot), QCryptographicHash::Sha256);
              try {
                const YAML::Node config = YAML::Load(*snapshot);
                const YAML::Node stitching = config["stitching"];
                const YAML::Node selection = stitching && stitching.IsMap() ? stitching["calibration_frame_selection"]
                                                                            : YAML::Node(YAML::NodeType::Undefined);
                const bool copied_selection = selection && selection["selected"].IsSequence() &&
                    selection["selected"].size() == static_cast<size_t>(candidate.settings.frame_count);
                const bool frozen_owner = candidate.selection_owner_sequence &&
                    candidate.selection_owner_sequence != candidate.sequence &&
                    source_snapshots.at(candidate.selection_owner_sequence).second;
                if (!copied_selection && !frozen_owner) {
                  for (int dependency : {candidate.baseline_sequence, candidate.selection_owner_sequence}) {
                    if (!dependency || dependency == candidate.sequence)
                      continue;
                    const auto& [revision, frozen] = source_snapshots.at(dependency);
                    if (!frozen && (revision.isEmpty() || revision != candidate.source_config_revision))
                      return absl::AbortedError(
                          "Source game configuration changed since the queued player selection was prepared; "
                          "run or remove that saved batch before adding candidates");
                  }
                }
              } catch (const YAML::Exception& error) {
                return absl::InvalidArgumentError("Invalid source game config: " + std::string(error.what()));
              }
              return CreateStitchingExperimentWorkspace(
                  source_game, session_root, candidate.settings, candidate.sequence);
            }();
            if (!workspace.ok()) {
              candidate.failure = QString::fromStdString(workspace.status().ToString());
              candidate.queued = false;
              result->status = workspace.status();
              continue;
            }
            candidate.workspace = *workspace;
            candidate.settings = workspace->settings;
            // Add's earlier main lookup may race a config update before this copy.
            // Bind both the queue expectation and catalog to the snapshot we own.
            const auto fingerprint =
                ReusableStitchingExperimentSelectionFingerprint(workspace->game_directory, candidate.settings);
            if (!fingerprint.ok()) {
              candidate.failure = QString::fromStdString(fingerprint.status().ToString());
              candidate.queued = false;
              result->status = fingerprint.status();
              continue;
            }
            if (!candidate.saved_selection_fingerprint.empty() &&
                *fingerprint != candidate.saved_selection_fingerprint) {
              result->status =
                  absl::AbortedError("The saved frame selection changed while this candidate was being prepared");
              candidate.failure = QString::fromStdString(result->status.ToString());
              candidate.queued = false;
              continue;
            }
            candidate.saved_selection_fingerprint = *fingerprint;
            const auto workspace_key =
                workspace->game_directory.lexically_relative(persistent.directory).generic_string();
            StoredStitchingExperiment record;
            record.workspace = *workspace;
            record.state = "queued";
            record.sequence = candidate.sequence;
            record.baseline_sequence = candidate.baseline_sequence;
            record.selection_owner_sequence = candidate.selection_owner_sequence;
            if (candidate.baseline_sequence)
              record.baseline_workspace_key = workspace_keys.at(candidate.baseline_sequence);
            if (candidate.selection_owner_sequence)
              record.selection_owner_workspace_key = candidate.selection_owner_sequence == candidate.sequence
                  ? workspace_key
                  : workspace_keys.at(candidate.selection_owner_sequence);
            record.saved_selection_fingerprint = candidate.saved_selection_fingerprint;
            record.source_config_revision = candidate.source_config_revision.toHex().toStdString();
            record.scan_duration_seconds = candidate.scan_duration_seconds;
            record.requires_ice_mask = candidate.requires_ice_mask;
            record.selection_fingerprint = candidate.saved_selection_fingerprint;
            const auto saved = SaveStitchingExperiment(persistent, record);
            if (!saved.ok()) {
              candidate.failure = QString::fromStdString(saved.ToString());
              candidate.queued = false;
              result->status = saved;
            } else {
              candidate.has_selected_frames = !record.selection_fingerprint.empty();
              candidate.stored = std::move(record);
              workspace_keys[candidate.sequence] = workspace_key;
              source_snapshots[candidate.sequence] = {candidate.source_config_revision, candidate.has_selected_frames};
            }
          }
        });
    preparation_worker = worker;
    QObject::connect(worker, &QThread::finished, dialog, [this, worker, result, first_row]() {
      if (preparation_worker != worker)
        return;
      preparation_worker = nullptr;
      for (size_t index = 0; index < result->rows.size(); ++index) {
        const int row = first_row + static_cast<int>(index);
        candidates[row] = std::move(result->rows[index]);
        if (candidates[row].has_selected_frames)
          table->item(row, 0)->setText(QString("Players %1").arg(candidates[row].sequence));
        table->item(row, 5)->setText(candidates[row].queued ? "Queued" : candidates[row].failure);
        table->item(row, 7)->setText(candidate_image_size(candidates[row]));
      }
      if (!result->status.ok()) {
        store_error = QString::fromStdString(result->status.ToString());
        show_status("Could not persist the queued candidates: " + store_error, true);
      } else {
        show_status("Queued candidates saved in this game. Add more options or start the batch.");
      }
      release_local_operation();
      update_controls();
      maybe_finish_close();
    });
    QObject::connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    show_status("Saving queued candidates and any retained calibration frames…");
    worker->start();
    update_controls();
  }

  absl::Status persist_candidate(Candidate& candidate, const std::string& state, bool publish_selection = false) {
    if (!store || !candidate.workspace || candidate.main_calibration)
      return absl::FailedPreconditionError("The persistent experiment workspace is unavailable");
    StoredStitchingExperiment saved = candidate_record(candidate, state);
    if (candidate.has_selected_frames && saved.selection_fingerprint.empty()) {
      auto fingerprint =
          ReusableStitchingExperimentSelectionFingerprint(candidate.workspace->game_directory, candidate.settings);
      if (!fingerprint.ok())
        return fingerprint.status();
      saved.selection_fingerprint = *fingerprint;
    }
    if (state == "running" || state == "scan") {
      saved.process_session_id = calibration_process_group;
      saved.process_token = calibration_process_token.toStdString();
    } else if (state != "quarantined") {
      saved.process_session_id = 0;
      saved.process_token.clear();
    }
    if (state == "complete") {
      auto lock = hm::stitching::HuginProject::RecoverAndLock(candidate.workspace->game_directory);
      if (!lock.ok())
        return lock.status();
      auto generation = hm::stitching::HuginProject::GenerationId(candidate.workspace->game_directory, **lock);
      if (!generation.ok())
        return generation.status();
      saved.artifact_generation_id = *generation;
    }
    const auto persisted =
        SaveStitchingExperiment(*store, saved, publish_selection, candidate.saved_selection_fingerprint);
    if (persisted.ok())
      candidate.stored = std::move(saved);
    return persisted;
  }

  absl::Status persist_calibration_process() {
    Candidate& candidate = candidates[running_candidate];
    const auto state = candidate.phase == CandidatePhase::kScan ? "scan" : "running";
    const auto saved = persist_candidate(candidate, state);
    if (!saved.ok())
      return saved;
    for (Candidate& owner : candidates) {
      if (owner.queued && owner.baseline_sequence == candidate.sequence &&
          owner.selection_owner_sequence == owner.sequence && !owner.reservation_token.isEmpty()) {
        const auto claimed = persist_candidate(owner, "running");
        if (!claimed.ok())
          return claimed;
      }
    }
    return absl::OkStatus();
  }

  absl::Status release_reservation(Candidate& candidate) {
    if (!store || !candidate.workspace || candidate.reservation_token.isEmpty() || candidate.selection_reuse_blocked)
      return absl::OkStatus();
    const auto released = ReleaseStitchingExperimentFrameCount(
        *store, candidate.settings.frame_count, *candidate.workspace, candidate.reservation_token.toStdString());
    if (released.ok())
      candidate.reservation_token.clear();
    return released;
  }

  void recover_completed_preview(Candidate& candidate) {
    const auto& saved = *candidate.stored;
    if ((saved.state != "failed" && saved.state != "quarantined") || saved.artifact_generation_id.empty() ||
        (saved.failure != "Preview process group still active; workspace retained" &&
         saved.failure != "Previous run stopped before durable completion"))
      return;
    // Older versions overwrote completion when preview cleanup ran late. Only
    // recover that history if its committed generation and complete config
    // still agree. A failed or replaced calibration must remain unavailable.
    {
      auto lock = hm::stitching::HuginProject::RecoverAndLock(candidate.workspace->game_directory, false);
      if (!lock.ok())
        return;
      const auto generation = hm::stitching::HuginProject::GenerationId(candidate.workspace->game_directory, **lock);
      const auto config =
          hm::stitching::load_game_config_file(candidate.workspace->game_directory / "_hockeymon/config.yaml");
      if (!generation.ok() || *generation != saved.artifact_generation_id || !config.ok() || !config->has_value() ||
          !(**config).IsMap())
        return;
      const auto ui = (**config)["hstream_ui"];
      if (!ui.IsMap())
        return;
      const auto calibration = ui["stitching_calibration"];
      if (!calibration.IsMap() || !calibration["status"].IsScalar() || calibration["status"].Scalar() != "complete" ||
          !calibration["invalidation_id"].IsScalar() ||
          calibration["invalidation_id"].Scalar() != candidate.workspace->invalidation_id)
        return;
    }
    auto recovered = saved;
    recovered.state = "complete";
    recovered.failure.clear();
    recovered.process_session_id = 0;
    recovered.process_token.clear();
    const auto persisted = SaveStitchingExperiment(*store, recovered);
    if (persisted.ok()) {
      candidate.stored = std::move(recovered);
      candidate.failure.clear();
    }
  }

  void restore_persistent_store(const StitchingExperimentSettings& displayed_settings) {
    const QScopedValueRollback<bool> restoring(restoring_candidates, true);
    const auto owned = owned_workflow();
    if (!owned.ok()) {
      store_error = QString::fromStdString(owned.status().ToString());
      show_status(store_error, true);
      return;
    }
    // Admission precedes catalog binding. Reopen the authoritative owner even
    // when the submitting client exited before its rows acquired workflow IDs,
    // or retained calibration data cannot currently be read.
    if (workflow && !owned->isEmpty())
      workflow->attach(*owned);
    // This dialog must always get a working store. A saved history it cannot
    // use, such as one saved before the game was renamed, is kept aside.
    auto opened = OpenOrRecoverStitchingExperimentStore(game_directory.toStdString());
    if (!opened.ok()) {
      store_error = QString::fromStdString(opened.status().ToString());
      show_status(store_error, true);
      return;
    }
    store = opened->store;
    const QString store_notice = QString::fromStdString(opened->notice);
    QString location = "Frame and experiment cache: " + QString::fromStdString(store->directory.string()) +
        " — retained when this dialog closes.";
    // The status line is replaced by the next message, sometimes before the
    // dialog is shown. What happened to the saved history stays on this line
    // for this open, and every kept copy is listed here on each one.
    if (!store_notice.isEmpty())
      location += " " + store_notice;
    QStringList earlier;
    kept_histories.clear();
    for (const auto& path : opened->unusable) {
      kept_histories.append(QString::fromStdString(path.string()));
      if (path != opened->kept)
        earlier.append(kept_histories.back());
    }
    if (!earlier.isEmpty())
      location += (earlier.size() == 1 ? " An earlier history that could not be used is kept in "
                                       : " Earlier histories that could not be used are kept in ") +
          earlier.join(", ") + "; nothing deletes " + (earlier.size() == 1 ? "it" : "them") + " automatically.";
    cache_location->setText(location);
    if (!store_notice.isEmpty())
      qWarning().noquote() << "Stitching Experiments:" << store_notice;
    const auto report_store_notice = qScopeGuard([this, store_notice] {
      if (!store_notice.isEmpty() && store_error.isEmpty())
        show_status(store_notice, true);
    });
    auto catalog = LoadStitchingExperimentStore(*store);
    if (!catalog.ok()) {
      store_error = QString::fromStdString(catalog.status().ToString());
      show_status(store_error + " Use Discard experiments to explicitly remove this retained history.", true);
      return;
    }
    if (workflow && owned->isEmpty()) {
      const StoredStitchingExperiment* attachment = nullptr;
      // Catalog rows retain insertion order. Reopen the newest batch, as the
      // browser does, while an active attachment takes precedence over history.
      for (auto row = catalog->experiments.rbegin(); row != catalog->experiments.rend(); ++row) {
        if (row->workflow_id.empty())
          continue;
        if (!attachment || row->workflow_active)
          attachment = &*row;
        if (row->workflow_active)
          break;
      }
      if (attachment)
        workflow->attach(QString::fromStdString(attachment->workflow_id), attachment->workflow_active);
    }
    auto main =
        MainStitchingExperimentWorkspace(game_directory.toStdString(), displayed_settings, /*advisory_read=*/true);
    if (!main.ok()) {
      store_error = QString::fromStdString(main.status().ToString());
      show_status(store_error, true);
      return;
    }
    if (main->has_value()) {
      Candidate candidate;
      candidate.settings = (**main).settings;
      candidate.workspace = **main;
      candidate.sequence = ++next_candidate_sequence;
      candidate.queued = false;
      candidate.main_calibration = true;
      auto fingerprint = ReusableStitchingExperimentSelectionFingerprint(
          (**main).game_directory, candidate.settings, /*advisory_read=*/true);
      if (fingerprint.ok()) {
        candidate.saved_selection_fingerprint = *fingerprint;
        candidate.has_selected_frames = !fingerprint->empty();
      } else
        candidate.failure = QString::fromStdString(fingerprint.status().ToString());
      // Listing and frame inspection stay bounded; Play validates all artifacts on a worker.
      candidate.complete = candidate.failure.isEmpty();
      set_candidate_row(std::move(candidate));
    }
    sync_catalog_rows(*catalog);
    if (!candidates.empty())
      table->selectRow(0);
  }

  // Add can observe rows queued or finished in another dialog. Keep existing
  // sequence numbers and local Add history while restoring durable dependencies.
  void sync_catalog_rows(StitchingExperimentCatalog& catalog) {
    const QSignalBlocker block_selection(table);
    std::map<std::string, int> restored_sequences;
    for (const auto& record : catalog.experiments)
      restored_sequences.emplace(catalog_key(record), 0);

    std::map<std::string, int> existing_rows;
    for (int row = 0; row < static_cast<int>(candidates.size());) {
      Candidate& item = candidates[row];
      if (item.stored) {
        const auto key = catalog_key(*item.stored);
        const auto sequence = restored_sequences.find(key);
        if (sequence == restored_sequences.end()) {
          candidates.erase(candidates.begin() + row);
          table->removeRow(row);
          continue;
        }
        sequence->second = item.sequence;
        existing_rows.emplace(key, row);
      }
      item.row = row++;
    }
    for (const auto& record : catalog.experiments) {
      int& sequence = restored_sequences.at(catalog_key(record));
      if (!sequence)
        sequence = ++next_candidate_sequence;
    }
    for (const auto& record : catalog.experiments) {
      const auto key = catalog_key(record);
      Candidate candidate;
      const auto existing = existing_rows.find(key);
      if (existing != existing_rows.end()) {
        const auto& previous = candidates[existing->second];
        if (previous.stored->revision == record.revision)
          continue;
        candidate.row = previous.row;
        candidate.requested_config_revision = previous.requested_config_revision;
      }
      candidate.settings = record.workspace.settings;
      candidate.workspace = ResolvedStitchingExperimentWorkspace(record);
      candidate.sequence = restored_sequences.at(key);
      candidate.queued = record.state == "queued";
      // Resuming a queue written before the switch must keep its original algorithm.
      if (candidate.queued && !candidate.settings.control_point_selection)
        candidate.settings.control_point_selection = "legacy";
      candidate.stored = record;
      candidate.saved_selection_fingerprint = record.saved_selection_fingerprint;
      candidate.source_config_revision = QByteArray::fromHex(QByteArray::fromStdString(record.source_config_revision));
      candidate.scan_duration_seconds = record.scan_duration_seconds;
      candidate.baseline_sequence =
          record.baseline_workspace_key.empty() ? 0 : restored_sequences[record.baseline_workspace_key];
      candidate.selection_owner_sequence =
          record.selection_owner_workspace_key.empty() ? 0 : restored_sequences[record.selection_owner_workspace_key];
      candidate.reservation_token = QString::fromStdString(record.reservation_token);
      candidate.requires_ice_mask = record.requires_ice_mask;
      candidate.has_selected_frames = !record.selection_fingerprint.empty();
      candidate.failure = QString::fromStdString(record.failure);
      if (!record.workflow_id.empty()) {
        candidate.queued = false;
        candidate.complete = record.state == "complete" && !record.artifact_generation_id.empty();
        candidate.selection_reuse_blocked = (!record.process_token.empty() || record.process_session_id != 0) ||
            (record.workflow_active && !candidate.complete && !record.selection_workspace);
        if (record.workflow_active)
          candidate.failure = "Workflow " + QString::fromStdString(record.workflow_id) + " owns this candidate";
        if (!record.workflow_active && (!record.process_token.empty() || record.process_session_id)) {
          candidate.selection_reuse_blocked = true;
          candidate.failure = "Completed workflow preview ownership is unconfirmed";
          if (!experiment_session_alive(record.process_session_id, QString::fromStdString(record.process_token)) &&
              claim_local_operation()) {
            auto saved = record;
            const auto retired =
                RecordStitchingExperimentPreview(*store, saved, record.process_session_id, record.process_token, true);
            if (retired.ok()) {
              candidate.stored = std::move(saved);
              candidate.selection_reuse_blocked = false;
              candidate.failure.clear();
            }
          }
        }
        const auto selected = catalog.selected_by_count.find(candidate.settings.frame_count);
        const auto retained = catalog.retained_by_count.find(candidate.settings.frame_count);
        const std::string owner_key = selected != catalog.selected_by_count.end() ? selected->second
            : retained != catalog.retained_by_count.end()                         ? retained->second
                                                                                  : std::string();
        if (key == owner_key)
          candidate.selection_owner_sequence = candidate.sequence;
        set_candidate_row(std::move(candidate));
        continue;
      }
      if (candidate.failure.startsWith("Unavailable: baseline calibration failed")) {
        const auto baseline =
            std::find_if(catalog.experiments.begin(), catalog.experiments.end(), [&](const auto& row) {
              return catalog_key(row) == record.baseline_workspace_key;
            });
        if (baseline != catalog.experiments.end() && !baseline->failure.empty())
          candidate.failure = QString("Unavailable: baseline calibration failed (Baseline %1): %2")
                                  .arg(candidate.baseline_sequence)
                                  .arg(QString::fromStdString(baseline->failure));
      }
      const bool pending_owner = record.state == "running" || record.state == "scan" || record.state == "quarantined" ||
          record.process_session_id != 0 || !record.process_token.empty();
      if (pending_owner &&
          ((record.process_session_id == 0 && record.process_token.empty()) ||
           experiment_session_alive(record.process_session_id, QString::fromStdString(record.process_token)))) {
        candidate.selection_reuse_blocked = true;
        candidate.failure = "Unavailable: previous process ownership is unconfirmed";
      } else {
        recover_completed_preview(candidate);
        // The catalog is bounded. Exact source, image and artifact validation runs
        // when this row is inspected, reused, previewed, or promoted.
        candidate.complete = candidate.stored->state == "complete" && !record.artifact_generation_id.empty() &&
            !candidate.selection_reuse_blocked;
        bool recovered_selection = false;
        if (!candidate.queued && !candidate.has_selected_frames &&
            (pending_owner || record.state == "failed" || candidate.selection_owner_sequence == candidate.sequence)) {
          const auto fingerprint = recover_selection_fingerprint(*store, *candidate.workspace);
          if (!fingerprint.ok()) {
            candidate.selection_reuse_blocked = true;
            candidate.failure = "Unavailable: saved frame selection recovery failed; " +
                QString::fromStdString(fingerprint.status().ToString());
          } else if (!fingerprint->empty()) {
            auto recovered = candidate_record(candidate, candidate.complete ? "complete" : "frozen");
            recovered.selection_fingerprint = *fingerprint;
            recovered.process_session_id = 0;
            recovered.process_token.clear();
            const auto saved = SaveStitchingExperiment(*store, recovered, true);
            if (saved.ok()) {
              candidate.stored = std::move(recovered);
              candidate.queued = false;
              candidate.has_selected_frames = true;
              candidate.reservation_token.clear();
              candidate.failure = "Previous run stopped; saved frame selection recovered";
              catalog.selected_by_count[candidate.settings.frame_count] = key;
              recovered_selection = true;
            } else {
              candidate.selection_reuse_blocked = true;
              candidate.failure =
                  "Unavailable: saved frame selection recovery failed; " + QString::fromStdString(saved.ToString());
            }
          }
        }
        // Process death and selected-input integrity are independent. Retain a
        // corrupt count's reservation, but clear confirmed-dead runner intent
        // so an explicit discard can still remove that unusable history.
        if (pending_owner && !recovered_selection) {
          if (!candidate.selection_reuse_blocked)
            candidate.failure = candidate.complete ? QString() : "Previous run stopped before durable completion";
          auto reconciled_record = *candidate.stored;
          const auto reconciled =
              MarkStitchingExperimentProcessStopped(*store, reconciled_record, candidate.failure.toStdString());
          if (reconciled.ok())
            candidate.stored = std::move(reconciled_record);
          if (!reconciled.ok()) {
            candidate.selection_reuse_blocked = true;
            candidate.failure += "; " + QString::fromStdString(reconciled.ToString());
          }
        }
        if (!candidate.selection_reuse_blocked && !candidate.reservation_token.isEmpty()) {
          const auto released = ReleaseStitchingExperimentFrameCount(
              *store, candidate.settings.frame_count, *candidate.workspace, candidate.reservation_token.toStdString());
          if (!released.ok()) {
            candidate.selection_reuse_blocked = true;
            candidate.failure += "; " + QString::fromStdString(released.ToString());
          } else
            candidate.reservation_token.clear();
        }
      }
      if (candidate.selection_reuse_blocked && !candidate.has_selected_frames)
        candidate.selection_owner_sequence = candidate.sequence;
      if (!candidate.queued && !candidate.selection_reuse_blocked &&
          candidate.selection_owner_sequence == candidate.sequence)
        candidate.selection_owner_sequence = 0;
      const auto selected = catalog.selected_by_count.find(candidate.settings.frame_count);
      const auto retained = catalog.retained_by_count.find(candidate.settings.frame_count);
      const std::string owner_key = selected != catalog.selected_by_count.end() ? selected->second
          : retained != catalog.retained_by_count.end()                         ? retained->second
                                                                                : std::string();
      if (key == owner_key)
        candidate.selection_owner_sequence = candidate.sequence;
      set_candidate_row(std::move(candidate));
    }
  }

  void append_output(QProcess* process) {
    if (!process)
      return;
    const QString output = QString::fromUtf8(process->readAllStandardOutput());
    if (!output.isEmpty()) {
      const int output_row = process == calibration_process.get() ? running_candidate : preview_candidate_row;
      if (output_row >= 0 && output_row < static_cast<int>(candidates.size()) && candidates[output_row].workspace) {
        QFile retained(
            QString::fromStdString((candidates[output_row].workspace->game_directory / "runner.log").string()));
        const QByteArray bytes = output.toUtf8();
        if (!retained.open(QIODevice::WriteOnly | QIODevice::Append) || retained.write(bytes) != bytes.size())
          show_status("Could not retain experiment runner output: " + retained.errorString(), true);
      }
      if (process == calibration_process.get() && running_candidate >= 0 &&
          running_candidate < static_cast<int>(candidates.size())) {
        QString& tail = candidates[running_candidate].process_output_tail;
        tail = (tail + output).right(64 * 1024);
      }
    }
    // QProcess chunks can split an escape sequence. Render complete lines and
    // flush the final unterminated line when this runner exits.
    QString pending = process->property("pendingAnsiLogLine").toString() + output;
    const int end = process->state() == QProcess::NotRunning ? pending.size() : pending.lastIndexOf('\n') + 1;
    if (process == preview_process.get() && end > 0) {
      static const QRegularExpression answered(
          R"((?:^|\n)HSTREAM_PREVIEW channel=stitched status=(?:ready|failed|unavailable) )");
      if (answered.match(pending.left(end)).hasMatch())
        video->wait.expect(false);
    }
    if (end > 0)
      insert_log_output(log, pending.left(end));
    process->setProperty("pendingAnsiLogLine", pending.mid(end));
  }

  QString candidate_process_error(const Candidate& candidate) const {
    const QRegularExpression error(
        "(?:FAILED_PRECONDITION|INVALID_ARGUMENT|ABORTED|INTERNAL|RESOURCE_EXHAUSTED|NOT_FOUND|UNAVAILABLE|DATA_LOSS|CANCELLED):[^\\r\\n]+|"
        "ERROR from [^:\\r\\n]+:[^\\r\\n]+|HSTREAM_CALIBRATION[^\\r\\n]*status=(?:error|failed)[^\\r\\n]*message=([^\\r\\n]+)");
    auto matches = error.globalMatch(candidate.process_output_tail);
    QString result;
    while (matches.hasNext()) {
      const auto match = matches.next();
      const QString message = (match.captured(1).isEmpty() ? match.captured(0) : match.captured(1)).trimmed();
      const bool generic =
          message == "INTERNAL: App run failed" || message == "Pipeline failed during stitching calibration";
      if (result.isEmpty() || !generic)
        result = message;
    }
    return result.left(1500);
  }

  void append_output_message(const QString& message) {
    insert_log_output(log, message);
  }

  Candidate* baseline_for(const Candidate& candidate) {
    const auto found = std::find_if(candidates.begin(), candidates.end(), [&](const Candidate& baseline) {
      return baseline.sequence == candidate.baseline_sequence && baseline.baseline_sequence == 0;
    });
    return found == candidates.end() ? nullptr : &*found;
  }

  Candidate* selection_owner_for(const Candidate& candidate) {
    const auto found = std::find_if(candidates.begin(), candidates.end(), [&](const Candidate& owner) {
      return owner.sequence == candidate.selection_owner_sequence;
    });
    return found == candidates.end() ? nullptr : &*found;
  }

  std::filesystem::path scan_report_path(const Candidate& candidate) const {
    return candidate.workspace->root / ("player-scan-" + std::to_string(candidate.sequence) + ".yaml");
  }

  void finalize_candidate_completion() {
    if (!candidate_completion_pending)
      return;
    const uint64_t generation = process_generation;
    QTimer::singleShot(0, dialog, [this, generation]() {
      if (!candidate_completion_pending || generation != process_generation)
        return;
      Candidate& finished = candidates[pending_candidate_row];
      finished.selection_reuse_blocked = current_candidate_workspace_unsafe;
      absl::Status configured = absl::OkStatus();
      bool continue_with_solve = false;
      const bool may_be_complete = !current_candidate_workspace_unsafe && !cancelling && !closing &&
          pending_candidate_startup_error.isEmpty() && pending_candidate_exit_status == QProcess::NormalExit &&
          pending_candidate_exit_code == 0;
      if (may_be_complete && finished.phase == CandidatePhase::kScan) {
        Candidate* baseline = baseline_for(finished);
        if (!baseline || !baseline->complete || !baseline->workspace) {
          configured = absl::FailedPreconditionError("The scan baseline is no longer available");
        } else {
          auto selection = PreparePlayerSelectedStitchingExperiment(
              *baseline->workspace, *finished.workspace, scan_report_path(finished), finished.scan_duration_seconds);
          if (!selection.ok()) {
            configured = selection.status();
          } else {
            append_output_message(QString::fromStdString(selection->diagnostic) + "\n");
            if (selection->available) {
              continue_with_solve = true;
              finished.has_selected_frames = true;
              finished.phase = CandidatePhase::kCalibration;
            } else {
              configured = absl::FailedPreconditionError("Unavailable: " + selection->diagnostic);
            }
          }
        }
      } else if (may_be_complete) {
        configured = CompleteStitchingExperimentWorkspace(*finished.workspace, finished.requires_ice_mask);
        finished.complete = configured.ok();
      }
      if (finished.complete) {
        finished.failure.clear();
        table->item(pending_candidate_row, 5)->setText("Ready");
      } else if (!continue_with_solve) {
        if (current_candidate_workspace_unsafe)
          finished.failure = "Process group still active; workspace retained";
        else if (cancelling || closing)
          finished.failure = "Cancelled";
        else if (!pending_candidate_startup_error.isEmpty())
          finished.failure = pending_candidate_startup_error;
        else if (pending_candidate_exit_status != QProcess::NormalExit)
          finished.failure = "Runner crashed";
        else if (pending_candidate_exit_code != 0) {
          finished.failure = candidate_process_error(finished);
          if (finished.failure.isEmpty())
            finished.failure = QString("Runner exited %1").arg(pending_candidate_exit_code);
        } else if (!configured.ok())
          finished.failure = QString::fromStdString(configured.ToString());
        else
          finished.failure = "Calibration failed";
        table->item(pending_candidate_row, 5)->setText(finished.failure);
        const QString exit_detail = QString("Runner exited %1%2")
                                        .arg(pending_candidate_exit_code)
                                        .arg(pending_candidate_exit_status == QProcess::CrashExit ? " (crashed)" : "");
        table->item(pending_candidate_row, 5)->setToolTip(finished.failure + "\n" + exit_detail);
        append_output_message(
            QString("Candidate %1: %2; %3\n").arg(finished.sequence).arg(finished.failure).arg(exit_detail));
        show_status(finished.failure, true);
      }
      const std::string saved_state = current_candidate_workspace_unsafe ? "quarantined"
          : finished.complete                                            ? "complete"
          : continue_with_solve                                          ? "frozen"
                                                                         : "failed";
      const auto persisted =
          persist_candidate(finished, saved_state, finished.has_selected_frames && !current_candidate_workspace_unsafe);
      if (!persisted.ok()) {
        finished.complete = false;
        finished.selection_reuse_blocked = true;
        finished.failure = "Could not save candidate state: " + QString::fromStdString(persisted.ToString());
        continue_with_solve = false;
        cancelling = true;
        table->item(finished.row, 5)->setText(finished.failure);
        show_status(finished.failure, true);
      }
      if (!continue_with_solve && !finished.has_selected_frames && !current_candidate_workspace_unsafe)
        (void)release_reservation(finished);
      for (Candidate& owner : candidates) {
        if (owner.queued && owner.baseline_sequence == finished.sequence &&
            owner.selection_owner_sequence == owner.sequence && !owner.reservation_token.isEmpty()) {
          owner.selection_reuse_blocked = current_candidate_workspace_unsafe;
          const auto saved_owner =
              persist_candidate(owner, current_candidate_workspace_unsafe ? "quarantined" : "queued");
          if (!saved_owner.ok()) {
            owner.selection_reuse_blocked = true;
            cancelling = true;
            show_status(QString::fromStdString(saved_owner.ToString()), true);
          }
        }
      }
      calibration_process.reset();
      calibration_process_group = 0;
      calibration_process_token.clear();
      candidate_completion_pending = false;
      current_candidate_workspace_unsafe = false;
      pending_candidate_row = -1;
      pending_candidate_exit_code = -1;
      pending_candidate_exit_status = QProcess::CrashExit;
      pending_candidate_startup_error.clear();
      if (continue_with_solve)
        launch_candidate_phase();
      else
        launch_next_candidate();
      maybe_finish_close();
    });
  }

  void finalize_preview_completion() {
    if (!preview_completion_pending)
      return;
    QTimer::singleShot(0, dialog, [this]() {
      if (!preview_completion_pending)
        return;
      const bool replay = preview_replay_pending && !stopping_preview && !closing;
      preview_replay_pending = false;
      // Loop replays the row that was playing, not whatever is selected now.
      const int replay_row = preview_candidate_row;
      const bool retained = candidates[preview_candidate_row].selection_reuse_blocked;
      const bool failed_to_start = preview_process && preview_process->error() == QProcess::FailedToStart;
      const auto persisted = persist_preview_process(true);
      if (!persisted.ok())
        show_status(QString::fromStdString(persisted.ToString()), true);
      preview_process.reset();
      preview_process_group = 0;
      preview_process_token.clear();
      preview_completion_pending = false;
      preview_candidate_row = -1;
      video->set_renderer_active(false);
      if (persisted.ok() && !replay && !closing && !retained && !failed_to_start)
        show_status("Preview stopped. The selected calibration is ready to use.");
      update_controls();
      if (replay)
        start_preview(replay_row);
      else
        maybe_finish_close();
    });
  }

  void stop_preview_process() {
    video->wait.expect(false);
    stopping_preview = true;
    preview_replay_pending = false;
    const bool process_running = preview_process && preview_process->state() != QProcess::NotRunning;
    if (!process_running && !experiment_session_alive(preview_process_group, preview_process_token))
      return;
    // The AMD runner executes a command when its line ends; the NVIDIA runner takes the byte.
    if (!process_running || preview_process->write("q\n") < 0 || !preview_process->waitForBytesWritten(250))
      interrupt_process(preview_process.get(), preview_process_group, preview_process_token);
    schedule_forced_stop(/*calibration=*/false);
  }

  void finish_shutdown_ticket(bool calibration, uint64_t ticket, bool retain_workspace = false) {
    std::optional<uint64_t>& active = calibration ? calibration_shutdown_ticket : preview_shutdown_ticket;
    if (!active.has_value() || *active != ticket)
      return;
    active.reset();
    --pending_group_shutdowns;
    qint64& process_group = calibration ? calibration_process_group : preview_process_group;
    process_group = 0;
    (calibration ? calibration_process_token : preview_process_token).clear();
    if (retain_workspace) {
      if (session) {
        session->setAutoRemove(false);
        session_retained = true;
      }
      if (calibration) {
        current_candidate_workspace_unsafe = true;
        cancelling = true;
      } else {
        preview_replay_pending = false;
        if (preview_candidate_row >= 0 && preview_candidate_row < static_cast<int>(candidates.size())) {
          Candidate& candidate = candidates[preview_candidate_row];
          candidate.selection_reuse_blocked = true;
          candidate.failure = "Preview cleanup is unconfirmed; saved calibration retained";
          table->item(candidate.row, 5)->setText(candidate.failure);
        }
      }
    }
    QProcess* process = calibration ? calibration_process.get() : preview_process.get();
    const bool process_finished = !process || process->state() == QProcess::NotRunning;
    if (process_finished) {
      if (calibration)
        finalize_candidate_completion();
      else
        finalize_preview_completion();
    }
    update_controls();
    maybe_finish_close();
  }

  bool cleanup_remains(bool calibration) const {
    const QProcess* process = calibration ? calibration_process.get() : preview_process.get();
    if (process && hm::ui::HasSupervisedProcess(*process)) {
      const auto stopped = hm::ui::SupervisedProcessStopped(*process);
      return !stopped.ok() || !*stopped;
    }
    return experiment_session_alive(
        calibration ? calibration_process_group : preview_process_group,
        calibration ? calibration_process_token : preview_process_token);
  }

  void settle_finished_process(bool calibration) {
    std::optional<uint64_t>& active = calibration ? calibration_shutdown_ticket : preview_shutdown_ticket;
    qint64& process_group = calibration ? calibration_process_group : preview_process_group;
    const QString& process_token = calibration ? calibration_process_token : preview_process_token;
    if (active.has_value()) {
      if (!cleanup_remains(calibration))
        finish_shutdown_ticket(calibration, *active);
      return;
    }
    if (cleanup_remains(calibration)) {
      QProcess* process = calibration ? calibration_process.get() : preview_process.get();
      interrupt_process(process, process_group, process_token);
      schedule_forced_stop(calibration);
      return;
    }
    process_group = 0;
    (calibration ? calibration_process_token : preview_process_token).clear();
    if (calibration)
      finalize_candidate_completion();
    else
      finalize_preview_completion();
  }

  void schedule_forced_stop(bool calibration) {
    QProcess* process = calibration ? calibration_process.get() : preview_process.get();
    qint64& process_group = calibration ? calibration_process_group : preview_process_group;
    const QString& process_token = calibration ? calibration_process_token : preview_process_token;
    const bool process_running = process && process->state() != QProcess::NotRunning;
    if (!process_running && !cleanup_remains(calibration))
      return;
    std::optional<uint64_t>& active = calibration ? calibration_shutdown_ticket : preview_shutdown_ticket;
    if (active.has_value())
      return;
    const uint64_t ticket = ++next_shutdown_ticket;
    active = ticket;
    ++pending_group_shutdowns;
    const qint64 captured_group = process_group;
    const QString captured_token = process_token;
    const QPointer<QProcess> guarded_process(process);
    QTimer::singleShot(3000, dialog, [this, calibration, ticket, captured_group, captured_token, guarded_process]() {
      const std::optional<uint64_t>& current = calibration ? calibration_shutdown_ticket : preview_shutdown_ticket;
      if (!current.has_value() || *current != ticket)
        return;
      const qint64 effective_group =
          captured_group > 0 ? captured_group : (calibration ? calibration_process_group : preview_process_group);
      const QString effective_token = !captured_token.isEmpty()
          ? captured_token
          : (calibration ? calibration_process_token : preview_process_token);
      kill_process(guarded_process.data(), effective_group, effective_token);
      QTimer::singleShot(100, dialog, [this, calibration, ticket, effective_group, effective_token]() {
        check_forced_stop(calibration, ticket, effective_group, effective_token);
      });
    });
  }

  void check_forced_stop(bool calibration, uint64_t ticket, qint64 group, const QString& token) {
    const auto& active = calibration ? calibration_shutdown_ticket : preview_shutdown_ticket;
    if (!active || *active != ticket)
      return;
    const bool descendants_remain = cleanup_remains(calibration);
    if (descendants_remain && !calibration && !closing) {
      // SIGKILL delivery is not proof that GPU teardown or descendants have
      // finished. Keep the same owner and admission fence until they do.
      show_status("Stopping preview; waiting for process cleanup. Saved calibration is retained.");
      QTimer::singleShot(
          100, dialog, [this, ticket, group, token]() { check_forced_stop(false, ticket, group, token); });
      return;
    }
    if (descendants_remain) {
      const QString retained_path = session ? session->path() : QString("(unknown path)");
      const QString message =
          QString(
              "An experiment process group could not be confirmed stopped; retaining its temporary workspace at %1.")
              .arg(retained_path);
      append_output_message(message + "\n");
      qWarning().noquote() << "Stitching Experiments:" << message;
    }
    finish_shutdown_ticket(calibration, ticket, descendants_remain);
  }

  void stop_calibration_process() {
    const bool process_running = calibration_process && calibration_process->state() != QProcess::NotRunning;
    if (!process_running && !experiment_session_alive(calibration_process_group, calibration_process_token))
      return;
    interrupt_process(calibration_process.get(), calibration_process_group, calibration_process_token);
    schedule_forced_stop(/*calibration=*/true);
  }

  bool ready_to_close() const {
    if (!closing)
      return false;
    const bool calibrating = calibration_process && calibration_process->state() != QProcess::NotRunning;
    const bool previewing = preview_process && preview_process->state() != QProcess::NotRunning;
    if ((workflow && (workflow->active() || workflow->busy())) || calibrating || previewing || promotion_worker ||
        preparation_worker || pending_group_shutdowns > 0 || candidate_completion_pending || preview_completion_pending)
      return false;
    return true;
  }

  void maybe_finish_close() {
    if (!ready_to_close() || close_completion_scheduled || !release_local_operation())
      return;
    close_completion_scheduled = true;
    const int result = pending_dialog_result;
    QTimer::singleShot(0, dialog, [this, result]() {
      close_completion_scheduled = false;
      if (ready_to_close() && release_local_operation())
        dialog->QDialog::done(result);
    });
  }

  void finish_candidate(
      int row,
      uint64_t generation,
      int exit_code,
      QProcess::ExitStatus exit_status,
      const QString& startup_error = {}) {
    if (candidate_completion_pending || generation != process_generation || row != running_candidate)
      return;
    candidate_completion_pending = true;
    append_output(calibration_process.get());
    pending_candidate_row = row;
    pending_candidate_exit_code = exit_code;
    pending_candidate_exit_status = exit_status;
    pending_candidate_startup_error = startup_error;
    settle_finished_process(/*calibration=*/true);
  }

  void launch_next_candidate() {
    ++running_candidate;
    while (running_candidate < static_cast<int>(candidates.size()) &&
           (!candidates[running_candidate].queued || (batch_only_row >= 0 && running_candidate != batch_only_row)))
      ++running_candidate;
    if (cancelling || closing || running_candidate >= static_cast<int>(candidates.size())) {
      calibration_process.reset();
      calibration_process_group = 0;
      calibration_process_token.clear();
      batch_active = false;
      for (Candidate& pending : candidates) {
        if (!pending.queued || (batch_only_row >= 0 && pending.row != batch_only_row))
          continue;
        if (!pending.selection_reuse_blocked) {
          (void)release_reservation(pending);
          pending.queued = false;
          pending.failure = "Cancelled";
          const auto saved = persist_candidate(pending, "failed");
          if (!saved.ok())
            show_status(QString::fromStdString(saved.ToString()), true);
        }
        table->item(pending.row, 5)
            ->setText(pending.selection_reuse_blocked ? "Unavailable: process ownership unconfirmed" : "Cancelled");
      }
      progress->setValue(std::min(running_candidate, static_cast<int>(candidates.size())));
      const auto unfinished = std::count_if(candidates.begin(), candidates.end(), retryable_candidate);
      show_status(
          cancelling || closing
              ? "Batch cancelled. Completed candidates remain available; the main Program is unchanged."
              : unfinished > 0
              ? QString(
                    "Batch complete. Press Start batch to retry %1 unfinished candidates; successful stages will be reused.")
                    .arg(unfinished)
              : "Batch complete. Select a successful row and preview the seam in motion.");
      cancelling = false;
      batch_only_row = -1;
      update_controls();
      if (!open_editor_after_candidate.isEmpty() && !closing) {
        const auto key = std::exchange(open_editor_after_candidate, {});
        QTimer::singleShot(0, dialog, [this, key] {
          const int row = row_for_key(key);
          // Matching snapshots remain useful when subsequent geometry failed.
          if (row >= 0 && candidate_has_inspection(candidates[row]))
            open_match_editor(row, /*report_refusal=*/false);
        });
      }
      return;
    }
    Candidate& candidate = candidates[running_candidate];
    candidate.queued = false;
    std::optional<StitchingExperimentWorkspace> owner_workspace;
    if (candidate.workspace && candidate.stored && !candidate.has_selected_frames &&
        candidate.selection_owner_sequence == candidate.sequence) {
      if (candidate.reservation_token.isEmpty())
        candidate.reservation_token = QUuid::createUuid().toString(QUuid::WithoutBraces);
      auto saved = persist_candidate(candidate, "queued");
      auto reserved = saved.ok() ? ReserveStitchingExperimentFrameCount(
                                       *store,
                                       candidate.settings.frame_count,
                                       hm::stitch_frame_time_to_nanoseconds(candidate.settings.stitch_frame_time),
                                       *candidate.workspace,
                                       candidate.reservation_token.toStdString())
                                 : absl::StatusOr<std::optional<StoredStitchingExperiment>>(saved);
      if (!reserved.ok()) {
        candidate.failure = QString::fromStdString(reserved.status().ToString());
        (void)release_reservation(candidate);
        (void)persist_candidate(candidate, "failed");
        table->item(candidate.row, 5)->setText(candidate.failure);
        QTimer::singleShot(0, dialog, [this] { launch_next_candidate(); });
        return;
      }
      if (reserved->has_value()) {
        owner_workspace = ResolvedStitchingExperimentWorkspace(**reserved);
        candidate.phase = CandidatePhase::kCalibration;
        (void)release_reservation(candidate);
      }
    }
    if (!owner_workspace && !candidate.has_selected_frames && candidate.baseline_sequence != 0 &&
        candidate.selection_owner_sequence == candidate.sequence) {
      Candidate* baseline = baseline_for(candidate);
      if (!baseline || !baseline->complete || !baseline->workspace) {
        candidate.failure = "Unavailable: baseline calibration failed";
        if (baseline && !baseline->failure.isEmpty())
          candidate.failure += QString(" (Baseline %1): %2").arg(baseline->sequence).arg(baseline->failure);
        (void)persist_candidate(candidate, "failed");
        (void)release_reservation(candidate);
        table->item(candidate.row, 5)->setText(candidate.failure);
        table->item(candidate.row, 5)->setToolTip(candidate.failure);
        append_output_message(QString("Candidate %1: %2\n").arg(candidate.sequence).arg(candidate.failure));
        QTimer::singleShot(0, dialog, [this]() { launch_next_candidate(); });
        return;
      }
      candidate.phase = CandidatePhase::kScan;
    }
    if (!candidate.workspace || !candidate.stored) {
      candidate.failure = "Unavailable: this queued candidate was not durably prepared";
      table->item(candidate.row, 5)->setText(candidate.failure);
      QTimer::singleShot(0, dialog, [this]() { launch_next_candidate(); });
      return;
    }
    if (!candidate.has_selected_frames && candidate.selection_owner_sequence != 0 &&
        candidate.selection_owner_sequence != candidate.sequence) {
      Candidate* owner = selection_owner_for(candidate);
      if (!owner || !owner->has_selected_frames || !owner->workspace || owner->selection_reuse_blocked) {
        candidate.failure = "Unavailable: the shared frame selection could not be prepared";
        if (owner && !owner->failure.isEmpty())
          candidate.failure += QString(" (Players %1): %2").arg(owner->sequence).arg(owner->failure);
        (void)persist_candidate(candidate, "failed");
        table->item(candidate.row, 5)->setText(candidate.failure);
        table->item(candidate.row, 5)->setToolTip(candidate.failure);
        append_output_message(QString("Candidate %1: %2\n").arg(candidate.sequence).arg(candidate.failure));
        QTimer::singleShot(0, dialog, [this]() { launch_next_candidate(); });
        return;
      }
      owner_workspace = *owner->workspace;
    }
    const auto workspace = *candidate.workspace;
    const auto expected_fingerprint = candidate.has_selected_frames && candidate.stored
        ? candidate.stored->selection_fingerprint
        : candidate.saved_selection_fingerprint;
    auto result = std::make_shared<absl::StatusOr<std::string>>(absl::UnknownError("Frame preparation did not finish"));
    QThread* worker = QThread::create([workspace, owner_workspace, expected_fingerprint, result]() {
      auto fingerprint = ReusableStitchingExperimentSelectionFingerprint(workspace.game_directory, workspace.settings);
      if (!fingerprint.ok()) {
        *result = fingerprint.status();
        return;
      }
      if (*fingerprint != expected_fingerprint) {
        *result = absl::AbortedError("The saved frame selection changed after this candidate was queued");
        return;
      }
      if (owner_workspace) {
        const auto reused = ReuseStitchingExperimentPlayerSelection(*owner_workspace, workspace);
        if (!reused.ok()) {
          *result = reused;
          return;
        }
        fingerprint = ReusableStitchingExperimentSelectionFingerprint(workspace.game_directory, workspace.settings);
      }
      *result = std::move(fingerprint);
    });
    preparation_worker = worker;
    table->item(candidate.row, 5)->setText("Preparing saved frames…");
    QObject::connect(worker, &QThread::finished, dialog, [this, worker, result, row = candidate.row]() {
      if (preparation_worker != worker)
        return;
      preparation_worker = nullptr;
      Candidate& prepared = candidates[row];
      if (!result->ok() || cancelling || closing) {
        prepared.failure = result->ok() ? "Cancelled" : QString::fromStdString(result->status().ToString());
        if (!result->ok()) {
          // A changed main selection can enter the workspace during Add. Do
          // not free its count when preparation discovers those frozen inputs.
          const auto fingerprint = recover_selection_fingerprint(*store, *prepared.workspace);
          if (!fingerprint.ok() || !fingerprint->empty()) {
            prepared.selection_reuse_blocked = true;
            prepared.selection_owner_sequence = prepared.sequence;
            prepared.failure = "Unavailable: saved frame selection requires recovery; " + prepared.failure;
          }
        }
        const auto persisted = persist_candidate(prepared, "failed");
        if (!persisted.ok())
          prepared.failure += "; " + QString::fromStdString(persisted.ToString());
        const auto released = release_reservation(prepared);
        if (!released.ok())
          prepared.failure += "; " + QString::fromStdString(released.ToString());
        table->item(row, 5)->setText(prepared.failure);
        launch_next_candidate();
        maybe_finish_close();
        return;
      }
      if (!(**result).empty()) {
        prepared.has_selected_frames = true;
        prepared.phase = CandidatePhase::kCalibration;
        append_output_message(
            QString("Candidate %1 reuses %2 saved frame pairs (selection %3); solving without a player scan.\n")
                .arg(prepared.sequence)
                .arg(prepared.settings.frame_count)
                .arg(QString::fromStdString(**result)));
      }
      launch_candidate_phase();
    });
    QObject::connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
    update_controls();
  }

  void launch_candidate_phase() {
    if (cancelling || closing) {
      launch_next_candidate();
      return;
    }
    Candidate& candidate = candidates[running_candidate];
    const bool scanning = candidate.phase == CandidatePhase::kScan;
    candidate.process_output_tail.clear();
    Candidate* source = scanning ? baseline_for(candidate) : &candidate;
    if (!source || !source->workspace) {
      candidate.failure = "Unavailable: missing baseline workspace";
      table->item(candidate.row, 5)->setText(candidate.failure);
      QTimer::singleShot(0, dialog, [this]() { launch_next_candidate(); });
      return;
    }
    // The row's own status cell and the status line below identify what is
    // running. Moving the selection would take the table away from whatever
    // finished candidate the operator is reading.
    table->item(candidate.row, 5)->setText(scanning ? "Scanning players…" : "Calibrating…");
    progress->setValue(running_candidate);
    show_status(
        QString(scanning ? "Selecting player-rich frames for candidate %1 of %2…" : "Calibrating candidate %1 of %2…")
            .arg(running_candidate + 1)
            .arg(candidates.size()));

    calibration_process = std::make_unique<QProcess>();
    const uint64_t generation = ++process_generation;
    calibration_process_group = 0;
    calibration_process_token = QUuid::createUuid().toString(QUuid::WithoutBraces);
    current_candidate_workspace_unsafe = false;
    calibration_process->setProcessChannelMode(QProcess::MergedChannels);
    calibration_process->setWorkingDirectory(working_directory);
    QProcessEnvironment env = candidate_environment(*source);
    env.insert("HSTREAM_EXPERIMENT_PROCESS_TOKEN", calibration_process_token);
    QStringList args = base_arguments(*source);
    args << "--enable-sinks=FAKE";
    if (scanning) {
      args.removeAll("--stitching-calibration-only");
      args << QString("--stitching-player-scan-output=%1")
                  .arg(QString::fromStdString(scan_report_path(candidate).string()))
           << QString("--stitching-player-scan-interval-ms=%1").arg(scan_interval_ms)
           << QString("--stitching-player-scan-frame-count=%1").arg(candidate.settings.frame_count)
           << QString("-t=%1").arg(candidate.scan_duration_seconds);
      if (candidate.settings.player_scan_playback_start) {
        args << QString("--stitching-player-scan-reference=%1")
                    .arg(QString::fromStdString(candidate.settings.stitch_frame_time))
             << QString("--stitching-player-scan-playback-start=%1")
                    .arg(QString::fromStdString(*candidate.settings.player_scan_playback_start));
      } else {
        args << QString("--start-time=%1").arg(QString::fromStdString(candidate.settings.stitch_frame_time));
      }
    } else {
      env.insert("HSTREAM_CALIBRATION_PENDING", "1");
      env.insert("HSTREAM_CALIBRATION_START_STAGE", "features");
      env.insert("HSTREAM_CALIBRATION_INVALIDATION_ID", QString::fromStdString(candidate.workspace->invalidation_id));
      env.insert("HSTREAM_STITCH_CALIBRATION_INSPECTION", "1");
      args << QString("--clean-expected-invalidation-id=%1")
                  .arg(QString::fromStdString(candidate.workspace->invalidation_id))
           << QString("--options=pipeline.hmstitcher.calibration-frame-count=%1").arg(candidate.settings.frame_count)
           << QString("--stitch-frame-time=%1").arg(QString::fromStdString(candidate.settings.stitch_frame_time))
           << "-t=1";
      if (candidate.settings.player_scan_playback_start)
        args << QString("--start-time=%1").arg(QString::fromStdString(*candidate.settings.player_scan_playback_start));
      if (candidate.requires_ice_mask)
        args << "--stitching-calibration-with-ice-mask";
    }
    calibration_process->setProcessEnvironment(env);
    const bool uses_process_group = true;
    calibration_process->setProgram(runner);
    calibration_process->setArguments(args);
    QObject::connect(calibration_process.get(), &QProcess::started, dialog, [this, uses_process_group, generation]() {
      if (uses_process_group && generation == process_generation) {
        calibration_process_group = calibration_process->processId();
        const auto persisted = persist_calibration_process();
        if (!persisted.ok()) {
          show_status("Could not record runner ownership: " + QString::fromStdString(persisted.ToString()), true);
          cancelling = true;
          stop_calibration_process();
        }
      }
    });
    QObject::connect(calibration_process.get(), &QProcess::readyReadStandardOutput, dialog, [this, generation]() {
      if (generation == process_generation)
        append_output(calibration_process.get());
    });
    QObject::connect(
        calibration_process.get(),
        qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
        dialog,
        [this, row = candidate.row, generation](int exit_code, QProcess::ExitStatus exit_status) {
          finish_candidate(row, generation, exit_code, exit_status);
        });
    QObject::connect(
        calibration_process.get(),
        &QProcess::errorOccurred,
        dialog,
        [this, row = candidate.row, generation](QProcess::ProcessError error) {
          if (error == QProcess::FailedToStart && generation == process_generation)
            finish_candidate(row, generation, -1, QProcess::CrashExit, calibration_process->errorString());
        });
    const auto intended = persist_calibration_process();
    if (!intended.ok()) {
      candidate.failure = "Could not save runner ownership: " + QString::fromStdString(intended.ToString());
      candidate.selection_reuse_blocked = true;
      cancelling = true;
      table->item(candidate.row, 5)->setText(candidate.failure);
      calibration_process.reset();
      calibration_process_token.clear();
      launch_next_candidate();
      return;
    }
    const auto supervised = hm::ui::PrepareSupervisedProcess(
        *calibration_process,
        game_directory.toStdString(),
        local_operation_token.toStdString(),
        shutdown_timeout_ms,
        operation_poll->interval(),
        true,
        source->workspace->game_directory);
    if (!supervised.ok()) {
      finish_candidate(
          candidate.row, generation, -1, QProcess::CrashExit, QString::fromStdString(supervised.ToString()));
      return;
    }
    calibration_process->start();
    update_controls();
  }

  static bool same_settings(const StitchingExperimentSettings& left, const StitchingExperimentSettings& right) {
    return left.player_scan_playback_start == right.player_scan_playback_start &&
        left.control_points == right.control_points && left.frame_count == right.frame_count &&
        hm::stitch_frame_time_to_nanoseconds(left.stitch_frame_time) ==
        hm::stitch_frame_time_to_nanoseconds(right.stitch_frame_time) &&
        left.rink_rotation_degrees == right.rink_rotation_degrees &&
        left.control_point_selection.value_or("legacy") == right.control_point_selection.value_or("legacy") &&
        left.control_point_resolution == right.control_point_resolution &&
        left.control_point_filtering == right.control_point_filtering &&
        left.control_point_matcher == right.control_point_matcher &&
        left.manual_control_points == right.manual_control_points && left.camera == right.camera &&
        (!left.camera || left.camera->same_automation(*right.camera));
  }

  void update_feature_size(const QString& size) {
    const auto matcher =
        hm::stitching::ParseControlPointMatcher(control_point_matcher->currentData().toString().toStdString());
    if (!matcher.ok())
      return;
    control_point_resolution->clear();
    feature_size_selectable = *matcher == hm::stitching::ControlPointMatcher::kSuperPointLightGlue;
    if (feature_size_selectable) {
      control_point_resolution->addItem("Native (full size)", "native");
      control_point_resolution->addItem("1K (1024 px long edge)", "1k");
      control_point_resolution->addItem("2K (2048 × 1152)", "2k");
      control_point_resolution->setCurrentIndex(control_point_resolution->findData(size));
      control_point_resolution->setToolTip(
          "SuperPoint + LightGlue input size. Native uses the original pixels; 1K uses a 1024-pixel long edge; "
          "2K fits each image into 2048 × 1152. Resizing preserves aspect ratio. "
          "Each added candidate keeps this choice independently of later changes.");
    } else {
      const QString fixed = fixed_feature_size(*matcher);
      control_point_resolution->addItem(fixed, size);
      control_point_resolution->setToolTip("This matcher uses a fixed processing size: " + fixed + ".");
    }
  }

  hm::stitching::ControlPointMatcher candidate_matcher(const Candidate& candidate) const {
    if (candidate.settings.control_point_matcher) {
      const auto matcher = hm::stitching::ParseControlPointMatcher(*candidate.settings.control_point_matcher);
      if (!matcher.ok())
        throw std::runtime_error(matcher.status().ToString());
      return *matcher;
    }
    YAML::Node effective = YAML::Clone(feature_defaults);
    if (candidate.workspace) {
      const auto config =
          hm::stitching::load_game_config_file(candidate.workspace->game_directory / "_hockeymon/config.yaml");
      if (!config.ok() || !config->has_value())
        throw std::runtime_error("Candidate configuration is unavailable");
      overlay_feature_settings(effective, **config);
    }
    return feature_matcher(effective);
  }

  QString candidate_matcher_label(const Candidate& candidate) const {
    try {
      const QString name = hm::stitching::ControlPointMatcherName(candidate_matcher(candidate));
      QString label = control_point_matcher->itemText(control_point_matcher->findData(name));
      if (candidate.settings.control_point_filtering && !candidate.settings.manual_control_points) {
        const auto filtering = *candidate.settings.control_point_filtering;
        if (!filtering.epipolar_ransac && !filtering.homography_consistency)
          label += " (filters off)";
        else if (!filtering.epipolar_ransac)
          label += " (RANSAC off)";
        else if (!filtering.homography_consistency)
          label += " (homography off)";
      }
      return label;
    } catch (const std::exception&) {
      return "Unavailable";
    }
  }

  QString candidate_image_size(const Candidate& candidate) const {
    try {
      const QString fixed = fixed_feature_size(candidate_matcher(candidate));
      if (!fixed.isEmpty())
        return fixed;
      if (!candidate.settings.control_point_resolution)
        return "Inherited";
      const auto& resolution = *candidate.settings.control_point_resolution;
      return resolution == "native" ? "Native" : QString::fromStdString(resolution).toUpper();
    } catch (const std::exception&) {
      return "Unavailable";
    }
  }

  void set_candidate_row(Candidate candidate) {
    const bool append = candidate.row < 0;
    const int row = append ? table->rowCount() : candidate.row;
    if (append) {
      candidate.row = row;
      table->insertRow(row);
    }
    const StitchingExperimentSettings& settings = candidate.settings;
    const QString rotation = settings.rink_rotation_degrees ? QString("%1 / %2")
                                                                  .arg((*settings.rink_rotation_degrees)[1], 0, 'g', 6)
                                                                  .arg((*settings.rink_rotation_degrees)[2], 0, 'g', 6)
                                                            : "Saved setting";
    const QStringList columns = {
        candidate.main_calibration           ? QString("Main calibration")
            : settings.manual_control_points ? QString("Manual %1").arg(candidate.sequence)
            : candidate.has_selected_frames || candidate.selection_owner_sequence != 0 ||
                !candidate.saved_selection_fingerprint.empty()
            ? QString("Players %1").arg(candidate.sequence)
            : QString(candidate.requires_ice_mask ? "Baseline %1" : "Candidate %1").arg(candidate.sequence),
        settings.manual_control_points ? QString("Edited") : QString::number(settings.control_points),
        QString::number(settings.frame_count),
        QString::fromStdString(settings.stitch_frame_time),
        rotation,
        candidate.queued                   ? "Queued"
            : candidate.complete           ? "Ready"
            : !candidate.failure.isEmpty() ? candidate.failure
                                           : "Saved frame set",
        frame_selection_policy(candidate).first,
        candidate_image_size(candidate),
        candidate_matcher_label(candidate),
        settings.camera
            ? (settings.camera->input_cameras.empty() ? QString::fromStdString(settings.camera->input_lens.projection)
                                                      : QString("Per-camera"))
            : QString("Saved setting"),
        settings.manual_control_points                                                  ? "Manual"
            : settings.control_point_selection.value_or("legacy") == "quality-coverage" ? "Quality + coverage"
                                                                                        : "Legacy",
    };
    for (int column = 0; column < columns.size(); ++column) {
      auto* item = new QTableWidgetItem(columns[column]);
      item->setFlags(item->flags() & ~Qt::ItemIsEditable);
      table->setItem(row, column, item);
    }
    if (settings.camera) {
      const auto describe = [](const hm::stitching::StitchCameraSelection& camera) {
        const auto& lens = camera.input_lens;
        return QString(
                   "Camera horizontal FOV: %1°\nCalibration: %2\nDistortion a/b/c: %3 / %4 / %5\n"
                   "Center offset X/Y: %6% / %7%\nProjection: %8")
            .arg(camera.horizontal_fov, 0, 'g', 12)
            .arg(QString::fromStdString(lens.optimization))
            .arg(lens.distortion[0], 0, 'g', 12)
            .arg(lens.distortion[1], 0, 'g', 12)
            .arg(lens.distortion[2], 0, 'g', 12)
            .arg(lens.center_offset[0] * 100, 0, 'g', 12)
            .arg(lens.center_offset[1] * 100, 0, 'g', 12)
            .arg(QString::fromStdString(lens.projection));
      };
      QStringList descriptions;
      for (const auto& [source, values] : settings.camera->input_cameras)
        descriptions << QString::fromStdString(source) + "\n" + describe(settings.camera->for_source(source));
      table->item(row, 9)->setToolTip(descriptions.empty() ? describe(*settings.camera) : descriptions.join("\n\n"));
    }
    table->item(row, 6)->setToolTip(frame_selection_policy(candidate).second);
    table->item(row, 5)->setToolTip(candidate.failure);
    if (settings.manual_control_points)
      table->item(row, 1)->setToolTip(
          "Uses every saved manual match across all pairs; the automatic per-pair cap does not apply.");
    if (append)
      candidates.push_back(std::move(candidate));
    else
      candidates[row] = std::move(candidate);
  }

  void finish_queue_planning() {
    release_local_operation();
    update_controls();
  }

  std::optional<StitchingExperimentCatalog> claim_current_queue() {
    // The idle Main still can hold the game's admission lock during its metadata read.
    still_preview->setSource({});
    if (!claim_local_operation()) {
      update_controls();
      return std::nullopt;
    }
    if (store_directory_missing()) {
      auto reopened = OpenStitchingExperimentStore(game_directory.toStdString());
      if (!reopened.ok()) {
        show_status(QString::fromStdString(reopened.status().ToString()), true);
        finish_queue_planning();
        return std::nullopt;
      }
      store = *reopened;
      session.reset();
    }
    auto catalog = LoadStitchingExperimentStore(*store);
    if (!catalog.ok()) {
      show_status(QString::fromStdString(catalog.status().ToString()), true);
      finish_queue_planning();
      return std::nullopt;
    }
    sync_catalog_rows(*catalog);
    return std::move(*catalog);
  }

  void add_candidates_to_batch() {
    if (batch_active || preparation_worker || promotion_worker || closing)
      return;
    if (!feature_settings_error.isEmpty()) {
      show_status(feature_settings_error, true);
      return;
    }
    if (!store) {
      show_status(store_error.isEmpty() ? "The persistent experiment cache is unavailable." : store_error, true);
      return;
    }
    QString error;
    auto points = parse_positive_list(
        control_points->text(), hm::stitching::kMinimumCalibrationControlPoints, 5000, "Control-point counts", &error);
    auto frames = parse_positive_list(frame_counts->text(), 1, 16, "Frame counts", &error);
    auto starts = parse_time_list(start_frames->text(), &error);
    std::optional<std::vector<std::array<double, 3>>> rink_rotations;
    if (!shared_rotation->isChecked())
      rink_rotations = parse_rotations(rotations->text(), &error);
    if (!points || !frames || !starts || (!shared_rotation->isChecked() && !rink_rotations)) {
      show_status(error, true);
      return;
    }
    QFile source_config(QDir(game_directory).filePath("_hockeymon/config.yaml"));
    constexpr qint64 kMaximumConfigBytes = 4 * 1024 * 1024;
    if (!source_config.open(QIODevice::ReadOnly)) {
      show_status("Could not read the source game configuration: " + source_config.errorString(), true);
      return;
    }
    const QByteArray config_bytes = source_config.read(kMaximumConfigBytes + 1);
    if (source_config.error() != QFileDevice::NoError || config_bytes.size() > kMaximumConfigBytes) {
      show_status("Could not read the source game configuration within the 4 MiB limit.", true);
      return;
    }
    const QByteArray config_revision = QCryptographicHash::hash(config_bytes, QCryptographicHash::Sha256);
    auto catalog = claim_current_queue();
    if (!catalog)
      return;
    const auto finish_planning = qScopeGuard([this] { finish_queue_planning(); });
    const QString mode = control_point_selection->currentData().toString();
    const QStringList selections = mode == "both" ? QStringList{"quality-coverage", "legacy"} : QStringList{mode};
    const size_t rotation_count = shared_rotation->isChecked() ? 1 : rink_rotations->size();
    std::vector<Candidate> additions;
    const auto append_addition = [&](Candidate candidate) {
      candidate.requested_config_revision = config_revision;
      candidate.source_config_revision = config_revision;
      additions.push_back(std::move(candidate));
    };
    std::set<int> required_baselines;
    int sequence = next_candidate_sequence;
    const auto find = [&](const auto& matches) -> const Candidate* {
      const auto existing = std::find_if(candidates.begin(), candidates.end(), matches);
      if (existing != candidates.end())
        return &*existing;
      const auto pending = std::find_if(additions.begin(), additions.end(), matches);
      return pending == additions.end() ? nullptr : &*pending;
    };
    for (int point_count : *points) {
      for (int frame_count : *frames) {
        for (const QString& start : *starts) {
          for (size_t rotation_index = 0; rotation_index < rotation_count; ++rotation_index) {
            for (const QString& match_selection : selections) {
              StitchingExperimentSettings settings{
                  .control_points = point_count,
                  .frame_count = frame_count,
                  .stitch_frame_time = start.toStdString(),
                  .rink_rotation_degrees = shared_rotation->isChecked()
                      ? std::nullopt
                      : std::optional<std::array<double, 3>>(rink_rotations->at(rotation_index)),
                  .control_point_resolution = control_point_resolution->currentData().toString().toStdString(),
                  .control_point_matcher = control_point_matcher->currentData().toString().toStdString(),
                  .camera = camera_settings,
                  .control_point_filtering =
                      hm::stitching::ControlPointFiltering{
                          epipolar_ransac->isChecked(), homography_consistency->isChecked()},
              };
              settings.control_point_selection = match_selection.toStdString();
              settings.player_scan_playback_start = initial_settings.player_scan_playback_start;
              if (hm::stitch_frame_time_to_nanoseconds(settings.stitch_frame_time) == 0)
                settings.stitch_frame_time = *settings.player_scan_playback_start;
              settings.camera->input_lens = input_lens->lens();
              const auto exact_fov = camera_horizontal_fov->property("exactLensFov");
              settings.camera->horizontal_fov =
                  exact_fov.isValid() ? exact_fov.toDouble() : camera_horizontal_fov->value();
              const auto exact_vertical = camera_vertical_fov->property("exactLensFov");
              settings.camera->vertical_fov =
                  exact_vertical.isValid() ? exact_vertical.toDouble() : camera_vertical_fov->value();
              settings.camera->auto_fov = camera_auto_fov->isChecked();
              settings.camera->auto_lens = input_lens->automatic();
              auto saved = ReusableStitchingExperimentSelectionFingerprint(game_directory.toStdString(), settings);
              if (!saved.ok()) {
                show_status(QString::fromStdString(saved.status().ToString()), true);
                return;
              }
              const auto cached = catalog->selected_by_count.find(frame_count);
              const auto retained = catalog->retained_by_count.find(frame_count);
              const std::string owner_key = cached != catalog->selected_by_count.end() ? cached->second
                  : retained != catalog->retained_by_count.end()                       ? retained->second
                                                                                       : std::string();
              const Candidate* owner = find([&](const Candidate& item) {
                if (item.main_calibration || item.settings.frame_count != frame_count)
                  return false;
                if (!owner_key.empty())
                  return item.stored && catalog_key(*item.stored) == owner_key;
                return item.selection_owner_sequence == item.sequence && item.saved_selection_fingerprint.empty() &&
                    !item.has_selected_frames && (item.queued || item.selection_reuse_blocked);
              });
              if (saved->empty() && !owner_key.empty() && !owner) {
                show_status("The saved frame owner for this count is missing from the experiment catalog.", true);
                return;
              }
              if (saved->empty() && owner && owner->selection_reuse_blocked) {
                show_status("This frame count is unavailable: " + owner->failure, true);
                return;
              }
              if (saved->empty() && owner && !owner->has_selected_frames &&
                  (owner->source_config_revision.isEmpty() || owner->source_config_revision != config_revision)) {
                show_status(
                    "The queued player selection has different or unverified source settings. "
                    "Run or remove its saved batch before adding candidates.",
                    true);
                return;
              }
              const Candidate* same_count = owner ? owner : find([&](const Candidate& item) {
                return item.settings.frame_count == frame_count && !item.main_calibration && item.queued;
              });
              if (saved->empty() && same_count &&
                  hm::stitch_frame_time_to_nanoseconds(same_count->settings.stitch_frame_time) !=
                      hm::stitch_frame_time_to_nanoseconds(settings.stitch_frame_time)) {
                show_status(
                    "Candidates with the same frame count share one frame set and reference time. "
                    "Restore that reference or choose a different frame count.",
                    true);
                return;
              }
              const bool selected = !saved->empty() || owner || (prefer_player_frames->isChecked() && frame_count > 1);
              const Candidate* duplicate = find([&](const Candidate& item) {
                const bool item_selected = item.has_selected_frames || item.selection_owner_sequence != 0 ||
                    !item.saved_selection_fingerprint.empty();
                return !item.main_calibration && (item.queued || item.complete || item.has_selected_frames) &&
                    item.requested_config_revision == config_revision && same_settings(item.settings, settings) &&
                    item_selected == selected;
              });
              if (duplicate)
                continue;
              if (!saved->empty()) {
                append_addition(
                    Candidate{.settings = settings, .sequence = ++sequence, .saved_selection_fingerprint = *saved});
              } else if (owner) {
                const int baseline_sequence = owner->baseline_sequence;
                const int owner_sequence = owner->sequence;
                const int duration = owner->scan_duration_seconds;
                if (owner->queued && !owner->has_selected_frames)
                  required_baselines.insert(baseline_sequence);
                append_addition(
                    Candidate{
                        .settings = settings,
                        .sequence = ++sequence,
                        .baseline_sequence = baseline_sequence,
                        .selection_owner_sequence = owner_sequence,
                        .scan_duration_seconds = duration});
              } else if (selected) {
                const Candidate* baseline = find([&](const Candidate& item) {
                  return !item.main_calibration && (item.queued || (item.complete && item.requires_ice_mask)) &&
                      item.settings.frame_count == frame_count && item.selection_owner_sequence == 0 &&
                      item.saved_selection_fingerprint.empty() && !item.source_config_revision.isEmpty() &&
                      item.source_config_revision == config_revision && item.settings.camera == settings.camera &&
                      hm::stitch_frame_time_to_nanoseconds(item.settings.stitch_frame_time) ==
                      hm::stitch_frame_time_to_nanoseconds(settings.stitch_frame_time);
                });
                const int baseline_sequence = baseline ? baseline->sequence : ++sequence;
                if (!baseline)
                  append_addition(Candidate{.settings = settings, .sequence = baseline_sequence});
                required_baselines.insert(baseline_sequence);
                const int owner_sequence = ++sequence;
                append_addition(
                    Candidate{
                        .settings = settings,
                        .sequence = owner_sequence,
                        .baseline_sequence = baseline_sequence,
                        .selection_owner_sequence = owner_sequence,
                        .scan_duration_seconds = scan_duration->value()});
              } else {
                append_addition(Candidate{.settings = settings, .sequence = ++sequence});
              }
              if (std::count_if(
                      candidates.begin(), candidates.end(), [](const Candidate& item) { return item.queued; }) +
                      additions.size() >
                  64) {
                show_status(
                    "Adding these options, including their baselines, would exceed the 64-candidate batch limit.",
                    true);
                return;
              }
            }
        }
      }
    }
    }
    if (additions.empty()) {
      show_status("Every combination from these options is already in the batch.");
      return;
    }
    if (!ensure_session())
      return;
    const int first_new_row = static_cast<int>(candidates.size());
    for (Candidate& baseline : candidates) {
      if (required_baselines.count(baseline.sequence)) {
        baseline.requires_ice_mask = true;
        table->item(baseline.row, 0)->setText(QString("Baseline %1").arg(baseline.sequence));
        if (baseline.stored) {
          const auto saved = persist_candidate(baseline, baseline.stored->state);
          if (!saved.ok()) {
            show_status(QString::fromStdString(saved.ToString()), true);
            return;
          }
        }
      }
    }
    next_candidate_sequence = sequence;
    for (Candidate& candidate : additions) {
      candidate.requires_ice_mask = required_baselines.count(candidate.sequence) != 0;
      set_candidate_row(std::move(candidate));
    }
    table->selectRow(table->rowCount() - 1);
    show_status(QString("Added %1 candidate%2. The batch now contains %3; add more options or start it.")
                    .arg(additions.size())
                    .arg(additions.size() == 1 ? "" : "s")
                    .arg(candidates.size()));
    prepare_queued_candidates(first_new_row);
  }

  void remove_selected_from_batch() {
    const int row = table->currentRow();
    if (batch_active || (workflow && workflow->active()) || preparation_worker || promotion_worker || preview_process ||
        pending_group_shutdowns || closing || !store || row < 0 || row >= static_cast<int>(candidates.size()) ||
        !removable_candidate(candidates[row]))
      return;
    // Follow dependencies transitively, including rows added in later sessions.
    std::set<int> sequences{candidates[row].sequence};
    std::set<std::string> dependencies;
    if (candidates[row].stored)
      dependencies.insert(catalog_key(*candidates[row].stored));
    size_t previous_size;
    do {
      previous_size = sequences.size();
      for (const Candidate& candidate : candidates) {
        // A saved sibling can become the count's current frame provider.
        // Removal follows its original parents across all retained sessions.
        const bool dependent = candidate.stored
            ? dependencies.count(candidate.stored->baseline_workspace_key) ||
                dependencies.count(candidate.stored->selection_owner_workspace_key)
            : sequences.count(candidate.baseline_sequence) || sequences.count(candidate.selection_owner_sequence);
        if (dependent && sequences.insert(candidate.sequence).second && candidate.stored)
          dependencies.insert(catalog_key(*candidate.stored));
      }
    } while (previous_size != sequences.size());
    std::vector<std::string> removed_keys;
    bool removes_completed = false;
    bool retains_workflow_history = false;
    for (const Candidate& candidate : candidates) {
      if (sequences.count(candidate.sequence)) {
        if (!removable_candidate(candidate)) {
          show_status(
              "This experiment has dependents that cannot be removed. Stop their runners before trying again.", true);
          return;
        }
        removes_completed |= candidate.complete || (candidate.stored && candidate.stored->state == "complete");
        retains_workflow_history |= candidate.stored && !candidate.stored->workflow_id.empty();
        // Preparation can fail before a workspace is published. Such rows have
        // no retained files; remove them from the table alongside durable rows.
        if (!candidate.workspace)
          continue;
        if (!candidate.stored) {
          show_status(
              "This attempt's files were not cataloged. Use Discard experiments to remove its retained files.", true);
          return;
        }
        removed_keys.push_back(catalog_key(*candidate.stored));
      }
    }
    if (removes_completed) {
      const auto dependents = sequences.size() - 1;
      QMessageBox prompt(
          QMessageBox::Warning,
          "Remove stitching experiments",
          dependents == 0 ? "Remove the selected experiment and its saved results?"
                          : QString("Remove the selected experiment and %1 dependent experiment%2?")
                                .arg(dependents)
                                .arg(dependents == 1 ? "" : "s"),
          QMessageBox::NoButton,
          dialog);
      prompt.setObjectName("stitchExperimentRemoveGuard");
      prompt.setInformativeText(
          retains_workflow_history
              ? "The selected catalog rows and local session files will be deleted. Retained workflow attempts, artifacts and logs remain in workflow history because other stages may reference them. The main calibration is preserved."
              : "Their private calibration files, saved frames, and logs will be deleted. The main game's calibration and unrelated experiments are preserved. This deletion cannot be undone.");
      auto* remove = prompt.addButton("Remove experiments", QMessageBox::DestructiveRole);
      auto* keep = prompt.addButton("Cancel", QMessageBox::RejectRole);
      remove->setObjectName("stitchExperimentRemoveConfirm");
      remove->setIcon(action_icon(ActionIcon::Remove));
      keep->setIcon(action_icon(ActionIcon::Cancel));
      prompt.setDefaultButton(keep);
      prompt.setEscapeButton(keep);
      prompt.exec();
      if (prompt.clickedButton() != remove)
        return;
    }
    if (!claim_local_operation())
      return;
    for (Candidate& candidate : candidates) {
      if (!sequences.count(candidate.sequence) || !candidate.workspace || !candidate.stored)
        continue;
      const auto released = release_reservation(candidate);
      if (!released.ok()) {
        show_status(QString::fromStdString(released.ToString()), true);
        return;
      }
    }
    const auto removed =
        removed_keys.empty() ? absl::OkStatus() : RemoveStitchingExperiments(*store, removed_keys, removes_completed);
    if (!removed.ok()) {
      candidates.clear();
      table->setRowCount(0);
      next_candidate_sequence = 0;
      restore_persistent_store(initial_settings);
      show_status(QString::fromStdString(removed.ToString()), true);
      update_controls();
      return;
    }
    // Removing a baseline also removes every dependent automatic candidate;
    // stable sequence identities keep other dependencies intact as rows shift.
    for (int index = static_cast<int>(candidates.size()) - 1; index >= 0; --index) {
      if (sequences.count(candidates[index].sequence)) {
        candidates.erase(candidates.begin() + index);
        table->removeRow(index);
      }
    }
    for (int index = 0; index < static_cast<int>(candidates.size()); ++index) {
      Candidate& candidate = candidates[index];
      candidate.row = index;
      if (candidate.baseline_sequence == 0 && candidate.queued) {
        candidate.requires_ice_mask = std::any_of(candidates.begin(), candidates.end(), [&](const Candidate& item) {
          return item.baseline_sequence == candidate.sequence;
        });
        const auto saved = persist_candidate(candidate, "queued");
        if (!saved.ok())
          show_status(QString::fromStdString(saved.ToString()), true);
        table->item(index, 0)->setText(QString(
                                           !candidate.saved_selection_fingerprint.empty() ? "Players %1"
                                               : candidate.requires_ice_mask              ? "Baseline %1"
                                                                                          : "Candidate %1")
                                           .arg(candidate.sequence));
      }
    }
    if (!store_error.isEmpty() &&
        std::none_of(
            candidates.begin(),
            candidates.end(),
            [](const Candidate& item) { return !item.main_calibration && !item.stored && !item.failure.isEmpty(); }) &&
        LoadStitchingExperimentStore(*store).ok())
      store_error.clear();
    if (!candidates.empty()) {
      table->selectRow(std::min(row, static_cast<int>(candidates.size()) - 1));
      show_status(QString("Removed the candidate. %1 remain in the batch.").arg(candidates.size()));
    } else {
      session.reset();
      next_candidate_sequence = 0;
      show_status("Removed the last candidate and its private files. The main calibration is unchanged.");
    }
    update_controls();
  }

  void clear_candidate_batch() {
    if (!store || batch_active || (workflow && workflow->active()) || preparation_worker || promotion_worker ||
        preview_process || pending_group_shutdowns)
      return;
    QMessageBox prompt(
        QMessageBox::Warning,
        "Discard stitching experiments",
        "Delete all experiment rows, frame caches, candidate configurations, previews, and runner logs for this game?",
        QMessageBox::NoButton,
        dialog);
    prompt.setObjectName("stitchExperimentDiscardGuard");
    const bool retains_workflow_history = std::any_of(candidates.begin(), candidates.end(), [](const Candidate& row) {
      return row.stored && !row.stored->workflow_id.empty();
    });
    QString preserved = retains_workflow_history
        ? "The main calibration and retained workflow attempts, artifacts and logs are preserved. This removes the experiment catalog and local session files; workflow history remains managed separately."
        : "The main game's promoted calibration and its saved frame bundle are preserved. This deletion cannot be undone.";
    // "All" above is the history this dialog shows. What was kept aside is not in it.
    if (!kept_histories.isEmpty())
      preserved += kept_histories.size() == 1
          ? " The earlier history kept beside the cache location is not deleted either."
          : " The earlier histories kept beside the cache location are not deleted either.";
    prompt.setInformativeText(preserved);
    auto* discard = prompt.addButton("Discard experiments and cache", QMessageBox::DestructiveRole);
    auto* keep = prompt.addButton("Cancel", QMessageBox::RejectRole);
    discard->setIcon(action_icon(ActionIcon::Delete));
    keep->setIcon(action_icon(ActionIcon::Cancel));
    discard->setObjectName("stitchExperimentDiscardConfirm");
    prompt.setDefaultButton(keep);
    prompt.setEscapeButton(keep);
    prompt.exec();
    if (prompt.clickedButton() != discard)
      return;
    if (!claim_local_operation())
      return;
    const auto persistent = *store;
    auto result = std::make_shared<absl::Status>();
    QThread* worker =
        QThread::create([persistent, result]() { *result = DiscardStitchingExperimentStore(persistent); });
    preparation_worker = worker;
    QObject::connect(worker, &QThread::finished, dialog, [this, worker, result]() {
      if (preparation_worker != worker)
        return;
      preparation_worker = nullptr;
      if (!result->ok()) {
        show_status("Could not discard experiments: " + QString::fromStdString(result->ToString()), true);
      } else {
        candidates.clear();
        table->setRowCount(0);
        session.reset();
        store.reset();
        store_error.clear();
        session_retained = false;
        next_candidate_sequence = 0;
        running_candidate = -1;
        batch_started = false;
        results_applied = false;
        restore_persistent_store(initial_settings);
        show_status(
            kept_histories.isEmpty()
                ? "Experiment history and caches deleted. The main calibration is preserved."
                : "Experiment history and caches deleted. The main calibration is preserved, and so are the kept "
                  "histories listed with the cache location.");
      }
      update_controls();
      maybe_finish_close();
    });
    QObject::connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    show_status("Discarding experiment history and caches…");
    worker->start();
    update_controls();
  }

  void start_candidate_batch(const QString& only_key = {}, bool local_only = false, bool open_editor = false) {
    if (!store || batch_active || preparation_worker || (workflow && workflow->active()))
      return;
    if (!claim_current_queue())
      return;
    const auto finish_planning = qScopeGuard([this] { finish_queue_planning(); });
    // The chapter confirmation runs a nested event loop. Hold admission until
    // its answer is applied to the same rows the operator saw.
    const QSignalBlocker hold_admission(operation_poll);
    int only_row = -1;
    if (!only_key.isEmpty()) {
      only_row = row_for_key(only_key);
      if (only_row < 0) {
        show_status("The selected candidate was removed before it could start.", true);
        return;
      }
    }
    const auto runnable = [&](const Candidate& candidate) {
      return (only_row < 0 || candidate.row == only_row) && (candidate.queued || retryable_candidate(candidate));
    };
    if (std::none_of(candidates.begin(), candidates.end(), runnable)) {
      show_status("No unfinished candidates to start.");
      return;
    }
    if (!ensure_session())
      return;
    QStringList warnings;
    for (const auto& candidate : candidates) {
      if (!runnable(candidate) || !candidate.workspace)
        continue;
      const auto warning = CameraChapterWarning(candidate.workspace->game_directory);
      if (!warning.isEmpty() && !warnings.contains(warning))
        warnings.push_back(warning);
    }
    if (!ConfirmCameraChapterWarning(dialog, warnings.join("\n")))
      return;
    for (auto& candidate : candidates) {
      if (!retryable_candidate(candidate) || !candidate.stored->workflow_id.empty() ||
          (only_row >= 0 && candidate.row != only_row))
        continue;
      candidate.queued = true;
      candidate.failure.clear();
      candidate.phase = CandidatePhase::kCalibration;
      if (!candidate.has_selected_frames && candidate.baseline_sequence != 0 &&
          candidate.stored->selection_owner_workspace_key == catalog_key(*candidate.stored))
        candidate.selection_owner_sequence = candidate.sequence;
      const auto saved = persist_candidate(candidate, "queued");
      if (!saved.ok()) {
        candidate.queued = false;
        show_status(QString::fromStdString(saved.ToString()), true);
        return;
      }
      table->item(candidate.row, 5)->setText("Queued");
    }
    const bool retained_workflows = std::any_of(candidates.begin(), candidates.end(), [](const auto& candidate) {
      return retryable_candidate(candidate) && !candidate.stored->workflow_id.empty();
    });
    if (!local_only && only_row < 0 && workflow && (workflow->selected() || retained_workflows)) {
      local_after_workflows = !workflow->selected() &&
          std::any_of(candidates.begin(), candidates.end(), [](const auto& candidate) { return candidate.queued; });
      submit_workflow(false);
      return;
    }
    std::set<int> reserved_counts;
    for (Candidate& owner : candidates) {
      if (!owner.queued || (only_row >= 0 && owner.row != only_row) ||
          owner.selection_owner_sequence != owner.sequence || owner.has_selected_frames)
        continue;
      // A retained failed scan and newly added options can have separate
      // immutable owners for the same count. Reserve the first; later owners
      // acquire it when reached, reusing frames if the earlier scan succeeds.
      if (!reserved_counts.insert(owner.settings.frame_count).second)
        continue;
      if (owner.reservation_token.isEmpty())
        owner.reservation_token = QUuid::createUuid().toString(QUuid::WithoutBraces);
      auto saved = persist_candidate(owner, "queued");
      if (!saved.ok()) {
        show_status(QString::fromStdString(saved.ToString()), true);
        return;
      }
      const auto reserved = ReserveStitchingExperimentFrameCount(
          *store,
          owner.settings.frame_count,
          hm::stitch_frame_time_to_nanoseconds(owner.settings.stitch_frame_time),
          *owner.workspace,
          owner.reservation_token.toStdString());
      if (reserved.ok() && reserved->has_value()) {
        // Selection may have finished since these options were added. The
        // per-candidate preparation below verifies and copies those frames.
        (void)release_reservation(owner);
        continue;
      }
      if (!reserved.ok()) {
        for (Candidate& pending : candidates)
          if (pending.queued && !pending.reservation_token.isEmpty())
            (void)release_reservation(pending);
        show_status(QString::fromStdString(reserved.status().ToString()), true);
        return;
      }
    }
    batch_started = true;
    session->setAutoRemove(false);
    batch_active = true;
    select_attached_workflow = false;
    view_tabs->setCurrentIndex(1);
    running_candidate = -1;
    batch_only_row = only_row;
    open_editor_after_candidate = open_editor ? only_key : QString();
    cancelling = false;
    progress->setRange(0, static_cast<int>(candidates.size()));
    progress->setFormat("%p%");
    progress->setValue(0);
    show_status(QString("Starting %1 queued calibration candidates…").arg(candidates.size()));
    update_controls();
    launch_next_candidate();
  }

  absl::Status persist_preview_process(bool stopped = false) {
    if (preview_candidate_row < 0 || !store)
      return absl::FailedPreconditionError("The preview candidate is unavailable");
    Candidate& candidate = candidates[preview_candidate_row];
    // A preview owns a previously completed calibration. Persist its process
    // separately so an interrupted cleanup cannot turn that solve into a failure.
    auto saved = candidate_record(candidate, "complete");
    if (!saved.workflow_id.empty()) {
      if (stopped && candidate.selection_reuse_blocked)
        return absl::FailedPreconditionError("Preview shutdown remains unconfirmed; retaining its local ownership");
      const auto persisted = RecordStitchingExperimentPreview(
          *store,
          saved,
          stopped ? saved.process_session_id : preview_process_group,
          stopped ? saved.process_token : preview_process_token.toStdString(),
          stopped);
      if (persisted.ok())
        candidate.stored = std::move(saved);
      return persisted;
    }
    if (stopped && !candidate.selection_reuse_blocked) {
      saved.process_session_id = 0;
      saved.process_token.clear();
    } else if (!stopped) {
      saved.process_session_id = preview_process_group;
      saved.process_token = preview_process_token.toStdString();
    }
    const auto persisted = SaveStitchingExperiment(*store, saved);
    if (persisted.ok())
      candidate.stored = std::move(saved);
    return persisted;
  }

  void default_passage_start() {
    const QTime zero(0, 0);
    if (preview_start->time() != zero)
      return;
    auto first = parse_time(start_frames->text().section(',', 0, 0, QString::SectionSkipEmpty));
    if (first == zero)
      first = parse_time(QString::fromStdString(*initial_settings.player_scan_playback_start));
    if (first)
      preview_start->setTime(*first);
  }

  // A nonnegative validated_row replays one exact row whose artifacts this
  // dialog already checked. Every other entry re-reads the selection and
  // validates it: double-clicking a ready row lands here directly, and the
  // table stays live, so the selection can move under an asynchronous retry.
  void start_preview(bool) = delete;
  void start_preview(int validated_row = -1) {
    const bool validated = validated_row >= 0;
    // Unconfirmed cleanup is left to claim_local_operation(), which explains
    // itself; nothing visible changes until the attempt gets that far.
    if (!validated && !can_preview_selected(/*cleanup_unconfirmed=*/false))
      return;
    if (!blend_settings_error.isEmpty()) {
      show_status(blend_settings_error, true);
      return;
    }
    if (!hm::stitching::ParseBlendMode(selected_blend_mode().toStdString()).ok()) {
      show_status("Choose a supported seam blend before previewing this candidate.", true);
      return;
    }
    if (preview_process && preview_process->state() != QProcess::NotRunning)
      return;
    const int row = validated ? validated_row : table->currentRow();
    if (row < 0 || row >= static_cast<int>(candidates.size()) || !candidates[row].complete ||
        candidates[row].main_calibration || preparation_worker)
      return;
    if (!claim_local_operation())
      return;
    still_preview->setSource({});
    view_tabs->setCurrentIndex(0);
    if (!validated) {
      const auto workspace = *candidates[row].workspace;
      const std::string expected =
          candidates[row].stored ? candidates[row].stored->artifact_generation_id : std::string();
      auto result = std::make_shared<absl::Status>();
      QThread* worker = QThread::create([workspace, expected, result]() {
        auto lock = hm::stitching::HuginProject::RecoverAndLock(workspace.game_directory);
        if (!lock.ok()) {
          *result = lock.status();
          return;
        }
        auto generation = hm::stitching::HuginProject::GenerationId(workspace.game_directory, **lock);
        if (!generation.ok())
          *result = generation.status();
        else if (!expected.empty() && *generation != expected)
          *result = absl::AbortedError("The saved candidate artifact generation changed");
      });
      preparation_worker = worker;
      QObject::connect(worker, &QThread::finished, dialog, [this, worker, result, row]() {
        if (preparation_worker != worker)
          return;
        preparation_worker = nullptr;
        if (!result->ok()) {
          candidates[row].complete = false;
          candidates[row].failure = QString::fromStdString(result->ToString());
          table->item(row, 5)->setText(candidates[row].failure);
          show_status(candidates[row].failure, true);
        } else if (!closing)
          start_preview(row);
        update_controls();
        maybe_finish_close();
      });
      QObject::connect(worker, &QThread::finished, worker, &QObject::deleteLater);
      show_status("Validating saved calibration artifacts before preview…");
      worker->start();
      update_controls();
      return;
    }
    stopping_preview = false;
    preview_completion_pending = false;
    preview_replay_pending = false;
    preview_candidate_row = row;
    Candidate& candidate = candidates[row];
    preview_process = std::make_unique<QProcess>();
    preview_process_group = 0;
    preview_process_token = QUuid::createUuid().toString(QUuid::WithoutBraces);
    preview_process->setProcessChannelMode(QProcess::MergedChannels);
    preview_process->setWorkingDirectory(working_directory);
    QProcessEnvironment preview_environment = candidate_environment(candidate);
    preview_environment.insert("HSTREAM_EXPERIMENT_PROCESS_TOKEN", preview_process_token);
    preview_process->setProcessEnvironment(preview_environment);
    QStringList args = base_arguments(candidate);
    default_passage_start();
    args << "--enable-sinks=RENDER"
         << "--render-realtime"
         << "--show" << QString("--start-time=%1").arg(format_time(preview_start->time()))
         << QString("--time-limit=%1").arg(preview_duration->value())
         << QString("--ui-preview-windows=stitched:%1").arg(static_cast<qulonglong>(video->winId()))
         << "--ui-preview-active=stitched";
    const bool uses_process_group = true;
    preview_process->setProgram(runner);
    preview_process->setArguments(args);
    QObject::connect(preview_process.get(), &QProcess::started, dialog, [this, uses_process_group]() {
      if (uses_process_group) {
        preview_process_group = preview_process->processId();
        const auto persisted = persist_preview_process();
        if (!persisted.ok()) {
          show_status(QString::fromStdString(persisted.ToString()), true);
          stop_preview_process();
        }
      }
    });
    QObject::connect(preview_process.get(), &QProcess::readyReadStandardOutput, dialog, [this]() {
      append_output(preview_process.get());
    });
    QObject::connect(
        preview_process.get(),
        qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
        dialog,
        [this](int exit_code, QProcess::ExitStatus exit_status) {
          if (preview_completion_pending)
            return;
          preview_completion_pending = true;
          append_output(preview_process.get());
          preview_replay_pending = !stopping_preview && !closing && loop->isChecked() &&
              exit_status == QProcess::NormalExit && exit_code == 0;
          settle_finished_process(/*calibration=*/false);
        });
    QObject::connect(preview_process.get(), &QProcess::errorOccurred, dialog, [this](QProcess::ProcessError error) {
      if (error != QProcess::FailedToStart || preview_completion_pending)
        return;
      preview_completion_pending = true;
      preview_replay_pending = false;
      // FailedToStart proves the launcher never ran; its saved intent has no
      // process session to wait for. Preserve the completed calibration.
      preview_process_group = 0;
      preview_process_token.clear();
      show_status("Could not start the stitched preview: " + preview_process->errorString(), true);
      settle_finished_process(/*calibration=*/false);
    });
    show_status(QString("Previewing Candidate %1 without crop or play tracking.").arg(candidate.sequence));
    const auto intended = persist_preview_process();
    if (!intended.ok()) {
      show_status("Could not save preview ownership: " + QString::fromStdString(intended.ToString()), true);
      preview_process.reset();
      preview_process_token.clear();
      preview_candidate_row = -1;
      update_controls();
      return;
    }
    const auto supervised = hm::ui::PrepareSupervisedProcess(
        *preview_process,
        game_directory.toStdString(),
        local_operation_token.toStdString(),
        shutdown_timeout_ms,
        operation_poll->interval(),
        true,
        candidate.workspace->game_directory);
    if (!supervised.ok()) {
      show_status(QString::fromStdString(supervised.ToString()), true);
      preview_completion_pending = true;
      settle_finished_process(false);
      return;
    }
    video->set_renderer_active(true);
    preview_process->start();
    update_controls();
  }

  void apply_selected() {
    const int row = table->currentRow();
    if (!can_apply_selected())
      return;
    if (!claim_local_operation())
      return;
    Candidate& candidate = candidates[row];
    show_status(QString("Publishing Candidate %1 to the main Program…").arg(candidate.sequence));
    QApplication::setOverrideCursor(Qt::WaitCursor);
    auto result = std::make_shared<absl::Status>(absl::UnknownError("Promotion did not complete"));
    const StitchingExperimentWorkspace workspace = *candidate.workspace;
    const std::string destination = game_directory.toStdString();
    const int sequence = candidate.sequence;
    const std::optional<StitchingExperimentBlend> blend = promoted_blend();
    QThread* worker = QThread::create([workspace, destination, result, blend]() {
      *result = PromoteStitchingExperiment(workspace, destination, blend);
    });
    promotion_worker = worker;
    QObject::connect(worker, &QThread::finished, dialog, [this, worker, result, sequence]() {
      if (promotion_worker != worker)
        return;
      promotion_worker = nullptr;
      QApplication::restoreOverrideCursor();
      if (!result->ok()) {
        // A candidate that no longer belongs to the game is refused in one sentence, the one
        // Stream Studio's session shows. What differs, where the backend names it, and the
        // status code stay in the output below.
        const QString sentence = QString::fromUtf8(kStitchingExperimentBelongsElsewhere);
        const QString reason = QString::fromStdString(result->ToString());
        const QString message = QString::fromStdString(std::string(result->message()));
        show_status(message.startsWith(sentence) ? sentence : reason, true);
        append_output_message("Candidate publication failed: " + reason + "\n");
      } else {
        results_applied = true;
        show_status(QString(
                        "Candidate %1 selected. Its maps and seam will be used by the next main Program run without "
                        "recalibration.")
                        .arg(sequence));
        if (selection_applied)
          selection_applied();
        request_close(QDialog::Accepted);
        return;
      }
      update_controls();
      maybe_finish_close();
    });
    QObject::connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    // Retire our optional still reader before the worker takes its nonblocking
    // source snapshot; an advisory image read must not make selection fail.
    update_controls();
    worker->start();
  }

  void show_selected_runner_log() {
    const int row = table->currentRow();
    if (row < 0 || row >= static_cast<int>(candidates.size()) || !candidates[row].workspace)
      return;
    const QString path = QString::fromStdString((candidates[row].workspace->game_directory / "runner.log").string());
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
      show_status("Could not read retained runner output: " + file.errorString(), true);
      return;
    }
    constexpr qint64 maximum = 1024 * 1024;
    const bool truncated = file.size() > maximum;
    if (truncated)
      file.seek(file.size() - maximum);
    const QByteArray bytes = file.read(maximum);
    QDialog viewer(dialog);
    viewer.setObjectName("stitchExperimentRunnerLogViewer");
    viewer.setWindowTitle(QString("Runner output — Candidate %1").arg(candidates[row].sequence));
    viewer.resize(1050, 650);
    auto* layout = new QVBoxLayout(&viewer);
    auto* location = new QLabel((truncated ? "Showing the last 1 MiB of " : "") + path);
    location->setTextFormat(Qt::PlainText);
    location->setTextInteractionFlags(Qt::TextSelectableByMouse);
    location->setWordWrap(true);
    layout->addWidget(location);
    auto* contents = new LogTextEdit();
    insert_log_output(contents, QString::fromUtf8(bytes));
    contents->setObjectName("stitchExperimentRetainedRunnerLog");
    contents->setReadOnly(true);
    layout->addWidget(contents, 1);
    auto* close = new QPushButton(action_icon(ActionIcon::Close), "Close");
    QObject::connect(close, &QPushButton::clicked, &viewer, &QDialog::accept);
    layout->addWidget(close, 0, Qt::AlignRight);
    viewer.exec();
  }

  void create_match_candidate(
      int source_row,
      std::optional<hm::stitching::CalibrationMatchSet> edited = std::nullopt,
      std::string expected_snapshot = {},
      QPointer<MatchEditorDialog> editor = {}) {
    // The inspector can now be opened during a batch, and the match editor
    // keeps running through one that starts after it opened. Both decided to
    // offer this earlier, so say why rather than doing nothing.
    if (!store || preparation_worker || batch_active || preview_session_owned() || (workflow && workflow->active()) ||
        closing) {
      if (!closing) {
        const QString reason = !store ? QString("This game has no experiment store to hold another candidate.")
                                      : QString(edited ? "Saving edited matches" : "Preparing an editable copy") +
                " needs an idle dialog; retry once the current work finishes.";
        show_status(reason, true);
        if (editor)
          editor->setSaving(false, reason);
      }
      return;
    }
    if (!ensure_session()) {
      if (editor)
        editor->setSaving(false, status->text());
      return;
    }
    if (!claim_local_operation())
      return;
    const auto source = *candidates[source_row].workspace;
    const auto root = std::filesystem::path(session->path().toStdString());
    const auto persistent = *store;
    const int sequence = ++next_candidate_sequence;
    auto result = std::make_shared<absl::StatusOr<StoredStitchingExperiment>>(
        absl::UnknownError("Match candidate preparation did not finish"));
    const bool preparing = !edited;
    QThread* worker =
        QThread::create([source, root, persistent, sequence, edited = std::move(edited), expected_snapshot, result]() {
          auto workspace = edited
              ? CreateEditedStitchingExperimentWorkspace(source, root, expected_snapshot, *edited, sequence)
              : CreateStitchingExperimentEditableCopy(source, root, sequence);
          if (!workspace.ok()) {
            *result = workspace.status();
            return;
          }
          auto selection =
              ReusableStitchingExperimentSelectionFingerprint(workspace->game_directory, workspace->settings);
          if (!selection.ok()) {
            *result = selection.status();
            return;
          }
          StoredStitchingExperiment record;
          record.workspace = *workspace;
          record.sequence = sequence;
          record.state = "queued";
          record.selection_fingerprint = *selection;
          record.saved_selection_fingerprint = *selection;
          auto status = SaveStitchingExperiment(persistent, record);
          if (!status.ok()) {
            *result = status;
            return;
          }
          *result = std::move(record);
        });
    preparation_worker = worker;
    if (editor)
      editor->setSaving(true);
    QObject::connect(worker, &QThread::finished, dialog, [this, worker, result, preparing, editor]() {
      if (preparation_worker != worker)
        return;
      preparation_worker = nullptr;
      if (!result->ok()) {
        const auto error = QString::fromStdString(result->status().ToString());
        show_status(error, true);
        if (editor)
          editor->setSaving(false, error);
      } else {
        if (editor) {
          editor->setSaving(false);
          editor->accept();
        }
        Candidate candidate;
        candidate.stored = **result;
        candidate.workspace = (**result).workspace;
        candidate.settings = (**result).workspace.settings;
        candidate.sequence = (**result).sequence;
        candidate.saved_selection_fingerprint = (**result).selection_fingerprint;
        candidate.has_selected_frames = !candidate.saved_selection_fingerprint.empty();
        set_candidate_row(std::move(candidate));
        const int row = static_cast<int>(candidates.size()) - 1;
        table->selectRow(row);
        if (!closing)
          start_candidate_batch(candidate_key(candidates[row]), /*local_only=*/true, preparing);
      }
      update_controls();
      maybe_finish_close();
    });
    QObject::connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    show_status(
        preparing ? "Preparing an editable copy with original camera images…"
                  : "Saving edited matches into a new candidate…");
    worker->start();
    update_controls();
  }

  void open_match_editor(int row, bool report_refusal = true) {
    if (closing || preparation_worker || batch_active || preview_session_owned() || (workflow && workflow->active()) ||
        row < 0 || row >= static_cast<int>(candidates.size()) || !candidates[row].workspace) {
      // A batch can start while the inspector is open, after it decided to
      // offer editing. Report that instead of dismissing it silently.
      if (report_refusal && !closing && row >= 0 && row < static_cast<int>(candidates.size()) &&
          candidates[row].workspace)
        show_status("Match editing needs an idle dialog; retry once the current work finishes.", true);
      return;
    }
    using MatchSet = hm::stitching::CalibrationMatchSet;
    struct Result {
      absl::Status status;
      MatchSet matches;
      MatchSet automatic;
    };
    const auto workspace = *candidates[row].workspace;
    auto result = std::make_shared<Result>();
    QThread* worker = QThread::create([workspace, result]() {
      auto config = hm::stitching::load_game_config_file(workspace.game_directory / "_hockeymon/config.yaml");
      if (!config.ok()) {
        result->status = config.status();
        return;
      }
      if (!config->has_value()) {
        result->status = absl::NotFoundError("Calibration configuration is missing");
        return;
      }
      try {
        const auto snapshot = (**config)["hstream_ui"]["stitching_calibration"]["match_snapshot"];
        if (!snapshot || !snapshot.IsScalar()) {
          result->status = absl::NotFoundError("Editable coordinates are unavailable. Prepare an editable copy first.");
          return;
        }
        auto matches = hm::stitching::LoadCalibrationMatches(workspace.game_directory, snapshot.as<std::string>());
        if (!matches.ok()) {
          result->status = matches.status();
          return;
        }
        result->matches = std::move(*matches);
        if (!result->matches.manual) {
          result->automatic = result->matches;
        } else {
          auto automatic = hm::stitching::LoadCalibrationMatches(
              workspace.game_directory, result->matches.automatic_fingerprint, false);
          if (!automatic.ok()) {
            result->status = automatic.status();
            return;
          }
          result->automatic = std::move(*automatic);
        }
      } catch (const std::exception& error) {
        result->status = absl::InvalidArgumentError(error.what());
      }
    });
    preparation_worker = worker;
    QObject::connect(worker, &QThread::finished, dialog, [this, worker, result, row]() {
      if (preparation_worker != worker)
        return;
      preparation_worker = nullptr;
      update_controls();
      if (closing) {
        maybe_finish_close();
        return;
      }
      if (!result->status.ok()) {
        show_status(QString::fromStdString(result->status.ToString()), true);
        return;
      }
      const auto expected = result->matches.fingerprint;
      MatchEditorDialog editor(std::move(result->matches), std::move(result->automatic), dialog);
      editor.setSaveHandler(
          [this, row, expected, &editor]() { create_match_candidate(row, editor.editedSet(), expected, &editor); });
      editor.exec();
    });
    QObject::connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    show_status("Loading original camera images and editable matches…");
    worker->start();
    update_controls();
  }

  void inspect_selected_frames() {
    const int row = table->currentRow();
    if (row < 0 || row >= static_cast<int>(candidates.size()) || !candidate_has_inspection(candidates[row]))
      return;
    // The read below waits for this game's config transaction lock on the UI
    // thread, so never aim it at a workspace our own work is still writing.
    if (local_work_owns_workspace(candidates[row])) {
      show_status(kWorkspaceInUseTip, true);
      return;
    }
    auto inspection = InspectStitchingExperimentFrames(*candidates[row].workspace);
    if (!inspection.ok()) {
      show_status(QString::fromStdString(inspection.status().ToString()), true);
      return;
    }
    // Mutter does not maximize transient windows with the Dialog window type,
    // even when Qt reports WindowMaximized. Keep QDialog ownership/modality,
    // but request an ordinary, resizable native window.
    QDialog viewer(dialog, Qt::Window);
    viewer.setObjectName("stitchExperimentFrameInspector");
    viewer.setWindowTitle(QString("Calibration frames — Candidate %1").arg(candidates[row].sequence));
    configure_preview_dialog_window(&viewer);
    viewer.resize(1180, 780);
    auto* layout = new QVBoxLayout(&viewer);
    auto* explanation = new QLabel(
        inspection->player_selected
            ? "These are the exact synchronized camera pairs selected for calibration. Thumbnails come from the same "
              "extracted images used by the matcher. The coverage grid summarizes people surviving the Program ice mask "
              "in the baseline stitched view; it is not an overlay on the raw cameras."
            : "These are this candidate's ordinary calibration pairs. Thumbnails come from the captured images supplied "
              "to the matcher. Source times are shown when recorded; player scores are unavailable for ordinary capture.");
    explanation->setWordWrap(true);
    auto* heading = new QHBoxLayout();
    heading->addWidget(explanation, 1);
    auto* maximize = new PreviewDialogWindowSizeButton(&viewer);
    maximize->setObjectName("maximizeCalibrationFramesWindowButton");
    heading->addWidget(maximize, 0, Qt::AlignTop);
    layout->addLayout(heading);
    auto* validation = new QLabel(QString::fromStdString(inspection->source_validation));
    validation->setTextFormat(Qt::PlainText);
    validation->setWordWrap(true);
    layout->addWidget(validation);
    auto* choices = new QTableWidget(static_cast<int>(inspection->frames.size()), 5);
    choices->setAlternatingRowColors(true);
    choices->setStyleSheet("QTableWidget { background: white; alternate-background-color: #f0f0f0; color: #161616; }");
    choices->setObjectName("stitchExperimentSelectedFrames");
    choices->setHorizontalHeaderLabels(
        inspection->player_selected
            ? QStringList{"Pair", "Time after anchor", "People in overlap", "Far / middle / near", "Quality"}
            : QStringList{"Pair", "Left source time", "Right source time", "", ""});
    if (!inspection->player_selected) {
      choices->hideColumn(3);
      choices->hideColumn(4);
    }
    choices->setSelectionBehavior(QAbstractItemView::SelectRows);
    choices->setSelectionMode(QAbstractItemView::SingleSelection);
    choices->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    choices->setMaximumHeight(190);
    for (size_t index = 0; index < inspection->frames.size(); ++index) {
      const auto& frame = inspection->frames[index];
      const QStringList values = inspection->player_selected ? QStringList{
          index == 0 ? "1 (anchor)" : QString::number(index + 1),
          exact_frame_time(frame.timeline_ns - inspection->frames.front().timeline_ns),
          QString::number(frame.eligible_people),
          QString("%1 / %2 / %3")
              .arg(frame.size_band_counts[0])
              .arg(frame.size_band_counts[1])
              .arg(frame.size_band_counts[2]),
          QString::number(frame.quality, 'g', 6),
      } : QStringList{
          QString::number(index + 1),
          frame.camera_paths[0].empty() ? "Unavailable" : QString::number(frame.source_seconds[0], 'f', 6) + " s",
          frame.camera_paths[1].empty() ? "Unavailable" : QString::number(frame.source_seconds[1], 'f', 6) + " s",
          "", ""};
      for (int column = 0; column < values.size(); ++column) {
        auto* item = new QTableWidgetItem(values[column]);
        item->setFlags(item->flags() & ~Qt::ItemIsEditable);
        choices->setItem(static_cast<int>(index), column, item);
      }
    }
    layout->addWidget(choices);
    auto* match_controls = new QHBoxLayout();
    auto* show_matches = new QCheckBox("Show matches");
    show_matches->setObjectName("stitchExperimentShowMatches");
    auto* points_only = new QCheckBox("Points only");
    points_only->setObjectName("stitchExperimentMatchPointsOnly");
    auto* match_status = new QLabel();
    match_status->setObjectName("stitchExperimentMatchStatus");
    match_status->setWordWrap(true);
    match_controls->addWidget(show_matches);
    match_controls->addWidget(points_only);
    match_controls->addWidget(match_status, 1);
    layout->addLayout(match_controls);
    auto* images = new QHBoxLayout();
    std::array<CalibrationFrameView*, 2> camera_images;
    std::array<QGroupBox*, 2> camera_groups;
    for (size_t camera = 0; camera < camera_images.size(); ++camera) {
      auto* group = new QGroupBox(camera == 0 ? "Left camera" : "Right camera");
      camera_groups[camera] = group;
      auto* image_layout = new QVBoxLayout(group);
      camera_images[camera] = new CalibrationFrameView(group);
      camera_images[camera]->setObjectName(
          camera == 0 ? "stitchExperimentSelectedLeft" : "stitchExperimentSelectedRight");
      add_image_navigation(image_layout, camera_images[camera]);
      image_layout->addWidget(camera_images[camera]);
      images->addWidget(group, 2);
    }
    auto* match_group = new QGroupBox("Matched control points — left / right camera");
    auto* match_layout = new QVBoxLayout(match_group);
    auto* match_image = new CalibrationFrameView(match_group);
    match_image->setObjectName("stitchExperimentSelectedMatches");
    add_image_navigation(match_layout, match_image);
    match_layout->addWidget(match_image);
    images->addWidget(match_group, 4);
    auto* coverage_group = new QGroupBox("Baseline stitched scoring coverage");
    auto* coverage_layout = new QVBoxLayout(coverage_group);
    auto* coverage = new SelectedFrameCoverage(coverage_group);
    coverage->setObjectName("stitchExperimentSelectedCoverage");
    coverage_layout->addWidget(coverage, 1);
    auto* legend = new QLabel("Blue: far · Green: middle · Amber: near\nApparent size bands, not measured distances");
    legend->setWordWrap(true);
    coverage_layout->addWidget(legend);
    images->addWidget(coverage_group, 1);
    coverage_group->setVisible(inspection->player_selected);
    layout->addLayout(images, 1);
    auto* detail = new QPlainTextEdit();
    detail->setObjectName("stitchExperimentSelectedFrameIdentity");
    detail->setReadOnly(true);
    detail->setMaximumHeight(150);
    layout->addWidget(detail);
    const auto show_match_view = [&]() {
      const int selected_row = choices->currentRow();
      if (selected_row < 0 || selected_row >= static_cast<int>(inspection->frames.size()))
        return;
      const auto& frame = inspection->frames[selected_row];
      const bool available = std::all_of(frame.match_images.begin(), frame.match_images.end(), [](const auto& path) {
        const QFileInfo info(QString::fromStdString(path.string()));
        return info.isFile() && !info.isSymLink();
      });
      show_matches->setEnabled(available);
      const bool showing = available && show_matches->isChecked();
      points_only->setEnabled(showing);
      match_group->setVisible(showing);
      for (auto* group : camera_groups)
        group->setVisible(!showing);
      match_status->setText(
          available ? "Retained matches for this pair, before multi-frame pooling and geometric validation."
                    : "Match images were not recorded for this pair. New calibrations save them after matching.");
      if (showing)
        match_image->load(frame.match_images[points_only->isChecked() ? 0 : 1], 2048);
    };
    const auto show_pair = [&]() {
      const int selected_row = choices->currentRow();
      if (selected_row < 0 || selected_row >= static_cast<int>(inspection->frames.size()))
        return;
      const auto& frame = inspection->frames[selected_row];
      QString identity = inspection->player_selected ? QString("Decode anchor: %1 (%2 ns)\nPair timeline: %3 ns\n")
                                                           .arg(exact_frame_time(inspection->anchor_ns))
                                                           .arg(inspection->anchor_ns)
                                                           .arg(frame.timeline_ns)
                                                     : QString();
      for (size_t camera = 0; camera < camera_images.size(); ++camera) {
        camera_images[camera]->load(frame.thumbnails[camera]);
        identity += inspection->player_selected
            ? QString("%1: %2\n  Source PTS: %3 (%4 ns); decoded sequence: %5\n")
                  .arg(camera == 0 ? "Left" : "Right")
                  .arg(QString::fromStdString(frame.camera_paths[camera]))
                  .arg(exact_frame_time(frame.source_pts_ns[camera]))
                  .arg(frame.source_pts_ns[camera])
                  .arg(frame.decoded_sequences[camera])
            : QString("%1: %2\n  Source time: %3\n")
                  .arg(camera == 0 ? "Left" : "Right")
                  .arg(
                      frame.camera_paths[camera].empty() ? "Source metadata unavailable"
                                                         : QString::fromStdString(frame.camera_paths[camera]))
                  .arg(
                      frame.camera_paths[camera].empty()
                          ? "Unavailable"
                          : QString::number(frame.source_seconds[camera], 'f', 9) + " s");
      }
      if (inspection->player_selected)
        identity += "Selection fingerprint: " + QString::fromStdString(inspection->fingerprint);
      detail->setPlainText(identity);
      coverage->set_coverage(frame.coverage);
      show_match_view();
    };
    QObject::connect(choices, &QTableWidget::itemSelectionChanged, &viewer, show_pair);
    QObject::connect(show_matches, &QCheckBox::toggled, &viewer, show_match_view);
    QObject::connect(points_only, &QCheckBox::toggled, &viewer, show_match_view);
    bool editable = false;
    const auto config =
        hm::stitching::load_game_config_file(candidates[row].workspace->game_directory / "_hockeymon/config.yaml");
    if (config.ok() && config->has_value()) {
      const YAML::Node saved = (**config)["hstream_ui"]["stitching_calibration"]["match_snapshot"];
      editable = saved && saved.IsScalar();
    }
    auto* footer = new QHBoxLayout();
    auto* edit = new QPushButton(
        action_icon(editable ? ActionIcon::Inspect : ActionIcon::Prepare),
        editable ? "Edit matches…" : "Prepare editable copy…");
    edit->setObjectName("stitchExperimentEditMatches");
    edit->setToolTip(
        editable
            ? "Edit original-resolution points, then save and recalibrate a new candidate."
            : "This older result has only JPEG previews. Recalculate a private copy to retain editable points and full-resolution images.");
    edit->setEnabled(store && store_error.isEmpty() && !batch_active && !(workflow && workflow->active()));
    bool edit_requested = false;
    QObject::connect(edit, &QPushButton::clicked, &viewer, [&]() {
      edit_requested = true;
      viewer.accept();
    });
    footer->addWidget(edit);
    footer->addStretch();
    auto* close = new QPushButton(action_icon(ActionIcon::Close), "Close");
    QObject::connect(close, &QPushButton::clicked, &viewer, &QDialog::accept);
    footer->addWidget(close);
    layout->addLayout(footer);
    choices->selectRow(0);
    viewer.exec();
    if (edit_requested) {
      if (editable)
        open_match_editor(row);
      else
        create_match_candidate(row);
    }
  }

  void shutdown() {
    closing = true;
    cancelling = true;
    stop_preview_process();
    stop_calibration_process();
    update_controls();
    maybe_finish_close();
  }

  void continue_workflow_close() {
    if (!close_after_workflow || !workflow || workflow->busy())
      return;
    if (!workflow->active()) {
      close_after_workflow = false;
      shutdown();
      return;
    }
    if (close_cancel_sent)
      return;
    close_cancel_sent = true;
    workflow->cancel([this](bool confirmed) {
      if (!confirmed) {
        close_after_workflow = false;
        close_cancel_sent = false;
        // Keep the controller's error visible. A later Close or Cancel batch
        // can retry without treating a lost response as released ownership.
      }
      update_controls();
      continue_workflow_close();
    });
  }

  void workflow_close_failed(const QString& error) {
    close_after_workflow = false;
    close_cancel_sent = false;
    show_status(error + " Workflow cleanup is not confirmed; the window stays open. Close can retry.", true);
    update_controls();
  }

  void request_close(int result) {
    if (closing || close_prompt_active || close_after_workflow)
      return;
    if (workflow && (workflow->active() || workflow->busy())) {
      close_prompt_active = true;
      QMessageBox prompt(
          QMessageBox::Question,
          "Cancel workflow and close?",
          "Closing Stitching Experiments will cancel queued and running workflow jobs.",
          QMessageBox::NoButton,
          dialog);
      prompt.setObjectName("stitchExperimentWorkflowCloseGuard");
      prompt.setInformativeText(
          "This window stays open until cancellation and cleanup release its resources. Completed results are kept.");
      auto* stop = prompt.addButton("Cancel workflow and close", QMessageBox::DestructiveRole);
      auto* keep = prompt.addButton("Keep workflow running", QMessageBox::RejectRole);
      stop->setIcon(action_icon(ActionIcon::Cancel));
      keep->setIcon(action_icon(ActionIcon::Play));
      stop->setObjectName("stitchExperimentCloseWorkflowCancel");
      keep->setObjectName("stitchExperimentCloseWorkflowKeep");
      prompt.setDefaultButton(keep);
      prompt.setEscapeButton(keep);
      prompt.exec();
      close_prompt_active = false;
      if (prompt.clickedButton() != stop)
        return;
      pending_dialog_result = result;
      close_after_workflow = true;
      close_cancel_sent = false;
      view_tabs->setCurrentIndex(1);
      show_status("Waiting for workflow cancellation and cleanup before closing…");
      update_controls();
      continue_workflow_close();
      return;
    }
    if (promotion_worker) {
      show_status("Candidate publication is still running; the dialog will close after it succeeds.");
      return;
    }
    const bool unapplied_results =
        !results_applied && std::any_of(candidates.begin(), candidates.end(), [](const Candidate& candidate) {
          return !candidate.main_calibration && (candidate.complete || candidate.has_selected_frames);
        });
    if (unapplied_results) {
      close_prompt_active = true;
      QMessageBox prompt(
          QMessageBox::Question,
          "Keep stitching experiment results",
          "This batch has calibration results or saved frame selections that have not been applied.",
          QMessageBox::NoButton,
          dialog);
      prompt.setObjectName("stitchExperimentCloseGuard");
      prompt.setInformativeText(
          "Keeping results closes without applying. Every experiment and frame set remains in this game for the next time you open the dialog.");
      auto* use = prompt.addButton("Use selected in main Program", QMessageBox::AcceptRole);
      auto* discard = prompt.addButton("Keep results and close", QMessageBox::ActionRole);
      auto* keep = prompt.addButton("Cancel", QMessageBox::RejectRole);
      use->setIcon(action_icon(ActionIcon::Apply));
      discard->setIcon(action_icon(ActionIcon::Save));
      keep->setIcon(action_icon(ActionIcon::Cancel));
      use->setObjectName("stitchExperimentCloseUse");
      discard->setObjectName("stitchExperimentCloseDiscard");
      keep->setObjectName("stitchExperimentCloseCancel");
      prompt.setDefaultButton(keep);
      prompt.setEscapeButton(keep);
      use->setEnabled(can_apply_selected());
      if (!use->isEnabled())
        prompt.setInformativeText(
            "Select a ready candidate after all runners and previews stop to apply it. "
            "Keep results and close preserves this game's experiment history. Cancel keeps this dialog open.");
      prompt.exec();
      close_prompt_active = false;
      if (prompt.clickedButton() == use) {
        apply_selected();
        return;
      }
      if (prompt.clickedButton() != discard)
        return;
    }
    pending_dialog_result = result;
    shutdown();
  }

  void abort_for_destruction() {
    closing = true;
    cancelling = true;
    const bool preview_owned = (preview_process && preview_process->state() != QProcess::NotRunning) ||
        preview_shutdown_ticket.has_value() || experiment_session_alive(preview_process_group, preview_process_token);
    const bool calibration_owned = (calibration_process && calibration_process->state() != QProcess::NotRunning) ||
        calibration_shutdown_ticket.has_value() ||
        experiment_session_alive(calibration_process_group, calibration_process_token);
    for (QProcess* process : {preview_process.get(), calibration_process.get()})
      if (process)
        QObject::disconnect(process, nullptr, dialog, nullptr);
    if (preview_owned)
      kill_process(preview_process.get(), preview_process_group, preview_process_token);
    if (calibration_owned)
      kill_process(calibration_process.get(), calibration_process_group, calibration_process_token);
    for (QProcess* process : {preview_process.get(), calibration_process.get()})
      if (process && process->state() != QProcess::NotRunning && hm::ui::HasSupervisedProcess(*process))
        process->waitForFinished(5000);
    const bool unverified_process =
        (preview_owned && preview_process_group <= 0) || (calibration_owned && calibration_process_group <= 0);
    if (session &&
        (unverified_process || experiment_session_alive(preview_process_group, preview_process_token) ||
         experiment_session_alive(calibration_process_group, calibration_process_token)))
      session->setAutoRemove(false);
    if (preparation_worker) {
      preparation_worker->wait();
      delete preparation_worker;
      preparation_worker = nullptr;
    }
    if (promotion_worker) {
      promotion_worker->wait();
      delete promotion_worker;
      promotion_worker = nullptr;
    }
    if (!local_operation_token.isEmpty()) {
      (void)hm::game_operation::SignalLocalChildren(local_operation_token.toStdString(), SIGKILL);
      (void)hm::game_operation::ReleaseLocal(
          game_directory.toStdString(),
          local_operation_token.toStdString(),
          pending_group_shutdowns == 0 && !candidate_completion_pending && !preview_completion_pending);
    }
  }
};

StitchingExperimentDialog::StitchingExperimentDialog(
    const QString& game_directory,
    const QString& runner,
    const QString& working_directory,
    const QString& pipeline_config,
    const QProcessEnvironment& environment,
    int control_points,
    int frame_count,
    const QString& stitch_frame_time,
    QWidget* parent,
    std::function<void()> selection_applied,
    const QString& playback_start_time)
    // A native Dialog window cannot maximize on Mutter. Qt::Window retains
    // QDialog's parent/modal lifecycle while allowing normal window actions.
    : QDialog(parent, Qt::Window), impl_(std::make_unique<Impl>(this)) {
  setObjectName("stitchingExperimentDialog");
  setWindowTitle("Stitching Experiments");
  configure_preview_dialog_window(this);
  resize(1280, 820);
  auto& s = *impl_;
  const auto experiment_baseline = environment.contains("HM_CONFIG_ROOT")
      ? hm::baseline_config::load_from_root(environment.value("HM_CONFIG_ROOT").toStdString())
      : hm::baseline_config::load();
  if (!experiment_baseline.ok())
    throw std::runtime_error(experiment_baseline.status().ToString());
  const auto experiment_defaults = ReadStitchingExperimentDefaults(experiment_baseline->values);
  s.scan_interval_ms = experiment_defaults.scan_interval_ms;
  s.shutdown_timeout_ms = experiment_baseline->values["workflow"]["shutdown_timeout_seconds"].as<int>() * 1000;
  s.game_directory = game_directory;
  s.runner = runner;
  s.working_directory = working_directory;
  s.pipeline_config = pipeline_config;
  s.environment = environment;
  s.initial_settings = {control_points, frame_count, stitch_frame_time.toStdString(), std::nullopt};
  s.initial_settings.player_scan_playback_start = playback_start_time.isEmpty()
      ? hm::config::PlaybackStartTime(experiment_baseline->values)
      : playback_start_time.toStdString();
  if (hm::stitch_frame_time_to_nanoseconds(*s.initial_settings.player_scan_playback_start) < 0)
    throw std::runtime_error("Playback start must be nonnegative");
  if (hm::stitch_frame_time_to_nanoseconds(s.initial_settings.stitch_frame_time) == 0)
    s.initial_settings.stitch_frame_time = *s.initial_settings.player_scan_playback_start;
  s.selection_applied = std::move(selection_applied);
  s.operation_poll = new QTimer(this);
  s.operation_poll->setInterval(experiment_baseline->values["workflow"]["poll_interval_ms"].as<int>());
  connect(s.operation_poll, &QTimer::timeout, this, [&s] {
    s.release_local_operation();
    s.update_controls();
    s.maybe_finish_close();
  });

  auto* root = new QVBoxLayout(this);
  auto* intro = new QLabel(
      "Add as many option combinations as you want to the batch, start it when ready, and leave it running. When "
      "you return, replay the same moving passage across each completed seam. Nothing changes the main stitching "
      "configuration unless you explicitly choose Use selected in main Program. Optional player selection uses "
      "the same ice filtering as Program; moving previews do not run crop or tracking.");
  intro->setWordWrap(true);
  auto* heading = new QHBoxLayout();
  heading->addWidget(intro, 1);
  auto* maximize = new PreviewDialogWindowSizeButton(this);
  maximize->setObjectName("maximizeStitchExperimentWindowButton");
  heading->addWidget(maximize, 0, Qt::AlignTop);
  root->addLayout(heading);

  auto* matrix_group = new QGroupBox("Candidate matrix");
  matrix_group->setObjectName("stitchExperimentMatrix");
  auto* matrix_layout = new QFormLayout(matrix_group);
  s.control_points = new QLineEdit(QString::number(control_points));
  s.control_points->setObjectName("stitchExperimentControlPoints");
  s.control_points->setPlaceholderText("600,900,1500");
  // Each of the three lists says that it is one; the browser's fields said so before they took these words.
  s.control_points->setToolTip(
      "Comma-separated limits. Maximum retained matches per synchronized frame pair. Contributions add across "
      "pairs: 100 with 2 frames gives up to 200 total before geometric validation.");
  s.frame_counts = new QLineEdit(QString::number(frame_count));
  s.frame_counts->setObjectName("stitchExperimentFrameCounts");
  s.frame_counts->setPlaceholderText("1,4,8");
  s.frame_counts->setToolTip("Comma-separated counts of synchronized frame pairs used for calibration.");
  s.start_frames = new QLineEdit(QString::fromStdString(s.initial_settings.stitch_frame_time));
  s.start_frames->setObjectName("stitchExperimentStartFrames");
  s.start_frames->setPlaceholderText("00:05:00,-00:00:01");
  s.start_frames->setToolTip(
      "Comma-separated references. Zero uses Playback start. Negative times count back from the synchronized "
      "recording end. Additional samples wrap to Playback start, preserving the first frame.");
  s.control_point_matcher = new QComboBox();
  s.control_point_matcher->setObjectName("stitchExperimentControlPointMatcher");
  s.control_point_matcher->addItem("SuperPoint + LightGlue", "superpoint-lightglue");
  s.control_point_matcher->addItem("DeDoDe + LightGlue", "dedode-lightglue");
  s.control_point_matcher->addItem("LoFTR (EfficientLoFTR outdoor)", "loftr");
  s.control_point_matcher->addItem("AKAZE + M-LDB + Hamming", "akaze-hamming");
  s.control_point_matcher->setToolTip(
      "Finder and matcher used to produce stitching control points. Each added candidate keeps its own choice.");
  s.camera_configuration = new QComboBox();
  s.camera_configuration->setObjectName("stitchExperimentCameraConfiguration");
  s.camera_configuration->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  s.camera_configuration->setMinimumContentsLength(18);
  s.camera_configuration->setToolTip(
      "Selecting a camera preset enables Auto FOV and lens correction, with the preset as the fallback. "
      "Choose Manual or turn either Auto control off to edit that component for new candidates.");
  s.input_lens = new InputLensWidget();
  s.camera_metadata_group = new QGroupBox("MP4 recording metadata");
  s.camera_metadata_group->setObjectName("stitchExperimentCameraMetadataGroup");
  auto* metadata_layout = new QVBoxLayout(s.camera_metadata_group);
  s.camera_metadata_status = new QLabel("Not checked yet.");
  s.camera_metadata_status->setObjectName("stitchExperimentCameraMetadataStatus");
  s.camera_metadata_status->setWordWrap(true);
  s.camera_metadata_status->setTextFormat(Qt::PlainText);
  metadata_layout->addWidget(s.camera_metadata_status);
  s.camera_fov_group = new QGroupBox("Camera field of view");
  s.camera_fov_group->setObjectName("stitchExperimentCameraFovGroup");
  s.camera_auto_fov = new QCheckBox("Auto camera FOV");
  s.camera_auto_fov->setObjectName("stitchExperimentCameraAutoFov");
  s.camera_auto_fov->setToolTip(
      "Read each camera's FOV independently of lens correction. Otherwise use verified mode or baseline defaults; panorama framing remains separate.");
  s.camera_fov_status = new QLabel();
  s.camera_fov_status->setObjectName("stitchExperimentCameraFovSource");
  s.camera_fov_status->setWordWrap(true);
  s.camera_fov_status->setTextFormat(Qt::PlainText);
  s.camera_vertical_fov = new QDoubleSpinBox();
  s.camera_vertical_fov->setObjectName("stitchExperimentCameraVerticalFov");
  s.camera_vertical_fov->setDecimals(6);
  s.camera_vertical_fov->setRange(0.01, 180);
  s.camera_vertical_fov->setSuffix(QString::fromUtf8("°"));
  connect(s.camera_vertical_fov, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [&s]() {
    s.camera_vertical_fov->setProperty("exactLensFov", QVariant());
  });
  s.camera_horizontal_fov = new QDoubleSpinBox();
  s.camera_horizontal_fov->setObjectName("stitchExperimentCameraHorizontalFov");
  s.camera_horizontal_fov->setDecimals(6);
  s.camera_horizontal_fov->setRange(0.01, 359.99);
  s.camera_horizontal_fov->setSuffix(QString::fromUtf8("°"));
  connect(s.camera_horizontal_fov, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [&s]() {
    s.camera_horizontal_fov->setProperty("exactLensFov", QVariant());
  });
  s.control_point_selection = new QComboBox();
  s.control_point_selection->setObjectName("stitchExperimentControlPointSelection");
  s.control_point_selection->addItem("Quality + coverage", "quality-coverage");
  s.control_point_selection->addItem("Legacy", "legacy");
  s.control_point_selection->addItem("Both (compare in one batch)", "both");
  s.control_point_selection->setToolTip(
      "Compare the previous selection with spatial AKAZE detection and fixed match quality gates. "
      "Both adds a candidate for each method using the same frame selection.");
  s.control_point_resolution = new QComboBox();
  s.control_point_resolution->setObjectName("stitchExperimentControlPointResolution");
  s.epipolar_ransac = new QCheckBox("Epipolar RANSAC");
  s.epipolar_ransac->setObjectName("stitchExperimentEpipolarRansac");
  s.epipolar_ransac->setToolTip("Reject automatic matches that contradict the fitted epipolar geometry.");
  s.homography_consistency = new QCheckBox("Homography consistency check");
  s.homography_consistency->setObjectName("stitchExperimentHomographyConsistency");
  s.homography_consistency->setToolTip(
      "Reject large projection disagreements only when at least 80% of candidates support a homography.");
  s.epipolar_ransac->setChecked(true);
  s.homography_consistency->setChecked(true);
  try {
    const auto baseline = environment.contains("HM_CONFIG_ROOT")
        ? hm::baseline_config::load_from_root(environment.value("HM_CONFIG_ROOT").toStdString())
        : hm::baseline_config::load();
    if (!baseline.ok())
      throw std::runtime_error(baseline.status().ToString());
    const auto user = hm::user_config::load_or_create();
    if (!user.ok())
      throw std::runtime_error(user.status().ToString());
    overlay_feature_settings(s.feature_defaults, baseline->values);
    overlay_feature_settings(s.feature_defaults, *user);
    YAML::Node effective = YAML::Clone(s.feature_defaults);
    const auto saved = hm::stitching::load_game_config_file(
        std::filesystem::path(game_directory.toStdString()) / "_hockeymon/config.yaml", /*advisory_read=*/true);
    if (!saved.ok())
      throw std::runtime_error(saved.status().ToString());
    if (saved->has_value()) {
      YAML::Node game = YAML::Clone(**saved);
      hm::stitching::restore_generated_stitching_backend_choices(game);
      hm::stitching::restore_generated_control_point_selection(game);
      hm::stitching::restore_generated_control_point_resolution(game);
      hm::stitching::restore_generated_control_point_filtering(game);
      overlay_feature_settings(effective, game);
    }
    auto camera = hm::stitching::read_stitch_camera_selection(effective);
    if (!camera.ok())
      throw std::runtime_error(camera.status().ToString());
    const auto configurations = hm::stitching::read_stitch_camera_configurations(effective);
    if (!configurations.ok())
      throw std::runtime_error(configurations.status().ToString());
    YAML::Node source_config = saved->has_value() ? YAML::Clone(**saved) : YAML::Node(YAML::NodeType::Map);
    source_config["stitching"] = YAML::Clone(effective["stitching"]);
    const auto auto_lens =
        hm::stitching::ReadAutoInputLensForGame(game_directory.toStdString(), source_config, *camera);
    s.camera_result = auto_lens;
    camera = auto_lens.camera;
    s.input_lens->setCameraDetails(auto_lens);
    s.input_lens->setMetadataStatus(
        QString::fromStdString(auto_lens.lens_message), camera->automatic_lens(), auto_lens.lens_from_mp4);
    s.camera_auto_fov->setChecked(camera->automatic_fov());
    s.camera_fov_status->setText(QString::fromStdString(auto_lens.fov_message));
    s.camera_metadata_status->setText(QString::fromStdString(auto_lens.recording_message));
    SetInputOpticsMetadataHighlight(s.camera_metadata_group, auto_lens.recording_metadata_found);
    const bool both_fov = auto_lens.horizontal_fov_from_mp4 && auto_lens.vertical_fov_from_mp4;
    SetInputOpticsMetadataHighlight(s.camera_fov_group, both_fov);
    SetInputOpticsMetadataHighlight(s.camera_horizontal_fov, auto_lens.horizontal_fov_from_mp4 && !both_fov);
    SetInputOpticsMetadataHighlight(s.camera_vertical_fov, auto_lens.vertical_fov_from_mp4 && !both_fov);
    s.camera_horizontal_fov->setReadOnly(camera->automatic_fov());
    s.camera_vertical_fov->setReadOnly(camera->automatic_fov());
    s.camera_vertical_fov->setValue(camera->vertical_fov);
    s.camera_vertical_fov->setProperty("exactLensFov", camera->vertical_fov);
    s.camera_configurations = *configurations;
    for (const auto& profile : s.camera_configurations)
      s.camera_configuration->addItem(QString::fromStdString(profile.display_name), QString::fromStdString(profile.id));
    const QString selected_camera = QString::fromStdString(camera->configuration);
    if (s.camera_configuration->findData(selected_camera) < 0)
      s.camera_configuration->addItem(selected_camera, selected_camera);
    s.camera_configuration->setCurrentIndex(s.camera_configuration->findData(selected_camera));
    s.camera_settings = *camera;
    s.initial_settings.camera = *camera;
    s.input_lens->setLens(camera->input_lens);
    s.camera_horizontal_fov->setValue(camera->horizontal_fov);
    s.camera_horizontal_fov->setProperty("exactLensFov", camera->horizontal_fov);
    const auto selection = hm::stitching::read_control_point_selection(effective);
    if (!selection.ok())
      throw std::runtime_error(selection.status().ToString());
    s.initial_settings.control_point_selection = hm::stitching::ControlPointSelectionName(*selection);
    s.control_point_selection->setCurrentIndex(
        s.control_point_selection->findData(QString::fromStdString(*s.initial_settings.control_point_selection)));
    const auto resolution = hm::stitching::read_control_point_resolution(effective);
    if (!resolution.ok())
      throw std::runtime_error(resolution.status().ToString());
    // Prefer the baseline this dialog resolved from the candidate's
    // HM_CONFIG_ROOT over the process baseline.
    const auto matcher = feature_matcher(effective, baseline->values);
    const QString size = hm::stitching::ControlPointResolutionName(*resolution);
    const QString matcher_name = hm::stitching::ControlPointMatcherName(matcher);
    s.control_point_matcher->setCurrentIndex(s.control_point_matcher->findData(matcher_name));
    s.initial_settings.control_point_matcher = matcher_name.toStdString();
    s.update_feature_size(size);
    s.initial_settings.control_point_resolution = size.toStdString();
    const auto filtering = hm::stitching::read_control_point_filtering(effective);
    if (!filtering.ok())
      throw std::runtime_error(filtering.status().ToString());
    s.initial_settings.control_point_filtering = *filtering;
    s.epipolar_ransac->setChecked(filtering->epipolar_ransac);
    s.homography_consistency->setChecked(filtering->homography_consistency);
  } catch (const std::exception& error) {
    s.feature_settings_error = "Cannot load camera and feature settings: " + QString::fromUtf8(error.what());
    s.control_point_resolution->addItem("Unavailable");
    s.control_point_resolution->setToolTip(s.feature_settings_error);
  }
  connect(s.control_point_matcher, &QComboBox::currentIndexChanged, this, [&s]() {
    const QString size = s.control_point_resolution->currentData().toString();
    s.update_feature_size(size);
    s.update_controls();
  });
  s.shared_rotation = new QCheckBox("Use the game’s saved rink leveling for every candidate");
  s.shared_rotation->setObjectName("stitchExperimentSharedRotation");
  s.shared_rotation->setChecked(experiment_defaults.share_saved_rotation);
  s.rotations = new QLineEdit("0/0");
  s.rotations->setObjectName("stitchExperimentRotations");
  s.rotations->setPlaceholderText("pitch/roll pairs: 0/0,-1.5/0.5");
  s.rotations->setEnabled(!experiment_defaults.share_saved_rotation);
  connect(s.shared_rotation, &QCheckBox::toggled, this, [&s](bool checked) { s.rotations->setEnabled(!checked); });
  matrix_layout->addRow("CP limits per frame pair", s.control_points);
  matrix_layout->addRow("Control-point matcher", s.control_point_matcher);
  matrix_layout->addRow("Match selection", s.control_point_selection);
  matrix_layout->addRow("Feature image size", s.control_point_resolution);
  auto* filtering_toggle = new QToolButton();
  filtering_toggle->setObjectName("stitchExperimentGeometricFilteringToggle");
  filtering_toggle->setText("Advanced geometric filtering");
  filtering_toggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  filtering_toggle->setArrowType(Qt::RightArrow);
  filtering_toggle->setCheckable(true);
  auto* filtering_controls = new QWidget();
  auto* filtering_layout = new QVBoxLayout(filtering_controls);
  filtering_layout->setContentsMargins(12, 0, 0, 0);
  filtering_layout->addWidget(s.epipolar_ransac);
  filtering_layout->addWidget(s.homography_consistency);
  filtering_controls->hide();
  connect(
      filtering_toggle, &QToolButton::toggled, filtering_controls, [filtering_toggle, filtering_controls](bool open) {
        filtering_toggle->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
        filtering_controls->setVisible(open);
      });
  matrix_layout->addRow(filtering_toggle);
  matrix_layout->addRow(filtering_controls);
  s.refresh_camera = [&s](bool reset_defaults) {
    const auto selected = s.camera_configuration->currentData().toString().toStdString();
    if (reset_defaults) {
      const auto profile =
          std::find_if(s.camera_configurations.begin(), s.camera_configurations.end(), [&](const auto& p) {
            return p.id == selected;
          });
      if (profile != s.camera_configurations.end()) {
        s.camera_settings = {profile->id, profile->horizontal_fov, profile->vertical_fov, profile->input_lens};
        s.camera_settings.auto_fov = selected != "manual";
        s.camera_settings.auto_lens = selected != "manual";
      } else if (s.initial_settings.camera && s.initial_settings.camera->configuration == selected)
        s.camera_settings = *s.initial_settings.camera;
      else
        return;
    } else {
      s.camera_settings.auto_fov = s.camera_auto_fov->isChecked();
      s.camera_settings.auto_lens = s.input_lens->automatic();
      s.camera_settings.input_lens = s.input_lens->lens();
      auto number = [](QDoubleSpinBox* spin) {
        const auto exact = spin->property("exactLensFov");
        return exact.isValid() ? exact.toDouble() : spin->value();
      };
      s.camera_settings.horizontal_fov = number(s.camera_horizontal_fov);
      s.camera_settings.vertical_fov = number(s.camera_vertical_fov);
    }
    auto source_config = hm::stitching::load_game_config_file(
        std::filesystem::path(s.game_directory.toStdString()) / "_hockeymon/config.yaml");
    YAML::Node effective = YAML::Clone(s.feature_defaults);
    if (source_config.ok() && source_config->has_value()) {
      overlay_feature_settings(effective, **source_config);
      if ((**source_config)["hstream_ui"])
        effective["hstream_ui"] = YAML::Clone((**source_config)["hstream_ui"]);
      if ((**source_config)["game"])
        effective["game"] = YAML::Clone((**source_config)["game"]);
    }
    effective["stitching"].remove("auto_input_lens_frozen");
    const auto resolved = !source_config.ok()
        ? hm::stitching::
              AutoInputLensResult{s.camera_settings, "Auto unavailable: " + source_config.status().ToString()}
        : hm::stitching::ReadAutoInputLensForGame(s.game_directory.toStdString(), effective, s.camera_settings);
    s.input_lens->setCameraDetails(resolved);
    SetSharedCameraFovVisible(s.camera_horizontal_fov, resolved.camera.input_cameras.empty());
    SetSharedCameraFovVisible(s.camera_vertical_fov, resolved.camera.input_cameras.empty());
    s.camera_settings = resolved.camera;
    s.input_lens->setLens(s.camera_settings.input_lens);
    s.input_lens->setMetadataStatus(
        QString::fromStdString(resolved.lens_message.empty() ? resolved.message : resolved.lens_message),
        s.camera_settings.automatic_lens(),
        resolved.lens_from_mp4);
    {
      const QSignalBlocker blocker(s.camera_auto_fov);
      s.camera_auto_fov->setChecked(s.camera_settings.automatic_fov());
    }
    s.camera_fov_status->setText(
        QString::fromStdString(resolved.fov_message.empty() ? resolved.message : resolved.fov_message));
    s.camera_metadata_status->setText(
        QString::fromStdString(resolved.recording_message.empty() ? resolved.message : resolved.recording_message));
    SetInputOpticsMetadataHighlight(s.camera_metadata_group, resolved.recording_metadata_found);
    const bool both_fov = resolved.horizontal_fov_from_mp4 && resolved.vertical_fov_from_mp4;
    SetInputOpticsMetadataHighlight(s.camera_fov_group, both_fov);
    SetInputOpticsMetadataHighlight(s.camera_horizontal_fov, resolved.horizontal_fov_from_mp4 && !both_fov);
    SetInputOpticsMetadataHighlight(s.camera_vertical_fov, resolved.vertical_fov_from_mp4 && !both_fov);
    s.camera_horizontal_fov->setReadOnly(s.camera_settings.automatic_fov());
    s.camera_vertical_fov->setReadOnly(s.camera_settings.automatic_fov());
    s.camera_horizontal_fov->setValue(s.camera_settings.horizontal_fov);
    s.camera_horizontal_fov->setProperty("exactLensFov", s.camera_settings.horizontal_fov);
    s.camera_vertical_fov->setValue(s.camera_settings.vertical_fov);
    s.camera_vertical_fov->setProperty("exactLensFov", s.camera_settings.vertical_fov);
  };
  connect(s.camera_configuration, &QComboBox::currentIndexChanged, this, [&s]() { s.refresh_camera(true); });
  connect(s.camera_auto_fov, &QCheckBox::toggled, this, [&s]() { s.refresh_camera(false); });

  s.input_lens->automationChanged = [&s]() { s.refresh_camera(false); };
  s.input_lens->changed = [&s]() {
    if (s.camera_auto_fov->isChecked())
      s.refresh_camera(false);
  };
  auto* camera_group = new QGroupBox("Input camera optics");
  camera_group->setObjectName("stitchExperimentCameraGroup");
  auto* camera_form = new QFormLayout(camera_group);
  camera_form->addRow(s.input_lens->takeCameraDetailsWidget());
  camera_form->addRow("Camera / recording-mode defaults", s.camera_configuration);
  camera_form->addRow(s.camera_metadata_group);
  auto* fov_form = new QFormLayout(s.camera_fov_group);
  fov_form->addRow(s.camera_auto_fov);
  fov_form->addRow(s.camera_fov_status);
  fov_form->addRow("Camera horizontal FOV", s.camera_horizontal_fov);
  fov_form->addRow("Camera vertical FOV", s.camera_vertical_fov);
  SetSharedCameraFovVisible(s.camera_horizontal_fov, s.camera_settings.input_cameras.empty());
  SetSharedCameraFovVisible(s.camera_vertical_fov, s.camera_settings.input_cameras.empty());
  camera_form->addRow(s.camera_fov_group);
  camera_form->addRow(s.input_lens);
  matrix_layout->addRow(camera_group);
  if (!s.camera_settings.input_cameras.empty()) {
    camera_group->hide();
    auto* camera_tabs = new QTabWidget();
    camera_tabs->setObjectName("stitchExperimentCameraTabs");
    std::vector<std::string> sources;
    for (const auto& [source, camera] : s.camera_settings.input_cameras)
      sources.push_back(source);
    auto rank = [&s](const auto& source) {
      const auto role = s.camera_result.source_metadata[source].role;
      return role == "left" ? 0 : role == "right" ? 2 : 1;
    };
    std::stable_sort(sources.begin(), sources.end(), [&](const auto& a, const auto& b) { return rank(a) < rank(b); });
    for (const auto& source : sources) {
      auto* scroll = new QScrollArea(camera_tabs);
      scroll->setWidgetResizable(true);
      auto* editor = new CameraOpticsWidget(s.camera_configurations, scroll);
      scroll->setWidget(editor);
      const auto metadata = s.camera_result.source_metadata[source];
      const QString label = metadata.role == "left" ? "Left camera"
          : metadata.role == "right"                ? "Right camera"
                                                    : QString("Camera %1").arg(s.camera_editors.size() + 1);
      auto* controls = new QTabWidget(camera_tabs);
      auto* source_start = new CameraSourceStartWidget(controls);
      source_start->setProperty("cameraSource", QString::fromStdString(source));
      source_start->setStart(hm::stitching::CameraSourceStart(s.camera_settings.input_start_times, {}, source));
      source_start->setFlip(s.camera_settings.input_cameras.at(source).flip);
      source_start->flipChanged = [&s, source](hm::media::FrameFlip flip) {
        s.camera_settings.input_cameras.at(source).flip = flip;
      };
      source_start->changed = [&s, source](double seconds) {
        if (seconds == 0)
          s.camera_settings.input_start_times.erase(source);
        else
          s.camera_settings.input_start_times[source] = seconds;
      };
      s.camera_start_editors.push_back(source_start);
      controls->addTab(scroll, tab_icon("Optics"), "Optics");
      controls->addTab(source_start, tab_icon("Input"), "Input");
      camera_tabs->addTab(controls, tab_icon(label), label);
      editor->setProperty("cameraSource", QString::fromStdString(source));
      editor->setCamera(s.camera_settings.for_source(source), metadata);
      s.camera_editors.push_back(editor);
      editor->changed = [&s, editor, source](bool refresh) {
        const auto edited = editor->camera();
        auto selection = s.camera_settings;
        auto& value = selection.input_cameras.at(source);
        value.configuration = edited.configuration;
        value.auto_fov = edited.automatic_fov();
        value.auto_lens = edited.automatic_lens();
        value.horizontal_fov = edited.horizontal_fov;
        value.vertical_fov = edited.vertical_fov;
        value.input_lens = edited.input_lens;
        if (refresh)
          value.frozen = false;
        const auto retained = selection.input_cameras;
        for (auto& [key, camera] : selection.input_cameras)
          if (key != source)
            camera.frozen = true;
        const auto saved = hm::stitching::load_game_config_file(
            std::filesystem::path(s.game_directory.toStdString()) / "_hockeymon/config.yaml");
        if (!saved.ok()) {
          editor->setCamera(s.camera_settings.for_source(source), s.camera_result.source_metadata[source]);
          s.show_status(QString::fromStdString(saved.status().ToString()), true);
          return;
        }
        YAML::Node config = YAML::Clone(s.feature_defaults);
        if (saved->has_value()) {
          overlay_feature_settings(config, **saved);
          for (const char* key : {"game", "hstream_ui"})
            if ((**saved)[key])
              config[key] = YAML::Clone((**saved)[key]);
        }
        config["stitching"]["auto_input_lens_frozen"] = false;
        auto resolved = hm::stitching::ReadAutoInputLensForGame(s.game_directory.toStdString(), config, selection);
        for (auto& [key, camera] : resolved.camera.input_cameras)
          if (key != source && retained.count(key)) {
            camera = retained.at(key);
            resolved.source_metadata[key] = s.camera_result.source_metadata[key];
          }
        s.camera_settings = resolved.camera;
        s.camera_result = resolved;
        editor->setCamera(s.camera_settings.for_source(source), resolved.source_metadata[source]);
      };
    }
    matrix_layout->addRow(camera_tabs);
  }
  matrix_layout->addRow("Frame counts", s.frame_counts);
  matrix_layout->addRow("First calibration frames", s.start_frames);
  matrix_layout->addRow(s.shared_rotation);
  matrix_layout->addRow("Rink pitch/roll variants", s.rotations);
  s.prefer_player_frames = new QCheckBox("Prefer player-rich frames");
  s.prefer_player_frames->setObjectName("stitchExperimentPreferPlayerFrames");
  s.prefer_player_frames->setChecked(experiment_defaults.prefer_player_frames);
  s.prefer_player_frames->setToolTip(
      "Choose player-rich frames once per frame count, using one ordinary baseline and the Program ice mask. "
      "At the recording end, search resumes at Playback start for the remaining duration. "
      "Later options reuse that exact selection and its original search duration, even when this box is unchecked. "
      "Saved selections are always retained. One-frame candidates keep only the anchor.");
  s.scan_duration = new QSpinBox();
  s.scan_duration->setObjectName("stitchExperimentPlayerScanDuration");
  s.scan_duration->setRange(1, 300);
  s.scan_duration->setValue(experiment_defaults.scan_duration_seconds);
  s.scan_duration->setSuffix(" s");
  s.scan_duration->setEnabled(false);
  auto* player_options = new QHBoxLayout();
  player_options->addWidget(s.prefer_player_frames);
  player_options->addWidget(s.scan_duration);
  matrix_layout->addRow("Player search", player_options);
  connect(s.prefer_player_frames, &QCheckBox::toggled, this, [&s]() { s.update_controls(); });
  connect(s.start_frames, &QLineEdit::textChanged, this, [&s]() { s.update_controls(); });
  auto* matrix_actions = new QHBoxLayout();
  s.add_to_batch = new QPushButton(action_icon(ActionIcon::Add), "Add options to batch");
  s.add_to_batch->setObjectName("addStitchExperimentsToBatchButton");
  s.remove_from_batch = new QPushButton(action_icon(ActionIcon::Remove), "Remove selected");
  s.remove_from_batch->setObjectName("removeStitchExperimentFromBatchButton");
  s.clear_batch = new QPushButton(action_icon(ActionIcon::Delete), "Discard experiments…");
  s.clear_batch->setObjectName("clearStitchExperimentBatchButton");
  s.start_batch = new QPushButton(action_icon(ActionIcon::Play), "Start batch");
  s.start_batch->setObjectName("startStitchExperimentBatchButton");
  s.cancel = new QPushButton(action_icon(ActionIcon::Cancel), "Cancel batch");
  s.cancel->setObjectName("cancelStitchExperimentsButton");
  s.cancel->setEnabled(false);
  matrix_actions->addWidget(s.add_to_batch);
  matrix_actions->addWidget(s.remove_from_batch);
  matrix_actions->addWidget(s.clear_batch);
  auto* batch_actions = new QHBoxLayout();
  batch_actions->addWidget(s.start_batch);
  batch_actions->addWidget(s.cancel);

  auto* splitter = s.splitter = new QSplitter(Qt::Horizontal);
  splitter->setObjectName("stitchExperimentSplitter");
  splitter->setChildrenCollapsible(false);
  auto* candidate_panel = new QWidget();
  candidate_panel->setObjectName("stitchExperimentCandidatePanel");
  auto* candidate_layout = new QVBoxLayout(candidate_panel);
  candidate_layout->setContentsMargins(0, 0, 0, 0);
  candidate_layout->setSizeConstraint(QLayout::SetMinimumSize);
  auto* matrix_scroll = new QScrollArea();
  matrix_scroll->setObjectName("stitchExperimentMatrixScroll");
  matrix_scroll->setWidgetResizable(true);
  matrix_scroll->setFrameShape(QFrame::NoFrame);
  matrix_scroll->setMinimumHeight(200);
  matrix_scroll->setMaximumHeight(440);
  matrix_scroll->setWidget(matrix_group);
  candidate_layout->addWidget(matrix_scroll);
  candidate_layout->addLayout(matrix_actions);
  candidate_layout->addLayout(batch_actions);
  auto workflow_settings = YAML::Clone(experiment_baseline->values);
  const auto workflow_user = hm::user_config::load_or_create();
  if (!workflow_user.ok())
    throw std::runtime_error(workflow_user.status().ToString());
  hm::experiment::merge_settings(workflow_settings, *workflow_user);
  ApplyClusterPreference(workflow_settings);
  const auto workflow_game = hm::stitching::load_game_config_file(
      std::filesystem::path(game_directory.toStdString()) / "_hockeymon/config.yaml", /*advisory_read=*/true);
  if (!workflow_game.ok()) {
    const auto owned = s.owned_workflow();
    if (!owned.ok() || owned->isEmpty())
      throw std::runtime_error(workflow_game.status().ToString());
    s.store_error = QString::fromStdString(workflow_game.status().ToString());
  } else if (workflow_game->has_value())
    hm::experiment::merge_settings(workflow_settings, **workflow_game);
  auto* workflow_panel = new QWidget();
  workflow_panel->setObjectName("stitchExperimentWorkflowPanel");
  auto* workflow_layout = new QVBoxLayout(workflow_panel);
  workflow_layout->setContentsMargins(0, 0, 0, 0);
  s.workflow = new StitchingWorkflow(game_directory, working_directory, environment, workflow_settings, workflow_panel);
  workflow_layout->addWidget(s.workflow);
  s.table = new QTableWidget(0, 11);
  s.table->setAlternatingRowColors(true);
  s.table->setStyleSheet("QTableWidget { background: white; alternate-background-color: #f0f0f0; color: #161616; }");
  s.table->setObjectName("stitchExperimentCandidates");
  s.table->setHorizontalHeaderLabels(
      {"Candidate",
       "CP",
       "Frames",
       "First frame",
       "Rink pitch / roll",
       "Status",
       "Frame selection",
       "Image size",
       "Matcher",
       "Input lens",
       "Match selection"});
  s.table->horizontalHeaderItem(1)->setToolTip("Maximum control points per synchronized frame pair.");
  s.table->setSelectionBehavior(QAbstractItemView::SelectRows);
  s.table->setSelectionMode(QAbstractItemView::SingleSelection);
  s.table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
  s.table->horizontalHeader()->setStretchLastSection(true);
  candidate_layout->addWidget(s.table, 1);
  splitter->addWidget(candidate_panel);

  auto* preview_panel = new QWidget();
  preview_panel->setObjectName("stitchExperimentPreviewPanel");
  auto* preview_layout = new QVBoxLayout(preview_panel);
  auto* preview_header = new QHBoxLayout();
  preview_header->addWidget(new QLabel("Stitched preview", preview_panel));
  preview_header->addStretch();
  s.expand_preview = new PreviewFocusButton(preview_panel);
  s.expand_preview->setObjectName("maximizeStitchExperimentButton");
  preview_header->addWidget(s.expand_preview);
  preview_layout->addLayout(preview_header);
  s.video = new StitchingExperimentVideoTarget(preview_panel);
  s.still_preview = new StitchingStillPreview(s.video);
  s.still_preview->setObjectName("stitchExperimentStillPreview");
  s.video->setObjectName("stitchExperimentVideo");
  preview_layout->addWidget(s.video, 1);
  auto* preview_controls = new QVBoxLayout();
  s.preview_start = new QTimeEdit();
  s.preview_start->setObjectName("stitchExperimentPreviewStart");
  s.preview_start->setDisplayFormat("HH:mm:ss.zzz");
  s.default_passage_start();
  connect(s.start_frames, &QLineEdit::editingFinished, this, [&s] { s.default_passage_start(); });
  s.preview_duration = new QSpinBox();
  s.preview_duration->setObjectName("stitchExperimentPreviewDuration");
  s.preview_duration->setRange(2, 120);
  s.preview_duration->setValue(experiment_defaults.preview_duration_seconds);
  s.preview_duration->setSuffix(" s");
  s.loop = new QCheckBox("Loop");
  s.loop->setObjectName("stitchExperimentLoop");
  s.loop->setChecked(experiment_defaults.preview_loop);
  s.preview = new QPushButton(action_icon(ActionIcon::Play), "Play selected");
  s.preview->setObjectName("previewStitchExperimentButton");
  s.stop_preview = new QPushButton(action_icon(ActionIcon::Stop), "Stop");
  s.stop_preview->setObjectName("stopStitchExperimentPreviewButton");
  auto* start_label = new QLabel("Passage start");
  start_label->setObjectName("stitchExperimentPreviewStartLabel");
  start_label->setBuddy(s.preview_start);
  auto* duration_label = new QLabel("Duration");
  duration_label->setObjectName("stitchExperimentPreviewDurationLabel");
  duration_label->setBuddy(s.preview_duration);
  auto* timing_controls = new QHBoxLayout();
  timing_controls->addWidget(start_label);
  timing_controls->addWidget(s.preview_start);
  timing_controls->addStretch();
  timing_controls->addWidget(duration_label);
  timing_controls->addWidget(s.preview_duration);
  timing_controls->addStretch();
  timing_controls->addWidget(s.loop);
  s.blend_mode = new QComboBox();
  s.blend_mode->setObjectName("stitchExperimentBlendMode");
  s.blend_mode->setAccessibleName("Seam blend mode");
  s.blend_mode->setToolTip(
      "Seam blend is a render-time choice, not a calibration input, so switching it replays the\n"
      "selected candidate without recalibrating. Laplacian mixes the cameras across every scale in\n"
      "the overlap; alpha crossfades over a narrow band at the seam.");
  s.blend_mode->addItem("Laplacian (multi-band)", "laplacian");
  s.blend_mode->addItem("Alpha (feathered seam)", "alpha");
  s.blend_mode->addItem("Hard seam (no blending)", "gpu-hard-seam");
  auto* blend_label = new QLabel("Seam blend");
  blend_label->setObjectName("stitchExperimentBlendModeLabel");
  blend_label->setBuddy(s.blend_mode);
  s.blend_feather = new QDoubleSpinBox();
  s.blend_feather->setObjectName("stitchExperimentBlendFeather");
  s.blend_feather->setAccessibleName("Seam feather width");
  s.blend_feather->setToolTip(
      "Crossfade width as a fraction of the narrowest camera image. Values much above 0.3 wash out\n"
      "the detail the detector reads.");
  s.blend_feather->setDecimals(3);
  s.blend_feather->setRange(0.0, 1.0);
  s.blend_feather->setSingleStep(0.01);
  s.blend_feather->setValue(0.05);
  s.blend_feather_row = new QWidget();
  s.blend_feather_row->setObjectName("stitchExperimentBlendFeatherRow");
  auto* feather_layout = new QHBoxLayout(s.blend_feather_row);
  feather_layout->setContentsMargins(0, 0, 0, 0);
  auto* feather_label = new QLabel("Seam feather width");
  feather_label->setObjectName("stitchExperimentBlendFeatherLabel");
  feather_label->setBuddy(s.blend_feather);
  feather_layout->addWidget(feather_label);
  feather_layout->addWidget(s.blend_feather, 1);
  // Resolve the same baseline, user and game layers as the runner, including native aliases.
  // An unsupported value is an explicit entry so choosing Laplacian is a real change to promote.
  try {
    const auto baseline = environment.contains("HM_CONFIG_ROOT")
        ? hm::baseline_config::load_from_root(environment.value("HM_CONFIG_ROOT").toStdString())
        : hm::baseline_config::load();
    if (!baseline.ok())
      throw std::runtime_error(baseline.status().ToString());
    const auto user = hm::user_config::load_or_create();
    if (!user.ok())
      throw std::runtime_error(user.status().ToString());
    const auto game = hm::stitching::load_game_config_file(
        std::filesystem::path(game_directory.toStdString()) / "_hockeymon/config.yaml", /*advisory_read=*/true);
    if (!game.ok())
      throw std::runtime_error(game.status().ToString());
    const auto blend =
        hm::stitching::ResolveBlendSettings(baseline->values, *user, game->value_or(YAML::Node(YAML::NodeType::Map)));
    if (!blend.ok())
      throw std::runtime_error(blend.status().ToString());
    const QString mode = QString::fromStdString(blend->mode);
    int index = s.blend_mode->findData(mode);
    if (index < 0) {
      s.blend_mode->addItem(mode + " (from config, not supported here)", mode);
      index = s.blend_mode->count() - 1;
    }
    s.blend_mode->setCurrentIndex(index);
    s.blend_feather->setValue(blend->feather_fraction);
  } catch (const std::exception& error) {
    s.blend_settings_error = "Cannot load seam blend settings: " + QString::fromUtf8(error.what());
    s.blend_mode->addItem("Unavailable", QString());
    s.blend_mode->setCurrentIndex(s.blend_mode->count() - 1);
    s.blend_mode->setEnabled(false);
    s.blend_mode->setToolTip(s.blend_settings_error);
    s.blend_feather->setEnabled(false);
  }
  s.initial_blend_mode = s.selected_blend_mode();
  s.initial_blend_feather = s.blend_feather->value();

  const auto sync_blend_feather = [&s] {
    if (s.blend_feather_row)
      s.blend_feather_row->setVisible(s.selected_blend_mode() == "alpha");
  };
  QObject::connect(s.blend_mode, qOverload<int>(&QComboBox::currentIndexChanged), this, [sync_blend_feather] {
    sync_blend_feather();
  });
  sync_blend_feather();
  auto* blend_controls = new QHBoxLayout();
  blend_controls->addWidget(blend_label);
  blend_controls->addWidget(s.blend_mode);
  blend_controls->addStretch();
  preview_controls->addLayout(timing_controls);
  preview_controls->addLayout(blend_controls);
  preview_controls->addWidget(s.blend_feather_row);
  preview_layout->addLayout(preview_controls);
  auto* preview_actions = new QHBoxLayout();
  preview_actions->addWidget(s.preview);
  preview_actions->addWidget(s.stop_preview);
  preview_layout->addLayout(preview_actions);
  s.view_tabs = new QTabWidget();
  s.view_tabs->setObjectName("stitchExperimentViewTabs");
  s.view_tabs->addTab(preview_panel, tab_icon("Stitched preview"), "Stitched preview");
  s.view_tabs->addTab(workflow_panel, tab_icon("Workflow"), "Workflow");
  splitter->addWidget(s.view_tabs);
  connect(s.view_tabs, &QTabWidget::currentChanged, this, [&s](int index) {
    // A deliberate tab choice must survive later workflow polling. Keep both
    // live surfaces and their state; changing tabs never controls playback.
    s.select_attached_workflow = false;
    if (index == 1)
      s.set_preview_focus(false);
    else
      s.workflow->restoreMonitor();
  });
  connect(s.view_tabs->tabBar(), &QTabBar::tabBarClicked, this, [&s](int) { s.select_attached_workflow = false; });
  splitter->setStretchFactor(0, 2);
  splitter->setStretchFactor(1, 3);
  splitter->setSizes({520, 760});
  root->addWidget(splitter, 1);

  s.progress = new QProgressBar();
  s.progress->setVisible(false);
  s.status = new QLabel("Choose options and add their combinations to the batch. The main Program remains unchanged.");
  s.status->setObjectName("stitchExperimentStatus");
  s.status->setWordWrap(true);
  // Both show paths, which are text whatever characters they hold.
  s.status->setTextFormat(Qt::PlainText);
  s.cache_location = new QLabel();
  s.cache_location->setObjectName("stitchExperimentCacheLocation");
  s.cache_location->setWordWrap(true);
  s.cache_location->setTextFormat(Qt::PlainText);
  s.cache_location->setTextInteractionFlags(Qt::TextSelectableByMouse);
  s.log = new LogTextEdit();
  s.log->setObjectName("stitchExperimentLog");
  s.log->setReadOnly(true);
  s.log->setMaximumBlockCount(4000);
  s.log->setMaximumHeight(130);
  root->addWidget(s.progress);
  root->addWidget(s.status);
  root->addWidget(s.cache_location);
  workflow_layout->addWidget(s.log, 1);
  connect(s.log, &QPlainTextEdit::textChanged, this, [&s] {
    const bool managed_view = s.workflow && !s.workflow->workflowId().isEmpty();
    s.log->setVisible(!managed_view || !s.log->document()->isEmpty());
  });
  s.preview_focus_siblings = {intro, candidate_panel};
  auto* bottom = new QHBoxLayout();
  s.apply = new QPushButton(action_icon(ActionIcon::Apply), "Use selected in main Program");
  s.apply->setObjectName("applyStitchExperimentButton");
  s.inspect_frames = new QPushButton(action_icon(ActionIcon::Inspect), "Inspect calibration frames");
  s.inspect_frames->setObjectName("inspectStitchExperimentFramesButton");
  s.view_runner_log = new QPushButton(action_icon(ActionIcon::Document), "View runner log");
  s.view_runner_log->setObjectName("viewStitchExperimentRunnerLogButton");
  auto* close = new QPushButton(action_icon(ActionIcon::Close), "Close");
  s.close_button = close;
  close->setObjectName("closeStitchExperimentButton");
  bottom->addWidget(s.apply);
  bottom->addWidget(s.inspect_frames);
  workflow_layout->addWidget(s.view_runner_log);
  bottom->addStretch(1);
  bottom->addWidget(close);
  root->addLayout(bottom);

  connect(s.add_to_batch, &QPushButton::clicked, this, [&s]() { s.add_candidates_to_batch(); });
  connect(s.remove_from_batch, &QPushButton::clicked, this, [&s]() { s.remove_selected_from_batch(); });
  connect(s.clear_batch, &QPushButton::clicked, this, [&s]() { s.clear_candidate_batch(); });
  connect(s.start_batch, &QPushButton::clicked, this, [&s]() { s.start_candidate_batch(); });
  connect(s.cancel, &QPushButton::clicked, this, [&s]() {
    s.local_after_workflows = false;
    if (s.workflow && s.workflow->active()) {
      s.workflow->cancel();
      return;
    }
    s.cancelling = true;
    s.show_status("Cancelling batch…");
    s.stop_calibration_process();
  });
  const auto select_ready_preview = [&s]() {
    const int row = s.table->currentRow();
    if (!s.close_after_workflow && row >= 0 && row < static_cast<int>(s.candidates.size()) &&
        s.candidates[row].complete && !s.candidates[row].selection_reuse_blocked) {
      if (!s.restoring_candidates)
        s.select_attached_workflow = false;
      s.view_tabs->setCurrentIndex(0);
    }
  };
  connect(s.table, &QTableWidget::itemSelectionChanged, this, [&s, select_ready_preview]() {
    const int row = s.table->currentRow();
    if (s.workflow)
      s.workflow->selectCandidate(
          row >= 0 && row < static_cast<int>(s.candidates.size()) ? s.candidate_key(s.candidates[row]) : QString());
    s.update_controls();
    select_ready_preview();
  });
  // Clicking the already-selected ready row is also an explicit preview choice.
  connect(s.table, &QTableWidget::cellClicked, this, [select_ready_preview](int, int) { select_ready_preview(); });
  connect(s.table, &QTableWidget::cellActivated, this, [select_ready_preview](int, int) { select_ready_preview(); });
  auto* select_ready = new QShortcut(QKeySequence(Qt::Key_Space), s.table);
  select_ready->setContext(Qt::WidgetShortcut);
  connect(select_ready, &QShortcut::activated, this, select_ready_preview);
  connect(s.table, &QTableWidget::cellDoubleClicked, this, [&s](int, int) { s.start_preview(); });
  connect(s.preview, &QPushButton::clicked, this, [&s]() { s.start_preview(); });
  connect(s.stop_preview, &QPushButton::clicked, this, [&s]() {
    s.set_preview_focus(false);
    s.stop_preview_process();
    s.show_status("Stopping preview…");
  });
  s.video->toggle_focus = [&s]() { s.set_preview_focus(!s.preview_focused); };
  connect(s.expand_preview, &QToolButton::clicked, this, s.video->toggle_focus);
  connect(s.apply, &QPushButton::clicked, this, [&s]() { s.apply_selected(); });
  connect(s.inspect_frames, &QPushButton::clicked, this, [&s]() { s.inspect_selected_frames(); });
  connect(s.view_runner_log, &QPushButton::clicked, this, [&s]() {
    if (s.workflow && s.workflow->hasSelection())
      s.workflow->showLog();
    else
      s.show_selected_runner_log();
  });
  s.workflow->changed = [&s] {
    s.update_controls();
    s.continue_workflow_close();
    s.maybe_finish_close();
    if (s.local_after_workflows && !s.closing && !s.close_after_workflow && !s.workflow->active() &&
        !s.workflow->busy()) {
      s.local_after_workflows = false;
      QTimer::singleShot(0, s.dialog, [&s] { s.start_candidate_batch({}, true); });
    }
  };
  s.workflow->snapshotChanged = [&s](const QJsonObject& value) {
    s.workflow_snapshot(value);
    if (s.close_after_workflow && s.close_cancel_sent && s.workflow->active()) {
      auto error = value.value("cancel_error").toObject().value("error").toString();
      if (error.isEmpty())
        error = value.value("controller_error").toObject().value("error").toString();
      if (error.isEmpty() && value.contains("controller_online") && !value.value("controller_online").toBool()) {
        error = value.value("controller_warning").toObject().value("error").toString();
        if (error.isEmpty())
          error = "The workflow controller is unavailable. Restore it before retrying cancellation.";
      }
      if (!error.isEmpty() || value.value("state").toString() == "recovery")
        s.workflow_close_failed(error.isEmpty() ? "Workflow cleanup requires recovery. Review its logs." : error);
    }
  };
  s.workflow->message = [&s](const QString& value, bool error, const QString& replaces) {
    // Cleanup failure must restore Close/Cancel even when its earlier notice
    // was replaced by the pending-close message.
    if (error && s.close_after_workflow && s.close_cancel_sent) {
      s.workflow_close_failed(value);
      return;
    }
    if (!replaces.isEmpty() && s.status->text() != replaces)
      return;
    s.show_status(value, error);
  };
  s.workflow->exportRequested = [&s] { s.submit_workflow(true); };
  connect(close, &QPushButton::clicked, this, [this]() { this->close(); });
  auto* catalog_poll = new QTimer(this);
  connect(catalog_poll, &QTimer::timeout, this, [&s] { s.observe_queue_availability(); });
  catalog_poll->start(s.operation_poll->interval());
  s.restore_persistent_store(s.initial_settings);
  if (!s.feature_settings_error.isEmpty())
    s.show_status(s.feature_settings_error, true);
  if (!s.blend_settings_error.isEmpty())
    s.show_status(s.blend_settings_error, true);
  s.update_controls();
}

StitchingExperimentDialog::~StitchingExperimentDialog() {
  impl_->abort_for_destruction();
}

void StitchingExperimentDialog::done(int result) {
  impl_->request_close(result);
}

void StitchingExperimentDialog::closeEvent(QCloseEvent* event) {
  event->ignore();
  impl_->request_close(QDialog::Rejected);
}

void StitchingExperimentDialog::keyPressEvent(QKeyEvent* event) {
  if (event->key() == Qt::Key_Escape && impl_->preview_focused) {
    impl_->set_preview_focus(false);
    event->accept();
    return;
  }
  QDialog::keyPressEvent(event);
}
