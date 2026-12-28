#include "src/apps/hstream-ui/ProjectionCropDialog.h"
#include "src/apps/hstream-ui/ActionIcons.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QRegularExpression>
#include <QtCore/QScopeGuard>
#include <QtCore/QSignalBlocker>
#include <QtCore/QStandardPaths>
#include <QtCore/QTimer>
#include <QtGui/QImageReader>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QWheelEvent>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QDoubleSpinBox>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <vector>

#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/RinkLeveling.h"
#include "src/apps/hstream-ui/PreviewDialogWindow.h"
#include "src/apps/hstream-ui/RinkLevelingDialog.h"
#include "src/apps/hstream-ui/ValueControlWheel.h"

namespace {
constexpr int kLeft = 1, kRight = 2, kTop = 4, kBottom = 8, kMove = 16;
constexpr int kRendererTimeoutMs = 20 * 60 * 1000;
constexpr int kRendererDiagnosticTailBytes = 64 * 1024;
constexpr int kRendererProgressPartialBytes = 4 * 1024;
constexpr double kMinimumSpan = 0.0001;
constexpr std::array<double, 4> kFullCrop{0, 1, 0, 1};

QByteArray readFile(const QString& path, qint64 limit = 16 * 1024 * 1024) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) && file.size() <= limit ? file.readAll() : QByteArray();
}

// The crop does not affect the projection's coordinate system.
hm::stitching::StitchProjectionFraming withoutCrop(hm::stitching::StitchProjectionFraming framing) {
  framing.crop = kFullCrop;
  framing.auto_crop = false;
  return framing;
}

// Whether a trim field already holds the value setValue(trim) would give it.
// The field rounds a value to its decimals and keeps it inside its range.
bool showsTrim(const QDoubleSpinBox& field, double trim) {
  return field.textFromValue(field.value()) == field.textFromValue(std::clamp(trim, field.minimum(), field.maximum()));
}

// Whether a trim field shows a number it has refused, and so not the value it
// holds. Undo and redo bring back a number without regard to the field's
// range, and one that is above the maximum by now stays in the field while
// its value stays what it was. An emptied field shows no number. The
// validator refuses it too once the opposite edge leaves the field a single
// value, and it is still a field about to be typed in.
bool showsRefusedNumber(const QDoubleSpinBox& field) {
  if (field.cleanText().isEmpty())
    return false;
  QString text = field.text();
  int cursor = 0;
  const QValidator::State state = field.validate(text, cursor);
  // A refused number fits again once the opposite edge has moved back far
  // enough. The validator accepts it then, but the field never took it: its
  // value is still the trim, and it would take the number at Return or when
  // the focus leaves it, as a trim the preview never showed. A number being
  // typed is not such a number: it is the field's value from the moment the
  // field accepts it.
  return state == QValidator::Invalid ||
      (state == QValidator::Acceptable &&
       field.textFromValue(field.valueFromText(field.text())) != field.textFromValue(field.value()));
}

// How long a dialog that is going away waits for a running estimate to finish
// what it reads in its first moments: the dialog's two preview files and,
// outside a solve, the game's saved masks under the artifact lock. Every way
// out waits once, in stopEstimate(): an accepted answer, Cancel, the close
// button, the backend ending the run and destruction.
constexpr auto kEstimateReadWait = std::chrono::seconds(2);

using EstimateFuture = std::future<absl::StatusOr<ProjectionCropPreview>>;

ProjectionCropDialog::Estimate& estimateOverride() {
  static ProjectionCropDialog::Estimate estimate;
  return estimate;
}

// A std::async future waits for its task when it is destroyed. An estimate
// that is still running when its dialog goes away has been cancelled, but a
// model it is loading cannot be interrupted, so its future is parked here
// instead of making a solve's Use crop, or Cancel, wait. Whatever is still
// running when the application object goes away is waited for then, before
// static destruction; the vector's own destructor covers a process without
// one.
std::mutex parked_estimates_mutex;
std::vector<EstimateFuture> parked_estimates;

void waitForParkedEstimates() {
  std::vector<EstimateFuture> waiting;
  {
    const std::lock_guard<std::mutex> lock(parked_estimates_mutex);
    waiting.swap(parked_estimates);
  }
}

void parkEstimate(EstimateFuture estimate) {
  static const bool registered = (qAddPostRoutine(waitForParkedEstimates), true);
  (void)registered;
  const std::lock_guard<std::mutex> lock(parked_estimates_mutex);
  parked_estimates.erase(
      std::remove_if(
          parked_estimates.begin(),
          parked_estimates.end(),
          [](const EstimateFuture& parked) {
            return parked.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
          }),
      parked_estimates.end());
  parked_estimates.push_back(std::move(estimate));
}
} // namespace

void ProjectionCropDialog::setEstimateForTesting(Estimate estimate) {
  estimateOverride() = std::move(estimate);
}

absl::StatusOr<ProjectionCropPreview> readProjectionCropPreview(
    const std::filesystem::path& game,
    const std::filesystem::path& project,
    const std::filesystem::path& preview,
    const std::function<bool()>& cancelled) {
  cv::Mat mask;
  const auto crop = hm::stitching::EstimatePanoramaCrop(game, project, preview, cancelled, &mask);
  if (!crop.ok())
    return crop.status();
  QImage overlay;
  if (!mask.empty() && cv::countNonZero(mask)) {
    // The detector and reviewed masks use nonzero pixels for ice. Keep a
    // transparent palette so the browser and Qt can draw the same layer.
    overlay = QImage(mask.data, mask.cols, mask.rows, mask.step, QImage::Format_Indexed8).copy();
    QList<QRgb> palette(256, qRgba(44, 210, 100, 100));
    palette[0] = qRgba(0, 0, 0, 0);
    overlay.setColorTable(palette);
  }
  return ProjectionCropPreview{*crop, overlay};
}

ProjectionCropCanvas::ProjectionCropCanvas(QWidget* parent) : QWidget(parent) {
  setObjectName("projectionCropCanvas");
  setMinimumSize(360, 220);
  setMouseTracking(true);
}

void ProjectionCropCanvas::setImage(const QImage& image) {
  if (image_.size() != image.size()) {
    fitImage();
    rink_mask_ = {};
  }
  image_ = image;
  setAccessibleDescription(image_.isNull() ? placeholder_message_ : QString());
  update();
}

void ProjectionCropCanvas::setRinkMask(const QImage& overlay) {
  rink_mask_ = overlay;
  update();
}

void ProjectionCropCanvas::setMaskVisible(bool visible) {
  show_mask_ = visible;
  update();
}

void ProjectionCropCanvas::centerOn(QPointF point) {
  center_ = QPointF(std::clamp(point.x(), 0.0, 1.0), std::clamp(point.y(), 0.0, 1.0));
  update();
}

void ProjectionCropCanvas::fitImage() {
  zoom_ = 1;
  centerOn({0.5, 0.5});
}

void ProjectionCropCanvas::zoomBy(double factor, const QPointF& anchor) {
  const auto before = imageRect();
  if (before.isEmpty() || dragged_ || pan_button_ != Qt::NoButton)
    return;
  zoom_ = std::clamp(zoom_ * factor, 1.0, 16.0);
  if (zoom_ == 1) {
    fitImage();
    return;
  }
  const auto after = imageRect();
  centerOn(
      center_ +
      QPointF(
          (anchor.x() - before.left()) / before.width() - (anchor.x() - after.left()) / after.width(),
          (anchor.y() - before.top()) / before.height() - (anchor.y() - after.top()) / after.height()));
}

void ProjectionCropCanvas::wheelEvent(QWheelEvent* event) {
  const int delta = event->pixelDelta().y() ? event->pixelDelta().y() : event->angleDelta().y();
  if (!image_.isNull() && delta) {
    zoomBy(std::pow(1.0015, delta), event->position());
    event->accept();
  } else {
    QWidget::wheelEvent(event);
  }
}

void ProjectionCropCanvas::setPlaceholderMessage(const QString& message) {
  placeholder_message_ = message;
  if (image_.isNull())
    setAccessibleDescription(message);
  update();
}

void ProjectionCropCanvas::setCrop(const std::array<double, 4>& crop, bool editable, bool keep_full_width) {
  crop_ = crop;
  editable_ = editable;
  keep_full_width_ = keep_full_width;
  update();
}

QRectF ProjectionCropCanvas::imageRect() const {
  if (image_.isNull())
    return {};
  const QSizeF available = QSizeF(size()) - QSizeF(32, 32);
  const double scale = std::min(available.width() / image_.width(), available.height() / image_.height());
  const QSizeF shown = QSizeF(image_.size()) * (scale * zoom_);
  return QRectF(
      QPointF(width() / 2.0 - center_.x() * shown.width(), height() / 2.0 - center_.y() * shown.height()), shown);
}

QRectF ProjectionCropCanvas::cropRect() const {
  const auto image = imageRect();
  return QRectF(
      image.left() + crop_[0] * image.width(),
      image.top() + crop_[2] * image.height(),
      (crop_[1] - crop_[0]) * image.width(),
      (crop_[3] - crop_[2]) * image.height());
}

void ProjectionCropCanvas::paintEvent(QPaintEvent*) {
  QPainter painter(this);
  painter.fillRect(rect(), QColor(18, 23, 29));
  if (image_.isNull()) {
    painter.setPen(QColor(210, 218, 225));
    painter.drawText(rect().adjusted(32, 24, -32, -24), Qt::AlignCenter | Qt::TextWordWrap, placeholder_message_);
    return;
  }
  painter.setRenderHint(QPainter::SmoothPixmapTransform);
  const auto image = imageRect(), crop = cropRect();
  painter.drawImage(image, image_);
  if (show_mask_ && !rink_mask_.isNull())
    painter.drawImage(image, rink_mask_);
  QPainterPath dim;
  dim.addRect(image);
  dim.addRect(crop);
  painter.fillPath(dim, QColor(0, 0, 0, 155));
  painter.setPen(QPen(QColor(86, 211, 255), 2));
  painter.setBrush(Qt::NoBrush);
  painter.drawRect(crop);
  if (!editable_)
    return;
  painter.setBrush(QColor(86, 211, 255));
  for (const auto point :
       {crop.topLeft(),
        crop.topRight(),
        crop.bottomLeft(),
        crop.bottomRight(),
        QPointF(crop.center().x(), crop.top()),
        QPointF(crop.center().x(), crop.bottom()),
        QPointF(crop.left(), crop.center().y()),
        QPointF(crop.right(), crop.center().y())}) {
    if (keep_full_width_ && (point.x() == crop.left() || point.x() == crop.right()))
      continue;
    painter.drawRect(QRectF(point - QPointF(4, 4), QSizeF(8, 8)));
  }
}

int ProjectionCropCanvas::hitTest(const QPointF& point) const {
  if (!editable_ || image_.isNull())
    return 0;
  const auto crop = cropRect();
  if (!crop.adjusted(-10, -10, 10, 10).contains(point))
    return 0;
  int edges = 0;
  if (!keep_full_width_) {
    if (std::abs(point.x() - crop.left()) <= 10)
      edges |= kLeft;
    else if (std::abs(point.x() - crop.right()) <= 10)
      edges |= kRight;
  }
  if (std::abs(point.y() - crop.top()) <= 10)
    edges |= kTop;
  else if (std::abs(point.y() - crop.bottom()) <= 10)
    edges |= kBottom;
  return edges ? edges : (crop.contains(point) ? kMove : 0);
}

bool ProjectionCropCanvas::event(QEvent* event) {
  if (event->type() == QEvent::UngrabMouse || event->type() == QEvent::WindowDeactivate ||
      event->type() == QEvent::Hide) {
    pan_button_ = Qt::NoButton;
    dragged_ = 0;
    unsetCursor();
  }
  return QWidget::event(event);
}

void ProjectionCropCanvas::mousePressEvent(QMouseEvent* event) {
  if (image_.isNull() || dragged_ || pan_button_ != Qt::NoButton ||
      (event->button() != Qt::LeftButton && event->button() != Qt::MiddleButton))
    return;
  press_ = event->position();
  if (event->button() == Qt::MiddleButton || event->modifiers().testFlag(Qt::ShiftModifier) ||
      !(dragged_ = hitTest(press_))) {
    pan_button_ = event->button();
    pan_center_ = center_;
    setCursor(Qt::ClosedHandCursor);
    event->accept();
    return;
  }
  drag_start_ = crop_;
  event->accept();
}

void ProjectionCropCanvas::mouseMoveEvent(QMouseEvent* event) {
  if (pan_button_ != Qt::NoButton) {
    const auto image = imageRect();
    if (!image.isEmpty()) {
      const auto delta = event->position() - press_;
      centerOn(pan_center_ - QPointF(delta.x() / image.width(), delta.y() / image.height()));
    }
    event->accept();
    return;
  }
  if (!dragged_) {
    const int hit = hitTest(event->position());
    setCursor(
        hit == kMove                                             ? Qt::SizeAllCursor
            : hit == kLeft || hit == kRight                      ? Qt::SizeHorCursor
            : hit == kTop || hit == kBottom                      ? Qt::SizeVerCursor
            : hit == (kLeft | kTop) || hit == (kRight | kBottom) ? Qt::SizeFDiagCursor
            : hit                                                ? Qt::SizeBDiagCursor
                                                                 : Qt::OpenHandCursor);
    return;
  }
  const auto image = imageRect();
  const QPointF delta = event->position() - press_;
  double dx = delta.x() / image.width(), dy = delta.y() / image.height();
  crop_ = drag_start_;
  if (dragged_ == kMove) {
    dx = keep_full_width_ ? 0 : std::clamp(dx, -crop_[0], 1 - crop_[1]);
    dy = std::clamp(dy, -crop_[2], 1 - crop_[3]);
    crop_[0] += dx;
    crop_[1] += dx;
    crop_[2] += dy;
    crop_[3] += dy;
  } else {
    if (dragged_ & kLeft)
      crop_[0] = std::clamp(crop_[0] + dx, 0.0, crop_[1] - kMinimumSpan);
    if (dragged_ & kRight)
      crop_[1] = std::clamp(crop_[1] + dx, crop_[0] + kMinimumSpan, 1.0);
    if (dragged_ & kTop)
      crop_[2] = std::clamp(crop_[2] + dy, 0.0, crop_[3] - kMinimumSpan);
    if (dragged_ & kBottom)
      crop_[3] = std::clamp(crop_[3] + dy, crop_[2] + kMinimumSpan, 1.0);
  }
  if (cropChanged)
    cropChanged(crop_);
  update();
  event->accept();
}

void ProjectionCropCanvas::mouseReleaseEvent(QMouseEvent* event) {
  if (event->button() == pan_button_ && pan_button_ != Qt::NoButton) {
    mouseMoveEvent(event);
    pan_button_ = Qt::NoButton;
    unsetCursor();
    event->accept();
  } else if (event->button() == Qt::LeftButton && dragged_) {
    mouseMoveEvent(event);
    dragged_ = 0;
    event->accept();
  }
}

ProjectionCropDialog::ProjectionCropDialog(
    const QString& game_directory,
    const hm::stitching::StitchProjectionFraming& framing,
    const QString& projection,
    const std::vector<double>& projection_parameters,
    const hm::stitching::StitchCameraSelection& camera,
    const QString& preview_unavailable_reason,
    QWidget* parent,
    bool in_progress_calibration,
    bool apply_on_accept)
    : QDialog(parent, Qt::Window),
      game_directory_(game_directory),
      in_progress_calibration_(in_progress_calibration),
      initial_(framing),
      projection_(projection),
      projection_parameters_(projection_parameters),
      camera_(camera),
      manual_crop_(framing.crop),
      saved_horizontal_{framing.crop[0], framing.crop[1]} {
  setObjectName("projectionCropDialog");
  setWindowTitle("Frame the rink");
  resize(1080, 760);
  configure_preview_dialog_window(this);
  qApp->installEventFilter(this);
  auto* layout = new QVBoxLayout(this);
  auto* window_actions = new QHBoxLayout();
  auto* window_size = new PreviewDialogWindowSizeButton(this);
  window_size->setObjectName("projectionCropWindowSize");
  window_actions->addStretch();
  window_actions->addWidget(window_size);
  layout->addLayout(window_actions);
  auto* instructions = new QLabel(
      "Scroll to zoom. Shift-drag or middle-drag to pan. In Manual, drag an edge or corner to resize the crop, "
      "or drag inside to move it. Dimmed areas will be removed.");
  instructions->setWordWrap(true);
  layout->addWidget(instructions);
  mode_ = new QComboBox();
  mode_->setObjectName("projectionCropMode");
  // No label stands beside the selector: its name is for assistive technology,
  // which it reaches through the label of no size below.
  mode_->setAccessibleName("Crop mode");
  mode_->addItem("Auto — keep ice and scoreboard", "auto");
  mode_->addItem("Full canvas — no cropping", "full");
  mode_->addItem("Manual", "manual");
  mode_->setCurrentIndex(initial_.auto_crop ? 0 : initial_.crop == kFullCrop ? 1 : 2);
  displayed_mode_ = mode_->currentData().toString();
  layout->addWidget(mode_);
  // Qt on Linux gives assistive technology a combo box's current text as its
  // name and takes its label from a sibling QLabel whose buddy it is. This
  // one has no size and is in no layout: the selector still stands alone.
  auto* mode_name = new QLabel(mode_->accessibleName(), this);
  mode_name->setObjectName("projectionCropModeName");
  mode_name->setBuddy(mode_);
  mode_name->setFixedSize(0, 0);
  blend_preview_ = new QCheckBox("Blend preview seams (slower)");
  blend_preview_->setObjectName("projectionCropBlendPreview");
  blend_preview_->setChecked(false);
  blend_preview_->setEnabled(false);
  blend_preview_->setToolTip(
      "Rerender the crop preview with NONA's slower blended seam. The default hard seam renders faster.");
  auto* options = new QHBoxLayout();
  options->addWidget(blend_preview_);
  show_mask_ = new QCheckBox("Show rink mask");
  show_mask_->setObjectName("projectionCropShowMask");
  show_mask_->setToolTip("Highlight the ice used for Auto crop when a mask is available.");
  show_mask_->setEnabled(false);
  options->addWidget(show_mask_);
  options->addStretch();
  canvas_ = new ProjectionCropCanvas();
  connect(show_mask_, &QCheckBox::toggled, canvas_, &ProjectionCropCanvas::setMaskVisible);
  navigation_ = new QWidget();
  auto* navigation = new QHBoxLayout(navigation_);
  navigation->setContentsMargins(0, 0, 0, 0);
  const auto view_button = [&](const QString& label, ActionIcon icon, auto action) {
    auto* button = new QPushButton(action_icon(icon), label);
    button->setAutoDefault(false);
    navigation->addWidget(button);
    connect(button, &QPushButton::clicked, canvas_, action);
  };
  view_button("Zoom Out", ActionIcon::ZoomOut, [this]() { canvas_->zoomBy(0.8, canvas_->rect().center()); });
  view_button("Zoom In", ActionIcon::ZoomIn, [this]() { canvas_->zoomBy(1.25, canvas_->rect().center()); });
  view_button("Fit Image", ActionIcon::Fit, [this]() { canvas_->fitImage(); });
  navigation_->setEnabled(false);
  options->addWidget(navigation_);
  layout->addLayout(options);
  layout->addWidget(canvas_, 1);
  auto* controls = new QGridLayout();
  keep_width_ = new QCheckBox("Keep full width");
  keep_width_->setObjectName("projectionCropKeepWidth");
  keep_width_->setToolTip("Uncheck this in Manual mode to adjust the left and right edges.");
  keep_width_->setChecked(false);
  controls->addWidget(keep_width_, 0, 0, 1, 4);
  const std::array<QString, 4> names{"Left", "Right", "Top", "Bottom"};
  for (size_t index = 0; index < edges_.size(); ++index) {
    auto* label = new QLabel(names[index] + " trim");
    auto* spin = new QDoubleSpinBox();
    spin->setObjectName("projectionCrop" + names[index]);
    spin->setRange(0, 99.99);
    spin->setDecimals(4);
    spin->setSingleStep(1);
    spin->setSuffix(" %");
    label->setBuddy(spin);
    edges_[index] = spin;
    // Redo in Qt's line edit can leave a selection that starts before the
    // text: selectionStart() is -1 while text is selected. The next key then
    // removes the wrong characters, and the line edit can be left with a text
    // the spin box was never told about, which Return then takes for the
    // trim. A focused trim field is no longer rewritten after every digit, so
    // it keeps its undo history and redo can leave it that way. The selection
    // is dropped as it appears, and the next key is typed at the cursor.
    auto* edit = spin->findChild<QLineEdit*>();
    connect(edit, &QLineEdit::textChanged, edit, [edit]() {
      if (edit->hasSelectedText() && edit->selectionStart() < 0)
        edit->deselect();
    });
    controls->addWidget(label, 1 + index / 2, (index % 2) * 2);
    controls->addWidget(spin, 1 + index / 2, (index % 2) * 2 + 1);
    connect(spin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this, index, spin](double trim) {
      // Return makes the field report its value again, changed or not, and the
      // key then goes on to the dialog, which presses Use crop if it is
      // enabled. Only a trim that changes is an edit: a report of the trim the
      // rectangle already has does not make an untouched rectangle the
      // operator's own, which would end the wait for Auto's rectangle in the
      // same key press that then answers with the rectangle it left.
      const double held = (index == 1 || index == 3 ? 1 - manual_crop_[index] : manual_crop_[index]) * 100;
      if (spin->textFromValue(trim) == spin->textFromValue(held))
        return;
      manual_crop_[index] = (index == 1 || index == 3) ? 1 - trim / 100 : trim / 100;
      manual_edited_ = true;
      manual_waiting_for_auto_ = false;
      syncControls();
    });
  }
  layout->addLayout(controls);
  coverage_ = new QLabel();
  coverage_->setObjectName("projectionCropCoverage");
  coverage_->setWordWrap(true);
  layout->addWidget(coverage_);
  status_ = new QLabel("Rendering the full projection from the saved calibration…");
  status_->setObjectName("projectionCropStatus");
  status_->setWordWrap(true);
  layout->addWidget(status_);
  auto* note = new QLabel(
      (in_progress_calibration_ || apply_on_accept)
          ? "Use crop saves this choice for the game and continues setup. Full canvas keeps the entire projection."
          : "Use crop returns this selection to the controls. Save Preset applies it to this game.");
  note->setWordWrap(true);
  layout->addWidget(note);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
  buttons->button(QDialogButtonBox::Cancel)->setIcon(action_icon(ActionIcon::Cancel));
  if (in_progress_calibration_)
    buttons->button(QDialogButtonBox::Cancel)->setText("Cancel calibration");
  else if (apply_on_accept)
    buttons->button(QDialogButtonBox::Cancel)->setText("Cancel playback");
  accept_ = buttons->addButton("Use crop", QDialogButtonBox::AcceptRole);
  accept_->setIcon(action_icon(ActionIcon::Apply));
  accept_->setObjectName("acceptProjectionCropButton");
  layout->addWidget(buttons);
  connect(buttons, &QDialogButtonBox::rejected, this, &ProjectionCropDialog::reject);
  connect(accept_, &QPushButton::clicked, this, [this]() { acceptCrop(); });
  connect(mode_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this]() {
    const QString next_mode = mode_->currentData().toString();
    if (next_mode == "manual" && displayed_mode_ != "manual")
      seedManualFromMode(displayed_mode_);
    displayed_mode_ = next_mode;
    syncControls();
  });
  connect(blend_preview_, &QCheckBox::toggled, this, [this]() {
    if (preview_ready_ && !process_) {
      // A refusal holds against what was running when it was given. This
      // render is one the operator asks for now: its progress and its failure
      // reach the status line.
      refusal_.clear();
      renderPreview(false);
    }
  });
  connect(keep_width_, &QCheckBox::toggled, this, [this](bool keep) {
    if (keep) {
      saved_horizontal_ = {manual_crop_[0], manual_crop_[1]};
      manual_crop_[0] = 0;
      manual_crop_[1] = 1;
    } else {
      manual_crop_[0] = saved_horizontal_[0];
      manual_crop_[1] = saved_horizontal_[1];
    }
    manual_edited_ = true;
    manual_waiting_for_auto_ = false;
    syncControls();
  });
  canvas_->cropChanged = [this](const auto& crop) {
    manual_crop_ = crop;
    manual_edited_ = true;
    manual_waiting_for_auto_ = false;
    syncControls();
  };
  estimate_poll_.setInterval(40);
  connect(&estimate_poll_, &QTimer::timeout, this, [this]() { pollEstimate(); });
  syncControls();
  if (preview_unavailable_reason.isEmpty())
    QTimer::singleShot(0, this, [this]() { loadPreview(); });
  else
    previewFailed(preview_unavailable_reason);
}

ProjectionCropDialog::~ProjectionCropDialog() {
  qApp->removeEventFilter(this);
  stopEstimate();
  stopTool();
}

bool ProjectionCropDialog::eventFilter(QObject* watched, QEvent* event) {
  return route_value_control_wheel(this, watched, event) || QDialog::eventFilter(watched, event);
}

hm::stitching::StitchProjectionFraming ProjectionCropDialog::framing() const {
  auto result = initial_;
  result.auto_crop = mode_->currentData() == "auto";
  result.crop = mode_->currentData() == "manual" ? manual_crop_ : kFullCrop;
  return result;
}

void ProjectionCropDialog::seedManualFromMode(const QString& source_mode) {
  if (mode_->currentData() != "manual" || (source_mode != "auto" && source_mode != "full"))
    return;
  manual_crop_ = source_mode == "auto" && auto_ready_ ? auto_crop_ : kFullCrop;
  saved_horizontal_ = {manual_crop_[0], manual_crop_[1]};
  manual_edited_ = false;
  manual_waiting_for_auto_ = source_mode == "auto" && !auto_ready_;
  const QSignalBlocker blocker(keep_width_);
  keep_width_->setChecked(false);
}

void ProjectionCropDialog::seedManualFromAuto() {
  if (mode_->currentData() != "manual" || !manual_waiting_for_auto_ || !auto_ready_ || manual_edited_)
    return;
  manual_crop_ = auto_crop_;
  saved_horizontal_ = {manual_crop_[0], manual_crop_[1]};
  manual_waiting_for_auto_ = false;
  const QSignalBlocker blocker(keep_width_);
  keep_width_->setChecked(false);
}

void ProjectionCropDialog::syncControls() {
  const bool manual = mode_->currentData() == "manual";
  const bool automatic = mode_->currentData() == "auto";
  const auto shown = manual ? manual_crop_ : automatic && auto_ready_ ? auto_crop_ : kFullCrop;
  keep_width_->setEnabled(manual);
  for (size_t index = 0; index < edges_.size(); ++index) {
    const QSignalBlocker blocker(edges_[index]);
    const size_t opposite = index ^ 1;
    const double other_trim = opposite == 1 || opposite == 3 ? 1 - shown[opposite] : shown[opposite];
    edges_[index]->setMaximum(std::max(0.0, 100 - other_trim * 100 - kMinimumSpan * 100));
    const double trim = (index == 1 || index == 3 ? 1 - shown[index] : shown[index]) * 100;
    // The field the operator is typing in keeps its text and its cursor while
    // its value stays what it is, as the focused input does in the browser's
    // editor: setValue() would write the old number back into a field emptied
    // to retype it, and give a number four decimals after its first digit. The
    // new maximum above does neither while the value still fits under it. A
    // value that does change is written into a focused field too: the
    // estimate's rectangle replacing an untouched one, and a drag on the
    // preview, which does not take the keyboard focus. So is the trim over a
    // number the field has refused, which undo or redo can leave in it. That
    // trim is then selected, as Return selects the value it has written:
    // setValue() keeps the length of the field's selection, the number undo
    // brought back comes back selected, and over a shorter trim that selection
    // reaches into the suffix, where the field refuses what is typed over it.
    const bool refused = edges_[index]->hasFocus() && showsRefusedNumber(*edges_[index]);
    if (!edges_[index]->hasFocus() || refused || !showsTrim(*edges_[index], trim))
      edges_[index]->setValue(trim);
    if (refused)
      edges_[index]->selectAll();
    edges_[index]->setEnabled(manual && (index >= 2 || !keep_width_->isChecked()));
    edges_[index]->setToolTip(
        !manual ? "Choose Manual to adjust the crop edges."
            : index < 2 && keep_width_->isChecked()
            ? "Uncheck Keep full width to adjust the left and right edges."
            : "Percentage trimmed from this edge of the full projection canvas.");
  }
  canvas_->setCrop(shown, manual, keep_width_->isChecked());
  coverage_->setText(
      automatic && !auto_ready_ ? "Auto crop is calculated during stitching calibration."
                                : QString("Retaining %1% of the width and %2% of the height.")
                                      .arg((shown[1] - shown[0]) * 100, 0, 'f', 1)
                                      .arg((shown[3] - shown[2]) * 100, 0, 'f', 1));
  if (manual && keep_width_->isChecked())
    coverage_->setText(coverage_->text() + " Uncheck Keep full width to adjust the left and right edges.");
  // A Manual rectangle taken from Auto before Auto had one is about to change:
  // the estimate replaces it while it is untouched.
  const bool replaced_by_auto = manual && manual_waiting_for_auto_ && !manual_edited_ && auto_pending_;
  // In a solve that is the one answer Use crop waits for. It needs neither the
  // preview nor the estimate otherwise: Manual returns the rectangle shown,
  // Full canvas the whole canvas and Auto only its flag, which calibration
  // resolves. Outside a solve, in Adjust crop and in the review before Play,
  // Use crop waits while a preview is being rendered and while the estimate
  // runs, as it did before the solve's prompt answered early and as the
  // browser's saved editor does. The two saved editors change together.
  const bool waiting = in_progress_calibration_ ? replaced_by_auto : rendering_ || estimate_.valid();
  if (replaced_by_auto && waiting)
    coverage_->setText(
        coverage_->text() +
        " Auto crop will replace this rectangle when it is ready, and Use crop waits for it. Edit the rectangle to "
        "keep your own.");
  if (accept_)
    accept_->setEnabled(!waiting);
}

void ProjectionCropDialog::setStatus(const QString& text) {
  if (refusal_.isEmpty())
    status_->setText(text);
}

void ProjectionCropDialog::refuse(const QString& text) {
  refusal_ = text;
  status_->setText(text);
}

void ProjectionCropDialog::previewFailed(const QString& message) {
  canvas_->setPlaceholderMessage("Crop preview unavailable\n\n" + message);
  setStatus(message + " You can still choose a crop mode or enter manual percentages.");
  // Without a preview there is nothing to bind the choice to and no estimate.
  snapshot_ready_ = false;
  auto_pending_ = false;
  syncControls();
}

QString ProjectionCropDialog::savedCalibrationPreviewError(
    const QString& game_directory,
    const hm::stitching::StitchProjectionFraming& framing,
    const QString& projection,
    const std::vector<double>& projection_parameters,
    const hm::stitching::StitchCameraSelection& camera) {
  // Match the runner's version-aware interpretation, including zero rotation
  // and full crop for reusable version-7 calibrations.
  const auto parsed = hm::stitching::HuginProject::ReadCanvasProvenanceLocked(game_directory.toStdString());
  if (!parsed.ok() || !parsed->has_value())
    return "Saved calibration metadata is incomplete. Recalibrate to enable the preview.";
  const auto& saved = **parsed;
  if (!saved.camera || !saved.projection_framing || !saved.projection || !saved.projection_parameters ||
      !saved.mapping_backend)
    return "Saved calibration metadata is incomplete. Recalibrate to enable the preview.";
  if (saved.camera->input_lens != camera.input_lens)
    return "The input lens settings differ from the saved calibration. Calibrate before previewing the crop.";
  if (withoutCrop(*saved.projection_framing) != withoutCrop(framing) ||
      *saved.mapping_backend != hm::stitching::MappingBackend::kNona ||
      hm::stitching::StitchProjectionName(*saved.projection) != projection ||
      *saved.projection_parameters != projection_parameters || saved.camera->configuration != camera.configuration ||
      saved.camera->horizontal_fov != camera.horizontal_fov || saved.camera->vertical_fov != camera.vertical_fov) {
    return "Calibrate the current projection and camera settings before previewing the crop.";
  }
  return {};
}

void ProjectionCropDialog::loadPreview() {
  if (finished_)
    return;
  bool loaded = false;
  const auto report = qScopeGuard([this, &loaded, started = CalibrationDialogTiming::Clock::now()] {
    timing_.report("crop-open", started, loaded ? QString() : QString("no-preview"));
  });
  QDir(temporary_.path()).mkpath("_hockeymon");
  if (in_progress_calibration_) {
    source_revision_ = RinkLevelingDialog::inProgressSourceRevision(game_directory_);
    if (!temporary_.isValid() || source_revision_.isEmpty()) {
      previewFailed("The current calibration preview is unavailable.");
      return;
    }
    for (const QString name : {"autooptimiser_out.pto", ".autooptimiser_out.aligned.pto", "left.png", "right.png"}) {
      if (!QFile::copy(
              QDir(in_progress_calibration_ ? game_directory_ : game_directory_ + "/_hockeymon").filePath(name),
              QDir(temporary_.path() + "/_hockeymon").filePath("" + QString(name)))) {
        previewFailed("Could not copy the current calibration preview.");
        return;
      }
    }
    if (RinkLevelingDialog::inProgressSourceRevision(temporary_.path() + "/_hockeymon") != source_revision_) {
      previewFailed("Calibration changed while opening the crop editor.");
      return;
    }
  } else {
    const auto lock = hm::stitching::try_lock_canvas_constraint_artifacts(game_directory_.toStdString());
    if (!lock.ok()) {
      previewFailed("Could not access the saved stitching calibration. Check access to the game folder and try again.");
      return;
    }
    if (!*lock) {
      previewFailed("Stitching calibration is being updated. Wait for it to finish, then reopen Adjust crop.");
      return;
    }
    const auto config_lock = hm::stitching::GameConfigTransactionLock::TryAcquire(game_directory_.toStdString());
    if (!config_lock.ok()) {
      previewFailed("Game settings are being updated. Reopen Adjust crop after the update finishes.");
      return;
    }
    // Explain calibration readiness before attempting to load its images. A
    // partial/failed run may leave old files, or have no images to snapshot yet.
    const QString config_path = QDir(game_directory_).filePath("_hockeymon/config.yaml");
    if (!QFileInfo::exists(config_path)) {
      previewFailed(
          "Stitching calibration is not available yet. Save the game settings and run stitching calibration, "
          "then reopen Adjust crop to drag the crop rectangle.");
      return;
    }
    const auto config_contents = readFile(config_path);
    try {
      if (config_contents.isEmpty())
        throw std::invalid_argument("Unreadable game settings");
      const auto config = YAML::Load(config_contents.toStdString());
      const auto geometry =
          hm::stitching::HuginProject::CheckSavedRecordingGeometry(game_directory_.toStdString(), config);
      if (!geometry.ok()) {
        previewFailed(
            QString::fromStdString(std::string(geometry.message())) + ". Recalibrate before adjusting the crop.");
        return;
      }
      const auto ui = config["hstream_ui"];
      if (ui && !ui.IsNull() && !ui.IsMap())
        throw std::invalid_argument("Invalid UI settings");
      const auto calibration = ui && ui.IsMap() ? ui["stitching_calibration"] : YAML::Node();
      if (calibration && !calibration.IsNull() && !calibration.IsMap())
        throw std::invalid_argument("Invalid calibration settings");
      const auto status = calibration && calibration.IsMap() ? calibration["status"] : YAML::Node();
      if (status && !status.IsNull() && status.as<std::string>() != "complete") {
        previewFailed(
            status.as<std::string>() == "failed"
                ? "Stitching calibration failed, so its crop preview is not ready. Resolve the calibration "
                  "error and run calibration again, then reopen Adjust crop."
                : "Stitching calibration is incomplete. Finish calibration with the current camera and "
                  "projection settings, then reopen Adjust crop to drag the crop rectangle.");
        return;
      }
    } catch (const std::exception&) {
      previewFailed("Could not read the game's calibration status. Check the game settings and reopen Adjust crop.");
      return;
    }
    for (const QString name : {"autooptimiser_out.pto", "stitching_canvas_provenance", "left.png", "right.png"}) {
      const QFileInfo file(
          QDir(in_progress_calibration_ ? game_directory_ : game_directory_ + "/_hockeymon").filePath(name));
      if (!file.exists() || file.size() == 0) {
        previewFailed(
            "Stitching calibration has not produced all the saved camera images and projection needed for "
            "the crop preview. Complete stitching calibration, then reopen Adjust crop.");
        return;
      }
    }
    if (!temporary_.isValid()) {
      previewFailed(
          "Could not create the temporary crop preview folder. Check temporary-folder access and free disk space.");
      return;
    }
    source_revision_ = RinkLevelingDialog::sourceRevision(game_directory_);
    if (source_revision_.isEmpty()) {
      previewFailed(
          "The saved calibration files could not be read for the crop preview. Check the game files and try again.");
      return;
    }
    for (const QString name :
         {"autooptimiser_out.pto", "stitching_canvas_provenance", "left.png", "right.png", "config.yaml"}) {
      const QString source =
          QDir(in_progress_calibration_ ? game_directory_ : game_directory_ + "/_hockeymon").filePath(name);
      if (QFileInfo(source).isSymLink() ||
          !QFile::copy(source, QDir(temporary_.path() + "/_hockeymon").filePath("" + QString(name)))) {
        previewFailed(
            "Could not copy the saved calibration into the crop preview folder. Check file access and free disk space.");
        return;
      }
    }
    if (RinkLevelingDialog::sourceRevision(temporary_.path()) != source_revision_ ||
        readFile(QDir(temporary_.path() + "/_hockeymon").filePath("config.yaml")) != config_contents) {
      previewFailed("The saved calibration changed. Reopen the crop editor.");
      return;
    }
    const QString preview_error =
        savedCalibrationPreviewError(temporary_.path(), initial_, projection_, projection_parameters_, camera_);
    if (!preview_error.isEmpty()) {
      previewFailed(preview_error);
      return;
    }
  }
  // The snapshot revision already hashed this file at the shared bound.
  const QByteArray pto = readFile(
      QDir(temporary_.path() + "/_hockeymon").filePath("autooptimiser_out.pto"),
      static_cast<qint64>(hm::stitching::maximum_stitch_artifact_bytes("autooptimiser_out.pto")));
  const auto prepared = hm::stitching::PrepareRinkLevelingProject(pto.toStdString());
  const auto localized = hm::stitching::LocalizeCalibrationPreviewImages(
      pto.toStdString(), (in_progress_calibration_ ? game_directory_ : game_directory_ + "/_hockeymon").toStdString());
  if (!prepared.ok() || !localized.ok()) {
    previewFailed("The saved project does not reference the calibrated camera images.");
    return;
  }
  QFile preview_project(QDir(temporary_.path() + "/_hockeymon").filePath("autooptimiser_out.pto"));
  if (!preview_project.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
      preview_project.write(QByteArray::fromStdString(*localized)) != static_cast<qint64>(localized->size()) ||
      !preview_project.flush()) {
    previewFailed("Could not prepare the temporary crop preview project.");
    return;
  }
  preview_project.close();
  geometry_ = hm::stitching::projection_crop_geometry(pto.toStdString(), initial_);
  const auto dimensions = QRegularExpression("(?m)^p .*?\\bw(\\d+) .*?\\bh(\\d+)").match(QString::fromUtf8(pto));
  const int width = dimensions.captured(1).toInt(), height = dimensions.captured(2).toInt();
  if (width <= 0 || height <= 0) {
    previewFailed("Saved canvas dimensions are invalid.");
    return;
  }
  // Offline still rendering only, at most 1600 pixels on either axis. It
  // restores the full PTO canvas instead of using an already-cropped snapshot.
  const double scale = std::min(1.0, 1600.0 / std::max(width, height));
  preview_size_ = QSize(std::max(1, int(std::round(width * scale))), std::max(1, int(std::round(height * scale))));
  loaded = snapshot_ready_ = true;
  // The first preview is this project step and the render that follows it.
  const auto render_started = CalibrationDialogTiming::Clock::now();
  runTool(
      "pano_modify",
      {QString("--canvas=%1x%2").arg(preview_size_.width()).arg(preview_size_.height()),
       "--crop=0,100,0,100%",
       "-o",
       "full.pto",
       "autooptimiser_out.pto"},
      [this, render_started]() { renderPreview(true, render_started); });
}

void ProjectionCropDialog::renderPreview(bool calculate_auto_crop, CalibrationDialogTiming::Clock::time_point started) {
  if (process_)
    return;
  const bool requested_blend = blend_preview_->isChecked();
  const bool previous_blend = rendered_blend_;
  blend_preview_->setEnabled(false);
  rendering_ = true;
  syncControls();
  setStatus(requested_blend ? "Rendering blended crop preview…" : "Rendering fast hard-seam crop preview…");
  QFile::remove(QDir(temporary_.path() + "/_hockeymon").filePath("full.png"));
  const auto render_failed = [this, previous_blend](const QString& message) {
    const QSignalBlocker blocker(blend_preview_);
    blend_preview_->setChecked(previous_blend);
    blend_preview_->setEnabled(preview_ready_);
    rendering_ = false;
    if (preview_ready_) {
      setStatus(message + " Keeping the previous preview.");
      syncControls();
    } else {
      previewFailed(message);
    }
  };
  runTool(
      "nona",
      {"-v",
       "-m",
       "PNG",
       "--ignore-exposure",
       requested_blend ? "--seam=blend" : "--seam=hard",
       "-o",
       "full.png",
       "full.pto"},
      [this, calculate_auto_crop, requested_blend, render_failed, started]() {
        QImageReader reader(QDir(temporary_.path() + "/_hockeymon").filePath("full.png"));
        const QImage image = reader.read();
        if (image.isNull()) {
          render_failed("The rendered crop preview could not be loaded: " + reader.errorString());
          return;
        }
        if (image.size() != preview_size_) {
          render_failed("The preview does not cover the full projection canvas.");
          return;
        }
        canvas_->setImage(image);
        navigation_->setEnabled(true);
        preview_ready_ = true;
        rendered_blend_ = requested_blend;
        rendering_ = false;
        timing_.report("crop-preview", started, requested_blend ? "blend" : "hard");
        if (calculate_auto_crop) {
          startEstimate();
          return;
        }
        blend_preview_->setEnabled(true);
        setStatus("Preview of the full projection. Changes to the rectangle update immediately.");
        syncControls();
      },
      render_failed);
}

void ProjectionCropDialog::startEstimate() {
  setStatus("Finding ice and scoreboard for Auto Crop…");
  const auto directory = std::filesystem::path(temporary_.path().toStdString()) / "_hockeymon";
  auto game = std::filesystem::path(game_directory_.toStdString());
  if (in_progress_calibration_) {
    // The window validated the staging directory under the game's _hockeymon.
    // The solve owns the artifacts, but its YAML margins apply to this preview too.
    const auto state = game.parent_path();
    game = state.filename() == "_hockeymon" ? state.parent_path() : std::filesystem::path{};
  }
  const Estimate estimate = estimateOverride() ? estimateOverride() : Estimate(readProjectionCropPreview);
  // The thread shares only its flags with the dialog. It reads the two preview
  // files in the dialog's temporary directory before it first asks whether it
  // was cancelled, and stopEstimate() waits for that, so afterwards it can
  // outlive the dialog.
  const auto flags = estimate_flags_ = std::make_shared<EstimateFlags>();
  estimate_started_ = CalibrationDialogTiming::Clock::now();
  estimate_ = std::async(std::launch::async, [estimate, game, directory, flags]() {
    return estimate(game, directory / "autooptimiser_out.pto", directory / "full.png", [flags]() {
      flags->asked = true;
      return flags->cancelled.load();
    });
  });
  estimate_poll_.start();
}

void ProjectionCropDialog::pollEstimate() {
  if (!estimate_.valid() || estimate_.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
    return;
  estimate_poll_.stop();
  const auto result = estimate_.get();
  timing_.report("crop-estimate", estimate_started_, result.ok() ? QString() : QString("no-estimate"));
  auto_pending_ = false;
  if (result.ok()) {
    auto_crop_ = result->crop;
    canvas_->setRinkMask(result->rink_mask);
    show_mask_->setEnabled(!result->rink_mask.isNull());
    auto_ready_ = true;
    seedManualFromAuto();
  }
  syncControls();
  blend_preview_->setEnabled(true);
  setStatus(
      result.ok() ? "Preview of the full projection. Changes to the rectangle update immediately."
                  : "Full preview ready. Auto Crop will be calculated during calibration.");
}

void ProjectionCropDialog::stopEstimate() {
  estimate_poll_.stop();
  if (!estimate_.valid())
    return;
  estimate_flags_->cancelled = true;
  // The estimate begins by reading the two preview files in this dialog's
  // temporary directory and, outside a solve, the game's saved masks under the
  // artifact lock. It first asks whether it was cancelled after that
  // (EstimatePanoramaCrop). Wait for that short read, here and nowhere else:
  // the directory goes away with the dialog, and a caller that saves or
  // reopens the editor next takes the same lock. The models the estimate loads
  // afterwards are not waited for.
  const auto deadline = std::chrono::steady_clock::now() + kEstimateReadWait;
  while (!estimate_flags_->asked && std::chrono::steady_clock::now() < deadline) {
    if (estimate_.wait_for(std::chrono::milliseconds(5)) == std::future_status::ready)
      break;
  }
  if (estimate_.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    estimate_ = {};
  else
    parkEstimate(std::move(estimate_));
  auto_pending_ = false;
}

void ProjectionCropDialog::runTool(
    const QString& program,
    const QStringList& arguments,
    std::function<void()> completed,
    std::function<void(const QString&)> failed) {
  const QString executable = QStandardPaths::findExecutable(program);
  if (executable.isEmpty()) {
    const QString message = program + " is not installed.";
    if (failed)
      failed(message);
    else
      previewFailed(message);
    return;
  }
  const bool renderer = program == "nona";
  auto* process = new QProcess(this);
  process_ = process;
  process_output_tail_.clear();
  process_progress_partial_.clear();
  process->setWorkingDirectory(temporary_.path() + "/_hockeymon");
  if (renderer)
    process->setProcessChannelMode(QProcess::MergedChannels);
  auto* timeout = new QTimer(process);
  auto terminal_handled = std::make_shared<bool>(false);
  timeout->setSingleShot(true);
  connect(timeout, &QTimer::timeout, process, [process]() { process->kill(); });
  connect(process, &QProcess::started, this, [process, timeout, renderer]() {
    process->closeWriteChannel();
    timeout->start(renderer ? kRendererTimeoutMs : 60000);
  });
  auto collect_output = [this, process, renderer]() {
    if (!renderer || process != process_)
      return;
    const QByteArray chunk = process->readAllStandardOutput();
    process_output_tail_ += chunk;
    if (process_output_tail_.size() > kRendererDiagnosticTailBytes)
      process_output_tail_.remove(0, process_output_tail_.size() - kRendererDiagnosticTailBytes);
    QByteArray progress = process_progress_partial_ + chunk;
    progress.replace('\r', '\n');
    const auto lines = progress.split('\n');
    for (auto line = lines.crbegin(); line != lines.crend(); ++line) {
      const QString stage = QString::fromUtf8(*line).trimmed();
      if (!stage.isEmpty()) {
        setStatus(QString("Rendering crop preview — %1…").arg(stage));
        break;
      }
    }
    const qsizetype newline = progress.lastIndexOf('\n');
    process_progress_partial_ = newline < 0 ? progress : progress.mid(newline + 1);
    if (process_progress_partial_.size() > kRendererProgressPartialBytes)
      process_progress_partial_ = process_progress_partial_.right(kRendererProgressPartialBytes);
  };
  connect(process, &QProcess::readyReadStandardOutput, this, collect_output);
  connect(
      process,
      &QProcess::errorOccurred,
      this,
      [this, process, program, failed, terminal_handled](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
          if (*terminal_handled)
            return;
          *terminal_handled = true;
          process_ = nullptr;
          process->deleteLater();
          const QString message = "Could not start " + program + ".";
          if (failed)
            failed(message);
          else
            previewFailed(message);
        }
      });
  connect(
      process,
      qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
      this,
      [this, process, timeout, program, completed, failed, renderer, collect_output, terminal_handled](
          int code, QProcess::ExitStatus status) {
        if (*terminal_handled)
          return;
        *terminal_handled = true;
        timeout->stop();
        collect_output();
        const QString error = renderer ? QString::fromUtf8(process_output_tail_).right(1500)
                                       : QString::fromUtf8(process->readAllStandardError()).right(500);
        process_ = nullptr;
        process->deleteLater();
        if (code || status != QProcess::NormalExit) {
          const QString message = program +
              (renderer ? " failed or exceeded the 20-minute preview limit. " : " failed or timed out. ") + error;
          if (failed)
            failed(message);
          else
            previewFailed(message);
          return;
        }
        completed();
      });
  process->start(executable, arguments);
}

void ProjectionCropDialog::stopTool() {
  if (!process_)
    return;
  process_->disconnect(this);
  process_->kill();
  process_->waitForFinished(3000);
  delete process_;
  process_ = nullptr;
}

void ProjectionCropDialog::acceptCrop() {
  const auto report =
      qScopeGuard([this, started = CalibrationDialogTiming::Clock::now()] { timing_.report("crop-accept", started); });
  refusal_.clear();
  // A refused answer leaves the dialog as it was: a render or an estimate that
  // is running goes on. An accepted one stops both in done(), which is where a
  // solve's estimate that is still reading is waited for.
  if (in_progress_calibration_) {
    if (!source_revision_.isEmpty() &&
        RinkLevelingDialog::inProgressSourceRevision(game_directory_) != source_revision_) {
      refuse("Calibration changed. Cancel calibration and retry.");
      return;
    }
  } else if (snapshot_ready_) {
    // The dialog's own estimate is not on this lock: outside a solve Use crop
    // is not available while it runs.
    const auto lock = hm::stitching::try_lock_canvas_constraint_artifacts(game_directory_.toStdString());
    if (!lock.ok() || !*lock) {
      refuse("Calibration is being updated. Cancel and reopen afterward.");
      return;
    }
    const auto config_lock = hm::stitching::GameConfigTransactionLock::TryAcquire(game_directory_.toStdString());
    if (!config_lock.ok() || RinkLevelingDialog::sourceRevision(game_directory_) != source_revision_) {
      refuse("Calibration or game settings changed. Cancel and reopen the crop editor.");
      return;
    }
  }
  accept();
}

void ProjectionCropDialog::done(int result) {
  finished_ = true;
  stopEstimate();
  stopTool();
  QDialog::done(result);
}

void ProjectionCropDialog::closeAfterBackendCompletion() {
  backend_completed_ = true;
  reject();
}
