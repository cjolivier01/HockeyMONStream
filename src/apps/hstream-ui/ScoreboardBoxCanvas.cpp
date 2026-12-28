#include "ScoreboardBoxCanvas.h"
#include "hstream/src/libs/scoreboard/ReadingFields.h"

#include <QtCore/QJsonArray>
#include <QtGui/QKeyEvent>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QWheelEvent>

#include <algorithm>
#include <cmath>

ScoreboardBoxCanvas::ScoreboardBoxCanvas() {
  setObjectName("scoreboardLayoutCanvas");
  setMinimumSize(240, 160);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  setAccessibleName("Rectified scoreboard cell editor");
  setFocusPolicy(Qt::StrongFocus);
  setMouseTracking(true);
  setToolTip(
      tr("Click a box to select it. Drag it to move, or drag a handle to resize. "
         "Drag around boxes to select them together. Shift-drag to add a box. Wheel to zoom. Middle-drag to pan."));
}

void ScoreboardBoxCanvas::setBoxes(const QJsonObject& fields, ScoreboardBoxId id, QString label) {
  cancelGesture();
  constrainPan();
  group_.clear();
  selected_ = std::move(id);
  label_ = std::move(label);
  setAccessibleDescription(label_);
  boxes_.clear();
  defaultBounds = {};
  for (auto f = fields.begin(); f != fields.end(); ++f) {
    const auto formats = f.value().toObject();
    for (auto v = formats.begin(); v != formats.end(); ++v) {
      if (editable && !alignGame && !showAllFields && (f.key() != selected_.field || v.key() != selected_.format))
        continue;
      const auto roles = v.value().toObject();
      for (auto r = roles.begin(); r != roles.end(); ++r) {
        const auto cells = r.value().toArray();
        for (int i = 0; i < cells.size(); ++i) {
          const auto a = cells[i].toArray();
          if (a.size() == 4) {
            boxes_.push_back(
                {{f.key(), v.key(), r.key(), i}, {a[0].toInt(), a[1].toInt(), a[2].toInt(), a[3].toInt()}});
            defaultBounds |= boxes_.back().rect;
          }
        }
      }
    }
  }
  update();
}
void ScoreboardBoxCanvas::setRegistrationOffset(QPoint offset) {
  if (offset != registrationOffset_) {
    registrationOffset_ = offset;
    update();
  }
}
void ScoreboardBoxCanvas::cancelGesture() {
  gesture_.reset();
  if (panFrom_)
    setCursor(pan ? Qt::OpenHandCursor : Qt::ArrowCursor);
  panFrom_.reset();
  last_hits_.clear();
  update();
}
QRectF ScoreboardBoxCanvas::area() const {
  if (reference.isEmpty())
    return {};
  QSizeF size(reference);
  size.scale(rect().adjusted(8, 8, -8, -8).size(), Qt::KeepAspectRatio);
  size *= zoom_;
  return {offset_ + QPointF((width() - size.width()) / 2, (height() - size.height()) / 2), size};
}
void ScoreboardBoxCanvas::constrainPan() {
  const auto size = area().size();
  const qreal x = std::max(0., (size.width() - width() + 16) / 2);
  const qreal y = std::max(0., (size.height() - height() + 16) / 2);
  offset_ = {std::clamp(offset_.x(), -x, x), std::clamp(offset_.y(), -y, y)};
}
void ScoreboardBoxCanvas::zoomBy(qreal factor, QPointF anchor) {
  if (board.isNull() || reference.isEmpty())
    return;
  cancelGesture();
  const auto old = zoom_;
  zoom_ = std::clamp(zoom_ * factor, 1., 16.);
  const auto relative = anchor - QPointF(width() / 2., height() / 2.);
  offset_ = relative + (offset_ - relative) * (zoom_ / old);
  constrainPan();
  update();
}
void ScoreboardBoxCanvas::fit() {
  cancelGesture();
  zoom_ = 1;
  offset_ = {};
  update();
}
void ScoreboardBoxCanvas::wheelEvent(QWheelEvent* e) {
  const auto delta = e->pixelDelta().isNull() ? e->angleDelta().y() : e->pixelDelta().y();
  zoomBy(std::pow(1.25, delta / 120.), e->position());
  e->accept();
}
QRect ScoreboardBoxCanvas::groupBounds() const {
  QRect bounds;
  for (const auto& b : boxes_)
    if (std::find(group_.begin(), group_.end(), b.id) != group_.end())
      bounds |= b.rect;
  return bounds;
}
QPoint ScoreboardBoxCanvas::boardPixel(QPointF pos) const {
  const auto a = area();
  return {
      int(std::floor((pos.x() - a.left()) * reference.width() / a.width())),
      int(std::floor((pos.y() - a.top()) * reference.height() / a.height()))};
}
QRectF ScoreboardBoxCanvas::screenRect(QRect r) const {
  const auto a = area();
  const qreal sx = a.width() / reference.width(), sy = a.height() / reference.height();
  return {a.x() + r.x() * sx, a.y() + r.y() * sy, r.width() * sx, r.height() * sy};
}
QRect ScoreboardBoxCanvas::selectedRect() const {
  if (alignGame)
    return gameBounds.isEmpty() ? defaultBounds : gameBounds;
  for (const auto& box : boxes_)
    if (box.id == selected_)
      return box.rect;
  return {};
}
std::vector<ScoreboardBoxCanvas::Handle> ScoreboardBoxCanvas::handles(QRect box) const {
  if (!editable || group_.size() > 1 || box.isEmpty())
    return {};
  const auto r = screenRect(box);
  // Offset tiny-box handles so that even a single LED pixel has a move target.
  const auto corners =
      r.adjusted(r.width() < 16 ? -6 : 0, r.height() < 16 ? -6 : 0, r.width() < 16 ? 6 : 0, r.height() < 16 ? 6 : 0);
  using namespace Qt;
  std::vector<Handle> out{
      {LeftEdge | TopEdge, corners.topLeft()},
      {RightEdge | TopEdge, corners.topRight()},
      {LeftEdge | BottomEdge, corners.bottomLeft()},
      {RightEdge | BottomEdge, corners.bottomRight()}};
  if (r.width() >= 20) {
    out.push_back({TopEdge, {r.center().x(), corners.top()}});
    out.push_back({BottomEdge, {r.center().x(), corners.bottom()}});
  }
  if (r.height() >= 20) {
    out.push_back({LeftEdge, {corners.left(), r.center().y()}});
    out.push_back({RightEdge, {corners.right(), r.center().y()}});
  }
  return out;
}
Qt::Edges ScoreboardBoxCanvas::handleAt(QPointF pos) const {
  for (const auto& h : handles(selectedRect()))
    if (std::abs(h.center.x() - pos.x()) <= 4.5 && std::abs(h.center.y() - pos.y()) <= 4.5)
      return h.edges;
  return {};
}
std::vector<ScoreboardBoxId> ScoreboardBoxCanvas::hitsAt(QPointF pos) const {
  std::vector<ScoreboardBoxId> hits;
  const auto pixel = boardPixel(pos);
  for (const auto& box : boxes_)
    if (box.rect.contains(pixel))
      hits.push_back(box.id);
  return hits;
}
void ScoreboardBoxCanvas::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.fillRect(rect(), QColor(29, 32, 37));
  if (board.isNull() || reference.isEmpty()) {
    p.setPen(Qt::white);
    p.drawText(
        rect().adjusted(8, 8, -8, -8), Qt::AlignCenter | Qt::TextWordWrap, tr("No scoreboard frame to display."));
    return;
  }
  const auto a = area();
  p.setRenderHint(QPainter::SmoothPixmapTransform);
  // Rectangles and mouse coordinates stay in the saved layout. A positive
  // reading offset samples farther right/down, so move the image left/up.
  const auto offset = gesture_ ? gesture_->registrationOffset : registrationOffset_;
  p.save();
  p.setClipRect(a);
  p.drawImage(
      a.translated(-offset.x() * a.width() / reference.width(), -offset.y() * a.height() / reference.height()), board);
  p.restore();
  const auto draw = [&](QRect r, QColor color, int stroke) {
    p.setPen(QPen(color, stroke));
    p.setBrush(Qt::NoBrush);
    p.drawRect(screenRect(r));
  };
  QRect current = selectedRect();
  if (group_.size() > 1) {
    const auto delta = gesture_ && gesture_->action == Action::Move
        ? gesture_->preview.topLeft() - gesture_->original.topLeft()
        : QPoint();
    for (const auto& box : boxes_) {
      const bool picked = std::find(group_.begin(), group_.end(), box.id) != group_.end();
      draw(picked ? box.rect.translated(delta) : box.rect, picked ? QColor("#ffce49") : QColor("#5de7cb"), 2);
    }
    current = {};
  } else if (alignGame && !defaultBounds.isEmpty()) {
    const auto target = gesture_ ? gesture_->preview : current;
    const auto box = [](QRect r) { return hm::scoreboard::LayoutBox{r.x(), r.y(), r.width(), r.height()}; };
    for (const auto& b : boxes_) {
      const auto r = hm::scoreboard::MapLayoutBox(box(b.rect), box(defaultBounds), box(target));
      draw({r[0], r[1], r[2], r[3]}, QColor("#5de7cb"), 1);
    }
  } else
    for (const auto& b : boxes_) {
      if (b.id == selected_)
        continue;
      const bool group = b.id.field == selected_.field && b.id.format == selected_.format;
      draw(b.rect, group ? QColor("#5de7cb") : QColor(130, 185, 200, 160), group ? 2 : 1);
    }
  if (gesture_ && gesture_->moved && group_.empty() &&
      (gesture_->action == Action::Resize || gesture_->action == Action::Move))
    current = gesture_->preview;
  if (!current.isEmpty()) {
    draw(current, QColor("#ffce49"), 2);
    for (const auto& h : handles(current)) {
      p.setPen(QColor("#202020"));
      p.setBrush(QColor("#ffce49"));
      p.drawRect(QRectF(h.center.x() - 2.5, h.center.y() - 2.5, 5, 5));
    }
    const auto r = screenRect(current);
    const int labelWidth = std::min(width(), p.fontMetrics().horizontalAdvance(label_) + 16);
    const int labelHeight = p.fontMetrics().height() + 6;
    const int y = r.top() >= labelHeight + 9 ? int(r.top()) - labelHeight - 8 : int(r.bottom()) + 8;
    const QRect tag(
        std::clamp(int(r.left()), 0, std::max(0, width() - labelWidth)),
        std::clamp(y, 0, std::max(0, height() - labelHeight)),
        labelWidth,
        labelHeight);
    p.fillRect(tag, QColor(20, 26, 32, 235));
    p.setPen(QColor("#ffe398"));
    p.drawText(
        tag.adjusted(6, 0, -6, 0),
        Qt::AlignVCenter,
        p.fontMetrics().elidedText(label_, Qt::ElideRight, labelWidth - 12));
  }
  if (editable && gesture_ && gesture_->moved &&
      (gesture_->action == Action::Draw || gesture_->action == Action::Select))
    draw(gesture_->preview, Qt::yellow, 2);
}
void ScoreboardBoxCanvas::mousePressEvent(QMouseEvent* e) {
  if (board.isNull() || reference.isEmpty())
    return;
  if (e->button() == Qt::MiddleButton || (pan && e->button() == Qt::LeftButton)) {
    setFocus(Qt::MouseFocusReason);
    cancelGesture();
    panFrom_ = e->position();
    setCursor(Qt::ClosedHandCursor);
    return;
  }
  if (e->button() != Qt::LeftButton)
    return;
  setFocus(Qt::MouseFocusReason);
  const auto pos = e->position();
  if (alignGame) {
    const auto bounds = selectedRect();
    const auto edges = handleAt(pos);
    if (!bounds.isEmpty() && (edges || bounds.contains(boardPixel(pos))))
      gesture_ = Gesture{edges ? Action::Resize : Action::Move, pos, boardPixel(pos), bounds, bounds, edges, {}, {}};
    return;
  }
  const bool forceDraw = editable && (drawBox || e->modifiers().testFlag(Qt::ShiftModifier));
  const auto edges = forceDraw ? Qt::Edges{} : handleAt(pos);
  if (!edges && !area().contains(pos))
    return;
  const auto hits = forceDraw ? std::vector<ScoreboardBoxId>{} : hitsAt(pos);
  const bool picked = std::any_of(hits.begin(), hits.end(), [&](const auto& id) {
    return std::find(group_.begin(), group_.end(), id) != group_.end();
  });
  if (!picked && !group_.empty()) {
    group_.clear();
    groupChanged(false);
  }
  if (!picked && !edges && !hits.empty() && std::find(hits.begin(), hits.end(), selected_) == hits.end())
    select(hits.front());
  const auto box = picked ? groupBounds() : selectedRect();
  const auto action = forceDraw ? Action::Draw : edges ? Action::Resize : hits.empty() ? Action::Select : Action::Move;
  gesture_ = Gesture{action, pos, boardPixel(pos), box, box, edges, hits, registrationOffset_};
  e->accept();
}
void ScoreboardBoxCanvas::previewAt(QPointF pos) {
  auto& g = *gesture_;
  if (!g.moved && std::hypot(pos.x() - g.press.x(), pos.y() - g.press.y()) < 3)
    return;
  g.moved = true;
  if (!editable)
    return;
  const auto pixel = boardPixel(pos);
  const auto delta = pixel - g.anchor;
  auto r = g.original;
  const int xmax = reference.width() - 1, ymax = reference.height() - 1;
  if (g.action == Action::Draw || g.action == Action::Select) {
    const auto constrain = [&](QPoint p) { return QPoint(std::clamp(p.x(), 0, xmax), std::clamp(p.y(), 0, ymax)); };
    const auto start = constrain(g.anchor), end = constrain(pixel);
    r = QRect(
        QPoint{std::min(start.x(), end.x()), std::min(start.y(), end.y())},
        QPoint{std::max(start.x(), end.x()), std::max(start.y(), end.y())});
  } else if (g.action == Action::Move) {
    r.moveTo(
        std::clamp(r.x() + delta.x(), 0, reference.width() - r.width()),
        std::clamp(r.y() + delta.y(), 0, reference.height() - r.height()));
  } else {
    if (g.edges.testFlag(Qt::LeftEdge))
      r.setLeft(std::clamp(r.left() + delta.x(), 0, r.right()));
    if (g.edges.testFlag(Qt::RightEdge))
      r.setRight(std::clamp(r.right() + delta.x(), r.left(), xmax));
    if (g.edges.testFlag(Qt::TopEdge))
      r.setTop(std::clamp(r.top() + delta.y(), 0, r.bottom()));
    if (g.edges.testFlag(Qt::BottomEdge))
      r.setBottom(std::clamp(r.bottom() + delta.y(), r.top(), ymax));
  }
  g.preview = r;
  update();
}
void ScoreboardBoxCanvas::mouseMoveEvent(QMouseEvent* e) {
  if (panFrom_) {
    offset_ += e->position() - *panFrom_;
    panFrom_ = e->position();
    constrainPan();
    update();
  } else if (gesture_)
    previewAt(e->position());
  else
    updateCursor(e->position());
}
void ScoreboardBoxCanvas::mouseReleaseEvent(QMouseEvent* e) {
  if (panFrom_) {
    panFrom_.reset();
    updateCursor(e->position());
    return;
  }
  if (e->button() != Qt::LeftButton || !gesture_)
    return;
  previewAt(e->position());
  const auto g = *gesture_;
  gesture_.reset();
  if (g.moved) {
    last_hits_.clear();
    if (editable && (g.action == Action::Draw || g.preview != g.original)) {
      if (alignGame)
        align(g.preview);
      else if (g.action == Action::Select) {
        std::vector<ScoreboardBoxId> picked;
        for (const auto& b : boxes_)
          if (g.preview.intersects(b.rect))
            picked.push_back(b.id);
        if (!picked.empty())
          select(picked.front());
        if (picked.size() > 1) {
          group_ = std::move(picked);
          groupChanged(true);
        }
      } else if (g.action == Action::Move && group_.size() > 1) {
        const auto ids = group_;
        moveGroup(ids, g.preview.topLeft() - g.original.topLeft());
        group_ = ids;
        groupChanged(true);
      } else {
        commit(g.preview, g.action == Action::Draw);
        if (g.action == Action::Draw)
          drawn();
      }
    }
  } else if (!g.hits.empty()) {
    if (!group_.empty()) {
      select(g.hits.front());
    } else if (last_hits_ == g.hits && (last_click_ - g.press).manhattanLength() <= 3) {
      const auto it = std::find(g.hits.begin(), g.hits.end(), selected_);
      const auto next = it == g.hits.end() || std::next(it) == g.hits.end() ? g.hits.begin() : std::next(it);
      select(*next);
    }
    last_hits_ = g.hits;
    last_click_ = g.press;
  } else
    last_hits_.clear();
  updateCursor(e->position());
  update();
}
void ScoreboardBoxCanvas::updateCursor(QPointF pos) {
  if (board.isNull() || reference.isEmpty()) {
    unsetCursor();
    return;
  }
  if (pan || drawBox) {
    setCursor(pan ? Qt::OpenHandCursor : Qt::CrossCursor);
    return;
  }
  const auto e = handleAt(pos);
  if (e == (Qt::TopEdge | Qt::LeftEdge) || e == (Qt::BottomEdge | Qt::RightEdge))
    setCursor(Qt::SizeFDiagCursor);
  else if (e == (Qt::BottomEdge | Qt::LeftEdge) || e == (Qt::TopEdge | Qt::RightEdge))
    setCursor(Qt::SizeBDiagCursor);
  else if (e.testFlag(Qt::LeftEdge) || e.testFlag(Qt::RightEdge))
    setCursor(Qt::SizeHorCursor);
  else if (e)
    setCursor(Qt::SizeVerCursor);
  else if (alignGame ? selectedRect().contains(boardPixel(pos)) : !hitsAt(pos).empty())
    setCursor(editable ? Qt::SizeAllCursor : Qt::PointingHandCursor);
  else
    setCursor(Qt::ArrowCursor);
}
void ScoreboardBoxCanvas::keyPressEvent(QKeyEvent* e) {
  if (e->key() == Qt::Key_Escape && (gesture_ || panFrom_)) {
    cancelGesture();
    e->accept();
    return;
  }
  if (e->key() == Qt::Key_Delete && editable && !alignGame && selected_.index >= 0) {
    if (group_.empty() && !gesture_ && !panFrom_ && !e->isAutoRepeat())
      remove();
    e->accept();
    return;
  }
  QWidget::keyPressEvent(e);
}
void ScoreboardBoxCanvas::focusOutEvent(QFocusEvent* e) {
  cancelGesture();
  QWidget::focusOutEvent(e);
}
bool ScoreboardBoxCanvas::event(QEvent* e) {
  if (((gesture_ || panFrom_) && e->type() == QEvent::UngrabMouse) || e->type() == QEvent::Hide ||
      e->type() == QEvent::WindowDeactivate || e->type() == QEvent::Resize)
    cancelGesture();
  if (e->type() == QEvent::Resize)
    constrainPan();
  return QWidget::event(e);
}
