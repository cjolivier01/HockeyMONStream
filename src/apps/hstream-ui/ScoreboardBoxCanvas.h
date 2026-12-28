#pragma once

#include <QtCore/QJsonObject>
#include <QtGui/QImage>
#include <QtWidgets/QWidget>

#include <functional>
#include <optional>
#include <vector>

struct ScoreboardBoxId {
  QString field, format, role;
  int index = -1;
  bool operator==(const ScoreboardBoxId& other) const {
    return field == other.field && format == other.format && role == other.role && index == other.index;
  }
};

class ScoreboardBoxCanvas final : public QWidget {
 public:
  ScoreboardBoxCanvas();
  QSize reference;
  QImage board;
  bool editable = false, alignGame = false;
  QRect defaultBounds, gameBounds;
  std::function<void(QRect)> align;
  std::function<void(const ScoreboardBoxId&)> select;
  std::function<void(QRect, bool append)> commit;
  std::function<void()> remove;
  void setBoxes(const QJsonObject& fields, ScoreboardBoxId id, QString label);
  void cancelGesture();
  bool drawBox = false, pan = false, showAllFields = false;
  void zoomBy(qreal factor, QPointF anchor);
  void fit();
  std::function<void(const std::vector<ScoreboardBoxId>&, QPoint)> moveGroup;
  std::function<void(bool)> groupChanged;
  std::function<void()> drawn;
  void setRegistrationOffset(QPoint offset);
  const ScoreboardBoxId& selection() const {
    return selected_;
  }

 protected:
  void paintEvent(QPaintEvent*) override;
  void mousePressEvent(QMouseEvent*) override;
  void mouseMoveEvent(QMouseEvent*) override;
  void mouseReleaseEvent(QMouseEvent*) override;
  void wheelEvent(QWheelEvent*) override;
  void keyPressEvent(QKeyEvent*) override;
  void focusOutEvent(QFocusEvent*) override;
  bool event(QEvent*) override;

 private:
  struct Box {
    ScoreboardBoxId id;
    QRect rect;
  };
  struct Handle {
    Qt::Edges edges;
    QPointF center;
  };
  enum class Action { Draw, Move, Resize, Select };
  struct Gesture {
    Action action;
    QPointF press;
    QPoint anchor;
    QRect original, preview;
    Qt::Edges edges;
    std::vector<ScoreboardBoxId> hits;
    QPoint registrationOffset;
    bool moved = false;
  };
  std::vector<Box> boxes_;
  ScoreboardBoxId selected_;
  QString label_;
  QPoint registrationOffset_;
  std::optional<Gesture> gesture_;
  std::vector<ScoreboardBoxId> last_hits_;
  QPointF last_click_;
  std::vector<ScoreboardBoxId> group_;
  QRect groupBounds() const;
  qreal zoom_ = 1;
  QPointF offset_;
  std::optional<QPointF> panFrom_;
  void constrainPan();
  QRectF area() const;
  QPoint boardPixel(QPointF pos) const;
  QRectF screenRect(QRect rect) const;
  QRect selectedRect() const;
  std::vector<Handle> handles(QRect box) const;
  Qt::Edges handleAt(QPointF pos) const;
  std::vector<ScoreboardBoxId> hitsAt(QPointF pos) const;
  void previewAt(QPointF pos);
  void updateCursor(QPointF pos);
};
