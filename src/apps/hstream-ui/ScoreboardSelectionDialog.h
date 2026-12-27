#pragma once

#include <QtCore/QJsonObject>
#include <QtCore/QPoint>
#include <QtCore/QPointF>
#include <QtCore/QPointer>
#include <QtCore/QUrl>
#include <QtCore/QVector>
#include <QtGui/QImage>
#include <QtGui/QPixmap>
#include <QtWidgets/QDialog>
#include <QtWidgets/QWidget>

#include <functional>

class QLabel;
class QCloseEvent;
class QMouseEvent;
class QPaintEvent;
class QNetworkAccessManager;
class QNetworkReply;
class QPushButton;
class QResizeEvent;
class QWheelEvent;

class ScoreboardSelectionCanvas : public QWidget {
 public:
  explicit ScoreboardSelectionCanvas(QWidget* parent = nullptr);

  bool setImage(const QString& path);
  bool setPreview(const QImage& image, const QSize& source_size);
  QImage rectifiedBoard(bool horizontal, bool vertical) const;
  void setPoints(const QVector<QPoint>& points);
  const QVector<QPoint>& points() const;
  QSize imageSize() const;
  QSize previewSize() const;
  double viewScale() const;
  quint64 viewportRenderCount() const;
  bool pointerInteractionActive() const;
  void fitImage();
  void actualSize();
  void focusPoints();
  void zoomBy(double factor);
  void undoLastPoint();
  void clearPoints();
  // Select independent endpoint pairs instead of a four-corner polygon.
  void setLineSelectionMode(int maximum_points = 8);
  struct ReferenceMark {
    QVector<QPointF> points;
    bool arc{false};
  };
  // Saved evidence in original image coordinates, drawn without editable handles.
  void setReferenceMarks(const QVector<ReferenceMark>& marks);

  std::function<void()> selectionChanged;
  std::function<void(const QPoint&, bool)> hoverChanged;

 protected:
  bool event(QEvent* event) override;
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void leaveEvent(QEvent* event) override;
  void wheelEvent(QWheelEvent* event) override;

 private:
  QPoint clampImagePoint(const QPointF& point) const;
  QPointF imageToScreen(const QPointF& point) const;
  QPointF screenToImage(const QPointF& point) const;
  int pointNear(const QPointF& position) const;
  void setScaleAround(const QPointF& position, double scale);
  void invalidateViewportCache();
  void renderViewportCache();
  void notifySelectionChanged();

  QImage image_;
  QSize image_size_;
  QVector<QPoint> points_;
  QVector<ReferenceMark> reference_marks_;
  bool line_selection_mode_{false};
  int maximum_points_{4};
  double view_scale_{1.0};
  QPointF view_offset_;
  bool view_initialized_{false};
  bool pointer_active_{false};
  bool pointer_moved_{false};
  int dragged_point_{-1};
  QPointF press_position_;
  QPointF pan_start_offset_;
  QPoint hover_point_;
  bool hover_valid_{false};
  QPixmap viewport_cache_;
  bool viewport_cache_valid_{false};
  quint64 viewport_render_count_{0};
};

class ScoreboardSelectionDialog : public QDialog {
 public:
  ScoreboardSelectionDialog(
      const QUrl& selector_url,
      const QString& image_path,
      const QVector<QPoint>& initial_points,
      QWidget* parent = nullptr,
      int request_timeout_ms = 10000);

  QString loadError() const;
  // Fetch the backend's session-local draft without persisting it or replacing
  // corners the operator has already begun editing.
  void loadProposal();
  void setRunScopedSelection();
  void closeAfterBackendCompletion();

  std::function<void(const QString&)> cancellationFailed;
  std::function<QString()> pointsOnlySaveError;
  std::function<bool(const ScoreboardSelectionCanvas&, const QJsonObject&, QJsonObject&)> reviewAlignment;

 protected:
  void reject() override;
  void closeEvent(QCloseEvent* event) override;

 private:
  enum class Submission {
    kSave,
    kNoScoreboard,
    kCancel,
  };

  void buildUi();
  void refreshSelectionUi();
  void updateHover(const QPoint& point, bool valid);
  void submit(Submission submission);
  void postSubmission(Submission submission, const QJsonObject& body);
  void finishSubmission(QNetworkReply* reply, Submission submission);
  void requestCancel();
  QUrl endpointFor(Submission submission) const;

  QUrl selector_url_;
  QString image_path_;
  QVector<QPoint> initial_points_;
  QString load_error_;
  ScoreboardSelectionCanvas* canvas_{nullptr};
  QLabel* selection_count_{nullptr};
  QLabel* status_title_{nullptr};
  QLabel* status_message_{nullptr};
  QLabel* hover_coordinates_{nullptr};
  QVector<QLabel*> point_values_;
  QPushButton* save_button_{nullptr};
  QPushButton* no_scoreboard_button_{nullptr};
  QPushButton* focus_button_{nullptr};
  QPushButton* undo_button_{nullptr};
  QPushButton* clear_button_{nullptr};
  QPushButton* cancel_button_{nullptr};
  QNetworkAccessManager* network_{nullptr};
  QPointer<QNetworkReply> pending_reply_;
  QPointer<QNetworkReply> proposal_reply_;
  bool run_scoped_{false};
  bool selection_edited_{false};
  bool submitting_{false};
  bool backend_completed_{false};
  int request_timeout_ms_{10000};
};
