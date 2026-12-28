#include "src/apps/hstream-ui/RinkMapDialog.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <string_view>
#include <tuple>
#include <utility>

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QSignalBlocker>
#include <QtGui/QKeyEvent>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPainterPathStroker>
#include <QtGui/QShortcut>
#include <QtGui/QWheelEvent>
#include <QtWidgets/QApplication>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QDoubleSpinBox>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QGraphicsEllipseItem>
#include <QtWidgets/QGraphicsItemGroup>
#include <QtWidgets/QGraphicsPixmapItem>
#include <QtWidgets/QGraphicsRectItem>
#include <QtWidgets/QGraphicsScene>
#include <QtWidgets/QGraphicsSceneMouseEvent>
#include <QtWidgets/QGraphicsTextItem>
#include <QtWidgets/QGraphicsView>
#include <QtWidgets/QGroupBox>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QLabel>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QProgressDialog>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QTableWidget>
#include <QtWidgets/QVBoxLayout>

#include "hstream/src/libs/stitching/PlaybackRinkMap.h"
#include "src/apps/hstream-ui/ActionIcons.h"
#include "src/apps/hstream-ui/PreviewDialogWindow.h"
#include "src/apps/hstream-ui/ValueControlWheel.h"

namespace {
namespace rink = hm::stitching;
bool sameInputs(const rink::RinkMapDocument& a, const rink::RinkMapDocument& b) {
  const auto dimensions = [](const rink::RinkLayout& d) {
    return std::make_tuple(d.length, d.width, d.blue_line_distance, d.goal_inset, d.corner_radius);
  };
  if (dimensions(a.layout) != dimensions(b.layout) || a.observations.size() != b.observations.size())
    return false;
  for (size_t i = 0; i < a.observations.size(); ++i) {
    const auto& x = a.observations[i];
    const auto& y = b.observations[i];
    if (std::tie(
            x.feature,
            x.label,
            x.camera,
            x.line,
            x.automatic,
            x.enabled,
            x.confidence,
            x.pixels,
            x.mask_revision,
            x.arc) !=
        std::tie(
            y.feature,
            y.label,
            y.camera,
            y.line,
            y.automatic,
            y.enabled,
            y.confidence,
            y.pixels,
            y.mask_revision,
            y.arc))
      return false;
  }
  return true;
}
QColor landmarkColor(std::string_view label) {
  // Keep a stable identity colour across model contours and reviewed marks.
  static const std::pair<std::string_view, QColor> colors[]{
      {"Center Line", QColor(255, 80, 80)},
      {"Blue Line", QColor(55, 140, 255)},
      {"Goal Line", QColor(255, 151, 60)},
      {"Center Ice Circle", QColor(255, 210, 70)},
      {"Zone Circle", QColor(160, 150, 255)},
      {"Crease", QColor(65, 225, 255)},
      {"Faceoff Dot", QColor(255, 125, 185)},
      {"Goal", QColor(230, 110, 255)},
      {"Slot Box", QColor(170, 230, 65)},
      {"Trapezoid", QColor(60, 225, 165)},
      {"Field", QColor(200, 210, 220)}};
  for (const auto& [name, color] : colors)
    if (label == name)
      return color;
  return QColor(200, 210, 220);
}
QColor observationColor(const rink::RinkMapObservation& observation) {
  if (!observation.enabled)
    return QColor(140, 140, 140);
  const auto& feature = observation.feature;
  if (feature.rfind("center", 0) == 0)
    return landmarkColor("Center Line");
  if (feature.rfind("blue-", 0) == 0)
    return landmarkColor("Blue Line");
  if (feature == "goal-left" || feature == "goal-right")
    return landmarkColor("Goal");
  if (feature.rfind("goal-", 0) == 0)
    return landmarkColor("Goal Line");
  if (feature == "near-boards" || feature == "far-boards")
    return QColor(73, 214, 234);
  return landmarkColor(observation.label);
}
QColor layoutColor(size_t index) {
  // RinkLayoutDrawing: boards, goal, blue, centre, blue, goal lines.
  if (index == 1 || index == 5)
    return landmarkColor("Goal Line");
  if (index == 2 || index == 4)
    return landmarkColor("Blue Line");
  if (index == 3)
    return landmarkColor("Center Line");
  return QColor(73, 214, 234); // Boards and estimated goal-mouth crosses.
}
QString featureName(const rink::RinkMapObservation& observation) {
  for (const auto& feature : rink::RinkMapFeatures())
    if (feature.id == observation.feature)
      return QString::fromUtf8(feature.name);
  return QString::fromStdString(observation.label) + " — choose identity";
}
bool hasGoalLineEnds(const rink::RinkMapObservation& observation) {
  return observation.line && observation.pixels.size() >= 2 &&
      (observation.feature == "goal-left-line" || observation.feature == "goal-right-line");
}
int selectedObservationRow(const QTableWidget* table) {
  const auto rows = table->selectionModel()->selectedRows();
  return rows.size() == 1 ? rows.front().row() : -1;
}
QPainterPath arcPath(const std::vector<cv::Point2d>& points) {
  QPainterPath path;
  if (points.size() != 3)
    return path;
  const auto control = 2 * points[1] - 0.5 * (points[0] + points[2]);
  path.moveTo(points[0].x, points[0].y);
  path.quadTo(control.x, control.y, points[2].x, points[2].y);
  return path;
}
class Anchor : public QGraphicsEllipseItem {
 public:
  Anchor(std::function<void(QPointF)> moved, std::function<void(QPointF)> preview, QGraphicsItem* parent)
      : QGraphicsEllipseItem(-5, -5, 10, 10, parent), moved_(std::move(moved)), preview_(std::move(preview)) {
    setFlags(ItemIsMovable | ItemIgnoresTransformations);
    setBrush(QColor(68, 224, 166));
    setPen(QPen(Qt::black, 1));
    setCursor(Qt::SizeAllCursor);
    setAcceptedMouseButtons(Qt::LeftButton);
    setZValue(20);
  }

 protected:
  void mousePressEvent(QGraphicsSceneMouseEvent* event) override {
    original_ = pos();
    press_ = event->scenePos();
    event->accept();
  }
  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override {
    QPointF point = original_ + event->scenePos() - press_;
    const QRectF bounds = scene()->sceneRect().adjusted(0, 0, -1, -1);
    point.setX(std::clamp(point.x(), bounds.left(), bounds.right()));
    point.setY(std::clamp(point.y(), bounds.top(), bounds.bottom()));
    setPos(point);
    preview_(point);
    event->accept();
  }
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override {
    event->accept();
    if (pos() != original_)
      moved_(pos());
  }

 private:
  std::function<void(QPointF)> moved_;
  std::function<void(QPointF)> preview_;
  QPointF original_;
  QPointF press_;
};
} // namespace

class RinkMapCanvas : public QGraphicsView {
 public:
  explicit RinkMapCanvas(QWidget* parent = nullptr) : QGraphicsView(parent) {
    setScene(new QGraphicsScene(this));
    setDragMode(QGraphicsView::ScrollHandDrag);
    setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    setBackgroundBrush(QColor(19, 25, 32));
    setMinimumSize(300, 220);
  }
  void setImage(const QImage& image, QSize original) {
    original_ = original;
    auto* item = scene()->addPixmap(QPixmap::fromImage(image));
    item->setTransform(
        QTransform::fromScale(double(original.width()) / image.width(), double(original.height()) / image.height()));
    scene()->setSceneRect(QRectF(QPointF(), original));
    fit();
  }
  void fit() {
    fitInView(sceneRect(), Qt::KeepAspectRatio);
    fitted_ = true;
  }
  std::function<void(QPointF)> clicked;
  std::function<void(int)> selected;
  std::function<void(size_t, size_t, QPointF)> moved;
  bool marking{false};
  void pendingPoint(std::optional<QPointF> point) {
    delete pending_;
    pending_ = nullptr;
    if (point) {
      pending_ = scene()->addEllipse(-6, -6, 12, 12, QPen(Qt::black, 2), QColor(255, 210, 70));
      pending_->setFlag(QGraphicsItem::ItemIgnoresTransformations);
      pending_->setPos(*point);
      pending_->setZValue(10);
      pending_->setAcceptedMouseButtons(Qt::NoButton);
      pending_->setToolTip("First line point — click a second point, or press Escape to cancel");
      pending_->setData(0, "rinkPendingLinePoint");
    }
  }
  void overlays(const RinkMapWorkResult& state, int camera, int selected, bool editing) {
    delete overlays_;
    overlays_ = new QGraphicsItemGroup();
    overlays_->setHandlesChildEvents(false);
    scene()->addItem(overlays_);
    auto path = [&](const std::vector<cv::Point2d>& points,
                    QColor color,
                    const QString& tooltip,
                    qreal width,
                    bool split_long_segments = true) {
      QPainterPath drawing;
      bool first = true;
      QPointF previous;
      for (const auto p : points) {
        const bool valid = std::isfinite(p.x) && std::isfinite(p.y) && p.x >= 0 && p.y >= 0 &&
            p.x < original_.width() && p.y < original_.height();
        if (!valid) {
          first = true;
          continue;
        }
        const QPointF point(p.x, p.y);
        if (first || (split_long_segments && QLineF(previous, point).length() > original_.width() / 3.0))
          drawing.moveTo(point);
        else
          drawing.lineTo(point);
        previous = point;
        first = false;
      }
      // A solid black underlay fills the dash gaps. Cosmetic flat-cap strokes
      // retain visible, alternating colour/black segments at every zoom level.
      std::vector<QGraphicsPathItem*> paths;
      for (bool foreground : {false, true}) {
        auto* item = new QGraphicsPathItem(drawing, overlays_);
        QPen pen(foreground ? color : QColor(Qt::black), width);
        pen.setCapStyle(Qt::FlatCap);
        pen.setCosmetic(true);
        if (foreground)
          pen.setDashPattern({4, 4});
        item->setPen(pen);
        item->setToolTip(tooltip);
        item->setAcceptedMouseButtons(Qt::NoButton);
        paths.push_back(item);
      }
      return paths;
    };
    for (size_t i = 0; i < state.projected_layout[camera].size(); ++i)
      path(state.projected_layout[camera][i], layoutColor(i), "Estimated rink geometry", 2);
    for (const auto& guide : state.mask_intersections) {
      if (guide.camera != camera || guide.pixels.empty())
        continue;
      auto* ring = new QGraphicsEllipseItem(-7, -7, 14, 14, overlays_);
      ring->setFlag(QGraphicsItem::ItemIgnoresTransformations);
      ring->setPos(guide.pixels.front().x, guide.pixels.front().y);
      ring->setPen(QPen(observationColor(guide), 2));
      ring->setBrush(Qt::NoBrush);
      ring->setAcceptedMouseButtons(Qt::NoButton);
      ring->setToolTip(featureName(guide) + " — mask intersection guide, not an additional measurement");
      ring->setData(0, "rinkMaskIntersectionGuide");
    }
    if (state.projected_layout[camera].size() == 10) {
      for (int end = 0; end < 2; ++end) {
        const auto& cross = state.projected_layout[camera][6 + 2 * end];
        const auto centre = cross[cross.size() / 2];
        if (!std::isfinite(centre.x) || !std::isfinite(centre.y) || !sceneRect().contains(centre.x, centre.y))
          continue;
        auto* text = new QGraphicsTextItem(end ? "Estimated right goal" : "Estimated left goal", overlays_);
        text->setDefaultTextColor(QColor(73, 214, 234));
        text->setFlag(QGraphicsItem::ItemIgnoresTransformations);
        text->setPos(centre.x, centre.y);
        text->setTransform(QTransform::fromTranslate(0, -24));
      }
    }
    for (const auto& detection : state.detections[camera]) {
      auto outline = detection.outline;
      if (!outline.empty())
        outline.push_back(outline.front());
      path(outline, landmarkColor(detection.label), QString::fromStdString(detection.label), 3);
    }
    for (size_t index = 0; index < state.document.observations.size(); ++index) {
      const auto& observation = state.document.observations[index];
      if (observation.camera != camera || observation.pixels.empty())
        continue;
      const bool active = int(index) == selected;
      const QColor color = active ? QColor(68, 224, 166) : observationColor(observation);
      const auto observation_paths = path(observation.pixels, color, featureName(observation), active ? 5 : 3, false);
      for (auto* item : observation_paths) {
        if (observation.arc)
          item->setPath(arcPath(observation.pixels));
        item->setData(0, "rinkMapObservationPath");
        item->setData(1, int(index));
      }
      auto preview_pixels = std::make_shared<std::vector<cv::Point2d>>(observation.pixels);
      const auto position = observation.pixels.front();
      auto* text = new QGraphicsTextItem(QString::number(index + 1) + " " + featureName(observation), overlays_);
      text->setDefaultTextColor(color);
      text->setFlag(QGraphicsItem::ItemIgnoresTransformations);
      text->setPos(position.x, position.y);
      text->setAcceptedMouseButtons(Qt::NoButton);
      text->setData(0, "rinkMapObservationLabel");
      text->setData(1, int(index));
      if (observation.pixels.size() == 1) {
        auto* point = new QGraphicsEllipseItem(-4, -4, 8, 8, overlays_);
        point->setFlag(QGraphicsItem::ItemIgnoresTransformations);
        point->setPos(position.x, position.y);
        point->setPen(QPen(Qt::black, 1));
        point->setBrush(color);
        point->setAcceptedMouseButtons(Qt::NoButton);
        point->setData(0, "rinkMapObservationPoint");
        point->setData(1, int(index));
      }
      if (int(index) == selected || !observation.automatic) {
        for (size_t sample = 0; sample < observation.pixels.size(); ++sample) {
          if (observation.automatic && !observation.arc && sample != 0 && sample + 1 != observation.pixels.size())
            continue;
          auto* anchor = new Anchor(
              [this, index, sample](QPointF position) { pending_move_ = std::make_tuple(index, sample, position); },
              [preview_pixels,
               sample,
               observation_paths,
               text,
               arc = observation.arc,
               automatic = observation.automatic,
               line = observation.line](QPointF point) {
                (*preview_pixels)[sample] = {point.x(), point.y()};
                QPainterPath drawing;
                const auto& first = preview_pixels->front();
                drawing.moveTo(first.x, first.y);
                if (arc) {
                  drawing = arcPath(*preview_pixels);
                } else if (automatic && line) {
                  const auto& last = preview_pixels->back();
                  drawing.lineTo(last.x, last.y);
                } else {
                  for (size_t i = 1; i < preview_pixels->size(); ++i)
                    drawing.lineTo((*preview_pixels)[i].x, (*preview_pixels)[i].y);
                }
                for (auto* item : observation_paths)
                  item->setPath(drawing);
                text->setPos(first.x, first.y);
              },
              overlays_);
          anchor->setData(0, "rinkMapAnchor");
          anchor->setData(1, int(index));
          anchor->setData(2, int(sample));
          anchor->setPos(observation.pixels[sample].x, observation.pixels[sample].y);
          anchor->setEnabled(editing);
          if (int(index) == selected && hasGoalLineEnds(observation) &&
              (sample == 0 || sample + 1 == observation.pixels.size())) {
            auto* label = new QGraphicsTextItem(sample == 0 ? "End 1" : "End 2", anchor);
            label->setPos(8, -26);
            label->setDefaultTextColor(Qt::black);
            label->setAcceptedMouseButtons(Qt::NoButton);
            auto* background = new QGraphicsRectItem(label->boundingRect(), label);
            background->setBrush(Qt::white);
            background->setPen(QPen(Qt::black, 1));
            background->setFlag(QGraphicsItem::ItemStacksBehindParent);
            background->setAcceptedMouseButtons(Qt::NoButton);
          }
        }
      }
    }
  }

 protected:
  void resizeEvent(QResizeEvent* event) override {
    QGraphicsView::resizeEvent(event);
    if (fitted_)
      fit();
  }
  void wheelEvent(QWheelEvent* event) override {
    fitted_ = false;
    const double delta = event->pixelDelta().isNull() ? event->angleDelta().y() : event->pixelDelta().y() * 3;
    const double multiplier = std::pow(1.0015, std::clamp(delta, -1200.0, 1200.0));
    if (transform().m11() * multiplier > 0.005 && transform().m11() * multiplier < 10)
      scale(multiplier, multiplier);
    event->accept();
  }
  void mousePressEvent(QMouseEvent* event) override {
    press_ = event->position();
    pressed_observation_ = observationAt(event->position().toPoint());
    QGraphicsView::mousePressEvent(event);
    anchor_pressed_ = dynamic_cast<Anchor*>(scene()->mouseGrabberItem()) != nullptr;
    if (anchor_pressed_)
      pressed_observation_ = scene()->mouseGrabberItem()->data(1).toInt();
  }
  void mouseReleaseEvent(QMouseEvent* event) override {
    QGraphicsView::mouseReleaseEvent(event);
    if (event->button() != Qt::LeftButton)
      return;
    // Selection rebuilds the overlays. Wait until the scene has finished
    // dispatching release, so an anchor is never destroyed inside its handler.
    if (anchor_pressed_) {
      if (selected)
        selected(pressed_observation_);
      if (auto move = std::exchange(pending_move_, std::nullopt); move && moved)
        moved(std::get<0>(*move), std::get<1>(*move), std::get<2>(*move));
    } else if (QLineF(press_, event->position()).length() < 4) {
      const auto point = mapToScene(event->position().toPoint());
      if (!marking && selected)
        selected(pressed_observation_);
      else if (clicked && sceneRect().contains(point))
        clicked(point);
    }
  }

 private:
  int observationAt(QPoint position) const {
    // Hit-test in viewport pixels so thin lines and arcs are equally easy to
    // select at every zoom. Only measured observations are editable; projected
    // rink geometry and raw model contours remain reference overlays.
    for (auto* item : items(position)) {
      const auto kind = item->data(0).toString();
      if (kind == "rinkMapAnchor" || kind == "rinkMapObservationLabel" || kind == "rinkMapObservationPoint")
        return item->data(1).toInt();
    }
    QPainterPathStroker stroker;
    stroker.setWidth(14);
    stroker.setCapStyle(Qt::RoundCap);
    for (auto* item : scene()->items()) {
      if (item->data(0) != "rinkMapObservationPath")
        continue;
      const auto* path = static_cast<QGraphicsPathItem*>(item);
      const auto screen_path = item->deviceTransform(viewportTransform()).map(path->path());
      if (stroker.createStroke(screen_path).contains(position))
        return item->data(1).toInt();
    }
    return -1;
  }

  QSize original_;
  QGraphicsItemGroup* overlays_{nullptr};
  QGraphicsEllipseItem* pending_{nullptr};
  QPointF press_;
  bool fitted_{true};
  bool anchor_pressed_{false};
  int pressed_observation_{-1};
  std::optional<std::tuple<size_t, size_t, QPointF>> pending_move_;
};

class RinkMapSchematic : public QWidget {
 public:
  rink::RinkLayout layout;
  bool ready{false};
  explicit RinkMapSchematic(QWidget* parent = nullptr) : QWidget(parent) {
    setMinimumHeight(140);
  }

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.fillRect(rect(), QColor(20, 30, 41));
    if (!rink::ValidateRinkLayout(layout).ok()) {
      painter.setPen(QColor(215, 225, 235));
      painter.drawText(rect(), Qt::AlignCenter, "Enter valid rink dimensions");
      return;
    }
    const double scale = std::min((width() - 28) / layout.length, (height() - 54) / layout.width);
    const QPointF origin(width() / 2.0, height() / 2.0 + 5);
    auto screen = [&](cv::Point2d p) { return origin + QPointF(p.x * scale, -p.y * scale); };
    const auto drawing = rink::RinkLayoutDrawing(layout);
    for (size_t i = 0; i < drawing.size(); ++i) {
      QPainterPath path;
      path.moveTo(screen(drawing[i].front()));
      for (const auto p : drawing[i])
        path.lineTo(screen(p));
      painter.setPen(QPen(layoutColor(i), 2));
      painter.drawPath(path);
    }
    painter.setPen(QColor(215, 225, 235));
    painter.drawText(
        QRect(8, 4, width() - 16, 24),
        Qt::AlignCenter,
        ready ? "Rink map · estimated from selected dimensions" : "Layout reference · camera map incomplete");
    for (double x : {-layout.length / 2 + layout.goal_inset, layout.length / 2 - layout.goal_inset}) {
      const auto centre = screen({x, 0});
      painter.setPen(
          QPen(ready ? QColor(64, 220, 177) : QColor(125, 135, 145), 2, ready ? Qt::SolidLine : Qt::DashLine));
      painter.drawEllipse(centre, 5, 5);
    }
    painter.setPen(QColor(155, 175, 190));
    painter.drawText(
        QRect(6, height() - 22, width() - 12, 20),
        Qt::AlignCenter,
        QString("%1 × %2 m  ·  near boards below").arg(layout.length, 0, 'f', 2).arg(layout.width, 0, 'f', 2));
  }
};

struct RinkMapDialog::Job {
  std::atomic<bool> cancelled{false};
  std::optional<absl::StatusOr<RinkMapWorkResult>> result;
  std::optional<absl::Status> playback_status;
};

RinkMapDialog::RinkMapDialog(const QString& game_directory, QWidget* parent, RinkMaskPreparation prepare_mask)
    : QDialog(parent, Qt::Window), prepare_mask_(std::move(prepare_mask)) {
  setObjectName("rinkMapDialog");
  setWindowTitle("Rink map and goal centres[*]");
  resize(1380, 920);
  configure_preview_dialog_window(this);
  qApp->installEventFilter(this);
  auto* root = new QVBoxLayout(this);
  auto* toolbar = new QHBoxLayout();
  detect_ = new QPushButton(action_icon(ActionIcon::Inspect), "Find landmarks");
  detect_->setObjectName("detectRinkLandmarksButton");
  stop_ = new QPushButton(action_icon(ActionIcon::Stop), "Stop");
  stop_->setObjectName("stopRinkMapButton");
  toolbar->addWidget(detect_);
  mask_ = new QPushButton(action_icon(ActionIcon::Inspect), "Use rink mask");
  mask_->setObjectName("suggestRinkMaskButton");
  mask_->setToolTip(
      "Suggest far boards and a smooth near-board arc from the saved ice mask. Select the near-board row to adjust its three points to ice level, then check Use.");
  toolbar->addWidget(mask_);
  connect(mask_, &QPushButton::clicked, this, [this] { update(false, true); });
  toolbar->addWidget(stop_);
  auto* fit = new QPushButton(action_icon(ActionIcon::Fit), "Fit images");
  fit->setObjectName("rinkMapFitImagesButton");
  toolbar->addWidget(fit);
  undo_ = new QPushButton(action_icon(ActionIcon::Undo), "Undo");
  undo_->setObjectName("rinkMapUndoButton");
  redo_ = new QPushButton(action_icon(ActionIcon::Next), "Redo");
  redo_->setObjectName("rinkMapRedoButton");
  toolbar->addWidget(undo_);
  toolbar->addWidget(redo_);
  connect(undo_, &QPushButton::clicked, this, [this] { travelHistory(false); });
  connect(redo_, &QPushButton::clicked, this, [this] { travelHistory(true); });
  const auto shortcut = [this](QKeySequence key, QPushButton* button) {
    auto* action = new QShortcut(key, this);
    connect(action, &QShortcut::activated, button, &QPushButton::click);
  };
  shortcut(QKeySequence::Undo, undo_);
  shortcut(QKeySequence::Redo, redo_);
  detect_->setToolTip("Replaces earlier model detections; manual marks are kept. Undo restores the previous result.");
  toolbar->addStretch();
  toolbar->addWidget(new PreviewDialogWindowSizeButton(this));
  root->addLayout(toolbar);
  auto* instructions = new QLabel(
      "Click a mark or its row to select it, drag green handles to adjust it, and press Delete to remove it. "
      "Choose a point or line to add marks; lines need two clicks. Scroll to zoom and drag the image to pan.");
  instructions->setWordWrap(true);
  root->addWidget(instructions);
  auto* splitter = new QSplitter(Qt::Horizontal);
  auto* preview = new QWidget();
  auto* preview_layout = new QVBoxLayout(preview);
  preview_layout->setContentsMargins(0, 0, 0, 0);
  auto* preview_header = new QHBoxLayout();
  feature_ = new QComboBox();
  feature_->setObjectName("rinkMapFeatureCombo");
  feature_->addItem("Select / edit / pan", "");
  for (const auto& feature : rink::RinkMapFeatures())
    feature_->addItem(QString(feature.line ? "Line: " : "Point: ") + feature.name, feature.id);
  preview_header->addWidget(feature_, 1);
  // The camera images are marked with the mouse: a double click there is two marks, and maximizes nothing.
  focus_ = new PreviewFocusButton(preview, /*double_click=*/false);
  preview_header->addWidget(focus_);
  preview_layout->addLayout(preview_header);
  auto* guided = new QGroupBox("Next landmark");
  auto* guided_layout = new QVBoxLayout(guided);
  guide_prompt_ = new QLabel("Find landmarks and use the rink mask, or start guided marking.");
  guide_prompt_->setObjectName("rinkMapGuidePrompt");
  guide_prompt_->setWordWrap(true);
  guide_prompt_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
  guided_layout->addWidget(guide_prompt_);
  auto* guided_buttons = new QHBoxLayout();
  guide_start_ = new QPushButton(action_icon(ActionIcon::Inspect), "Guide remaining marks");
  guide_start_->setObjectName("rinkMapGuideStart");
  guide_previous_ = new QPushButton(action_icon(ActionIcon::Previous), "Previous");
  guide_previous_->setObjectName("rinkMapGuidePrevious");
  guide_next_ = new QPushButton(action_icon(ActionIcon::Next), "Next / skip");
  guide_next_->setObjectName("rinkMapGuideNext");
  guide_action_ = new QPushButton(action_icon(ActionIcon::Apply), "Use this mark");
  guide_action_->setObjectName("rinkMapGuideApply");
  guide_action_->hide();
  for (auto* button : {guide_start_, guide_previous_, guide_next_, guide_action_})
    guided_buttons->addWidget(button);
  guided_layout->addLayout(guided_buttons);
  preview_layout->addWidget(guided);
  connect(guide_start_, &QPushButton::clicked, this, &RinkMapDialog::startGuide);
  connect(guide_previous_, &QPushButton::clicked, this, [this] { moveGuide(-1); });
  connect(guide_next_, &QPushButton::clicked, this, [this] { moveGuide(1); });
  connect(guide_action_, &QPushButton::clicked, this, &RinkMapDialog::applyGuideAction);
  tabs_ = new QTabWidget();
  tabs_->setObjectName("rinkMapCameraTabs");
  for (int camera = 0; camera < 2; ++camera) {
    cameras_[camera] = new RinkMapCanvas();
    cameras_[camera]->setObjectName(QString("rinkMapCamera%1").arg(camera));
    tabs_->addTab(
        cameras_[camera], tab_icon(camera ? "Right camera" : "Left camera"), camera ? "Right camera" : "Left camera");
    cameras_[camera]->clicked = [this, camera](QPointF point) { addPoint(camera, point); };
    cameras_[camera]->selected = [this](int row) {
      if (busy_ || (row == table_->currentRow() && (row < 0 || table_->selectionModel()->isRowSelected(row, {}))))
        return;
      if (row >= 0) {
        table_->selectRow(row);
        table_->scrollToItem(table_->item(row, 0));
      } else {
        table_->setCurrentCell(-1, -1);
        table_->clearSelection();
      }
    };
    cameras_[camera]->moved = [this](size_t index, size_t sample, QPointF point) {
      if (busy_ || index >= state_.document.observations.size())
        return;
      recordEdit();
      auto& observation = state_.document.observations[index];
      const QSize size = snapshot_->original_sizes[observation.camera];
      point.setX(std::clamp(point.x(), 0.0, double(size.width() - 1)));
      point.setY(std::clamp(point.y(), 0.0, double(size.height() - 1)));
      if (observation.automatic && observation.line && !observation.arc) {
        auto first = observation.pixels.front(), last = observation.pixels.back();
        (sample == 0 ? first : last) = cv::Point2d(point.x(), point.y());
        observation.pixels = {first, last};
      } else {
        observation.pixels[sample] = cv::Point2d(point.x(), point.y());
      }
      observation.automatic = false;
      observation.mask_revision.clear();
      observation.confidence = 1;
      update();
    };
  }
  preview_layout->addWidget(tabs_, 1);
  splitter->addWidget(preview);
  auto* sidebar_scroll = new QScrollArea();
  sidebar_scroll->setWidgetResizable(true);
  sidebar_scroll->setFrameShape(QFrame::NoFrame);
  sidebar_ = sidebar_scroll;
  sidebar_->setMinimumWidth(360);
  auto* sidebar_content = new QWidget();
  sidebar_scroll->setWidget(sidebar_content);
  auto* side = new QVBoxLayout(sidebar_content);
  side->setContentsMargins(0, 0, 0, 0);
  auto* heading = new QLabel("Observed landmarks");
  side->addWidget(heading);
  minimap_readiness_ = new QLabel();
  minimap_readiness_->setObjectName("rinkMapMinimapReadiness");
  framing_readiness_ = new QLabel();
  framing_readiness_->setObjectName("rinkMapFramingReadiness");
  for (auto* label : {minimap_readiness_, framing_readiness_}) {
    label->setWordWrap(true);
    side->addWidget(label);
  }
  guidance_ = new QLabel();
  guidance_->setObjectName("rinkMapGuidanceLabel");
  guidance_->setWordWrap(true);
  guidance_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
  side->addWidget(guidance_);
  auto* board_actions = new QHBoxLayout();
  for (int i = 0; i < 2; ++i) {
    auto* button = new QPushButton(action_icon(ActionIcon::Add), i ? "Mark far boards" : "Mark near boards");
    board_shortcuts_[i] = button;
    button->setObjectName(i ? "rinkMapMarkFarBoardsButton" : "rinkMapMarkNearBoardsButton");
    button->setToolTip("Click two separated points on the straight boards at ice level, away from rounded corners.");
    board_actions->addWidget(button);
    connect(button, &QPushButton::clicked, this, [this, i] {
      feature_->setCurrentIndex(feature_->findData(i ? "far-boards" : "near-boards"));
    });
  }
  side->addLayout(board_actions);
  table_ = new QTableWidget(0, 3);
  table_->setObjectName("rinkMapObservationsTable");
  table_->setMinimumHeight(140);
  table_->setAlternatingRowColors(true);
  table_->setStyleSheet("QTableWidget { background: white; alternate-background-color: #f0f0f0; color: #161616; }");
  table_->setHorizontalHeaderLabels({"Use", "Identity", "Source"});
  table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
  table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
  table_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
  table_->setSelectionBehavior(QAbstractItemView::SelectRows);
  table_->setSelectionMode(QAbstractItemView::SingleSelection);
  side->addWidget(table_, 1);
  remove_ = new QPushButton(action_icon(ActionIcon::Delete), "Delete selected mark");
  remove_->setObjectName("removeRinkMapObservationButton");
  remove_->setToolTip("Delete the selected mark from the image and list (Delete). Undo restores it.");
  goal_line_ends_ = new QPushButton(action_icon(ActionIcon::Apply), "Use goal-line ends at boards…");
  goal_line_ends_->setObjectName("rinkMapGoalLineEndsButton");
  goal_line_ends_->setToolTip(
      "Select a goal-line row. Reuse its existing endpoints as near/far board intersections after identifying the near end.");
  auto* row_actions = new QHBoxLayout();
  row_actions->addWidget(goal_line_ends_);
  row_actions->addWidget(remove_);
  side->addLayout(row_actions);
  connect(goal_line_ends_, &QPushButton::clicked, this, &RinkMapDialog::useGoalLineEnds);
  auto* layout_box = new QGroupBox("Rink dimensions (assumptions, metres)");
  auto* form = new QFormLayout(layout_box);
  const char* labels[]{"Length", "Width", "Centre to blue line", "Goal line from end", "Corner radius"};
  const auto baseline_layout = ReadRinkMapDefaults();
  if (!baseline_layout.ok())
    throw std::runtime_error(baseline_layout.status().ToString());
  state_.document.layout = *baseline_layout;
  const auto& layout = state_.document.layout;
  const double values[]{
      layout.length, layout.width, layout.blue_line_distance, layout.goal_inset, layout.corner_radius};
  for (size_t i = 0; i < dimensions_.size(); ++i) {
    dimensions_[i] = new QDoubleSpinBox();
    dimensions_[i]->setObjectName(QString("rinkMapDimension%1").arg(i));
    dimensions_[i]->setRange(i == 4 ? 0 : 0.1, 80);
    dimensions_[i]->setDecimals(4);
    dimensions_[i]->setValue(values[i]);
    form->addRow(labels[i], dimensions_[i]);
    connect(dimensions_[i], qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this] {
      if (!rebuilding_) {
        if (!pending_dimension_edit_)
          pending_dimension_edit_ = captureEdit();
        state_.document.layout = dimensionValues();
        resolved_ = false;
        state_.fit = {};
        state_.projected_layout = {};
        refresh();
        save_->setEnabled(false);
        refresh_timer_.start();
      }
    });
  }
  side->addWidget(layout_box);
  schematic_ = new RinkMapSchematic();
  schematic_->setObjectName("rinkMapSchematic");
  side->addWidget(schematic_);
  splitter->addWidget(sidebar_);
  splitter->setStretchFactor(0, 3);
  splitter->setStretchFactor(1, 2);
  root->addWidget(splitter, 1);
  status_ = new QLabel();
  status_->setObjectName("rinkMapStatus");
  status_->setWordWrap(true);
  status_->setMinimumHeight(42);
  root->addWidget(status_);
  edited_ = new QLabel();
  edited_->setObjectName("rinkMapEditedLabel");
  root->addWidget(edited_);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
  save_ = buttons->addButton("Save partial map", QDialogButtonBox::ActionRole);
  save_->setObjectName("saveRinkMapButton");
  save_->setIcon(action_icon(ActionIcon::Save));
  root->addWidget(buttons);
  refresh_timer_.setSingleShot(true);
  refresh_timer_.setInterval(250);
  connect(&refresh_timer_, &QTimer::timeout, this, [this] { update(); });
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  connect(save_, &QPushButton::clicked, this, [this] { save(); });
  connect(detect_, &QPushButton::clicked, this, [this] { update(true); });
  connect(stop_, &QPushButton::clicked, this, [this] {
    if (job_)
      job_->cancelled = true;
    restorePreview();
    setStatus("Stopping rink analysis…");
  });
  connect(fit, &QPushButton::clicked, this, [this] {
    for (auto* camera : cameras_)
      camera->fit();
  });
  connect(feature_, &QComboBox::currentIndexChanged, this, [this] {
    if (!guide_selecting_)
      leaveGuide();
    cancelLine();
    for (auto* camera : cameras_)
      camera->marking = !feature_->currentData().toString().isEmpty();
  });
  connect(tabs_, &QTabWidget::currentChanged, this, [this] { cancelLine(); });
  connect(focus_, &QToolButton::clicked, this, [this] {
    const bool focused = !sidebar_->isHidden();
    sidebar_->setVisible(!focused);
    focus_->setFocused(focused);
  });
  connect(remove_, &QPushButton::clicked, this, &RinkMapDialog::removeSelected);
  connect(table_, &QTableWidget::itemSelectionChanged, this, [this] {
    if (!rebuilding_) {
      const int row = selectedObservationRow(table_);
      if (!guide_selecting_ && guide_active_ && guide_index_ < guide_steps_.size() &&
          row != guide_steps_[guide_index_].observation)
        leaveGuide();
      if (row >= 0 && row < int(state_.document.observations.size()))
        tabs_->setCurrentIndex(state_.document.observations[row].camera);
      refresh();
    }
  });
  connect(table_, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* item) {
    if (rebuilding_ || busy_ || item->column() != 0 || item->row() < 0 ||
        size_t(item->row()) >= state_.document.observations.size())
      return;
    recordEdit();
    state_.document.observations[item->row()].enabled = item->checkState() == Qt::Checked;
    update();
  });
  auto snapshot = LoadRinkMapSnapshot(game_directory);
  if (!snapshot.ok()) {
    setStatus(QString::fromStdString(snapshot.status().ToString()), true);
    setBusy(false);
    return;
  }
  snapshot_ = std::move(*snapshot);
  state_.document.generation = snapshot_->generation;
  state_.document.calibration_revision = snapshot_->revision.toStdString();
  for (int camera = 0; camera < 2; ++camera)
    cameras_[camera]->setImage(snapshot_->images[camera], snapshot_->original_sizes[camera]);
  const auto& saved = snapshot_->saved_map;
  QString load_notice;
  if (saved) {
    auto document = rink::ParseRinkMap(*saved);
    if (!document.ok()) {
      load_notice = QString::fromStdString(document.status().ToString());
    } else if (
        document->generation != snapshot_->generation ||
        document->calibration_revision != snapshot_->revision.toStdString()) {
      load_notice = "The saved map belongs to an older calibration. New marks will be saved against this calibration.";
    } else {
      state_.document = *document;
      const auto& dims = document->layout;
      const double restored[]{dims.length, dims.width, dims.blue_line_distance, dims.goal_inset, dims.corner_radius};
      rebuilding_ = true;
      for (size_t i = 0; i < dimensions_.size(); ++i)
        dimensions_[i]->setValue(restored[i]);
      rebuilding_ = false;
    }
  }
  state_.document.layout = dimensionValues();
  clean_document_ = state_.document;
  setBusy(false);
  update();
  if (!load_notice.isEmpty()) {
    auto* notice = new QLabel(load_notice);
    notice->setWordWrap(true);
    root->insertWidget(2, notice);
  }
  QTimer::singleShot(0, this, [this] {
    for (auto* camera : cameras_)
      camera->fit();
  });
}

RinkMapDialog::~RinkMapDialog() {
  qApp->removeEventFilter(this);
  if (job_)
    job_->cancelled = true;
  if (worker_) {
    worker_->wait();
    delete worker_;
  }
}

bool RinkMapDialog::eventFilter(QObject* watched, QEvent* event) {
  if ((event->type() == QEvent::FocusIn || event->type() == QEvent::MouseButtonPress) && !rebuilding_ && !busy_ &&
      table_) {
    if (auto* identity = qobject_cast<QComboBox*>(watched); identity && table_->isAncestorOf(identity)) {
      const int row = table_->indexAt(identity->mapTo(table_->viewport(), QPoint())).row();
      if (row >= 0 && size_t(row) < state_.document.observations.size() &&
          !table_->selectionModel()->isRowSelected(row, {}))
        table_->selectRow(row);
    }
  }
  if (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress) {
    auto* key = static_cast<QKeyEvent*>(event);
    auto* widget = qobject_cast<QWidget*>(watched);
    const bool editing_marks = widget && table_ && cameras_[0] && cameras_[1] &&
        (widget == table_ || table_->isAncestorOf(widget) || widget == cameras_[0] || widget == cameras_[1] ||
         cameras_[0]->isAncestorOf(widget) || cameras_[1]->isAncestorOf(widget));
    if (editing_marks && key->key() == Qt::Key_Delete && key->modifiers() == Qt::NoModifier &&
        !QApplication::activePopupWidget()) {
      if (event->type() == QEvent::KeyPress && !key->isAutoRepeat())
        removeSelected();
      key->accept();
      return true;
    }
  }
  return route_value_control_wheel(this, watched, event) || QDialog::eventFilter(watched, event);
}

void RinkMapDialog::removeSelected() {
  const int row = selectedObservationRow(table_);
  if (busy_ || !snapshot_ || close_prompt_active_ || QApplication::mouseButtons() != Qt::NoButton || row < 0 ||
      row >= int(state_.document.observations.size()))
    return;
  recordEdit();
  guide_active_ = false;
  guide_steps_.clear();
  state_.document.observations.erase(state_.document.observations.begin() + row);
  // A different observation will occupy this row after rebuilding. Leave it
  // unselected until the user explicitly chooses it in the image or list.
  {
    const QSignalBlocker blocker(table_);
    table_->clearSelection();
    table_->setCurrentCell(-1, -1);
  }
  update();
}

rink::RinkLayout RinkMapDialog::dimensionValues() const {
  return {
      dimensions_[0]->value(),
      dimensions_[1]->value(),
      dimensions_[2]->value(),
      dimensions_[3]->value(),
      dimensions_[4]->value()};
}

RinkMapDialog::EditState RinkMapDialog::captureEdit() const {
  auto document = state_.document;
  for (auto& observation : document.observations)
    observation.rays.clear(); // Recomputed from original pixels after restoration.
  return {std::move(document), history_detections_};
}

bool RinkMapDialog::hasUnsavedEdits() const {
  return clean_document_ && !sameInputs(*clean_document_, state_.document);
}

void RinkMapDialog::flushDimensionEdit() {
  if (!pending_dimension_edit_)
    return;
  if (!sameInputs(pending_dimension_edit_->document, state_.document)) {
    undo_history_.push_back(std::move(*pending_dimension_edit_));
    if (undo_history_.size() > 32)
      undo_history_.pop_front();
    redo_history_.clear();
  }
  pending_dimension_edit_.reset();
}

void RinkMapDialog::recordEdit() {
  flushDimensionEdit();
  undo_history_.push_back(captureEdit());
  if (undo_history_.size() > 32)
    undo_history_.pop_front();
  redo_history_.clear();
}

void RinkMapDialog::travelHistory(bool redo) {
  if (busy_ || !snapshot_ || QApplication::mouseButtons() != Qt::NoButton)
    return;
  flushDimensionEdit();
  auto& from = redo ? redo_history_ : undo_history_;
  auto& to = redo ? undo_history_ : redo_history_;
  if (from.empty())
    return;
  guide_active_ = false;
  guide_steps_.clear();
  to.push_back(captureEdit());
  auto restored = std::move(from.back());
  from.pop_back();
  state_.document = std::move(restored.document);
  history_detections_ = std::move(restored.detections);
  state_.detections = *history_detections_;
  const auto& layout = state_.document.layout;
  const double values[]{
      layout.length, layout.width, layout.blue_line_distance, layout.goal_inset, layout.corner_radius};
  rebuilding_ = true;
  for (size_t i = 0; i < dimensions_.size(); ++i)
    dimensions_[i]->setValue(values[i]);
  rebuilding_ = false;
  update();
}

void RinkMapDialog::refreshEditControls() {
  undo_->setEnabled(!busy_ && (!undo_history_.empty() || pending_dimension_edit_.has_value()));
  redo_->setEnabled(!busy_ && redo_history_.size() && !pending_dimension_edit_);
  const int selected = selectedObservationRow(table_);
  remove_->setEnabled(snapshot_ && !busy_ && selected >= 0 && size_t(selected) < state_.document.observations.size());
  goal_line_ends_->setEnabled(
      snapshot_ && !busy_ && !refresh_timer_.isActive() && state_.document.observations.size() < 128 && selected >= 0 &&
      size_t(selected) < state_.document.observations.size() &&
      hasGoalLineEnds(state_.document.observations[selected]));
  const bool dirty = hasUnsavedEdits();
  setWindowModified(dirty);
  edited_->setText(dirty ? "Unsaved changes — save this map before playback." : "No unsaved changes.");
}

void RinkMapDialog::refreshGuidance() {
  std::set<std::string> identities;
  size_t enabled = 0, unassigned = 0;
  bool cross = false, points = false;
  for (const auto& observation : state_.document.observations) {
    if (!observation.enabled)
      continue;
    ++enabled;
    if (observation.feature.empty()) {
      ++unassigned;
      continue;
    }
    identities.insert(observation.feature);
    points |= !observation.line;
    cross |= observation.line && observation.feature != "near-boards" && observation.feature != "far-boards";
  }
  QString readiness, help, color = "#925b00";
  const auto dimensions = rink::ValidateRinkLayout(dimensionValues());
  if (!snapshot_) {
    readiness = "Unavailable — calibration not loaded";
    help = "Complete NONA stitching calibration, then reopen this dialog. The map needs the calibrated camera views.";
  } else if (!dimensions.ok()) {
    readiness = "Not ready — invalid rink dimensions";
    help = QString::fromStdString(std::string(dimensions.message()));
  } else if (busy_ || refresh_timer_.isActive()) {
    readiness = "Checking current landmarks…";
    help = "Wait for the geometry check. Changes must be checked and saved before playback uses them.";
  } else if (!resolved_) {
    readiness = "Not ready — geometry check incomplete";
    help =
        "The current marks have not passed the geometry check. See the message below, correct the problem and retry.";
  } else if (state_.fit.state == rink::RinkMapState::kReady) {
    readiness = hasUnsavedEdits() ? "Geometry ready — review and save"
        : playback_verified_      ? "Ready — saved and validated for playback"
                                  : "Not ready — playback validation failed";
    color = hasUnsavedEdits() ? "#925b00" : "#237a3b";
    help =
        "Enough landmark data for both uses. You do not need every rink item or visible goals. "
        "Review the outline in both cameras, then Save reviewed map after changes. "
        "Goal estimates depend on the marks and rink dimensions.\n"
        "Enable the mini-map for playback. Program framing is off by default; enable it under Program → Rink framing.";
    if (!hasUnsavedEdits() && !playback_verified_) {
      color = "#b23b32";
      help = playback_error_;
    }
  } else if (state_.fit.state == rink::RinkMapState::kInconsistent) {
    readiness = "Not ready — marks need correction";
    color = "#b23b32";
    help = QString::fromStdString(state_.fit.message);
  } else {
    readiness = "Not ready — more independent landmarks needed";
    const bool only_cross_lines =
        cross && !points && !identities.count("near-boards") && !identities.count("far-boards");
    const bool goal_line_ends =
        only_cross_lines && identities.count("goal-left-line") && identities.count("goal-right-line");
    if (goal_line_ends) {
      help =
          "Both goal lines are marked. To locate goal centres, identify their board intersections. "
          "If your clicks already meet the boards at ice level, select each goal-line row and choose "
          "Use goal-line ends at boards. This reuses your clicks.";
    } else {
      help = only_cross_lines
          ? "Centre, blue and goal lines are parallel. They do not pin down positions across the rink, so players and play cannot be placed reliably."
          : "The assigned marks do not yet locate positions both along and across the ice. Repeated marks of one feature are not enough.";
    }
    // Suggestions are alternatives, never a second readiness gate. Only the
    // calibrated fit can accept the marks, including combinations not listed.
    const std::vector<std::vector<std::string>> alternatives{
        {"blue-left-line", "blue-right-line", "far-boards", "center"},
        {"goal-left-line", "goal-right-line", "far-boards", "center"},
        {"goal-left-line", "goal-right-line", "near-boards", "far-boards"},
        {"center-line", "blue-left-line", "near-boards", "far-boards"},
        {"center-line", "blue-right-line", "near-boards", "far-boards"},
        {"center-near", "center-far", "blue-left-near", "blue-left-far"},
        {"center-near", "center-far", "blue-right-near", "blue-right-far"},
        {"goal-left-near", "goal-left-far", "goal-right-near", "goal-right-far"}};
    std::vector<std::string> missing;
    for (const auto& alternative : alternatives) {
      std::vector<std::string> candidate;
      for (const auto& feature : alternative)
        if (!identities.count(feature))
          candidate.push_back(feature);
      if (missing.empty() || candidate.size() < missing.size())
        missing = std::move(candidate);
      if (missing.empty())
        break;
    }
    if (missing.empty()) {
      help +=
          "\nThese identities could be sufficient, but their measured positions are too ambiguous. Spread endpoints along the actual marking and check that each identity is correct.";
    } else {
      QStringList names;
      for (const auto& id : missing)
        for (const auto& feature : rink::RinkMapFeatures())
          if (id == feature.id)
            names << feature.name;
      help +=
          (goal_line_ends ? "\nOr add or enable: " : "\nTo complete the map, add or enable: ") + names.join(", ") + ".";
    }
    help += "\nUse ice-level marks, never board tops. Save partial map keeps unfinished work.";
  }
  minimap_readiness_->setText("Playback mini-map: " + readiness);
  framing_readiness_->setText("Program framing: " + readiness);
  for (auto* label : {minimap_readiness_, framing_readiness_})
    label->setStyleSheet("font-weight: bold; color: " + color);
  if (unassigned)
    help += (state_.fit.state == rink::RinkMapState::kReady
                 ? QString("\nThe %1 unassigned detection(s) are unused; no further marks are required.")
                 : QString("\nGuided marking can help assign the %1 unassigned detection(s), or use the list."))
                .arg(unassigned);
  guidance_->setText(QString("%1 enabled marks · %2 distinct identities · %3 unassigned\n%4")
                         .arg(enabled)
                         .arg(identities.size())
                         .arg(unassigned)
                         .arg(help));
}

void RinkMapDialog::cancelLine() {
  first_line_point_.reset();
  for (auto* camera : cameras_)
    if (camera)
      camera->pendingPoint(std::nullopt);
}

void RinkMapDialog::leaveGuide() {
  if (!guide_active_)
    return;
  guide_active_ = false;
  guide_advance_ = false;
  guide_action_->hide();
  guide_prompt_->setText(
      "Manual editing. Choose Guide remaining marks for updated steps, or Previous / Next to resume.");
}

void RinkMapDialog::startGuide() {
  if (busy_ || !snapshot_ || !resolved_)
    return;
  guide_steps_.clear();
  guide_index_ = 0;
  guide_active_ = true;
  guide_advance_ = false;
  for (const auto row : state_.fit.review_observations)
    guide_steps_.push_back({state_.document.observations[row].feature, int(row), true});
  if (guide_steps_.empty() && state_.fit.state != rink::RinkMapState::kReady) {
    // Choose a usable recipe that reuses the operator's existing evidence.
    // Recipes suggest inputs only; the calibrated fit remains authoritative.
    const std::vector<std::vector<std::string>> recipes{
        {"goal-left-near", "goal-left-far", "goal-right-near", "goal-right-far"},
        {"blue-left-line", "blue-right-line", "far-boards", "center"},
        {"goal-left-line", "goal-right-line", "far-boards", "center"},
        {"goal-left-line", "goal-right-line", "near-boards", "far-boards"},
        {"center-line", "blue-left-line", "near-boards", "far-boards"},
        {"center-line", "blue-right-line", "near-boards", "far-boards"},
        {"center-near", "center-far", "blue-left-near", "blue-left-far"},
        {"center-near", "center-far", "blue-right-near", "blue-right-far"}};
    int best_cost = 1000;
    for (const auto& recipe : recipes) {
      int cost = 0;
      std::vector<GuideStep> steps;
      std::set<size_t> assigned;
      for (const auto& feature : recipe) {
        const bool line_feature =
            std::any_of(rink::RinkMapFeatures().begin(), rink::RinkMapFeatures().end(), [&](const auto& definition) {
              return feature == definition.id && definition.line;
            });
        int row = -1, item_cost = 3;
        for (size_t i = 0; i < state_.document.observations.size(); ++i) {
          const auto& mark = state_.document.observations[i];
          if (assigned.count(i))
            continue;
          const bool candidate = line_feature && mark.line && mark.feature.empty() &&
              ((feature.find("blue-") == 0 && mark.label == "Blue Line") ||
               (feature.find("goal-") == 0 && mark.label == "Goal Line"));
          const int candidate_cost = mark.feature == feature ? (mark.enabled ? 0 : 1) : candidate ? 2 : 4;
          if (candidate_cost < item_cost) {
            row = int(i);
            item_cost = candidate_cost;
          }
        }
        if (row >= 0)
          assigned.insert(size_t(row));
        steps.push_back({feature, row, false});
        cost += item_cost;
      }
      if (cost < best_cost) {
        best_cost = cost;
        guide_steps_ = std::move(steps);
      }
    }
    while (guide_index_ < guide_steps_.size()) {
      const auto& step = guide_steps_[guide_index_];
      if (step.observation < 0)
        break;
      const auto& mark = state_.document.observations[step.observation];
      if (!mark.enabled || mark.feature != step.feature)
        break;
      ++guide_index_;
    }
    // Complete identities can still conflict. Open their first mark for
    // correction instead of claiming that adding arbitrary evidence will help.
    if (guide_index_ == guide_steps_.size() && state_.fit.state != rink::RinkMapState::kReady)
      guide_index_ = 0;
  }
  showGuideStep();
}

void RinkMapDialog::moveGuide(int direction) {
  if (busy_ || !snapshot_)
    return;
  guide_active_ = true;
  if (direction < 0 && guide_index_)
    --guide_index_;
  else if (direction > 0 && guide_index_ < guide_steps_.size())
    ++guide_index_;
  showGuideStep();
}

void RinkMapDialog::showGuideStep() {
  if (busy_ || !guide_active_)
    return;
  guide_selecting_ = true;
  feature_->setCurrentIndex(0);
  cancelLine();
  guide_action_->hide();
  guide_previous_->setEnabled(guide_index_ > 0);
  guide_next_->setEnabled(guide_index_ < guide_steps_.size());
  if (guide_index_ >= guide_steps_.size()) {
    guide_prompt_->setText(
        state_.fit.state == rink::RinkMapState::kReady
            ? "Geometry is ready. Review the outline in both cameras, then Save reviewed map for playback."
            : "Some marks still need attention. Choose Guide remaining marks to update the steps, or Previous to review.");
    guide_selecting_ = false;
    return;
  }
  auto& step = guide_steps_[guide_index_];
  // Indices can change after an ordinary list edit or Undo. Rebind by identity
  // rather than selecting or changing an unrelated observation.
  if (step.observation >= int(state_.document.observations.size()) ||
      (step.observation >= 0 && !state_.document.observations[step.observation].feature.empty() &&
       state_.document.observations[step.observation].feature != step.feature))
    step.observation = -1;
  if (step.observation < 0)
    for (size_t i = 0; i < state_.document.observations.size(); ++i)
      if (state_.document.observations[i].feature == step.feature) {
        step.observation = int(i);
        break;
      }
  const auto found = std::find_if(rink::RinkMapFeatures().begin(), rink::RinkMapFeatures().end(), [&](const auto& f) {
    return step.feature == f.id;
  });
  const QString name = found == rink::RinkMapFeatures().end() ? QString::fromStdString(step.feature) : found->name;
  QString instruction;
  if (step.observation >= 0) {
    const auto& mark = state_.document.observations[step.observation];
    table_->selectRow(step.observation);
    table_->scrollToItem(table_->item(step.observation, 0));
    tabs_->setCurrentIndex(mark.camera);
    if (step.conflict && !mark.enabled) {
      instruction = name + " is excluded. Its coordinates are retained; use the list to enable it after correction.";
    } else if (
        step.conflict &&
        std::find(
            state_.fit.review_observations.begin(), state_.fit.review_observations.end(), size_t(step.observation)) !=
            state_.fit.review_observations.end()) {
      instruction = "Review " + name +
          ": this mark conflicts with the other landmarks. Drag it to the correct "
          "ice-level location or exclude it if it is wrong. Its coordinates are kept for Undo or later correction.";
      guide_action_->setText("Exclude this mark");
      guide_action_->show();
    } else if (mark.feature.empty() || !mark.enabled) {
      instruction = "Review the highlighted " + name +
          ". Adjust its handles on the ice marking, then confirm. "
          "Near/far boards mean the ice edge, not the board top. Use Next to skip an incorrect suggestion.";
      guide_action_->setText("Use as " + name);
      guide_action_->show();
    } else {
      instruction = name + " is already marked. Drag its handles to correct it, or choose Next.";
    }
  } else {
    const int preferred_camera = step.feature.find("right") != std::string::npos ? 1 : 0;
    tabs_->setCurrentIndex(preferred_camera);
    table_->clearSelection();
    table_->setCurrentCell(-1, -1);
    feature_->setCurrentIndex(feature_->findData(QString::fromStdString(step.feature)));
    if (step.feature == "center")
      instruction =
          "Select centre ice: click the centre faceoff dot, in the middle of the centre circle. "
          "Do not click where the centre line meets the boards.";
    else if (found != rink::RinkMapFeatures().end() && found->line)
      instruction = "Mark " + name + ": select two well-separated points on the same ice-level line.";
    else
      instruction = "Select " + name +
          ": click where the painted line meets the boards at ice level. "
          "Near is closest to the cameras; far is across the rink. Switch camera tabs if needed.";
  }
  guide_prompt_->setText(QString("Step %1 of %2 — %3").arg(guide_index_ + 1).arg(guide_steps_.size()).arg(instruction));
  guide_selecting_ = false;
  refresh();
}

void RinkMapDialog::applyGuideAction() {
  if (busy_ || !guide_active_ || guide_index_ >= guide_steps_.size())
    return;
  const auto step = guide_steps_[guide_index_];
  if (step.observation < 0 || step.observation >= int(state_.document.observations.size()))
    return;
  recordEdit();
  auto& mark = state_.document.observations[step.observation];
  if (step.conflict)
    mark.enabled = false;
  else {
    mark.feature = step.feature;
    mark.enabled = true;
  }
  guide_advance_ = true;
  update();
}

void RinkMapDialog::reject() {
  if (close_prompt_active_)
    return;
  if (first_line_point_) {
    cancelLine();
    setStatus("Unfinished line cancelled. Previous marks are unchanged.");
    return;
  }
  for (auto* dimension : dimensions_)
    dimension->interpretText();
  if (busy_) {
    close_after_worker_ = true;
    if (job_)
      job_->cancelled = true;
    setStatus("Stopping rink analysis before closing…");
    return;
  }
  const bool needs_update = refresh_timer_.isActive();
  refresh_timer_.stop();
  flushDimensionEdit();
  if (hasUnsavedEdits()) {
    close_prompt_active_ = true;
    QMessageBox prompt(
        QMessageBox::Question,
        "Discard rink map changes?",
        "Your rink map edits have not been saved. Discard these changes and close the editor?",
        QMessageBox::NoButton,
        this);
    prompt.setObjectName("rinkMapDiscardPrompt");
    auto* discard = prompt.addButton("Discard changes", QMessageBox::DestructiveRole);
    discard->setObjectName("rinkMapDiscardChanges");
    discard->setIcon(action_icon(ActionIcon::Delete));
    auto* keep = prompt.addButton("Keep editing", QMessageBox::RejectRole);
    keep->setObjectName("rinkMapKeepEditing");
    keep->setIcon(action_icon(ActionIcon::Cancel));
    prompt.setDefaultButton(keep);
    prompt.setEscapeButton(keep);
    prompt.exec();
    close_prompt_active_ = false;
    if (prompt.clickedButton() != discard) {
      if (needs_update || !resolved_)
        update();
      return;
    }
  }
  QDialog::reject();
}

void RinkMapDialog::setStatus(const QString& message, bool error) {
  status_->setText(message);
  status_->setStyleSheet(error ? "color: #d56565" : "");
}

void RinkMapDialog::restorePreview() {
  sidebar_->show();
  focus_->setFocused(false);
}

void RinkMapDialog::setBusy(bool busy) {
  busy_ = busy;
  const bool editable = snapshot_.has_value() && !busy;
  detect_->setEnabled(editable);
  mask_->setEnabled(editable);
  stop_->setEnabled(busy);
  feature_->setEnabled(editable);
  table_->setEnabled(editable);
  remove_->setEnabled(editable);
  for (auto* button : board_shortcuts_)
    button->setEnabled(editable);
  for (auto* dimension : dimensions_)
    dimension->setEnabled(editable);
  save_->setEnabled(
      editable && resolved_ && (snapshot_->saved_map.has_value() || !state_.document.observations.empty()));
  for (auto* control : {guide_start_, guide_previous_, guide_next_, guide_action_})
    if (control)
      control->setEnabled(editable);
  guide_previous_->setEnabled(editable && guide_index_ > 0 && !guide_steps_.empty());
  guide_next_->setEnabled(editable && guide_index_ < guide_steps_.size());
  refreshEditControls();
  refreshGuidance();
}

void RinkMapDialog::update(bool detect, bool use_mask) {
  if (busy_ || !snapshot_)
    return;
  flushDimensionEdit();
  refresh_timer_.stop();
  cancelLine();
  state_.document.layout = dimensionValues();
  auto valid = rink::ValidateRinkLayout(state_.document.layout);
  if ((!detect && !use_mask) || !valid.ok()) {
    resolved_ = false;
    state_.fit = {};
    state_.projected_layout = {};
    state_.mask_intersections.clear();
  }
  if (!valid.ok()) {
    setStatus(QString::fromStdString(std::string(valid.message())), true);
    save_->setEnabled(false);
    table_->setEnabled(false);
    // A combo box may be emitting currentIndexChanged. Rebuild on the next
    // turn so its sender survives the signal, and fence old row indices now.
    QTimer::singleShot(0, this, [this] {
      if (busy_)
        return; // The running update will rebuild from its result.
      rebuildTable();
      refresh();
      setBusy(false);
    });
    return;
  }
  setBusy(true);
  refresh();
  setStatus(
      use_mask     ? "Analysing the saved ice mask; fitting boards across local obstructions…"
          : detect ? "Preparing the landmark model (269 MiB on first use), then analysing the saved cameras…"
                   : "Updating calibrated rink geometry…");
  job_ = std::make_shared<Job>();
  const auto job = job_;
  const auto snapshot = *snapshot_;
  const auto document = state_.document;
  const auto before_detection = detect || use_mask ? std::optional<EditState>(captureEdit()) : std::nullopt;
  if (use_mask) {
    progress_ = new QProgressDialog("Checking the saved ice mask…", "Stop", 0, 0, this);
    progress_->setObjectName("rinkMapMaskProgress");
    progress_->setWindowTitle("Prepare rink mask");
    progress_->setWindowModality(Qt::WindowModal);
    progress_->setMinimumDuration(500);
    progress_->setValue(0);
    // The run is asked to end and then waited for: seconds, when it has a game to give back.
    connect(progress_, &QProgressDialog::canceled, this, [this, job] {
      job->cancelled = true;
      if (job_ == job)
        setStatus("Stopping rink analysis…");
    });
  }
  const auto prepare_mask = prepare_mask_;
  const bool check_playback = !detect && !use_mask && !hasUnsavedEdits() && snapshot.saved_map.has_value();
  if (!detect && !use_mask) {
    playback_verified_ = false;
    playback_error_.clear();
  }
  worker_ = QThread::create([this, job, snapshot, document, detect, use_mask, prepare_mask, check_playback] {
    const auto progress = [this, job](const QString& message) {
      QMetaObject::invokeMethod(
          this,
          [this, job, message] {
            if (job_ == job && progress_ && !job->cancelled)
              progress_->setLabelText(message);
          },
          Qt::QueuedConnection);
    };
    job->result = UpdateRinkMap(
        snapshot, document, detect, [job] { return job->cancelled.load(); }, use_mask, prepare_mask, progress);
    if (check_playback && job->result->ok() && (**job->result).fit.state == rink::RinkMapState::kReady) {
      const auto playback =
          rink::LoadPlaybackRinkMap(snapshot.game_directory.toStdString(), [job] { return job->cancelled.load(); });
      job->playback_status = playback.status();
    }
  });
  connect(worker_, &QThread::finished, this, [this, job, detect, use_mask, before_detection] {
    auto* completed = worker_;
    worker_ = nullptr;
    completed->deleteLater();
    if (progress_) {
      progress_->reset();
      progress_->deleteLater();
      progress_ = nullptr;
    }
    if (job->cancelled) {
      setStatus("Stopped. Previous marks are retained.");
    } else if (!job->result || !job->result->ok()) {
      setStatus(
          job->result ? QString::fromStdString(job->result->status().ToString()) : "Rink analysis did not complete",
          true);
    } else {
      auto result = std::move(**job->result);
      if (!detect) {
        result.detections = std::move(state_.detections);
      }
      if (detect || use_mask) {
        undo_history_.push_back(*before_detection);
        if (undo_history_.size() > 32)
          undo_history_.pop_front();
        redo_history_.clear();
        if (detect)
          history_detections_ = std::make_shared<Detections>(result.detections);
      }
      state_ = std::move(result);
      resolved_ = true;
      if (job->playback_status) {
        playback_verified_ = job->playback_status->ok();
        playback_error_ = QString::fromStdString(std::string(job->playback_status->message()));
      } else if (hasUnsavedEdits()) {
        playback_verified_ = false;
        playback_error_.clear();
      }
      setStatus(
          (state_.assistance_message.empty() ? QString() : QString::fromStdString(state_.assistance_message) + "\n") +
          QString::fromStdString(state_.fit.message) +
          (state_.fit.state == rink::RinkMapState::kReady
               ? QString("  Residual to %1 marks: %2° (not a position accuracy).")
                     .arg(state_.fit.constraints)
                     .arg(state_.fit.rms_degrees, 0, 'f', 3)
               : "") +
          (detect
               ? " Assign each blue/goal line to its rink end in the list; unassigned detections do not constrain the map."
               : ""));
    }
    job_.reset();
    setBusy(false);
    rebuildTable();
    if (use_mask && !job->cancelled && job->result && job->result->ok()) {
      for (size_t row = 0; row < state_.document.observations.size(); ++row) {
        const auto& mark = state_.document.observations[row];
        if (mark.arc && mark.automatic && !mark.mask_revision.empty()) {
          table_->selectRow(int(row));
          tabs_->setCurrentIndex(mark.camera);
          break;
        }
      }
    }
    refresh();
    if (!job->cancelled && job->result && job->result->ok()) {
      if (detect || use_mask || (!guide_active_ && guide_steps_.empty() && !state_.fit.review_observations.empty()))
        startGuide();
      else if (guide_advance_) {
        guide_advance_ = false;
        moveGuide(1);
      } else if (guide_active_)
        showGuideStep();
    }
    if (close_after_worker_) {
      close_after_worker_ = false;
      QTimer::singleShot(0, this, [this] { reject(); });
    }
  });
  worker_->start();
}

void RinkMapDialog::refresh() {
  for (int camera = 0; camera < 2; ++camera)
    cameras_[camera]->overlays(state_, camera, selectedObservationRow(table_), !busy_);
  schematic_->layout = state_.document.layout;
  schematic_->ready = state_.fit.state == rink::RinkMapState::kReady;
  schematic_->update();
  save_->setText(state_.fit.state == rink::RinkMapState::kReady ? "Save reviewed map" : "Save partial map");
  refreshEditControls();
  refreshGuidance();
}

void RinkMapDialog::rebuildTable() {
  rebuilding_ = true;
  const int selected = selectedObservationRow(table_);
  table_->setRowCount(int(state_.document.observations.size()));
  for (size_t i = 0; i < state_.document.observations.size(); ++i) {
    const auto& observation = state_.document.observations[i];
    auto* enabled = new QTableWidgetItem();
    enabled->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
    enabled->setCheckState(observation.enabled ? Qt::Checked : Qt::Unchecked);
    table_->setItem(int(i), 0, enabled);
    auto* identity = new QComboBox();
    identity->setStyleSheet(QString("QComboBox { background: %1; color: #161616; }").arg(i % 2 ? "#f0f0f0" : "white"));
    identity->addItem(QString::fromStdString(observation.label) + " (unassigned)", "");
    for (const auto& feature : rink::RinkMapFeatures())
      if (feature.line == observation.line)
        identity->addItem(feature.name, feature.id);
    identity->setCurrentIndex(std::max(0, identity->findData(QString::fromStdString(observation.feature))));
    table_->setCellWidget(int(i), 1, identity);
    connect(identity, &QComboBox::currentIndexChanged, this, [this, i, identity] {
      if (rebuilding_ || busy_ || i >= state_.document.observations.size())
        return;
      leaveGuide();
      recordEdit();
      state_.document.observations[i].feature = identity->currentData().toString().toStdString();
      update();
    });
    auto* source = new QTableWidgetItem(
        QString(observation.camera ? "R · " : "L · ") +
        (!observation.mask_revision.empty() ? "mask · review"
             : observation.automatic        ? QString("model %1%").arg(qRound(observation.confidence * 100))
                                            : "manual"));
    source->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    table_->setItem(int(i), 2, source);
  }
  if (selected >= 0 && selected < table_->rowCount())
    table_->selectRow(selected);
  rebuilding_ = false;
}

void RinkMapDialog::addPoint(int camera, QPointF point) {
  if (busy_ || !snapshot_)
    return;
  if (state_.document.observations.size() >= 128) {
    setStatus("The map already has 128 marks. Remove an unused mark before adding another.", true);
    return;
  }
  const auto id = feature_->currentData().toString().toStdString();
  const auto found =
      std::find_if(rink::RinkMapFeatures().begin(), rink::RinkMapFeatures().end(), [&](const auto& feature) {
        return id == feature.id;
      });
  if (found == rink::RinkMapFeatures().end())
    return;
  if (found->line && (!first_line_point_ || first_line_camera_ != camera)) {
    first_line_point_ = point;
    first_line_camera_ = camera;
    cameras_[camera]->pendingPoint(point);
    setStatus("First line mark selected. Click a second point farther along the same marking.");
    return;
  }
  rink::RinkMapObservation observation;
  observation.feature = id;
  observation.label = found->name;
  observation.camera = camera;
  observation.line = found->line;
  if (found->line)
    observation.pixels.emplace_back(first_line_point_->x(), first_line_point_->y());
  observation.pixels.emplace_back(point.x(), point.y());
  recordEdit();
  cancelLine();
  state_.document.observations.push_back(std::move(observation));
  const bool guided = guide_active_ && guide_index_ < guide_steps_.size() && guide_steps_[guide_index_].feature == id;
  if (guided) {
    guide_steps_[guide_index_].observation = int(state_.document.observations.size()) - 1;
    guide_advance_ = true;
  }
  guide_selecting_ = guided;
  feature_->setCurrentIndex(0);
  guide_selecting_ = false;
  rebuildTable();
  table_->selectRow(int(state_.document.observations.size()) - 1);
  update();
}

void RinkMapDialog::useGoalLineEnds() {
  const int row = selectedObservationRow(table_);
  if (busy_ || refresh_timer_.isActive() || !snapshot_ || close_prompt_active_ || row < 0 ||
      size_t(row) >= state_.document.observations.size() || state_.document.observations.size() >= 128)
    return;
  const auto original = state_.document.observations[row];
  if (!hasGoalLineEnds(original))
    return;
  tabs_->setCurrentIndex(original.camera);
  QMessageBox prompt(
      QMessageBox::Question,
      "Identify the goal-line ends",
      QString(
          "%1: use the two numbered ends already marked in the camera image.\n\n"
          "Both ends must be where this goal line meets the boards at ice level. "
          "Which end meets the near boards (closest to the camera)?\n\n"
          "If either end stops short of the boards or sits on a board top, cancel and adjust it first.")
          .arg(featureName(original)),
      QMessageBox::NoButton,
      this);
  prompt.setObjectName("rinkMapGoalLineEndsPrompt");
  auto* first_near = prompt.addButton("End 1 is near", QMessageBox::AcceptRole);
  auto* last_near = prompt.addButton("End 2 is near", QMessageBox::AcceptRole);
  auto* cancel = prompt.addButton(QMessageBox::Cancel);
  first_near->setObjectName("rinkMapEnd1Near");
  last_near->setObjectName("rinkMapEnd2Near");
  cancel->setObjectName("rinkMapCancelEnds");
  first_near->setIcon(action_icon(ActionIcon::Apply));
  last_near->setIcon(action_icon(ActionIcon::Apply));
  prompt.setDefaultButton(cancel);
  prompt.setEscapeButton(cancel);
  close_prompt_active_ = true;
  prompt.exec();
  close_prompt_active_ = false;
  if (prompt.clickedButton() != first_near && prompt.clickedButton() != last_near)
    return;
  const bool first_is_near = prompt.clickedButton() == first_near;
  const std::string end = original.feature == "goal-left-line" ? "goal-left" : "goal-right";
  auto point = [&](bool near) {
    auto mark = original;
    mark.feature = end + (near ? "-near" : "-far");
    mark.label = featureName(mark).toStdString();
    mark.line = false;
    mark.arc = false;
    mark.automatic = false; // Explicitly confirmed points survive future model searches.
    mark.confidence = 1;
    mark.mask_revision.clear();
    mark.rays.clear();
    mark.pixels = {near == first_is_near ? original.pixels.front() : original.pixels.back()};
    return mark;
  };
  recordEdit();
  guide_active_ = false;
  guide_steps_.clear();
  state_.document.observations[row] = point(true);
  state_.document.observations.insert(state_.document.observations.begin() + row + 1, point(false));
  update();
}

bool RinkMapDialog::save() {
  if (busy_ || !snapshot_ || !resolved_ || refresh_timer_.isActive())
    return false;
  const auto status = SaveRinkMap(*snapshot_, state_.document);
  if (!status.ok()) {
    setStatus(QString::fromStdString(status.ToString()), true);
    return false;
  }
  clean_document_ = state_.document;
  refreshEditControls();
  refreshGuidance();
  if (state_.document.observations.empty()) {
    setStatus("Saved an empty rink map. Previous observations and goal estimates are cleared.");
    return true;
  }
  setStatus(
      state_.fit.state == rink::RinkMapState::kReady
          ? "Saved reviewed rink map and estimated goal centres for this calibration."
          : state_.fit.state == rink::RinkMapState::kInconsistent
          ? "Saved all marks. Review the marked positions, identities and rink dimensions before using this map."
          : "Saved all marks. To locate goal centres and players, add the missing landmarks listed above.");
  if (state_.fit.state == rink::RinkMapState::kReady)
    update();
  return true;
}
