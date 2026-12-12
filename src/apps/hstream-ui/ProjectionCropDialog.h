#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QProcess>
#include <QtCore/QRectF>
#include <QtCore/QTemporaryDir>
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
  QByteArray sourceRevision() const {
    return preview_ready_ ? source_revision_ : QByteArray();
  }
  // Records of this dialog's own work: crop-open, crop-preview, crop-estimate
  // and crop-accept.
  void setTimingSink(CalibrationDialogTiming::Sink sink) {
    timing_.setSink(std::move(sink));
  }

 protected:
  void reject() override;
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
  void stopTool();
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
  QSize preview_size_;
  std::shared_ptr<std::atomic<bool>> crop_preview_cancelled_;
  std::future<absl::StatusOr<ProjectionCropPreview>> crop_preview_;
  std::array<double, 4> manual_crop_;
  std::array<double, 4> auto_crop_{0, 1, 0, 1};
  std::array<double, 2> saved_horizontal_{};
  QString displayed_mode_;
  bool manual_edited_{false};
  bool manual_waiting_for_auto_{false};
  bool preview_ready_{false};
  bool auto_ready_{false};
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
