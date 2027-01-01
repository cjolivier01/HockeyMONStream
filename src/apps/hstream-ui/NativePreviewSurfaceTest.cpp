#include "src/apps/hstream-ui/NativePreviewSurface.h"

#include <QtGui/qguiapplication_platform.h>
#include <xcb/xcb.h>
#include <QtCore/QCoreApplication>
#include <QtCore/QEvent>
#include <QtCore/QEventLoop>
#include <QtGui/QGuiApplication>
#include <QtGui/QPaintEngine>
#include <QtWidgets/QApplication>

#include <cstdlib>
#include <cstring>
#include <iostream>

namespace {
class Surface : public hm::ui::NativePreviewSurface {
 public:
  Surface() {
    setAttribute(Qt::WA_NativeWindow);
    setAttribute(Qt::WA_PaintOnScreen);
    setAttribute(Qt::WA_NoSystemBackground);
  }
  QPaintEngine* paintEngine() const override {
    return nullptr;
  }
};

class PostedEvent : public QObject {
 public:
  bool delivered{false};
  bool event(QEvent* event) override {
    if (event->type() == QEvent::User)
      delivered = true;
    return QObject::event(event);
  }
};
} // namespace

int main(int argc, char** argv) {
  QApplication app(argc, argv);
  if (QGuiApplication::platformName() != "xcb") {
    std::cerr << "Run with QT_QPA_PLATFORM=xcb and an X server\n";
    return 1;
  }
  Surface surface;
  surface.resize(320, 180);
  surface.show();
  QGuiApplication::sync();
  auto* connection = qGuiApp->nativeInterface<QNativeInterface::QX11Application>()->connection();
  const auto window = static_cast<xcb_window_t>(surface.winId());
  // Model the child window glimagesink embeds below its supplied XID. An idle
  // child has no event handler to help repaint after its parent is resized.
  const auto renderer = xcb_generate_id(connection);
  xcb_create_window(
      connection,
      XCB_COPY_FROM_PARENT,
      renderer,
      window,
      40,
      40,
      80,
      60,
      0,
      XCB_WINDOW_CLASS_INPUT_OUTPUT,
      XCB_COPY_FROM_PARENT,
      0,
      nullptr);
  xcb_map_window(connection, renderer);
  const auto gc = xcb_generate_id(connection);
  const uint32_t magenta = 0xff00ff;
  xcb_create_gc(connection, gc, window, XCB_GC_FOREGROUND, &magenta);
  auto fill = [&] {
    const xcb_rectangle_t rect{0, 0, static_cast<uint16_t>(surface.width()), static_cast<uint16_t>(surface.height())};
    xcb_poly_fill_rectangle(connection, window, gc, 1, &rect);
    xcb_poly_fill_rectangle(connection, renderer, gc, 1, &rect);
    xcb_flush(connection);
  };
  auto pixel = [&](int x, int y) {
    auto* reply = xcb_get_image_reply(
        connection, xcb_get_image(connection, XCB_IMAGE_FORMAT_Z_PIXMAP, window, x, y, 1, 1, ~0U), nullptr);
    uint32_t value = ~0U;
    if (reply && xcb_get_image_data_length(reply) >= 4)
      std::memcpy(&value, xcb_get_image_data(reply), 4);
    std::free(reply);
    return value & 0xffffff;
  };
  auto expect = [](bool value, const char* message) {
    if (!value)
      std::cerr << message << '\n';
    return value;
  };
  bool ok = true;
  for (const QSize size : {QSize(480, 270), QSize(240, 135)}) {
    fill();
    ok &= expect(pixel(20, 20) == magenta && pixel(50, 50) == magenta, "Fixture must contain stale native pixels");
    surface.update();
    QGuiApplication::sync();
    ok &= expect(
        pixel(20, 20) == magenta && pixel(50, 50) == magenta,
        "Ordinary Qt updates must preserve externally rendered frames, including sink children");
    PostedEvent probe;
    QCoreApplication::postEvent(&probe, new QEvent(QEvent::User));
    surface.resize(size);
    ok &= expect(!probe.delivered, "Resize must not drain posted events");
    QGuiApplication::sync();
    ok &= expect(probe.delivered, "The normal event loop must deliver the probe");
    ok &= expect(
        pixel(20, 20) == 0 && pixel(50, 50) == 0 && pixel(size.width() - 2, size.height() - 2) == 0,
        "Growing and shrinking idle previews must clear all stale native pixels");
  }
  fill();
  surface.hide();
  surface.show();
  QGuiApplication::sync();
  ok &= expect(
      pixel(20, 20) == 0 && pixel(50, 50) == 0,
      "Remapping must clear stale pixels and sink children without waiting for a video frame");
  xcb_destroy_window(connection, renderer);
  // Model the direct renderer in a dialog, including a frame drawn while
  // the indicator is still mapped and held indefinitely after it clears.
  QWidget dialog;
  dialog.resize(480, 270);
  Surface video;
  video.setParent(&dialog);
  video.setGeometry(20, 20, 400, 200);
  dialog.show();
  QGuiApplication::sync();
  const auto area = video.geometry();
  const auto target = static_cast<xcb_window_t>(video.winId());
  const xcb_rectangle_t whole{0, 0, 400, 200};
  auto advance = [](int ms) {
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
  };
  video.wait.observe(true, 1);
  advance(250);
  video.wait.observe(true, 2);
  advance(300);
  ok &= expect(!dialog.findChild<QWidget*>("previewWait"), "Brief delays must not flash a spinner");
  video.wait.observe(true, 2);
  advance(300);
  auto* wait = dialog.findChild<QWidget*>("previewWait");
  ok &= expect(
      wait && wait->isVisible() && wait->geometry().center() == area.center() && video.geometry() == area &&
          wait->testAttribute(Qt::WA_TransparentForMouseEvents),
      "A stalled preview needs a centered indicator without changing its geometry or input");
  video.raise();
  advance(350);
  QGuiApplication::sync();
  auto* stack = xcb_query_tree_reply(connection, xcb_query_tree(connection, dialog.winId()), nullptr);
  ok &= expect(
      stack && wait && stack->children_len && xcb_query_tree_children(stack)[stack->children_len - 1] == wait->winId(),
      "Expanding a waiting preview must keep its indicator above the video");
  std::free(stack);
  xcb_poly_fill_rectangle(connection, target, gc, 1, &whole);
  xcb_flush(connection);
  video.wait.observe(true, 3);
  QGuiApplication::sync();
  ok &= expect(wait && wait->isHidden(), "A fresh picture must clear the wait immediately");
  auto* reply = xcb_get_image_reply(
      connection, xcb_get_image(connection, XCB_IMAGE_FORMAT_Z_PIXMAP, target, 200, 100, 1, 1, ~0U), nullptr);
  uint32_t center = 0;
  if (reply && xcb_get_image_data_length(reply) >= 4)
    std::memcpy(&center, xcb_get_image_data(reply), 4);
  std::free(reply);
  ok &= expect((center & 0xffffff) == magenta, "The held picture must survive removing the native indicator");
  video.wait.expect(false);
  advance(600);
  ok &= expect(wait && wait->isHidden(), "An intentional hold must stay clear");
  xcb_free_gc(connection, gc);
  return ok ? 0 : 1;
}
