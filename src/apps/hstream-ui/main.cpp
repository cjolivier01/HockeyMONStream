#include "src/apps/hstream-ui/ActionIcons.h"
#include "src/apps/hstream-ui/BackendOptions.h"
#include "src/apps/hstream-ui/HStreamWindow.h"
#include "src/apps/hstream-ui/ValueControlWheel.h"

#ifdef HSTREAM_USE_HIP
#include "hstream/src/libs/gpu/AmdRuntime.h"
#else
#include "hstream/src/apps/apps-common/HmGpuPreview.h"
#endif

#include <QtCore/QCommandLineParser>
#include <QtCore/QDebug>
#include <QtCore/QtGlobal>
#include <QtGui/QIcon>
#include <QtWidgets/QApplication>
#include <QtWidgets/QMessageBox>

#include <exception>
#include <iostream>
#include <string>
#include <vector>

#include "hstream/src/libs/common/ProcessDiagnostics.h"
#include "src/apps/hstream-ui/UiDiagnostics.h"

int main(int argc, char** argv) {
  // Help must also work on a headless machine with no display server.
  for (int index = 1; index < argc; ++index) {
    if (QString::fromLocal8Bit(argv[index]) == "--help" || QString::fromLocal8Bit(argv[index]) == "-h") {
      std::cout << "Usage: hstream-ui [options]\n"
                   "  --backend hstream|hockeymon    Program processing backend (default: hstream)\n"
                   "  --backend-runner PATH         Absolute backend executable\n"
                   "  --backend-launch PATH         Initial HockeyMON launch document\n"
                   "  --game-id ID                  Select an existing game\n"
                   "  --play                        Start the selected game\n"
                   "  --stitching-calibration-only   Open shared native calibration mode\n";
      return 0;
    }
  }
#ifdef HSTREAM_USE_HIP
  // The camera tabs decode through VA in this process, and the pipeline it
  // starts inherits this environment. Before diagnostics, so the re-executed
  // process owns the only report.
  std::vector<std::string> runtime_notes;
  if (const auto runtime = hm::gpu::UseAmdRuntime(argv, &runtime_notes); !runtime.ok()) {
    std::cerr << "hstream-ui runtime setup failed: " << runtime << '\n';
    return 78;
  }
  for (const auto& note : runtime_notes)
    std::cerr << "AMD runtime: " << note << ". `make perf-rocm` prepares the private builds.\n";
  // A session set up for another vendor's GPU can name its VA driver for every process.
  if (const auto va_driver = hm::gpu::UseAmdVaDriver())
    std::cerr << "AMD session: " << *va_driver << ".\n";
#endif
  hm::diagnostics::Initialize("hstream-ui", argc ? argv[0] : nullptr);
  install_qt_diagnostics();
  hm::ui_internal::configure_application_identity();
#ifndef HSTREAM_USE_HIP
  hm::gpu_preview::initialize_process();
  // DeepStream picks the legacy or replacement nvstreammux/nvstreamdemux once,
  // when the plugin is first loaded, for the whole process. Camera Experiments,
  // Highlights and the web preview each call gst_init() and scan the DeepStream
  // plugin directory themselves, so whichever of them a session happens to open
  // first decides it. Set it here, before anything can load the plugin, instead
  // of in whichever dialog remembered to. An explicit caller override still wins.
  if (qEnvironmentVariableIsEmpty("USE_NEW_NVSTREAMMUX")) {
    qputenv("USE_NEW_NVSTREAMMUX", "yes");
  }
#endif
#if defined(Q_OS_LINUX)
  // DeepStream's EGL render sink consumes an X11 Window handle. On a Wayland
  // desktop Qt otherwise returns a wl_surface pointer from winId(), which the
  // pipeline cannot use as an XID. XWayland provides the compatible embedding
  // path until the renderer supports native Wayland handles.
  if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM") && !qEnvironmentVariableIsEmpty("DISPLAY")) {
    qputenv("QT_QPA_PLATFORM", "xcb");
  }
#endif
  QApplication app(argc, argv);
#ifdef HSTREAM_USE_HIP
  // Where Qt runs this process on X11, the camera tabs' player draws into its
  // windows by their X11 IDs, through GStreamer's GL, and so does the pipeline
  // this process starts. In a Wayland session that GL would open the Wayland
  // display and take an ID for a Wayland surface. Another window system named
  // in the environment cannot draw into those windows either, and is replaced.
  // Qt has chosen its platform by now, its `-platform` option included, and
  // nothing has opened GStreamer's GL yet.
  if (QGuiApplication::platformName() == QLatin1String("xcb")) {
    const QByteArray named = qgetenv("GST_GL_WINDOW");
    if (!named.isEmpty() && named != "x11")
      std::cerr << "AMD session: GST_GL_WINDOW=" << named.constData()
                << " is not used: the desktop's previews are X11 windows.\n";
    qputenv("GST_GL_WINDOW", "x11");
  }
#endif
  install_value_control_wheel_guard();
  QCommandLineParser parser;
  parser.addHelpOption();
  parser.addOptions({
      {QStringList{"backend"}, "Program processing backend", "name", "hstream"},
      {QStringList{"backend-runner"}, "Absolute Program backend executable", "path"},
      {QStringList{"backend-launch"}, "Private initial HockeyMON launch document", "path"},
      {QStringList{"game-id", "g"}, "Select an existing game", "id"},
      {QStringList{"play"}, "Start the selected game"},
      {QStringList{"stitching-calibration-only"}, "Open shared native calibration mode"},
  });
  parser.process(app);
  UiDiagnostics diagnostics;
  hm::diagnostics::Breadcrumb("ui", "QApplication ready");
  if (!hm::diagnostics::Directory().empty())
    qInfo().noquote() << "HStream diagnostics:" << QString::fromStdString(hm::diagnostics::Directory());
  install_button_icon_style();
  app.setWindowIcon(hm::ui_internal::application_icon());
  const QString desktop_error = hm::ui_internal::ensure_desktop_integration(QCoreApplication::applicationFilePath());
  if (!desktop_error.isEmpty())
    qWarning().noquote() << "HStream desktop integration:" << desktop_error;
  try {
    const hm::ui::BackendOptions backend{
        parser.value("backend"), parser.value("backend-runner"), parser.value("backend-launch")};
    backend.verifyRunner();
    HStreamWindow window(nullptr, backend);
    window.openGame(parser.value("game-id"), parser.isSet("play"), parser.isSet("stitching-calibration-only"));
    window.show();
    const int result = app.exec();
    hm::diagnostics::Finish(result);
    return result;
  } catch (const std::exception& error) {
    hm::diagnostics::Log("startup-error", error.what());
    hm::diagnostics::Finish(1);
    QMessageBox::critical(nullptr, "HStream configuration error", error.what());
    return 1;
  }
}
