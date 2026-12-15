#include "src/apps/hstream-ui/RinkLevelingDialog.h"
#include "src/apps/hstream-ui/ActionIcons.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QMap>
#include <QtCore/QProcessEnvironment>
#include <QtCore/QRegularExpression>
#include <QtCore/QScopeGuard>
#include <QtCore/QSignalBlocker>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QDoubleSpinBox>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <utility>

#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/StitchingReframe.h"
#include "src/apps/hstream-ui/PreviewDialogWindow.h"
#include "src/apps/hstream-ui/RinkMapBackend.h"
#include "src/apps/hstream-ui/ScoreboardSelectionDialog.h"
#include "src/apps/hstream-ui/ValueControlWheel.h"

namespace {
constexpr int kRendererDiagnosticTailBytes = 64 * 1024;
constexpr int kRendererProgressPartialBytes = 4 * 1024;

const QStringList kSnapshotFiles =
    {"autooptimiser_out.pto", "stitching_canvas_provenance", "left.png", "right.png", "config.yaml"};
const QStringList kInProgressSnapshotFiles = {
    "autooptimiser_out.pto",
    ".autooptimiser_out.aligned.pto",
    "left.png",
    "right.png"};

// Shared by readFile and the config.yaml entry in sourceRevisionForFiles, so
// the snapshot cannot hash a config that readFile then returns empty for. 4 MiB
// is the most common bound for this file across the native and web readers;
// what matters here is that one constant serves both, in the direction that
// widens the read rather than narrowing the hash.
constexpr uint64_t kMaximumReadFileBytes = 4 * 1024 * 1024;

QByteArray readFile(const QString& path, qint64 limit = kMaximumReadFileBytes) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly) || file.size() > limit)
    return {};
  return file.readAll();
}

std::string readProject(const QString& path) {
  auto project = hm::stitching::HuginProject::ReadProject(path.toStdString());
  return project.ok() ? std::move(*project) : std::string{};
}

bool writeFile(const QString& path, const QByteArray& contents) {
  QFile file(path);
  return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(contents) == contents.size() &&
      file.flush();
}

// How many revisions this process has computed, for sourceRevisionReadsForTesting().
std::atomic<int> source_revision_reads{0};

// The SHA-256 of each file, in order. Nothing stores this value: every user
// compares two results of this function, in one process. The digests come
// from the reader calibration uses for the same stills, on OpenSSL, which
// hashes them several times faster than QCryptographicHash did.
QByteArray sourceRevisionForFiles(const QString& directory, const QStringList& files) {
  ++source_revision_reads;
  QByteArray revision;
  for (const QString& name : files) {
    // config.yaml is the one entry that is not a stitch artifact, so it takes
    // readFile's own limit: hashing a config this dialog would then read back
    // as empty skips the calibration-status check below instead of failing.
    const auto maximum = name == "config.yaml" ? kMaximumReadFileBytes
                                               : hm::stitching::maximum_stitch_artifact_bytes(name.toStdString());
    // A symbolic link is followed, as QFile followed it.
    const auto digest =
        hm::stitching::FileSha256(QDir(directory).filePath(name).toStdString(), maximum, /*follow_symlink=*/true);
    if (!digest.ok())
      return {};
    revision += QByteArray::fromStdString(*digest);
  }
  return revision;
}
} // namespace

struct RinkLevelingDialog::LandmarkJob {
  std::atomic<bool> cancelled{false};
  std::optional<absl::StatusOr<hm::stitching::RinkCornerLevelingEstimate>> result;
  std::array<QVector<ScoreboardSelectionCanvas::ReferenceMark>, 2> marks;
};

RinkLevelingDialog::RinkLevelingDialog(
    const QString& game_directory,
    const std::array<double, 3>& current_rotation,
    QWidget* parent,
    std::optional<hm::stitching::StitchCameraSelection> expected_camera,
    bool in_progress_calibration,
    std::optional<hm::stitching::StitchProjection> preview_projection,
    std::vector<double> preview_projection_parameters,
    hm::stitching::StitchProjectionFraming preview_projection_framing)
    : QDialog(parent, Qt::Window),
      game_directory_(game_directory),
      initial_rotation_(current_rotation),
      expected_camera_(std::move(expected_camera)),
      in_progress_calibration_(in_progress_calibration),
      preview_projection_(preview_projection),
      preview_projection_parameters_(std::move(preview_projection_parameters)),
      preview_projection_framing_(preview_projection_framing) {
  const auto opened = CalibrationDialogTiming::Clock::now();
  setObjectName("rinkLevelingDialog");
  setWindowTitle("Level the rink");
  resize(1120, 820);
  configure_preview_dialog_window(this);
  qApp->installEventFilter(this);
  estimate_timer_.setSingleShot(true);
  estimate_timer_.setInterval(150);
  connect(&estimate_timer_, &QTimer::timeout, this, [this]() { estimate(); });
  auto* layout = new QVBoxLayout(this);
  auto* window_actions = new QHBoxLayout();
  auto* window_size = new PreviewDialogWindowSizeButton(this);
  window_size->setObjectName("rinkLevelingWindowSize");
  window_actions->addStretch();
  window_actions->addWidget(window_size);
  layout->addLayout(window_actions);
  post_method_check_ = new QCheckBox("Mark vertical posts");
  post_method_check_->setObjectName("markRinkPostsCheck");
  layout->addWidget(post_method_check_);
  landmarks_button_ = new QPushButton(action_icon(ActionIcon::Apply), "Use saved rink landmarks");
  landmarks_button_->setObjectName("useSavedRinkLandmarksButton");
  landmarks_button_->setToolTip(
      "Reuse identified manual or detected marks from Rink map and goals. Preview before applying.");
  layout->addWidget(landmarks_button_);
  connect(landmarks_button_, &QPushButton::clicked, this, &RinkLevelingDialog::useSavedLandmarks);
  instructions_ = new QLabel();
  instructions_->setObjectName("rinkLevelingInstructions");
  instructions_->setWordWrap(true);
  layout->addWidget(instructions_);
  tabs_ = new QTabWidget();
  tabs_->setObjectName("rinkLevelingTabs");
  for (size_t camera = 0; camera < canvases_.size(); ++camera) {
    auto* page = new QWidget();
    auto* page_layout = new QVBoxLayout(page);
    canvases_[camera] = new ScoreboardSelectionCanvas();
    canvases_[camera]->setObjectName(QString("rinkLevelingCamera%1").arg(camera));
    canvases_[camera]->setLineSelectionMode(2);
    canvases_[camera]->selectionChanged = [this]() { selectionChanged(); };
    page_layout->addWidget(canvases_[camera], 1);
    auto* actions = new QHBoxLayout();
    for (const auto& name : {"Undo point", "Clear", "Fit image"}) {
      auto* button = new QPushButton(name);
      button->setIcon(action_icon(
          QString(name) == "Undo point"  ? ActionIcon::Undo
              : QString(name) == "Clear" ? ActionIcon::Delete
                                         : ActionIcon::Fit));
      button->setObjectName(QString("rinkLevelingCamera%1%2").arg(camera).arg(QString(name).remove(' ')));
      actions->addWidget(button);
      connect(button, &QPushButton::clicked, this, [this, camera, name]() {
        if (QString(name) == "Undo point")
          canvases_[camera]->undoLastPoint();
        else if (QString(name) == "Clear")
          canvases_[camera]->clearPoints();
        else
          canvases_[camera]->fitImage();
      });
    }
    page_layout->addLayout(actions);
    tabs_->addTab(
        page, tab_icon(camera == 0 ? "Left camera" : "Right camera"), camera == 0 ? "Left camera" : "Right camera");
  }
  preview_canvas_ = new ScoreboardSelectionCanvas();
  preview_canvas_->setObjectName("rinkLevelingPreview");
  preview_canvas_->setLineSelectionMode(2);
  auto* preview_page = new QWidget();
  auto* preview_layout = new QVBoxLayout(preview_page);
  preview_hint_ = new QLabel("Return to Preview with Next or Prev to render the current angles.");
  preview_hint_->setWordWrap(true);
  preview_layout->addWidget(preview_hint_);
  blend_preview_check_ = new QCheckBox("Blend preview seams (slower)");
  blend_preview_check_->setObjectName("blendRinkLevelingPreviewCheck");
  blend_preview_check_->setChecked(false);
  blend_preview_check_->setToolTip(
      "Use NONA's slower blended seam for closer inspection. The default hard seam renders faster.");
  preview_layout->addWidget(blend_preview_check_);
  preview_layout->addWidget(preview_canvas_, 1);
  preview_canvas_->hide();
  tabs_->addTab(preview_page, tab_icon("Preview"), "Preview");
  connect(tabs_, &QTabWidget::currentChanged, this, [this](int index) {
    if (index >= 0 && index < 2)
      QTimer::singleShot(0, this, [this, index]() { canvases_[index]->fitImage(); });
    else if (index == 2 && !previewed_)
      requestPreview();
  });
  connect(blend_preview_check_, &QCheckBox::toggled, this, [this]() {
    invalidatePreview();
    if (tabs_->currentIndex() == 2)
      requestPreview();
  });
  layout->addWidget(tabs_, 1);
  auto* angles = new QHBoxLayout();
  const std::array<QString, 3> angle_names{"Yaw", "Pitch", "Roll"};
  for (size_t index = 0; index < angle_spins_.size(); ++index) {
    angles->addWidget(new QLabel(angle_names[index]));
    auto* spin = new QDoubleSpinBox();
    spin->setObjectName("rinkLeveling" + angle_names[index]);
    spin->setRange(-180, 180);
    spin->setDecimals(3);
    spin->setSingleStep(0.25);
    spin->setSuffix(QString::fromUtf8("°"));
    spin->setValue(initial_rotation_[index]);
    angle_spins_[index] = spin;
    connect(spin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this, index]() {
      // Yaw changes the view direction without replacing a pending tilt fit.
      if (index != 0) {
        estimate_timer_.stop();
        manual_angles_ = true;
      }
      preview_requested_ = false;
      invalidatePreview();
    });
    angles->addWidget(spin);
  }
  angles->addStretch();
  previous_button_ = new QPushButton(action_icon(ActionIcon::Previous), "Prev");
  previous_button_->setObjectName("previousRinkLevelingButton");
  next_button_ = new QPushButton(action_icon(ActionIcon::Next), "Next");
  next_button_->setObjectName("nextRinkLevelingButton");
  for (auto* button : {previous_button_, next_button_})
    button->setAutoDefault(false);
  connect(previous_button_, &QPushButton::clicked, this, [this]() { navigate(-1); });
  connect(next_button_, &QPushButton::clicked, this, [this]() { navigate(1); });
  angles->addWidget(previous_button_);
  angles->addWidget(next_button_);
  layout->addLayout(angles);
  status_ = new QLabel();
  status_->setObjectName("rinkLevelingStatus");
  status_->setWordWrap(true);
  layout->addWidget(status_);
  auto* note = new QLabel(
      QString(
          "Preview uses the saved projection and crop. The estimate levels the scene; you can adjust yaw, pitch "
          "and roll. ") +
      (in_progress_calibration_
           ? "Use angles continues calibration with the result. Skip leveling keeps the configured angles."
           : "Use angles returns the result to the controls. Save Preset applies it to this game. Cancel keeps "
             "existing settings."));
  note->setWordWrap(true);
  layout->addWidget(note);
  auto* buttons =
      new QDialogButtonBox(in_progress_calibration_ ? QDialogButtonBox::NoButton : QDialogButtonBox::Cancel);
  QPushButton* reject_button = in_progress_calibration_
      ? buttons->addButton("Skip leveling", QDialogButtonBox::RejectRole)
      : buttons->button(QDialogButtonBox::Cancel);
  reject_button->setObjectName(in_progress_calibration_ ? "skipRinkLevelingButton" : "cancelRinkLevelingButton");
  reject_button->setIcon(action_icon(in_progress_calibration_ ? ActionIcon::Next : ActionIcon::Cancel));
  if (in_progress_calibration_) {
    auto* cancel_calibration = buttons->addButton("Cancel calibration", QDialogButtonBox::DestructiveRole);
    cancel_calibration->setIcon(action_icon(ActionIcon::Cancel));
    cancel_calibration->setObjectName("cancelRinkCalibrationButton");
    connect(cancel_calibration, &QPushButton::clicked, this, [this]() { cancelCalibration(); });
  }
  accept_button_ = buttons->addButton("Use angles", QDialogButtonBox::AcceptRole);
  accept_button_->setIcon(action_icon(ActionIcon::Apply));
  accept_button_->setObjectName("acceptRinkLevelingButton");
  accept_button_->setEnabled(false);
  connect(reject_button, &QPushButton::clicked, this, &RinkLevelingDialog::reject);
  connect(accept_button_, &QPushButton::clicked, this, [this]() { acceptAngles(); });
  layout->addWidget(buttons);
  connect(post_method_check_, &QCheckBox::toggled, this, [this](bool checked) { switchMethod(!checked); });
  loadSnapshot();
  switchMethod(true);
  QTimer::singleShot(0, this, [this]() { canvases_[0]->fitImage(); });
  if (!load_error_.isEmpty())
    fail(load_error_);
  setBusy(false);
  timing_.report("leveling-open", opened, load_error_.isEmpty() ? QString() : QString("no-snapshot"));
}

RinkLevelingDialog::~RinkLevelingDialog() {
  qApp->removeEventFilter(this);
  if (landmark_worker_) {
    landmark_job_->cancelled = true;
    landmark_worker_->disconnect(this);
    landmark_worker_->wait();
    delete landmark_worker_;
  }
  if (process_) {
    process_->disconnect(this);
    process_->kill();
    process_->waitForFinished(3000);
  }
}

bool RinkLevelingDialog::eventFilter(QObject* watched, QEvent* event) {
  return route_value_control_wheel(this, watched, event) || QDialog::eventFilter(watched, event);
}

QByteArray RinkLevelingDialog::sourceRevision(const QString& directory) {
  return sourceRevisionForFiles(directory + "/_hockeymon", kSnapshotFiles);
}

QByteArray RinkLevelingDialog::inProgressSourceRevision(const QString& directory) {
  return sourceRevisionForFiles(directory, kInProgressSnapshotFiles);
}

int RinkLevelingDialog::sourceRevisionReadsForTesting() {
  return source_revision_reads;
}

void RinkLevelingDialog::loadSnapshot() {
  QDir(temporary_.path()).mkpath("_hockeymon");
  auto copy_snapshot = [&](const QStringList& files, const QByteArray& revision) {
    source_revision_ = revision;
    if (!temporary_.isValid() || source_revision_.isEmpty())
      return false;
    for (const QString& name : files) {
      if (!QFile::copy(
              QDir(in_progress_calibration_ ? game_directory_ : game_directory_ + "/_hockeymon").filePath(name),
              QDir(temporary_.path() + "/_hockeymon").filePath("" + QString(name))))
        return false;
    }
    return (in_progress_calibration_ ? inProgressSourceRevision(temporary_.path() + "/_hockeymon")
                                     : sourceRevision(temporary_.path())) == source_revision_;
  };

  if (in_progress_calibration_) {
    if (!preview_projection_.has_value()) {
      load_error_ = "The in-progress projection settings are unavailable. Cancel calibration and retry.";
      return;
    }
    if (!copy_snapshot(kInProgressSnapshotFiles, inProgressSourceRevision(game_directory_))) {
      load_error_ = "The in-progress calibration snapshot is unavailable. Skip leveling and retry calibration.";
      return;
    }
    published_rotation_ = initial_rotation_;
  } else {
    const auto lock = hm::stitching::try_lock_canvas_constraint_artifacts(game_directory_.toStdString());
    if (!lock.ok() || !*lock) {
      load_error_ = "Stitching is being updated. Stop playback and try again after calibration finishes.";
      return;
    }
    const auto config_lock = hm::stitching::GameConfigTransactionLock::TryAcquire(game_directory_.toStdString());
    if (!config_lock.ok()) {
      load_error_ = "Game settings are being updated. Try again after the update finishes.";
      return;
    }
    if (!copy_snapshot(kSnapshotFiles, sourceRevision(game_directory_))) {
      load_error_ = "Could not create a stable temporary calibration snapshot. Reopen the dialog.";
      return;
    }
    try {
      const QByteArray config_contents = readFile(QDir(temporary_.path() + "/_hockeymon").filePath("config.yaml"));
      // An empty read must not reach YAML::Load. A null document satisfies
      // CheckSavedRecordingGeometry and leaves the status check below untaken,
      // so the dialog would treat an unreadable config as a complete
      // calibration. Matching the bounds above removes the only path that
      // reaches this today; a truncated or unreadable file still can.
      if (config_contents.isEmpty()) {
        load_error_ = "Could not read the game's calibration settings. Repair the config and recalibrate first.";
        return;
      }
      const YAML::Node config = YAML::Load(config_contents.toStdString());
      const auto geometry =
          hm::stitching::HuginProject::CheckSavedRecordingGeometry(game_directory_.toStdString(), config);
      if (!geometry.ok()) {
        load_error_ = QString::fromStdString(std::string(geometry.message())) + ". Recalibrate before leveling.";
        return;
      }
      const auto ui = config["hstream_ui"];
      const auto calibration = ui && ui.IsMap() ? ui["stitching_calibration"] : YAML::Node();
      const auto status = calibration && calibration.IsMap() ? calibration["status"] : YAML::Node();
      if (status && !status.IsNull() && (!status.IsScalar() || status.as<std::string>() != "complete")) {
        load_error_ =
            "Stitching calibration is pending or incomplete. Finish calibration with the current camera and reference-frame settings first.";
        return;
      }
    } catch (const YAML::Exception&) {
      load_error_ = "Could not read the game's calibration settings. Repair the config and recalibrate first.";
      return;
    }
  }
  const QStringList preview_projects = in_progress_calibration_
      ? QStringList{"autooptimiser_out.pto", ".autooptimiser_out.aligned.pto"}
      : QStringList{"autooptimiser_out.pto"};
  for (const auto& name : preview_projects) {
    const auto localized = hm::stitching::LocalizeCalibrationPreviewImages(
        readProject(QDir(temporary_.path() + "/_hockeymon").filePath("" + QString(name))),
        (in_progress_calibration_ ? game_directory_ : game_directory_ + "/_hockeymon").toStdString());
    if (!localized.ok()) {
      load_error_ =
          "The saved project does not reference the expected left and right camera images. Recalibrate first.";
      return;
    }
    const auto lens_status = hm::stitching::HuginProject::ValidateLensCenters(*localized);
    if (!lens_status.ok()) {
      load_error_ = "The camera calibration has an invalid lens center. Recalibrate before selecting rink points.\n" +
          QString::fromStdString(std::string(lens_status.message()));
      return;
    }
    if (!writeFile(
            QDir(temporary_.path() + "/_hockeymon").filePath("" + QString(name)),
            QByteArray::fromStdString(*localized))) {
      load_error_ = "Could not prepare the temporary calibration preview project.";
      return;
    }
  }
  const auto prepared = hm::stitching::PrepareRinkLevelingProject(
      readProject(QDir(temporary_.path() + "/_hockeymon").filePath("autooptimiser_out.pto")));
  if (!prepared.ok() || prepared->image_sizes.size() != 2) {
    load_error_ = prepared.ok() ? "This selector requires two calibrated cameras."
                                : QString::fromStdString(prepared.status().ToString());
    return;
  }
  project_ = *prepared;
  if (!in_progress_calibration_) {
    QMap<QString, QString> fields;
    std::vector<std::string> lines;
    for (const QByteArray& line :
         readFile(QDir(temporary_.path() + "/_hockeymon").filePath("stitching_canvas_provenance")).split('\n')) {
      const int separator = line.indexOf('=');
      if (separator < 0)
        continue;
      const QString key = QString::fromUtf8(line.left(separator));
      if (fields.contains(key)) {
        load_error_ = "The saved calibration metadata has duplicate fields. Recalibrate before leveling.";
        return;
      }
      fields[key] = QString::fromUtf8(line.mid(separator + 1));
      lines.push_back(line.toStdString());
    }
    const auto sizes = hm::stitching::ReadStitchSourceSizeSuffix(lines);
    if (!sizes.ok() ||
        (sizes->has_value() &&
         (!std::equal((**sizes)[0].begin(), (**sizes)[0].end(), project_.image_sizes[0].begin()) ||
          !std::equal((**sizes)[1].begin(), (**sizes)[1].end(), project_.image_sizes[1].begin())))) {
      load_error_ = "Camera image dimensions differ from the saved calibration. Recalibrate before leveling.";
      return;
    }
    // The shared suffix reader has validated the source sizes and normalized
    // both generations of size-aware provenance to their prior layout.
    const auto version_line = lines.empty() ? QString() : QString::fromStdString(lines.front());
    int version = version_line.startsWith("version=") ? version_line.mid(8).toInt() : 0;
    if (version >= 18 && version <= 21) {
      if (!hm::stitching::ParseControlPointSelection(fields.value("control-point-selection").toStdString()).ok()) {
        load_error_ =
            "The saved calibration has invalid control point selection metadata. Recalibrate before leveling.";
        return;
      }
      version -= 4;
    }
    // Versions 10 and 11 add selected-frame and manual-match provenance.
    // Versions 12 and 13 add input lens correction; 14 and 15 add match filtering;
    // 16 and 17 bind independent optics to each source camera.
    // Rotation keeps its version-9 representation.
    if (version < 2 || version > 17 || fields.value("mapping-backend") != "nona") {
      load_error_ = "Leveling requires saved NONA calibration metadata. Run stitching calibration first.";
      return;
    }
    if (expected_camera_ && version < 7) {
      load_error_ =
          "This older calibration has no camera-model metadata. Recalibrate once with the current camera settings before leveling the rink.";
      return;
    }
    if (version >= 16) {
      const auto cameras = hm::stitching::ParseStitchInputCameras(fields.value("input-cameras").toStdString());
      if (!cameras.ok() || cameras->size() != 2) {
        load_error_ = "The saved calibration has invalid per-camera optics metadata. Recalibrate before leveling.";
        return;
      }
      if (expected_camera_ && *cameras != expected_camera_->input_cameras) {
        load_error_ = "The camera optics differ from the saved calibration. Recalibrate before leveling the rink.";
        return;
      }
    } else if (expected_camera_) {
      bool horizontal_ok = false, vertical_ok = false;
      const double horizontal = fields.value("camera-horizontal-fov").toDouble(&horizontal_ok);
      const double vertical = fields.value("camera-vertical-fov").toDouble(&vertical_ok);
      const auto lens = hm::stitching::ParseStitchInputLens(fields.value("input-lens", "{}").toStdString());
      if (!lens.ok() || *lens != expected_camera_->input_lens || !horizontal_ok || !vertical_ok ||
          fields.value("camera-configuration").toStdString() != expected_camera_->configuration ||
          horizontal != expected_camera_->horizontal_fov || vertical != expected_camera_->vertical_fov) {
        load_error_ =
            "The camera model, FOV or input lens differs from the saved calibration. Recalibrate before leveling the rink.";
        return;
      }
    }
    // Versions 2-7 predate the shared camera-space rotation and imply zero.
    for (size_t index = 0; index < published_rotation_.size(); ++index) {
      const QString key = QString("projection-rotation-%1").arg(index);
      if (version < 8 && !fields.contains(key))
        continue;
      bool ok = false;
      published_rotation_[index] = fields.value(key).toDouble(&ok);
      if (!ok || !std::isfinite(published_rotation_[index]) || std::abs(published_rotation_[index]) > 180) {
        load_error_ = "The saved calibration rotation is invalid. Recalibrate before leveling.";
        return;
      }
    }
  }
  if (!writeFile(
          QDir(temporary_.path() + "/_hockeymon").filePath("sphere.pto"), QByteArray::fromStdString(project_.pto))) {
    load_error_ = "Could not prepare the calibration project.";
    return;
  }
  for (size_t camera = 0; camera < canvases_.size(); ++camera) {
    if (!canvases_[camera]->setImage(
            QDir(temporary_.path() + "/_hockeymon").filePath(camera == 0 ? "left.png" : "right.png")) ||
        canvases_[camera]->imageSize() != QSize(project_.image_sizes[camera][0], project_.image_sizes[camera][1])) {
      load_error_ = "Saved camera image dimensions do not match the calibration. Run stitching calibration again.";
      return;
    }
  }
}

std::array<double, 3> RinkLevelingDialog::rotationDegrees() const {
  return {angle_spins_[0]->value(), angle_spins_[1]->value(), angle_spins_[2]->value()};
}

void RinkLevelingDialog::setBusy(bool busy) {
  busy_ = busy;
  const bool enabled = !busy && load_error_.isEmpty();
  tabs_->setEnabled(enabled);
  for (auto* canvas : canvases_)
    canvas->setEnabled(enabled);
  for (auto* spin : angle_spins_)
    spin->setEnabled(enabled);
  post_method_check_->setEnabled(enabled);
  landmarks_button_->setEnabled(enabled && !in_progress_calibration_);
  blend_preview_check_->setEnabled(enabled);
  previous_button_->setEnabled(enabled);
  next_button_->setEnabled(enabled);
  accept_button_->setEnabled(enabled && previewed_);
}

void RinkLevelingDialog::fail(const QString& message) {
  preview_requested_ = false;
  setBusy(false);
  status_->setText(message);
}

void RinkLevelingDialog::invalidatePreview() {
  previewed_ = false;
  if (accept_button_)
    accept_button_->setEnabled(false);
  preview_canvas_->hide();
  preview_hint_->show();
}

void RinkLevelingDialog::switchMethod(bool corners) {
  estimate_timer_.stop();
  preview_requested_ = false;
  restoring_marks_ = true;
  auto& saved = corner_method_ ? corner_marks_ : post_marks_;
  for (size_t camera = 0; camera < canvases_.size(); ++camera)
    saved[camera] = canvases_[camera]->points();
  corner_method_ = corners;
  const auto& restored = corner_method_ ? corner_marks_ : post_marks_;
  for (size_t camera = 0; camera < canvases_.size(); ++camera) {
    canvases_[camera]->setLineSelectionMode(corner_method_ ? 2 : 8);
    canvases_[camera]->setPoints(restored[camera]);
  }
  // Changing the tilt method does not reset the user's view direction.
  for (size_t index = 1; index < angle_spins_.size(); ++index) {
    const QSignalBlocker blocked(angle_spins_[index]);
    angle_spins_[index]->setValue(initial_rotation_[index]);
  }
  tabs_->setCurrentIndex(0);
  restoring_marks_ = false;
  selectionChanged();
}

void RinkLevelingDialog::updateInstructions() {
  if (landmarks_estimated_) {
    instructions_->setText(
        "Saved rink landmarks supplied these angles; no points need to be entered again. "
        "The camera tabs show the saved marks in yellow. Edit them in Rink map and goals. "
        "Inspect Preview, then choose Use angles. Placing new points starts a manual estimate.");
    return;
  }
  instructions_->setText(
      corner_method_
          ? "Select four corners of a rectangle on the ice: two at one end in Left camera, then two at the other "
            "end in Right camera. Use where the red goal line meets the boards at ice level. "
            "Click the same side board first in both images. "
            "Scroll to zoom, drag to pan, and drag numbered points to adjust them."
          : "Mark the top and bottom of at least three tall, upright wall or glass posts, spread across both cameras. "
            "Each pair of clicks marks one post. Avoid rink corners, sloping beams and short marks. "
            "Scroll to zoom, drag the image to pan, and drag a numbered point to adjust it.");
}

void RinkLevelingDialog::navigate(int direction) {
  if (busy_ || !load_error_.isEmpty())
    return;
  const int target = (tabs_->currentIndex() + direction + tabs_->count()) % tabs_->count();
  if (target == 2)
    requestPreview();
  else
    tabs_->setCurrentIndex(target);
}

void RinkLevelingDialog::requestPreview() {
  if (busy_ || !load_error_.isEmpty())
    return;
  if (corner_method_ && !landmarks_estimated_ &&
      (canvases_[0]->points().size() != 2 || canvases_[1]->points().size() != 2)) {
    fail("Select two rectangle corners in each camera image before continuing to Preview.");
    return;
  }
  preview_requested_ = true;
  const bool has_marks = !canvases_[0]->points().isEmpty() || !canvases_[1]->points().isEmpty();
  if (has_marks && !estimated_ && !manual_angles_) {
    estimate_timer_.stop();
    estimate();
    return;
  }
  preview_requested_ = false;
  if (previewed_)
    tabs_->setCurrentIndex(2);
  else
    preview();
}

void RinkLevelingDialog::selectionChanged() {
  if (restoring_marks_)
    return;
  landmarks_estimated_ = false;
  for (auto* canvas : canvases_)
    canvas->setReferenceMarks({});
  updateInstructions();
  estimated_ = false;
  manual_angles_ = false;
  preview_requested_ = false;
  if (!accept_button_)
    return;
  invalidatePreview();
  if (corner_method_) {
    const auto left = canvases_[0]->points().size();
    const auto right = canvases_[1]->points().size();
    if (left != 2 || right != 2) {
      estimate_timer_.stop();
      status_->setText(
          QString("Rectangle corners: Left %1/2, Right %2/2. Select the same side board first.").arg(left).arg(right));
      return;
    }
    status_->setText("Updating pitch and roll from the four rectangle corners…");
    estimate_timer_.start();
    return;
  }
  const auto count = canvases_[0]->points().size() / 2 + canvases_[1]->points().size() / 2;
  const bool complete_pairs = std::all_of(canvases_.begin(), canvases_.end(), [](const auto* canvas) {
    return canvas->points().size() >= 2 && canvas->points().size() % 2 == 0;
  });
  if (count < 3 || !complete_pairs) {
    estimate_timer_.stop();
    status_->setText(QString("%1 complete posts selected. Use at least three, spread across both cameras.").arg(count));
    return;
  }
  status_->setText("Updating pitch and roll from the selected posts…");
  estimate_timer_.start();
}

void RinkLevelingDialog::startTool(
    const QString& program,
    const QStringList& arguments,
    const QByteArray& input,
    std::function<void(const QByteArray&)> completed) {
  static const QMap<QString, QString> overrides = {
      {"pano_trafo", "HM_PANO_TRAFO"},
      {"pano_modify", "HM_PANO_MODIFY"},
      {"nona", "HM_NONA"},
  };
  const auto override = overrides.find(program);
  if (override == overrides.end()) {
    fail(QString("Unsupported rink leveling tool: %1").arg(program));
    return;
  }
  const auto resolved =
      hm::stitching::HuginProject::ResolveExecutable(override.value().toStdString(), program.toStdString());
  if (!resolved.ok()) {
    fail(QString::fromStdString(resolved.status().ToString()));
    return;
  }
  const QString executable = QString::fromStdString(*resolved);
  const bool renderer = program == "nona";
  setBusy(true);
  auto* process = new QProcess(this);
  process_ = process;
  process_stdout_.clear();
  process_stderr_.clear();
  process_progress_partial_.clear();
  process->setWorkingDirectory(temporary_.path() + "/_hockeymon");
  if (renderer)
    process->setProcessChannelMode(QProcess::MergedChannels);
  QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
  environment.insert("LC_ALL", "C");
  process->setProcessEnvironment(environment);
  auto* timeout = new QTimer(process);
  timeout->setSingleShot(true);
  connect(timeout, &QTimer::timeout, process, [process]() { process->kill(); });
  connect(process, &QProcess::started, this, [process, input, timeout, renderer]() {
    process->write(input);
    process->closeWriteChannel();
    if (!renderer)
      timeout->start(60000);
  });
  auto collect_output = [this, process, renderer]() {
    if (process != process_)
      return;
    const QByteArray stdout_chunk = process->readAllStandardOutput();
    const QByteArray stderr_chunk = renderer ? QByteArray() : process->readAllStandardError();
    if (!renderer) {
      process_stdout_ += stdout_chunk;
      process_stderr_ += stderr_chunk;
      return;
    }
    const QByteArray chunk = stdout_chunk + stderr_chunk;
    process_stderr_ += chunk;
    if (process_stderr_.size() > kRendererDiagnosticTailBytes)
      process_stderr_.remove(0, process_stderr_.size() - kRendererDiagnosticTailBytes);
    QByteArray progress = process_progress_partial_ + chunk;
    progress.replace('\r', '\n');
    const auto lines = progress.split('\n');
    for (auto line = lines.crbegin(); line != lines.crend(); ++line) {
      const QString stage = QString::fromUtf8(*line).trimmed();
      if (!stage.isEmpty()) {
        status_->setText(QString("Rendering preview — %1…").arg(stage));
        break;
      }
    }
    const qsizetype newline = progress.lastIndexOf('\n');
    process_progress_partial_ = newline < 0 ? progress : progress.mid(newline + 1);
    if (process_progress_partial_.size() > kRendererProgressPartialBytes)
      process_progress_partial_ = process_progress_partial_.right(kRendererProgressPartialBytes);
  };
  connect(process, &QProcess::readyReadStandardOutput, this, collect_output);
  connect(process, &QProcess::readyReadStandardError, this, collect_output);
  connect(process, &QProcess::errorOccurred, this, [this, process, program](QProcess::ProcessError error) {
    if (error == QProcess::FailedToStart) {
      process_ = nullptr;
      process->deleteLater();
      fail(QString("Could not start %1: %2").arg(program, process->errorString()));
    }
  });
  connect(
      process,
      qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
      this,
      [this, process, program, completed, timeout, renderer, collect_output](int code, QProcess::ExitStatus status) {
        timeout->stop();
        collect_output();
        const QByteArray output = std::move(process_stdout_);
        const QString error = QString::fromUtf8(std::move(process_stderr_)).right(1500);
        process_ = nullptr;
        process->deleteLater();
        if (code != 0 || status != QProcess::NormalExit) {
          fail(QString("%1 %2. %3").arg(program, renderer ? "failed" : "failed or timed out", error));
          return;
        }
        setBusy(false);
        completed(output);
      });
  process->start(executable, arguments);
}

void RinkLevelingDialog::estimate() {
  if (busy_ || !load_error_.isEmpty())
    return;
  // A pause while dragging a point must not disable the canvas before it can
  // receive the release event. Wait until the interaction ends, then apply the
  // normal debounce to the final endpoint position.
  if (std::any_of(
          canvases_.begin(), canvases_.end(), [](const auto* canvas) { return canvas->pointerInteractionActive(); })) {
    estimate_timer_.start();
    return;
  }
  std::vector<hm::stitching::RinkLevelingLine> lines;
  for (size_t camera = 0; camera < canvases_.size(); ++camera) {
    const auto& points = canvases_[camera]->points();
    if (corner_method_ ? points.size() != 2 : (points.size() < 2 || points.size() % 2)) {
      fail(
          corner_method_ ? "Select two rectangle corners in each camera image."
                         : "Mark complete top/bottom pairs in both camera images.");
      return;
    }
    for (qsizetype index = 0; index < points.size(); index += 2)
      lines.push_back(
          {camera,
           {double(points[index].x()), double(points[index].y())},
           {double(points[index + 1].x()), double(points[index + 1].y())}});
  }
  const auto method =
      corner_method_ ? hm::stitching::RinkLevelingMethod::kRinkCorners : hm::stitching::RinkLevelingMethod::kPosts;
  const auto input = hm::stitching::FormatRinkLevelingPoints(lines, project_.image_sizes, method);
  if (!input.ok()) {
    fail(QString::fromStdString(input.status().ToString()));
    return;
  }
  status_->setText("Estimating pitch and roll from the calibrated viewing rays…");
  startTool(
      "pano_trafo",
      {"sphere.pto"},
      QByteArray::fromStdString(*input),
      [this, count = lines.size(), method](const QByteArray& output) {
        const auto rays = hm::stitching::ParseRinkLevelingRays(output.toStdString(), count, method);
        if (!rays.ok()) {
          fail(QString::fromStdString(rays.status().ToString()));
          return;
        }
        std::array<double, 3> rotation;
        QString message;
        double rectangle_mismatch = 0;
        if (corner_method_) {
          const auto result =
              hm::stitching::EstimateRinkLevelingFromCorners(*rays, published_rotation_, angle_spins_[0]->value());
          if (!result.ok()) {
            fail(QString::fromStdString(result.status().ToString()));
            return;
          }
          rotation = result->rotation_degrees;
          rectangle_mismatch = result->orthogonality_error_degrees;
          message = QString("Used four corners; rectangle angle mismatch %1°. Use Next to inspect Preview.")
                        .arg(result->orthogonality_error_degrees, 0, 'f', 2);
        } else {
          const auto result = hm::stitching::EstimateRinkLeveling(*rays, published_rotation_, angle_spins_[0]->value());
          if (!result.ok()) {
            fail(QString::fromStdString(result.status().ToString()));
            return;
          }
          rotation = result->rotation_degrees;
          message = QString("Used %1 of %2 posts; RMS angular residual %3°. Use Next to inspect Preview.")
                        .arg(result->inlier_indices.size())
                        .arg(count)
                        .arg(result->rms_residual_degrees, 0, 'f', 2);
        }
        auto apply_estimate = [this, rotation, message]() {
          for (size_t index = 0; index < angle_spins_.size(); ++index) {
            const QSignalBlocker blocked(angle_spins_[index]);
            angle_spins_[index]->setValue(rotation[index]);
          }
          estimated_ = true;
          status_->setText(message);
          if (preview_requested_)
            requestPreview();
        };
        if (rectangle_mismatch <= 10) {
          apply_estimate();
          return;
        }
        auto* confirmation = new QMessageBox(
            QMessageBox::Warning,
            "Check rectangle points",
            QString(
                "The rectangle check found an angle mismatch of %1°. Camera calibration or point placement "
                "can cause this mismatch.\n\nUse these points anyway and inspect the preview, or return to "
                "the camera images to adjust them.")
                .arg(rectangle_mismatch, 0, 'f', 2),
            QMessageBox::NoButton,
            this);
        confirmation->setObjectName("rinkLevelingRectangleWarning");
        confirmation->setAttribute(Qt::WA_DeleteOnClose);
        confirmation->setInformativeText(
            QString(
                "If the points are correct, check the camera's FOV setting. Stabilization such as HyperSmooth "
                "can narrow the recorded field of view. ") +
            (in_progress_calibration_
                 ? "To change camera settings, return to the points, choose Cancel calibration, then recalibrate."
                 : "To change camera settings, return to the points, choose Cancel, then recalibrate."));
        auto* use_points = confirmation->addButton("Use points anyway", QMessageBox::AcceptRole);
        auto* select_again = confirmation->addButton("Select points again", QMessageBox::RejectRole);
        use_points->setIcon(action_icon(ActionIcon::Apply));
        select_again->setIcon(action_icon(ActionIcon::Reset));
        confirmation->setDefaultButton(select_again);
        confirmation->setEscapeButton(select_again);
        rectangle_confirmation_ = confirmation;
        setBusy(true);
        // Keep the normal event loop running so backend completion can close
        // both dialogs without resuming an obsolete estimate.
        connect(confirmation, &QDialog::finished, this, [this, confirmation, use_points, apply_estimate]() {
          rectangle_confirmation_ = nullptr;
          setBusy(false);
          if (confirmation->clickedButton() == use_points) {
            apply_estimate();
          } else {
            fail("Adjust the rectangle points, then continue to Preview. Use Clear to start over.");
            if (tabs_->currentIndex() == 2)
              tabs_->setCurrentIndex(0);
          }
        });
        confirmation->open();
      });
}

void RinkLevelingDialog::preview() {
  if (busy_ || !load_error_.isEmpty())
    return;
  estimate_timer_.stop();
  invalidatePreview();
  preview_started_ = CalibrationDialogTiming::Clock::now();
  status_->setText("Rendering a temporary still preview…");
  auto render_preview = [this](const QString& framed_project) {
    const auto canvas = hm::stitching::HuginProject::ParseCanvasSize(
        readProject(QDir(temporary_.path() + "/_hockeymon").filePath(framed_project)));
    if (!canvas.ok() || canvas->first == 0 || canvas->second == 0 || canvas->second > canvas->first * 4ULL) {
      fail(
          canvas.ok() ? "Saved preview canvas dimensions are invalid."
                      : QString::fromStdString(canvas.status().ToString()));
      return;
    }
    const size_t preview_width = std::min<size_t>(1600, canvas->first);
    const size_t preview_height =
        std::max<size_t>(1, size_t(std::llround(double(canvas->second) * preview_width / canvas->first)));
    startTool(
        "pano_modify",
        {QString("--canvas=%1x%2").arg(preview_width).arg(preview_height), "--output=preview.pto", framed_project},
        {},
        [this](const QByteArray&) {
          QFile::remove(QDir(temporary_.path() + "/_hockeymon").filePath("preview.png"));
          const QString seam = blend_preview_check_->isChecked() ? "--seam=blend" : "--seam=hard";
          startTool(
              "nona",
              {"-v", "-m", "PNG", "--ignore-exposure", seam, "-o", "preview.png", "preview.pto"},
              {},
              [this](const QByteArray&) {
                if (!preview_canvas_->setImage(QDir(temporary_.path() + "/_hockeymon").filePath("preview.png"))) {
                  fail("Hugin did not produce a readable preview.");
                  return;
                }
                preview_canvas_->fitImage();
                previewed_ = true;
                preview_hint_->hide();
                preview_canvas_->show();
                tabs_->setCurrentIndex(2);
                preview_canvas_->fitImage();
                accept_button_->setEnabled(true);
                timing_.report(
                    "leveling-preview", preview_started_, blend_preview_check_->isChecked() ? "blend" : "hard");
                status_->setText(
                    landmarks_estimated_
                        ? "Reused saved landmarks. Inspect the walls and both rink ends, then Use angles when satisfied."
                        : "Inspect the walls and both rink ends. Use angles when satisfied, or Prev to adjust the marks.");
              });
        });
  };

  if (in_progress_calibration_) {
    auto framing = preview_projection_framing_;
    framing.rotation_degrees = rotationDegrees();
    const auto arguments = hm::stitching::HuginProject::ProjectionPanoModifyArguments(
        *preview_projection_,
        preview_projection_parameters_,
        framing,
        "preview-framed.pto",
        ".autooptimiser_out.aligned.pto");
    if (!arguments.ok()) {
      fail(QString::fromStdString(arguments.status().ToString()));
      return;
    }
    QStringList qt_arguments;
    for (const std::string& argument : *arguments)
      qt_arguments.push_back(QString::fromStdString(argument));
    startTool(
        "pano_modify", qt_arguments, {}, [render_preview](const QByteArray&) { render_preview("preview-framed.pto"); });
    return;
  }

  const auto delta = hm::stitching::RinkLevelingRotationDelta(published_rotation_, rotationDegrees());
  if (!delta.ok()) {
    fail(QString::fromStdString(delta.status().ToString()));
    return;
  }
  const QString rotation = QString("--rotate=%1,%2,%3")
                               .arg((*delta)[0], 0, 'g', 16)
                               .arg((*delta)[1], 0, 'g', 16)
                               .arg((*delta)[2], 0, 'g', 16);
  startTool(
      "pano_modify",
      {rotation, "--output=preview-framed.pto", "autooptimiser_out.pto"},
      {},
      [render_preview](const QByteArray&) { render_preview("preview-framed.pto"); });
}

void RinkLevelingDialog::acceptAngles() {
  if (busy_ || !previewed_)
    return;
  const auto report = qScopeGuard(
      [this, started = CalibrationDialogTiming::Clock::now()] { timing_.report("leveling-accept", started); });
  if (in_progress_calibration_) {
    if (inProgressSourceRevision(game_directory_) != source_revision_) {
      fail("The in-progress calibration changed. Skip leveling and retry calibration.");
      accept_button_->setEnabled(false);
      return;
    }
    accept();
    return;
  }
  const auto lock = hm::stitching::try_lock_canvas_constraint_artifacts(game_directory_.toStdString());
  if (!lock.ok() || !*lock) {
    fail("The stitching calibration is being updated. Cancel and reopen after it finishes.");
    return;
  }
  const auto config_lock = hm::stitching::GameConfigTransactionLock::TryAcquire(game_directory_.toStdString());
  if (!config_lock.ok() || sourceRevision(game_directory_) != source_revision_) {
    fail("The stitching calibration changed. Cancel and reopen the dialog before applying angles.");
    accept_button_->setEnabled(false);
    return;
  }
  accept();
}

void RinkLevelingDialog::reject() {
  if (landmark_job_)
    landmark_job_->cancelled = true;
  estimate_timer_.stop();
  preview_requested_ = false;
  if (rectangle_confirmation_) {
    rectangle_confirmation_->disconnect(this);
    rectangle_confirmation_->close();
    rectangle_confirmation_ = nullptr;
  }
  if (process_) {
    process_->disconnect(this);
    process_->kill();
    process_->waitForFinished(3000);
    process_->deleteLater();
    process_ = nullptr;
  }
  QDialog::reject();
}

void RinkLevelingDialog::useSavedLandmarks() {
  if (busy_ || !load_error_.isEmpty() || in_progress_calibration_)
    return;
  estimate_timer_.stop();
  invalidatePreview();
  landmarks_estimated_ = false;
  for (auto* canvas : canvases_)
    canvas->setReferenceMarks({});
  updateInstructions();
  setBusy(true);
  status_->setText("Checking saved landmarks against this calibration…");
  landmark_job_ = std::make_shared<LandmarkJob>();
  const auto job = landmark_job_;
  const auto directory = game_directory_;
  const auto revision = source_revision_;
  const auto rotation = published_rotation_;
  const double yaw = angle_spins_[0]->value();
  landmark_worker_ = QThread::create([job, directory, revision, rotation, yaw] {
    const auto work = [&]() -> absl::StatusOr<hm::stitching::RinkCornerLevelingEstimate> {
      if (sourceRevision(directory) != revision)
        return absl::FailedPreconditionError("Calibration changed. Reopen leveling before using saved landmarks.");
      auto snapshot = LoadRinkMapSnapshot(directory);
      if (!snapshot.ok())
        return snapshot.status();
      if (!snapshot->saved_map)
        return absl::FailedPreconditionError(
            "No saved rink landmarks. Save a partial or reviewed map in Rink map and goals first.");
      auto document = hm::stitching::ParseRinkMap(*snapshot->saved_map);
      if (!document.ok())
        return document.status();
      if (document->generation != snapshot->generation ||
          document->calibration_revision != snapshot->revision.toStdString())
        return absl::FailedPreconditionError(
            "Saved landmarks belong to a different calibration. Review and save the map again.");
      auto result = UpdateRinkMap(*snapshot, *document, false, [job] { return job->cancelled.load(); });
      if (!result.ok())
        return result.status();
      if (job->cancelled || sourceRevision(directory) != revision)
        return absl::CancelledError("Landmark leveling stopped or calibration changed; no angles were applied.");
      for (const auto& mark : result->document.observations) {
        if (!mark.enabled)
          continue;
        ScoreboardSelectionCanvas::ReferenceMark reference;
        reference.arc = mark.arc;
        for (const auto& point : mark.pixels)
          reference.points.push_back({point.x, point.y});
        job->marks[mark.camera].push_back(std::move(reference));
      }
      return RinkLandmarkLeveling(*result, rotation, yaw);
    };
    job->result = work();
  });
  connect(landmark_worker_, &QThread::finished, this, [this, job] {
    auto* completed = landmark_worker_;
    landmark_worker_ = nullptr;
    completed->deleteLater();
    landmark_job_.reset();
    setBusy(false);
    if (job->cancelled)
      return;
    if (!job->result || !job->result->ok()) {
      fail(
          job->result ? QString::fromStdString(job->result->status().ToString()) : "Landmark leveling did not finish.");
      return;
    }
    const auto& estimate = **job->result;
    for (size_t i = 0; i < angle_spins_.size(); ++i) {
      const QSignalBlocker blocked(angle_spins_[i]);
      angle_spins_[i]->setValue(estimate.rotation_degrees[i]);
    }
    landmarks_estimated_ = estimated_ = true;
    manual_angles_ = false;
    restoring_marks_ = true;
    for (size_t camera = 0; camera < canvases_.size(); ++camera) {
      canvases_[camera]->clearPoints();
      canvases_[camera]->setReferenceMarks(job->marks[camera]);
    }
    restoring_marks_ = false;
    updateInstructions();
    instructions_->setText(
        instructions_->text() +
        QString(" Rectangle angle mismatch: %1°.").arg(estimate.orthogonality_error_degrees, 0, 'f', 2));
    requestPreview();
  });
  landmark_worker_->start();
}

void RinkLevelingDialog::cancelCalibration() {
  calibration_cancellation_requested_ = true;
  reject();
}

void RinkLevelingDialog::closeAfterBackendCompletion() {
  closed_after_backend_completion_ = true;
  reject();
}
