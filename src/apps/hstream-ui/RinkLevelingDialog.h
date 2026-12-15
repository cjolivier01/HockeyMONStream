#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QPoint>
#include <QtCore/QPointer>
#include <QtCore/QProcess>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>
#include <QtCore/QVector>
#include <QtWidgets/QDialog>

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/RinkLeveling.h"
#include "src/apps/hstream-ui/CalibrationDialogTiming.h"

class QLabel;
class QPushButton;
class QDoubleSpinBox;
class QCheckBox;
class QMessageBox;
class QTabWidget;
class QThread;
class ScoreboardSelectionCanvas;

// Offline calibration only: reads a locked snapshot, runs Hugin on temporary
// still images, and returns an angle. Never writes game configuration/artifacts.
class RinkLevelingDialog : public QDialog {
 public:
  RinkLevelingDialog(
      const QString& game_directory,
      const std::array<double, 3>& current_rotation,
      QWidget* parent = nullptr,
      std::optional<hm::stitching::StitchCameraSelection> expected_camera = std::nullopt,
      bool in_progress_calibration = false,
      std::optional<hm::stitching::StitchProjection> preview_projection = std::nullopt,
      std::vector<double> preview_projection_parameters = {},
      hm::stitching::StitchProjectionFraming preview_projection_framing = {});
  ~RinkLevelingDialog() override;
  QString loadError() const {
    return load_error_;
  }
  std::array<double, 3> rotationDegrees() const;
  QByteArray sourceRevision() const {
    return source_revision_;
  }
  // Caller holds artifact -> config locks when this is used at publication.
  static QByteArray sourceRevision(const QString& game_directory);
  static QByteArray inProgressSourceRevision(const QString& calibration_directory);
  // How many revisions this process has computed. Each one reads both stills,
  // so tests hold the paths that must not compute one to this count.
  static int sourceRevisionReadsForTesting();
  bool calibrationCancellationRequested() const {
    return calibration_cancellation_requested_;
  }
  bool closedAfterBackendCompletion() const {
    return closed_after_backend_completion_;
  }
  void closeAfterBackendCompletion();
  void useSavedLandmarks();
  // Records of this dialog's own work: leveling-open, leveling-preview and
  // leveling-accept. The snapshot is loaded during construction, so the first
  // record is delivered when the sink is set.
  void setTimingSink(CalibrationDialogTiming::Sink sink) {
    timing_.setSink(std::move(sink));
  }

 protected:
  void reject() override;
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  void loadSnapshot();
  void estimate();
  void preview();
  void selectionChanged();
  void switchMethod(bool corners);
  void updateInstructions();
  void navigate(int direction);
  void requestPreview();
  void invalidatePreview();
  void startTool(
      const QString& program,
      const QStringList& arguments,
      const QByteArray& input,
      std::function<void(const QByteArray&)> completed);
  void setBusy(bool busy);
  void fail(const QString& message);
  void acceptAngles();
  void cancelCalibration();

  CalibrationDialogTiming timing_;
  CalibrationDialogTiming::Clock::time_point preview_started_;
  QString game_directory_;
  QTemporaryDir temporary_;
  QString load_error_;
  QByteArray source_revision_;
  hm::stitching::RinkLevelingProject project_;
  std::array<double, 3> published_rotation_{};
  std::array<double, 3> initial_rotation_{};
  std::optional<hm::stitching::StitchCameraSelection> expected_camera_;
  bool in_progress_calibration_{false};
  std::optional<hm::stitching::StitchProjection> preview_projection_;
  std::vector<double> preview_projection_parameters_;
  hm::stitching::StitchProjectionFraming preview_projection_framing_;
  std::array<ScoreboardSelectionCanvas*, 2> canvases_{};
  std::array<QVector<QPoint>, 2> post_marks_;
  std::array<QVector<QPoint>, 2> corner_marks_;
  std::array<QDoubleSpinBox*, 3> angle_spins_{};
  QCheckBox* post_method_check_{nullptr};
  QLabel* instructions_{nullptr};
  QLabel* status_{nullptr};
  QTabWidget* tabs_{nullptr};
  ScoreboardSelectionCanvas* preview_canvas_{nullptr};
  QLabel* preview_hint_{nullptr};
  QCheckBox* blend_preview_check_{nullptr};
  QPushButton* next_button_{nullptr};
  QPushButton* previous_button_{nullptr};
  QPushButton* accept_button_{nullptr};
  QPushButton* landmarks_button_{nullptr};
  struct LandmarkJob;
  std::shared_ptr<LandmarkJob> landmark_job_;
  QThread* landmark_worker_{nullptr};
  bool landmarks_estimated_{false};
  QTimer estimate_timer_;
  QProcess* process_{nullptr};
  QByteArray process_stdout_;
  QByteArray process_stderr_;
  QByteArray process_progress_partial_;
  QPointer<QMessageBox> rectangle_confirmation_;
  bool busy_{false};
  bool estimated_{false};
  bool previewed_{false};
  bool corner_method_{true};
  bool restoring_marks_{false};
  bool manual_angles_{false};
  bool preview_requested_{false};
  bool calibration_cancellation_requested_{false};
  bool closed_after_backend_completion_{false};
};
