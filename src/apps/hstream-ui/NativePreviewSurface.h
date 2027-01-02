#pragma once

#include <QtCore/QElapsedTimer>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtGui/QImage>
#include <QtWidgets/QWidget>

namespace hm::ui {

// Keep an existing native window in sync even while its widget is hidden.
void set_native_child_geometry(QWidget* child, const QRect& geometry);

// A separate child, like the focus button. Never paint into a sink's window
// or sample its pixels to decide whether a new picture has arrived.
class PreviewWait {
 public:
  explicit PreviewWait(QWidget* host);
  ~PreviewWait();
  void setRenderer(QWidget* target) {
    renderer_ = target;
  }
  void expect(bool waiting);
  void presented();
  void observe(bool playing, qint64 position);

 private:
  void tick();
  void hide();
  void backingStore(bool enable);
  QWidget* host_;
  QPointer<QWidget> renderer_;
  QPointer<QWidget> icon_;
  WId backed_window_{0};
  QTimer timer_;
  QElapsedTimer elapsed_;
  qint64 position_{-1};
};

// Native video sinks own their pixels while WA_PaintOnScreen is set. Qt must
// not repaint incoming frames, but a geometry change needs a defined background
// even when the renderer is idle or its process is SIGSTOP-paused.
class NativePreviewSurface : public QWidget {
 public:
  using QWidget::QWidget;

  PreviewWait wait{this};

  void setImageMode(bool enabled);
  bool imageMode() const {
    return image_mode_;
  }
  void setImage(const QImage& image);
  QPaintEngine* paintEngine() const override;

 protected:
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  void showEvent(QShowEvent* event) override;

 private:
  void clearNativeSurface();
  bool image_mode_{false};
  bool native_paint_on_screen_{false};
  bool native_no_system_background_{false};
  QImage image_;
};

} // namespace hm::ui
