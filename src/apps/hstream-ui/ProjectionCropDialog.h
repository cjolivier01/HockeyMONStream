#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QProcess>
#include <QtCore/QRectF>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>
#include <QtGui/QImage>
#include <QtWidgets/QDialog>

#include <array>
#include <atomic>
#include <functional>
#include <future>
#include <memory>

#include "hstream/src/libs/stitching/GameConfig.h"
#include "src/apps/hstream-ui/CalibrationDialogTiming.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;

struct ProjectionCropPreview {
  std::array<double, 4> crop;
  QImage rink_mask;
};

absl::StatusOr<ProjectionCropPreview> readProjectionCropPreview(
    const std::filesystem::path& game,
    const std::filesystem::path& project,
    const std::filesystem::path& preview,
    const std::function<bool()>& cancelled = {});

// The image is a bounded offline preview. Crop coordinates are fractions of
// the full projected canvas, independent of widget size and preview resolution.
class ProjectionCropCanvas : public QWidget {
 public:
  explicit ProjectionCropCanvas(QWidget* parent = nullptr);
  void setImage(const QImage& image);
  void setRinkMask(const QImage& overlay);
  void setMaskVisible(bool visible);
  void zoomBy(double factor, const QPointF& anchor);
  void fitImage();
  void setPlaceholderMessage(const QString& message);
  void setCrop(const std::array<double, 4>& crop, bool editable, bool keep_full_width);
  const std::array<double, 4>& crop() const {
    return crop_;
  }
  QRectF imageRect() const;
  std::function<void(const std::array<double, 4>&)> cropChanged;

 protected:
  bool event(QEvent*) override;
  void wheelEvent(QWheelEvent*) override;
  void paintEvent(QPaintEvent*) override;
  void mousePressEvent(QMouseEvent*) override;
  void mouseMoveEvent(QMouseEvent*) override;
  void mouseReleaseEvent(QMouseEvent*) override;

 private:
  QRectF cropRect() const;
  int hitTest(const QPointF& point) const;
  void centerOn(QPointF point);
  QImage image_;
  QImage rink_mask_;
  bool show_mask_{false};
  double zoom_{1};
  QPointF center_{0.5, 0.5};
  Qt::MouseButton pan_button_{Qt::NoButton};
  QPointF pan_center_;
  QString placeholder_message_{"Preparing crop preview…"};
  std::array<double, 4> crop_{0, 1, 0, 1};
  bool editable_{false};
  bool keep_full_width_{false};
  int dragged_{0};
  QPointF press_;
  std::array<double, 4> drag_start_{};
};

class ProjectionCropDialog : public QDialog {
 public:
  ProjectionCropDialog(
      const QString& game_directory,
      const hm::stitching::StitchProjectionFraming& framing,
      const QString& projection,
      const std::vector<double>& projection_parameters,
      const hm::stitching::StitchCameraSelection& camera,
      const QString& preview_unavailable_reason = {},
      QWidget* parent = nullptr,
      bool in_progress_calibration = false,
      bool apply_on_accept = false);
  ~ProjectionCropDialog() override;
  // Advisory preflight using the same metadata validation as the preview. The
  // caller holds the artifact lock or supplies a private calibration snapshot.
  static QString savedCalibrationPreviewError(
      const QString& game_directory,
      const hm::stitching::StitchProjectionFraming& framing,
      const QString& projection,
      const std::vector<double>& projection_parameters,
      const hm::stitching::StitchCameraSelection& camera);
  hm::stitching::StitchProjectionFraming framing() const;
  void closeAfterBackendCompletion();
  bool closedAfterBackendCompletion() const {
    return backend_completed_;
  }
  std::string geometry() const {
    return geometry_;
  }
  // The revision of the calibration this choice was made against, from the
  // moment its snapshot has been validated: a solve's Use crop does not wait
  // for the preview, and outside a solve Use crop is available until the
  // render starts. Empty when there is no preview to make the choice against.
  QByteArray sourceRevision() const {
    return snapshot_ready_ ? source_revision_ : QByteArray();
  }
  // Every way out of the dialog: Use crop, Cancel, the window's close button
  // and the backend ending the run.
  void done(int result) override;
  // The Auto estimate runs on a thread of its own with the game directory
  // (empty during a solve), the preview project, the rendered preview and a
  // callback that says whether it was cancelled. Tests replace it to hold it
  // open; an empty function restores the real one.
  using Estimate = std::function<absl::StatusOr<ProjectionCropPreview>(
      const std::filesystem::path&,
      const std::filesystem::path&,
      const std::filesystem::path&,
      const std::function<bool()>&)>;
  static void setEstimateForTesting(Estimate estimate);
  // Records of this dialog's own work: crop-open, crop-preview, crop-estimate
  // and crop-accept.
  void setTimingSink(CalibrationDialogTiming::Sink sink) {
    timing_.setSink(std::move(sink));
  }

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  void syncControls();
  void seedManualFromMode(const QString& source_mode);
  void seedManualFromAuto();
  void loadPreview();
  void renderPreview(
      bool calculate_auto_crop,
      CalibrationDialogTiming::Clock::time_point started = CalibrationDialogTiming::Clock::now());
  void runTool(
      const QString& program,
      const QStringList& arguments,
      std::function<void()> completed,
      std::function<void(const QString&)> failed = {});
  void previewFailed(const QString& message);
  void acceptCrop();
  // The status line. A refusal at Use crop stays in it until the next answer or
  // the next rerender the operator asks for: the render and the estimate that
  // were running go on, and their progress would write over it.
  void setStatus(const QString& text);
  void refuse(const QString& text);
  void stopTool();
  void startEstimate();
  void pollEstimate();
  // Cancels a running estimate, waits a bounded time for it to finish reading
  // files and lets go of it. The only wait for an estimate: done() and the
  // destructor both come here, and the second finds nothing left to wait for.
  void stopEstimate();
  struct EstimateFlags {
    std::atomic<bool> cancelled{false};
    // Set when the estimate first asks whether it was cancelled. Before that
    // it reads the dialog's preview files and, outside a solve, the game's
    // saved masks under the artifact lock. Afterwards it touches neither.
    std::atomic<bool> asked{false};
  };
  CalibrationDialogTiming timing_;
  QString game_directory_;
  bool in_progress_calibration_{false};
  bool backend_completed_{false};
  std::string geometry_;
  hm::stitching::StitchProjectionFraming initial_;
  QString projection_;
  std::vector<double> projection_parameters_;
  hm::stitching::StitchCameraSelection camera_;
  QTemporaryDir temporary_;
  QByteArray source_revision_;
  QString refusal_;
  QSize preview_size_;
  std::shared_ptr<EstimateFlags> estimate_flags_;
  std::future<absl::StatusOr<ProjectionCropPreview>> estimate_;
  CalibrationDialogTiming::Clock::time_point estimate_started_;
  QTimer estimate_poll_;
  std::array<double, 4> manual_crop_;
  std::array<double, 4> auto_crop_{0, 1, 0, 1};
  std::array<double, 2> saved_horizontal_{};
  QString displayed_mode_;
  bool manual_edited_{false};
  bool manual_waiting_for_auto_{false};
  bool snapshot_ready_{false};
  bool preview_ready_{false};
  bool auto_ready_{false};
  // An estimate may still arrive: none has ended and the preview it needs has
  // not failed.
  bool auto_pending_{true};
  // A preview render is in flight, from its request to its picture or its
  // failure. Outside a solve Use crop waits for it.
  bool rendering_{false};
  bool finished_{false};
  bool rendered_blend_{false};
  ProjectionCropCanvas* canvas_{nullptr};
  QComboBox* mode_{nullptr};
  QCheckBox* keep_width_{nullptr};
  QCheckBox* show_mask_{nullptr};
  QWidget* navigation_{nullptr};
  QCheckBox* blend_preview_{nullptr};
  std::array<QDoubleSpinBox*, 4> edges_{};
  QLabel* coverage_{nullptr};
  QLabel* status_{nullptr};
  QPushButton* accept_{nullptr};
  QProcess* process_{nullptr};
  QByteArray process_output_tail_;
  QByteArray process_progress_partial_;
};
