#include "src/apps/hstream-ui/NativePreviewSurface.h"

#include <QtGui/QGuiApplication>
#include <QtGui/QPainter>
#include <QtGui/QWindow>
#include <QtWidgets/QApplication>
#include <QtWidgets/QStyle>
#if QT_CONFIG(xcb)
#include <QtGui/qguiapplication_platform.h>
#include <xcb/xcb.h>
#endif

namespace hm::ui {

void set_native_child_geometry(QWidget* child, const QRect& geometry) {
  child->setGeometry(geometry);
  // QWidget defers native geometry updates while hidden. Keep its existing
  // QWindow in sync too, so a delayed native resize cannot restore the initial
  // 100x30 size when a preview tab is shown. QWindow uses logical coordinates.
  if (QWindow* window = child->windowHandle()) {
    if (QWidget* parent = child->nativeParentWidget())
      window->setGeometry(QRect(child->mapTo(parent, QPoint()), child->size()));
  }
}

namespace {
class WaitIcon final : public QWidget {
 public:
  explicit WaitIcon(QWidget* parent) : QWidget(parent) {
    setObjectName("previewWait");
    setAccessibleName("Waiting for preview");
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setFixedSize(60, 60);
    if (QGuiApplication::platformName() == "xcb" && parent->internalWinId()) {
      setAttribute(Qt::WA_NativeWindow);
      setMask(QRegion(rect(), QRegion::Ellipse));
    }
    clock_.start();
  }

 protected:
  void paintEvent(QPaintEvent*) override;

 private:
  QElapsedTimer clock_;
};
} // namespace

PreviewWait::PreviewWait(QWidget* host) : host_(host), renderer_(host) {
  timer_.setTimerType(Qt::PreciseTimer);
  QObject::connect(&timer_, &QTimer::timeout, host, [this] { tick(); });
}

PreviewWait::~PreviewWait() {
  delete icon_;
}

// Without backing store X11 clips even a newly presented frame around a
// mapped sibling, leaving a black square when the indicator goes away.
// Ask the server to retain those pixels only while the icon is mapped.
void PreviewWait::backingStore(bool enable) {
#if QT_CONFIG(xcb)
  if (!renderer_ || !renderer_->internalWinId())
    return;
  const WId window = renderer_->internalWinId();
  if (enable ? !renderer_->testAttribute(Qt::WA_PaintOnScreen) : backed_window_ != window)
    return;
  if (auto* x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>()) {
    const uint32_t mode = enable ? XCB_BACKING_STORE_WHEN_MAPPED : XCB_BACKING_STORE_NOT_USEFUL;
    xcb_change_window_attributes(x11->connection(), window, XCB_CW_BACKING_STORE, &mode);
    backed_window_ = enable ? window : 0;
  }
#else
  Q_UNUSED(enable);
#endif
}

void PreviewWait::hide() {
  if (icon_ && !icon_->isHidden()) {
    icon_->hide();
    backingStore(false);
  }
}

void PreviewWait::expect(bool waiting) {
  if (waiting == elapsed_.isValid())
    return;
  if (waiting) {
    elapsed_.start();
    timer_.start(500);
  } else {
    elapsed_.invalidate();
    timer_.stop();
    position_ = -1;
    hide();
  }
}

void PreviewWait::presented() {
  if (!elapsed_.isValid())
    return;
  elapsed_.restart();
  if (icon_ && !icon_->isHidden()) {
    hide();
    timer_.start(500);
  }
}

void PreviewWait::observe(bool playing, qint64 position) {
  expect(playing);
  if (playing && position >= 0 && position_ != position) {
    position_ = position;
    presented();
  }
}

void PreviewWait::tick() {
  const auto left = 500 - elapsed_.elapsed();
  if (left > 0) {
    timer_.start(static_cast<int>(left));
    return;
  }
  if (!host_->isVisible()) {
    hide();
    timer_.start(500);
    return;
  }
  // A child of a direct-rendering widget shares its paint restrictions.
  // Use a sibling there, and a normal child on a Qt-painted preview.
  auto* parent = host_->testAttribute(Qt::WA_PaintOnScreen) ? host_->parentWidget() : host_;
  if (!parent)
    return;
  if (!icon_) {
    icon_ = new WaitIcon(parent);
    icon_->hide();
  }
  icon_->move(host_->mapTo(parent, QPoint((host_->width() - 60) / 2, (host_->height() - 60) / 2)));
  if (icon_->isHidden()) {
    backingStore(true);
    icon_->show();
    timer_.start(icon_->style()->styleHint(QStyle::SH_Widget_Animate) ? 32 : 250);
  }
  // Expanding or restoring an experiment raises the video target again.
  icon_->raise();
  icon_->update();
}

void WaitIcon::paintEvent(QPaintEvent*) {
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor(9, 18, 29, 172));
  painter.drawEllipse(rect());
  painter.setBrush(Qt::NoBrush);
  const QRectF ring(12, 12, 36, 36);
  painter.setPen(QPen(QColor(250, 252, 255, 61), 3.5));
  painter.drawEllipse(ring);
  painter.setPen(QPen(Qt::white, 3.5, Qt::SolidLine, Qt::RoundCap));
  const int rotation = style()->styleHint(QStyle::SH_Widget_Animate) ? (clock_.elapsed() % 960) * 6 : 0;
  painter.drawArc(ring, 120 * 16 - rotation, -110 * 16);
}

void NativePreviewSurface::setImageMode(bool enabled) {
  if (enabled == image_mode_)
    return;
  if (enabled) {
    native_paint_on_screen_ = testAttribute(Qt::WA_PaintOnScreen);
    native_no_system_background_ = testAttribute(Qt::WA_NoSystemBackground);
  }
  image_mode_ = enabled;
  image_ = {};
  setAttribute(Qt::WA_PaintOnScreen, enabled ? false : native_paint_on_screen_);
  setAttribute(Qt::WA_NoSystemBackground, enabled ? false : native_no_system_background_);
  update();
}

void NativePreviewSurface::setImage(const QImage& image) {
  if (!image_mode_)
    return;
  image_ = image;
  update();
}

QPaintEngine* NativePreviewSurface::paintEngine() const {
  return testAttribute(Qt::WA_PaintOnScreen) ? nullptr : QWidget::paintEngine();
}

void NativePreviewSurface::paintEvent(QPaintEvent* event) {
  if (!image_mode_) {
    QWidget::paintEvent(event);
    return;
  }
  QPainter painter(this);
  painter.fillRect(rect(), Qt::black);
  if (!image_.isNull()) {
    const QSize size = image_.size().scaled(this->size(), Qt::KeepAspectRatio);
    const QRect target(QPoint((width() - size.width()) / 2, (height() - size.height()) / 2), size);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(target, image_);
  }
}

void NativePreviewSurface::clearNativeSurface() {
#if QT_CONFIG(xcb)
  if (!testAttribute(Qt::WA_PaintOnScreen) || QGuiApplication::platformName() != "xcb")
    return;
  auto* x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
  if (!x11 || !internalWinId())
    return;
  auto* connection = x11->connection();
  const auto window = static_cast<xcb_window_t>(internalWinId());
  const uint32_t black = 0;
  xcb_change_window_attributes(connection, window, XCB_CW_BACK_PIXEL, &black);
  // Zero width/height clears to the current window edges, including newly
  // exposed pixels. The server also uses this background for later exposes.
  // Stay on Qt's connection so geometry and clears remain ordered. Never pump
  // posted events from a geometry callback (including QGuiApplication::sync).
  xcb_clear_area(connection, 0, window, 0, 0, 0, 0);
  // GL sinks can create a native child under the supplied window. ClearArea
  // clips those children, leaving a stopped renderer's old frame visible.
  // IncludeInferiors clears that front buffer too, without waking the renderer
  // or reading its pixels. The server clips this rectangle to the actual size.
  const auto gc = xcb_generate_id(connection);
  const uint32_t values[] = {black, XCB_SUBWINDOW_MODE_INCLUDE_INFERIORS};
  xcb_create_gc(connection, gc, window, XCB_GC_FOREGROUND | XCB_GC_SUBWINDOW_MODE, values);
  const xcb_rectangle_t rectangle{0, 0, UINT16_MAX, UINT16_MAX};
  xcb_poly_fill_rectangle(connection, window, gc, 1, &rectangle);
  xcb_free_gc(connection, gc);
  xcb_flush(connection);
#endif
}

void NativePreviewSurface::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  clearNativeSurface();
}

void NativePreviewSurface::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  clearNativeSurface();
}

} // namespace hm::ui
