#include "src/apps/hstream-ui/RinkLevelingDialog.h"
#include <QtCore/QFileInfo>
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "src/apps/hstream-ui/AnsiLogFormat.h"
#include "src/apps/hstream-ui/ScoreboardSelectionDialog.h"

#include <QtTest/qtest_widgets.h>
#include <QtTest/qtestmouse.h>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QRegularExpression>
#include <QtCore/QTemporaryDir>
#include <QtGui/QImage>
#include <QtGui/QWheelEvent>
#include <QtTest/QTest>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QDoubleSpinBox>
#include <QtWidgets/QLabel>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QTabBar>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QToolButton>

#include <cmath>
#include <functional>
#include <iostream>

namespace {
bool expect(bool condition, const char* message) {
  if (!condition)
    std::cerr << "FAIL: " << message << '\n';
  return condition;
}
bool waitUntil(const std::function<bool()>& ready, int timeout = 10000) {
  QElapsedTimer timer;
  timer.start();
  while (!ready() && timer.elapsed() < timeout) {
    QApplication::processEvents();
    QTest::qWait(5);
  }
  return ready();
}
bool write(const QString& path, const QByteArray& data) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile file(path);
  return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(data) == data.size();
}
bool script(const QString& path, const QByteArray& data) {
  return write(path, "#!/bin/sh\n" + data) &&
      QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
}
QByteArray read(const QString& path) {
  QFile f(path);
  return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}
void markPosts(RinkLevelingDialog& dialog) {
  dialog.findChild<QCheckBox*>("markRinkPostsCheck")->setChecked(true);
  static_cast<ScoreboardSelectionCanvas*>(dialog.findChild<QWidget*>("rinkLevelingCamera0"))
      ->setPoints({{10, 10}, {12, 70}, {70, 12}, {70, 75}});
  static_cast<ScoreboardSelectionCanvas*>(dialog.findChild<QWidget*>("rinkLevelingCamera1"))
      ->setPoints({{10, 10}, {12, 70}, {70, 12}, {70, 75}});
}
void advanceToPreview(RinkLevelingDialog& dialog) {
  // The legacy manual-angle fixtures use post mode, which permits no marks.
  auto* left = static_cast<ScoreboardSelectionCanvas*>(dialog.findChild<QWidget*>("rinkLevelingCamera0"));
  auto* right = static_cast<ScoreboardSelectionCanvas*>(dialog.findChild<QWidget*>("rinkLevelingCamera1"));
  if (left->points().isEmpty() && right->points().isEmpty())
    dialog.findChild<QCheckBox*>("markRinkPostsCheck")->setChecked(true);
  auto* tabs = dialog.findChild<QTabWidget*>("rinkLevelingTabs");
  auto* next = dialog.findChild<QPushButton*>("nextRinkLevelingButton");
  if (tabs->currentIndex() == 2)
    dialog.findChild<QPushButton*>("previousRinkLevelingButton")->click();
  if (tabs->currentIndex() == 0)
    next->click();
  next->click();
}
bool estimateComplete(RinkLevelingDialog& dialog, int timeout = 10000) {
  auto* status = dialog.findChild<QLabel*>("rinkLevelingStatus");
  return status && waitUntil([status]() { return status->text().startsWith("Used "); }, timeout);
}
hm::stitching::StitchProjectionFraming previewFraming(const std::array<double, 3>& rotation) {
  hm::stitching::StitchProjectionFraming framing;
  framing.auto_fov = true;
  framing.auto_canvas = true;
  framing.auto_crop = true;
  framing.rotation_degrees = rotation;
  return framing;
}
bool writeInProgressSnapshot(const QTemporaryDir& staging, const QImage& source, const QByteArray& pto) {
  return source.save(staging.filePath("left.png")) && source.save(staging.filePath("right.png")) &&
      write(staging.filePath("autooptimiser_out.pto"), pto) &&
      write(staging.filePath(".autooptimiser_out.aligned.pto"), pto);
}
} // namespace

int main(int argc, char** argv) {
  QApplication app(argc, argv);
  if (argc == 4 && QString::fromLocal8Bit(argv[1]) == "--saved-landmarks") {
    RinkLevelingDialog dialog(QString::fromLocal8Bit(argv[2]), {0, 0, 0});
    if (!expect(dialog.loadError().isEmpty(), qPrintable(dialog.loadError())))
      return 1;
    dialog.show();
    auto* use = dialog.findChild<QPushButton*>("useSavedRinkLandmarksButton");
    use->click();
    auto* status = dialog.findChild<QLabel*>("rinkLevelingStatus");
    auto* accept = dialog.findChild<QPushButton*>("acceptRinkLevelingButton");
    if (!waitUntil([&] { return accept->isEnabled(); }, 120000) || !status->text().contains("Reused saved")) {
      std::cerr << status->text().toStdString() << '\n';
      return 1;
    }
    const QString prefix = QString::fromLocal8Bit(argv[3]);
    if (!dialog.grab().save(prefix + "-preview.png"))
      return 1;
    for (int camera = 0; camera < 2; ++camera) {
      dialog.findChild<QTabWidget*>("rinkLevelingTabs")->setCurrentIndex(camera);
      QTest::qWait(30);
      if (!dialog.grab().save(prefix + QString("-camera%1.png").arg(camera)))
        return 1;
    }
    return 0;
  }
  if (argc == 4 && QString::fromLocal8Bit(argv[1]) == "--inspect-snapshot") {
    RinkLevelingDialog dialog(QString::fromLocal8Bit(argv[2]), {0, 0, 0});
    if (!expect(dialog.loadError().isEmpty(), qPrintable(dialog.loadError())))
      return 1;
    dialog.show();
    QApplication::processEvents();
    for (int camera = 0; camera < 2; ++camera) {
      auto* canvas = static_cast<ScoreboardSelectionCanvas*>(
          dialog.findChild<QWidget*>(QString("rinkLevelingCamera%1").arg(camera)));
      if (!expect(canvas && !canvas->imageSize().isEmpty(), "saved camera image loads without recalibration"))
        return 1;
      std::cout << "Loaded camera " << camera << ": " << canvas->imageSize().width() << 'x'
                << canvas->imageSize().height() << '\n';
    }
    return dialog.grab().save(QString::fromLocal8Bit(argv[3])) ? 0 : 1;
  }
  // Manual integration/visual check uses real saved Sabercats images and the
  // installed Hugin tools; no production config/artifacts are modified.
  if (argc == 3) {
    RinkLevelingDialog dialog(QString::fromLocal8Bit(argv[1]), {0, -35, 3});
    if (!expect(dialog.loadError().isEmpty(), qPrintable(dialog.loadError())))
      return 1;
    dialog.show();
    dialog.findChild<QCheckBox*>("markRinkPostsCheck")->setChecked(true);
    static_cast<ScoreboardSelectionCanvas*>(dialog.findChild<QWidget*>("rinkLevelingCamera0"))
        ->setPoints(
            {{728, 914}, {808, 1099}, {1693, 549}, {1746, 704}, {2576, 248}, {2638, 475}, {3189, 107}, {3242, 355}});
    static_cast<ScoreboardSelectionCanvas*>(dialog.findChild<QWidget*>("rinkLevelingCamera1"))
        ->setPoints(
            {{589, 32}, {560, 294}, {1218, 109}, {1176, 346}, {1757, 222}, {1714, 422}, {2166, 338}, {2118, 485}});
    if (!estimateComplete(dialog, 65000))
      return 1;
    const auto rotation = dialog.rotationDegrees();
    std::cout << "Real image estimate: " << rotation[0] << ',' << rotation[1] << ',' << rotation[2] << '\n';
    std::cout << dialog.findChild<QLabel*>("rinkLevelingStatus")->text().toStdString() << '\n';
    dialog.grab().save(QString::fromLocal8Bit(argv[2]) + "-selection.png");
    auto* preview = dialog.findChild<QPushButton*>("nextRinkLevelingButton");
    advanceToPreview(dialog);
    auto* accept = dialog.findChild<QPushButton*>("acceptRinkLevelingButton");
    if (!waitUntil([&]() { return preview->isEnabled(); }, 65000) || !accept->isEnabled()) {
      std::cerr << dialog.findChild<QLabel*>("rinkLevelingStatus")->text().toStdString() << '\n';
      return 1;
    }
    dialog.grab().save(QString::fromLocal8Bit(argv[2]) + "-preview.png");
    const QImage preview_image = dialog.findChild<QWidget*>("rinkLevelingPreview")->grab().toImage();
    const QColor ice = preview_image.pixelColor(preview_image.width() / 2, preview_image.height() / 2);
    if (!expect(ice.lightness() > 30, "real 16-bit camera preview must contain visible rink pixels"))
      return 1;
    accept->click();
    return dialog.result() == QDialog::Accepted ? 0 : 1;
  }
  QTemporaryDir game, bin;
  QDir(game.path()).mkpath("_hockeymon");
  bool ok = game.isValid() && bin.isValid();
  QImage source(100, 100, QImage::Format_RGB32);
  source.fill(Qt::gray);
  ok &= source.save(game.filePath("_hockeymon/left.png")) && source.save(game.filePath("_hockeymon/right.png"));
  const QByteArray pto =
      "p f2 w400 h200 v180 n\"PNG\"\ni w100 h100 f0 v90 y-30 p0 r0 n\"left.png\"\n"
      "i w100 h100 f0 v90 y30 p0 r0 n\"right.png\"\n";
  ok &= write(game.filePath("_hockeymon/autooptimiser_out.pto"), pto);
  const QByteArray provenance =
      "version=8\nmapping-backend=nona\nprojection-rotation-0=0\nprojection-rotation-1=0\nprojection-rotation-2=0\n"
      "camera-configuration=test-camera\ncamera-horizontal-fov=90\ncamera-vertical-fov=90\n";
  ok &= write(game.filePath("_hockeymon/stitching_canvas_provenance"), provenance);
  const QByteArray config =
      "stitching:\n  rink_config: vallco\n  projection_framing:\n    rotation_degrees: [0, -33, 2]\n";
  ok &= write(game.filePath("_hockeymon/config.yaml"), config);
  {
    const QByteArray collapsed_pto = QByteArray(pto).replace("v90 y-30", "v90 e19950752.8660212 y-30");
    ok &= write(game.filePath("_hockeymon/autooptimiser_out.pto"), collapsed_pto);
    RinkLevelingDialog dialog(game.path(), {0, 0, 0});
    ok &= expect(
        dialog.loadError().contains("camera calibration") && dialog.loadError().contains("lens center") &&
            !dialog.findChild<QPushButton*>("acceptRinkLevelingButton")->isEnabled(),
        "A collapsed saved calibration must report its lens center before asking the user to select corners");
    ok &= write(game.filePath("_hockeymon/autooptimiser_out.pto"), pto);
    QTemporaryDir staging;
    ok &= writeInProgressSnapshot(staging, source, collapsed_pto);
    RinkLevelingDialog pending(
        staging.path(), {0, 0, 0}, nullptr, std::nullopt, true, hm::stitching::StitchProjection::kEquirectangular);
    ok &= expect(
        pending.loadError().contains("lens center"),
        "An in-progress calibration must also reject collapsed optics before point selection");
  }
  // Plane intersections are exactly vertical, with well-separated azimuths.
  QByteArray transformed;
  constexpr double pi = 3.14159265358979323846;
  for (double azimuth : {-60.0, -20.0, 20.0, 60.0}) {
    for (double z : {0.8, 0.1}) {
      transformed += QByteArray::number(1799.5 - azimuth * 10, 'g', 16) + " " +
          QByteArray::number(899.5 - std::atan(z) * 1800 / pi, 'g', 16) + "\n";
    }
  }
  ok &= script(bin.filePath("pano_trafo"), "cat >/dev/null\ncat <<'RAYS'\n" + transformed + "RAYS\n");
  ok &= script(
      bin.filePath("pano_modify"),
      "if [ -n \"$RINK_PREVIEW_ARGS\" ]; then printf 'BEGIN\\nLC_ALL=%s\\n' \"$LC_ALL\" >>\"$RINK_PREVIEW_ARGS\"; printf '%s\\n' \"$@\" >>\"$RINK_PREVIEW_ARGS\"; fi\n"
      "output=\ninput=\nexpect_output=0\n"
      "for argument do\n"
      "  if [ \"$expect_output\" = 1 ]; then output=$argument; expect_output=0; continue; fi\n"
      "  case \"$argument\" in --output=*) output=${argument#--output=} ;; -o) expect_output=1 ;; -*) ;; *) input=$argument ;; esac\n"
      "done\n"
      "cp \"$input\" \"$output\"\n");
  const QByteArray nona_script =
      "if [ -n \"$RINK_NONA_ARGS\" ]; then printf '%s\\n' \"$@\" >\"$RINK_NONA_ARGS\"; fi\n"
      "printf 'Remapping and stitching\\nloading left.png\\nremapping left.png\\nblending left.png\\n'\n"
      "cp left.png preview.png\n";
  ok &= script(bin.filePath("nona"), nona_script);
  if (!ok)
    return 1;
  const QByteArray old_path = qgetenv("PATH");
  const QByteArray old_pano_trafo = qgetenv("HM_PANO_TRAFO");
  const QByteArray old_pano_modify = qgetenv("HM_PANO_MODIFY");
  const QByteArray old_nona = qgetenv("HM_NONA");
  const QByteArray old_nona_args = qgetenv("RINK_NONA_ARGS");
  qputenv("PATH", bin.path().toUtf8() + ":/usr/bin:/bin");
  qputenv("HM_PANO_TRAFO", bin.filePath("pano_trafo").toUtf8());
  qputenv("HM_PANO_MODIFY", bin.filePath("pano_modify").toUtf8());
  qputenv("HM_NONA", bin.filePath("nona").toUtf8());
  qputenv("RINK_PREVIEW_ARGS", bin.filePath("rink-preview-arguments").toUtf8());
  qputenv("RINK_NONA_ARGS", bin.filePath("rink-nona-arguments").toUtf8());
  {
    RinkLevelingDialog dialog(game.path(), {0, -33, 2});
    dialog.show();
    QTest::qWait(20);
    auto* size = dialog.findChild<QToolButton*>("rinkLevelingWindowSize");
    ok &= expect(
        dialog.windowType() == Qt::Window && dialog.windowFlags().testFlag(Qt::WindowMaximizeButtonHint) &&
            dialog.isSizeGripEnabled() && size && !size->icon().isNull(),
        "Leveling preview must expose normal resizable and maximizable window controls");
    if (size) {
      size->click();
      ok &= expect(waitUntil([&]() { return dialog.isMaximized(); }), "Leveling maximize action works");
      size->click();
      ok &= expect(waitUntil([&]() { return !dialog.isMaximized(); }), "Leveling restore action works");
    }
    const auto wheel = [](QWidget* widget) {
      widget->setFocus();
      const QPointF center(widget->rect().center());
      QWheelEvent event(
          center,
          widget->mapToGlobal(center.toPoint()),
          {},
          {0, -120},
          Qt::NoButton,
          Qt::NoModifier,
          Qt::NoScrollPhase,
          false);
      QApplication::sendEvent(widget, &event);
    };
    auto* pitch = dialog.findChild<QDoubleSpinBox*>("rinkLevelingPitch");
    auto* method = dialog.findChild<QCheckBox*>("markRinkPostsCheck");
    auto* tabs = dialog.findChild<QTabWidget*>("rinkLevelingTabs");
    const auto angles = dialog.rotationDegrees();
    wheel(pitch);
    wheel(method);
    wheel(tabs->findChild<QTabBar*>());
    ok &= expect(
        dialog.rotationDegrees() == angles && !method->isChecked() && tabs->currentIndex() == 0,
        "Focused leveling angles, methods and tabs never change through wheel input");
    auto* canvas = static_cast<ScoreboardSelectionCanvas*>(dialog.findChild<QWidget*>("rinkLevelingCamera0"));
    const auto scale = canvas->viewScale();
    wheel(canvas);
    ok &= expect(canvas->viewScale() != scale, "Leveling image wheel zoom remains available");
    dialog.close();
  }
  {
    QByteArray large_pto = pto;
    for (size_t i = 0; i < 16 * 2000; ++i)
      large_pto += "c n0 N1 x12.3456789 y23.4567891 X34.5678912 Y45.6789123 t0\n";
    ok &= expect(large_pto.size() > 1024 * 1024, "multi-frame leveling fixture must exceed the old PTO read cap");
    ok &= write(game.filePath("_hockeymon/autooptimiser_out.pto"), large_pto);
    RinkLevelingDialog dialog(game.path(), {0, -33, 2});
    dialog.show();
    advanceToPreview(dialog);
    auto* accept = dialog.findChild<QPushButton*>("acceptRinkLevelingButton");
    ok &= expect(
        waitUntil([&]() { return accept->isEnabled(); }, 5000),
        "multi-frame projects larger than 1 MiB must load and render a leveling preview");
    dialog.close();
    ok &= write(game.filePath("_hockeymon/autooptimiser_out.pto"), pto);
  }
  {
    // A 7680x4320 16-bit still is ~140 MB, so the snapshot revision must accept
    // what the calibration transaction publishes. The old 128 MiB cap returned
    // an empty revision, and the dialog opened with no image at all.
    ok &= expect(
        hm::stitching::maximum_stitch_artifact_bytes("left.png") >= 7680ULL * 4320 * 6,
        "the published PNG bound must cover a 16-bit camera-resolution still");
    const QByteArray original = read(game.filePath("_hockeymon/left.png"));
    const qint64 oversized = 130LL * 1024 * 1024;
    ok &= expect(!original.isEmpty(), "the camera still fixture must be readable before it is grown");
    QFile still(game.filePath("_hockeymon/left.png"));
    ok &= expect(
        still.open(QIODevice::ReadWrite) && still.resize(oversized) && (still.close(), true) &&
            QFileInfo(game.filePath("_hockeymon/left.png")).size() == oversized,
        "test must be able to grow the camera still past the old cap");
    ok &= expect(
        !RinkLevelingDialog::sourceRevision(game.path()).isEmpty(),
        "a camera still larger than 128 MiB must still produce a snapshot revision");
    RinkLevelingDialog dialog(game.path(), {0, -33, 2});
    dialog.show();
    auto* left = static_cast<ScoreboardSelectionCanvas*>(dialog.findChild<QWidget*>("rinkLevelingCamera0"));
    auto* right = static_cast<ScoreboardSelectionCanvas*>(dialog.findChild<QWidget*>("rinkLevelingCamera1"));
    ok &= expect(
        dialog.loadError().isEmpty() && left && right && !left->imageSize().isEmpty() && !right->imageSize().isEmpty(),
        "an oversized camera still must load into both leveling canvases");
    dialog.close();
    ok &= write(game.filePath("_hockeymon/left.png"), original);
  }
  {
    // A config the snapshot hashes must be one the dialog can still read. When
    // readFile stopped at 1 MiB it returned empty for a config the revision had
    // accepted, and an empty document satisfies both the recording-geometry
    // check and the status guard, so a pending calibration opened as complete.
    const QByteArray padded = config + "hstream_ui:\n  stitching_calibration:\n    status: pending\n# " +
        QByteArray(2 * 1024 * 1024, 'x') + "\n";
    ok &= expect(padded.size() > 1024 * 1024, "the padded config must pass readFile's old limit");
    ok &= write(game.filePath("_hockeymon/config.yaml"), padded);
    RinkLevelingDialog dialog(game.path(), {0, -33, 2});
    ok &= expect(
        dialog.loadError().contains("pending or incomplete"),
        "a pending calibration must be reported even when config.yaml is over 1 MiB");
    // A snapshot that was not loaded is timed as such. The run log colours a
    // line by the words in it, and this one is neither an error nor a warning.
    QStringList timing;
    dialog.setTimingSink([&timing](const QString& record) { timing.push_back(record); });
    ok &= expect(
        timing.size() == 1 &&
            QRegularExpression("^HSTREAM_TIMING scope=dialog step=leveling-open ms=[0-9]+\\.[0-9] detail=no-snapshot$")
                .match(timing.value(0))
                .hasMatch() &&
            hm::ui::log_message_color(timing.value(0), false, true).isEmpty() &&
            hm::ui::log_message_color(timing.value(0), false, false).isEmpty(),
        "a snapshot that could not be loaded is reported in a line the log view does not colour");
    ok &= write(game.filePath("_hockeymon/config.yaml"), config);
  }
  const auto revision = RinkLevelingDialog::sourceRevision(game.path());
  // Later cases compare against this; an empty revision would match vacuously.
  ok &= expect(!revision.isEmpty(), "the restored fixture must still produce a snapshot revision");
  {
    // The revision is the SHA-256 of each snapshot file, in order, in hex:
    // the digests Qt gives for the same bytes, read by the calibration library.
    const auto digests = [](const QString& directory, const QStringList& names) {
      QByteArray joined;
      for (const QString& name : names)
        joined += QCryptographicHash::hash(read(QDir(directory).filePath(name)), QCryptographicHash::Sha256).toHex();
      return joined;
    };
    const QString state = game.filePath("_hockeymon");
    ok &= expect(
        revision ==
            digests(
                state,
                {"autooptimiser_out.pto", "stitching_canvas_provenance", "left.png", "right.png", "config.yaml"}),
        "a saved revision is the digest of each of its five files");
    QTemporaryDir staging;
    ok &= writeInProgressSnapshot(staging, source, pto);
    ok &= expect(
        RinkLevelingDialog::inProgressSourceRevision(staging.path()) ==
            digests(
                staging.path(), {"autooptimiser_out.pto", ".autooptimiser_out.aligned.pto", "left.png", "right.png"}),
        "an in-progress revision is the digest of each of its four files");
    // One changed byte in a still is a different calibration.
    const QByteArray still = read(state + "/left.png");
    QByteArray changed = still;
    changed[changed.size() / 2] = static_cast<char>(changed[changed.size() / 2] ^ 1);
    ok &= write(state + "/left.png", changed);
    const auto changed_revision = RinkLevelingDialog::sourceRevision(game.path());
    ok &= expect(
        !changed_revision.isEmpty() && changed_revision != revision && changed_revision.size() == revision.size(),
        "one changed byte in a still changes the revision");
    ok &= write(state + "/left.png", still);
    // A still reached through a symbolic link is read, as before.
    ok &= QFile::rename(state + "/right.png", staging.filePath("linked-right.png")) &&
        QFile::link(staging.filePath("linked-right.png"), state + "/right.png");
    ok &= expect(RinkLevelingDialog::sourceRevision(game.path()) == revision, "a symbolic link to a still is followed");
    ok &= QFile::remove(state + "/right.png") &&
        QFile::rename(staging.filePath("linked-right.png"), state + "/right.png");
    // The bounds are the ones the dialog reads with: 4 MiB for the config,
    // none for a still, and nothing empty or missing.
    const qsizetype limit = 4 * 1024 * 1024;
    ok &= write(state + "/config.yaml", config + "# " + QByteArray(limit - config.size() - 3, 'x') + "\n");
    ok &= expect(
        QFileInfo(state + "/config.yaml").size() == limit && !RinkLevelingDialog::sourceRevision(game.path()).isEmpty(),
        "a config at the read limit still has a revision");
    ok &= write(state + "/config.yaml", config + "# " + QByteArray(limit - config.size() - 2, 'x') + "\n");
    ok &= expect(
        QFileInfo(state + "/config.yaml").size() == limit + 1 &&
            RinkLevelingDialog::sourceRevision(game.path()).isEmpty(),
        "a config one byte over the read limit has none");
    ok &= write(state + "/config.yaml", config);
    ok &= write(state + "/stitching_canvas_provenance", "");
    ok &= expect(RinkLevelingDialog::sourceRevision(game.path()).isEmpty(), "an empty snapshot file has no revision");
    ok &= QFile::remove(state + "/stitching_canvas_provenance");
    ok &= expect(RinkLevelingDialog::sourceRevision(game.path()).isEmpty(), "a missing snapshot file has no revision");
    ok &= write(state + "/stitching_canvas_provenance", provenance);
    ok &= expect(
        RinkLevelingDialog::sourceRevision(game.path()) == revision,
        "the fixture is back to the revision the later cases compare against");
  }
  {
    RinkLevelingDialog dialog(game.path(), {0, -33, 2});
    dialog.show();
    auto* tabs = dialog.findChild<QTabWidget*>("rinkLevelingTabs");
    auto* next = dialog.findChild<QPushButton*>("nextRinkLevelingButton");
    auto* previous = dialog.findChild<QPushButton*>("previousRinkLevelingButton");
    auto* method = dialog.findChild<QCheckBox*>("markRinkPostsCheck");
    auto* blend_preview = dialog.findChild<QCheckBox*>("blendRinkLevelingPreviewCheck");
    auto* accept = dialog.findChild<QPushButton*>("acceptRinkLevelingButton");
    ok &= expect(
        method && blend_preview && !method->isChecked() && !blend_preview->isChecked() && next->text() == "Next" &&
            previous->text() == "Prev" && !dialog.findChild<QPushButton*>("previewRinkLevelingButton") &&
            tabs->currentIndex() == 0,
        "Corners and hard-seam previews are the defaults");
    previous->click();
    ok &= expect(
        tabs->currentIndex() == 0 && !accept->isEnabled(),
        "Default corner leveling requires a complete rectangle before preview");
    method->setChecked(true);
    previous->click();
    ok &= expect(
        waitUntil([&]() { return accept->isEnabled(); }) && tabs->currentIndex() == 2,
        "Prev wraps from Left to Preview and renders the current angles");
    const QByteArray nona_arguments = read(bin.filePath("rink-nona-arguments"));
    ok &= expect(
        nona_arguments.contains("-v\n") && nona_arguments.contains("--seam=hard\n") &&
            !nona_arguments.contains("--seam=blend\n"),
        "Leveling preview reports NONA stages and defaults to fast hard-seam composition");
    blend_preview->setChecked(true);
    ok &= expect(
        !accept->isEnabled() && waitUntil([&]() { return accept->isEnabled(); }) &&
            read(bin.filePath("rink-nona-arguments")).contains("--seam=blend\n"),
        "Blend preview seams rerenders the current view with blended composition");
    const auto rendered_arguments = read(bin.filePath("rink-preview-arguments"));
    next->click();
    ok &= expect(tabs->currentIndex() == 0, "Next wraps from Preview to Left");
    next->click();
    ok &= expect(tabs->currentIndex() == 1, "Next advances from Left to Right");
    next->click();
    ok &= expect(
        tabs->currentIndex() == 2 && read(bin.filePath("rink-preview-arguments")) == rendered_arguments,
        "Navigation reuses an unchanged preview");
    auto* yaw = dialog.findChild<QDoubleSpinBox*>("rinkLevelingYaw");
    ok &= expect(yaw && yaw->value() == 0, "The dialog exposes the saved yaw beside pitch and roll");
    if (!yaw)
      return 1;
    yaw->setValue(17);
    ok &= expect(!accept->isEnabled(), "Editing yaw invalidates preview acceptance");
    previous->click();
    next->click();
    ok &= expect(
        waitUntil([&]() { return accept->isEnabled(); }) && dialog.rotationDegrees()[0] == 17 &&
            read(bin.filePath("rink-preview-arguments")).contains("--rotate=17,-33,2"),
        "Yaw changes reach the preview rotation and returned angles");
    dialog.findChild<QDoubleSpinBox*>("rinkLevelingPitch")->setValue(-30);
    ok &= expect(!accept->isEnabled(), "Edited angles invalidate preview acceptance");
    previous->click();
    next->click();
    ok &= expect(
        waitUntil([&]() { return accept->isEnabled(); }) &&
            read(bin.filePath("rink-preview-arguments")) != rendered_arguments,
        "Returning to Preview renders changed angles");
  }
  {
    RinkLevelingDialog dialog(game.path(), {0, -33, 2});
    dialog.show();
    markPosts(dialog);
    ok &= expect(estimateComplete(dialog), "Post selections are ready before switching methods");
    auto* left = static_cast<ScoreboardSelectionCanvas*>(dialog.findChild<QWidget*>("rinkLevelingCamera0"));
    auto* right = static_cast<ScoreboardSelectionCanvas*>(dialog.findChild<QWidget*>("rinkLevelingCamera1"));
    const auto saved_posts = left->points();
    auto* method = dialog.findChild<QCheckBox*>("markRinkPostsCheck");
    auto* tabs = dialog.findChild<QTabWidget*>("rinkLevelingTabs");
    auto* next = dialog.findChild<QPushButton*>("nextRinkLevelingButton");
    auto* previous = dialog.findChild<QPushButton*>("previousRinkLevelingButton");
    auto* accept = dialog.findChild<QPushButton*>("acceptRinkLevelingButton");
    method->setChecked(false);
    next->click();
    next->click();
    ok &= expect(
        left->points().isEmpty() && right->points().isEmpty() && tabs->currentIndex() == 1 && !accept->isEnabled(),
        "Corner mode has separate marks and cannot preview an incomplete rectangle");
    QByteArray corner_rays;
    for (const auto& point :
         std::vector<std::array<double, 3>>{{8, -12, -5}, {8, 12, -5}, {28, -12, -5}, {28, 12, -5}}) {
      const double radius = std::hypot(std::hypot(point[0], point[1]), point[2]);
      corner_rays += QByteArray::number(1799.5 - std::atan2(point[1], point[0]) * 1800 / pi, 'g', 16) + " " +
          QByteArray::number(899.5 - std::asin(point[2] / radius) * 1800 / pi, 'g', 16) + "\n";
    }
    const auto corner_tool = "cat >/dev/null\nsleep 0.1\ncat <<'RAYS'\n" + corner_rays + "RAYS\n";
    ok &= script(bin.filePath("pano_trafo"), corner_tool);
    left->setPoints({{10, 20}, {70, 80}, {50, 50}});
    right->setPoints({{20, 30}, {80, 70}});
    auto* yaw = dialog.findChild<QDoubleSpinBox*>("rinkLevelingYaw");
    yaw->setValue(23);
    // Click before the debounce expires: navigation must estimate before rendering.
    next->click();
    ok &= expect(
        left->points().size() == 2 && !next->isEnabled() && !previous->isEnabled() && !method->isEnabled(),
        "Corner mode bounds selections to four points and locks navigation during estimation");
    ok &= expect(
        waitUntil([&]() { return accept->isEnabled(); }) && tabs->currentIndex() == 2 &&
            dialog.rotationDegrees()[0] == 23 && std::abs(dialog.rotationDegrees()[1]) < 0.001 &&
            std::abs(dialog.rotationDegrees()[2]) < 0.001,
        "Yaw edits preserve a pending corner estimate, which renders its tilt with the chosen yaw");
    previous->click();
    ok &= script(bin.filePath("pano_trafo"), "cat >/dev/null\nprintf 'invalid rays\\n'\n");
    right->setPoints({{21, 30}, {80, 70}});
    next->click();
    auto* status = dialog.findChild<QLabel*>("rinkLevelingStatus");
    ok &= expect(
        waitUntil([&]() { return next->isEnabled() && status->text().contains("could not be transformed"); }) &&
            !accept->isEnabled() && tabs->currentIndex() == 1,
        "Failed corner estimation must leave stale preview angles unavailable for acceptance");
    ok &= script(bin.filePath("pano_trafo"), "cat >/dev/null\ncat <<'RAYS'\n" + transformed + "RAYS\n");
    method->setChecked(true);
    ok &= expect(
        left->points() == saved_posts && estimateComplete(dialog) && dialog.rotationDegrees()[0] == 23,
        "Switching back restores post marks and estimates with the post method while preserving edited yaw");
    ok &= script(bin.filePath("pano_trafo"), corner_tool);
    method->setChecked(false);
    ok &= expect(
        left->points().size() == 2 && right->points().front() == QPoint(21, 30) && estimateComplete(dialog) &&
            dialog.rotationDegrees()[0] == 23,
        "Switching again restores the independent corner marks and preserves edited yaw");
    advanceToPreview(dialog);
    ok &= expect(waitUntil([&]() { return accept->isEnabled(); }), "Restored corners can render again");
    dialog.findChild<QPushButton*>("cancelRinkLevelingButton")->click();
    ok &= expect(
        dialog.result() == QDialog::Rejected && RinkLevelingDialog::sourceRevision(game.path()) == revision,
        "Cancel discards corner leveling and preserves the game snapshot");
    ok &= script(bin.filePath("pano_trafo"), "cat >/dev/null\ncat <<'RAYS'\n" + transformed + "RAYS\n");
  }
  {
    std::array<std::array<double, 3>, 4> rays{{{2, -26, -1.5}, {28, -26, -1.5}, {2, 26, -1.5}, {28, 26, -1.5}}};
    for (auto& ray : rays) {
      const double length = std::hypot(std::hypot(ray[0], ray[1]), ray[2]);
      for (double& value : ray)
        value /= length;
    }
    rays[0][2] += 0.01;
    rays[1][2] -= 0.01;
    auto write_corner_tool = [&]() {
      QByteArray output;
      for (const auto& ray : rays) {
        const double length = std::hypot(std::hypot(ray[0], ray[1]), ray[2]);
        output += QByteArray::number(1799.5 - std::atan2(ray[1], ray[0]) * 1800 / pi, 'g', 16) + " " +
            QByteArray::number(899.5 - std::asin(ray[2] / length) * 1800 / pi, 'g', 16) + "\n";
      }
      return script(bin.filePath("pano_trafo"), "cat >/dev/null\ncat <<'RAYS'\n" + output + "RAYS\n");
    };
    ok &= write_corner_tool();
    RinkLevelingDialog dialog(game.path(), {13, -33, 2});
    dialog.show();
    auto* left = static_cast<ScoreboardSelectionCanvas*>(dialog.findChild<QWidget*>("rinkLevelingCamera0"));
    auto* right = static_cast<ScoreboardSelectionCanvas*>(dialog.findChild<QWidget*>("rinkLevelingCamera1"));
    auto* status = dialog.findChild<QLabel*>("rinkLevelingStatus");
    auto* accept = dialog.findChild<QPushButton*>("acceptRinkLevelingButton");
    auto* next = dialog.findChild<QPushButton*>("nextRinkLevelingButton");
    auto* tabs = dialog.findChild<QTabWidget*>("rinkLevelingTabs");
    const auto original_angles = dialog.rotationDegrees();
    const auto preview_arguments = read(bin.filePath("rink-preview-arguments"));
    auto warning = [&]() -> QMessageBox* {
      for (auto* message : dialog.findChildren<QMessageBox*>("rinkLevelingRectangleWarning")) {
        if (message->isVisible())
          return message;
      }
      return nullptr;
    };
    left->setPoints({{10, 20}, {70, 80}});
    right->setPoints({{20, 30}, {80, 70}});
    // A direct Preview-tab click must wait for the choice, and return to a
    // camera image if the user declines the mismatched estimate.
    tabs->setCurrentIndex(2);
    if (!expect(waitUntil([&]() { return warning() != nullptr; }), "Rectangle mismatch opens a choice dialog"))
      return 1;
    ok &= expect(
        warning()->defaultButton()->text() == "Select points again" &&
            warning()->escapeButton() == warning()->defaultButton() && warning()->text().contains("12.31") &&
            warning()->informativeText().contains("FOV") && warning()->informativeText().contains("HyperSmooth") &&
            dialog.rotationDegrees() == original_angles && !accept->isEnabled() && !next->isEnabled() &&
            read(bin.filePath("rink-preview-arguments")) == preview_arguments,
        "Mismatch confirmation defaults to reselecting, explains FOV, and blocks applying or rendering the estimate");
    warning()->defaultButton()->click();
    QTest::qWait(250);
    ok &= expect(
        !warning() && tabs->currentIndex() == 0 && next->isEnabled() && !accept->isEnabled() &&
            dialog.rotationDegrees() == original_angles && left->points().size() == 2 && right->points().size() == 2 &&
            read(bin.filePath("rink-preview-arguments")) == preview_arguments,
        "Select points again preserves marks for adjustment and stops the pending preview without reprompting");
    advanceToPreview(dialog);
    if (!expect(waitUntil([&]() { return warning() != nullptr; }), "Retrying the same points still requires a choice"))
      return 1;
    QTest::keyClick(warning(), Qt::Key_Escape);
    ok &= expect(
        !warning() && !accept->isEnabled() && dialog.isVisible(), "Escape returns to selection, keeping leveling open");
    right->setPoints({{21, 30}, {80, 70}});
    if (!expect(
            waitUntil([&]() { return warning() != nullptr; }),
            "Automatic estimation also asks about mismatched points"))
      return 1;
    for (auto* button : warning()->buttons()) {
      if (button->text() == "Use points anyway") {
        button->click();
        break;
      }
    }
    ok &= expect(
        estimateComplete(dialog) && dialog.rotationDegrees()[0] == 13 && !accept->isEnabled(),
        "Use points anyway applies the estimate and preserves yaw, with acceptance still requiring a preview");
    advanceToPreview(dialog);
    ok &= expect(waitUntil([&]() { return accept->isEnabled(); }), "Confirmed rectangle points can proceed to Preview");
    dialog.findChild<QPushButton*>("previousRinkLevelingButton")->click();
    right->setPoints({{22, 30}, {80, 70}});
    next->click();
    if (!expect(waitUntil([&]() { return warning() != nullptr; }), "Changed points require fresh confirmation"))
      return 1;
    for (auto* button : warning()->buttons()) {
      if (button->text() == "Use points anyway") {
        button->click();
        break;
      }
    }
    ok &= expect(
        waitUntil([&]() { return accept->isEnabled(); }) && tabs->currentIndex() == 2,
        "Use points anyway resumes a requested preview");
    dialog.findChild<QPushButton*>("previousRinkLevelingButton")->click();
    std::swap(rays[2], rays[3]);
    ok &= write_corner_tool();
    right->setPoints({{80, 70}, {20, 30}});
    next->click();
    ok &= expect(
        waitUntil([&]() { return next->isEnabled() && status->text().contains("corner order crosses"); }) &&
            !accept->isEnabled(),
        "Crossed selections still block acceptance after a successful advisory preview");
    std::swap(rays[2], rays[3]);
    ok &= write_corner_tool();
    // The backend can finish while the choice is open. Closing the leveling
    // dialog must dismiss the prompt without applying or rendering its result.
    QTemporaryDir staging;
    ok &= staging.isValid() && writeInProgressSnapshot(staging, source, pto);
    RinkLevelingDialog pending(
        staging.path(),
        original_angles,
        nullptr,
        std::nullopt,
        true,
        hm::stitching::StitchProjection::kRectilinear,
        {},
        previewFraming(original_angles));
    pending.show();
    static_cast<ScoreboardSelectionCanvas*>(pending.findChild<QWidget*>("rinkLevelingCamera0"))
        ->setPoints({{10, 20}, {70, 80}});
    static_cast<ScoreboardSelectionCanvas*>(pending.findChild<QWidget*>("rinkLevelingCamera1"))
        ->setPoints({{20, 30}, {80, 70}});
    advanceToPreview(pending);
    QPointer<QMessageBox> pending_warning;
    if (!expect(
            waitUntil([&]() {
              pending_warning = pending.findChild<QMessageBox*>("rinkLevelingRectangleWarning");
              return pending_warning && pending_warning->isVisible();
            }),
            "In-progress calibration asks before using mismatched points"))
      return 1;
    ok &= expect(
        pending_warning->informativeText().contains("Cancel calibration") &&
            pending.findChild<QPushButton*>("cancelRinkCalibrationButton"),
        "Mismatch guidance points to the existing whole-calibration cancellation option");
    const auto before_completion = read(bin.filePath("rink-preview-arguments"));
    pending.closeAfterBackendCompletion();
    QTest::qWait(250);
    ok &= expect(
        (!pending_warning || !pending_warning->isVisible()) && !pending.isVisible() &&
            pending.closedAfterBackendCompletion() && !pending.calibrationCancellationRequested() &&
            pending.rotationDegrees() == original_angles &&
            read(bin.filePath("rink-preview-arguments")) == before_completion,
        "Backend completion dismisses the pending warning without applying or previewing the estimate");
    ok &= script(bin.filePath("pano_trafo"), "cat >/dev/null\ncat <<'RAYS'\n" + transformed + "RAYS\n");
  }
  {
    const auto producer_lock = hm::stitching::try_lock_canvas_constraint_artifacts(game.path().toStdString());
    if (!expect(producer_lock.ok() && *producer_lock, "producer holds the artifact lock before opening"))
      return 1;
    RinkLevelingDialog dialog(game.path(), {0, -33, 2});
    ok &= expect(
        !dialog.loadError().isEmpty() && !dialog.findChild<QPushButton*>("nextRinkLevelingButton")->isEnabled(),
        "opening must reject artifact-lock contention even before any source files change");
  }
  {
    ok &= script(bin.filePath("pano_trafo"), "cat >/dev/null\nsleep 0.3\ncat <<'RAYS'\n" + transformed + "RAYS\n");
    RinkLevelingDialog dialog(game.path(), {0, -33, 2});
    dialog.show();
    markPosts(dialog);
    auto* clear = dialog.findChild<QPushButton*>("rinkLevelingCamera0Clear");
    auto* undo = dialog.findChild<QPushButton*>("rinkLevelingCamera0Undopoint");
    ok &= expect(waitUntil([&]() { return !clear->isEnabled(); }), "automatic estimate starts after its debounce");
    ok &= expect(
        clear && undo && !clear->isEnabled() && !undo->isEnabled(), "point actions are disabled while estimating");
    clear->click();
    undo->click();
    ok &= expect(estimateComplete(dialog), "delayed automatic estimate completes");
    auto* canvas = static_cast<ScoreboardSelectionCanvas*>(dialog.findChild<QWidget*>("rinkLevelingCamera0"));
    ok &= expect(
        canvas->points().size() == 4 && clear->isEnabled(),
        "disabled mutation buttons preserve the estimated selection");
  }
  {
    RinkLevelingDialog dialog(game.path(), {0, -33, 2});
    dialog.show();
    markPosts(dialog);
    QApplication::processEvents();
    auto* canvas = static_cast<ScoreboardSelectionCanvas*>(dialog.findChild<QWidget*>("rinkLevelingCamera0"));
    canvas->fitImage();
    const double scale = canvas->viewScale();
    const QPointF offset(
        (canvas->width() - canvas->imageSize().width() * scale) / 2.0,
        (canvas->height() - canvas->imageSize().height() * scale) / 2.0);
    const QPoint press = ((QPointF(10.5, 10.5) * scale) + offset).toPoint();
    const QPoint moved = press + QPoint(20, 0);
    QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, press);
    QTest::mouseMove(canvas, moved, 10);
    QTest::qWait(250);
    ok &= expect(
        canvas->isEnabled() && canvas->pointerInteractionActive(),
        "automatic estimate waits for a paused point drag to finish");
    QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, moved);
    const QVector<QPoint> released_points = canvas->points();
    ok &= expect(
        waitUntil([canvas]() { return !canvas->isEnabled(); }),
        "automatic estimate starts after the dragged point is released");
    ok &= expect(estimateComplete(dialog), "post-drag automatic estimate completes");
    QTest::mouseMove(canvas, moved + QPoint(20, 0), 10);
    ok &= expect(
        !canvas->pointerInteractionActive() && canvas->points() == released_points,
        "hover after automatic estimation does not continue the completed drag");
  }
  {
    ScoreboardSelectionCanvas canvas;
    canvas.setLineSelectionMode();
    canvas.setImage(game.filePath("_hockeymon/left.png"));
    canvas.resize(600, 600);
    canvas.show();
    QApplication::processEvents();
    canvas.fitImage();
    for (int index = 0; index < 10; ++index) {
      canvas.zoomBy(2);
      canvas.zoomBy(0.5);
    }
    QTest::mouseClick(&canvas, Qt::LeftButton, Qt::NoModifier, QPoint(123, 183));
    ok &= expect(canvas.points() == QVector<QPoint>{{20, 30}}, "zoom cycles preserve source pixel-center coordinates");
    canvas.clearPoints();
    canvas.resize(800, 700);
    QApplication::processEvents();
    QTest::mouseClick(&canvas, Qt::LeftButton, Qt::NoModifier, QPoint(223, 233));
    ok &= expect(
        canvas.points() == QVector<QPoint>{{20, 30}}, "resize preserves pixel centers at the pinned view center");
  }
  {
    RinkLevelingDialog dialog(game.path(), {0, -33, 2});
    ok &= expect(dialog.loadError().isEmpty(), "snapshot loads");
    dialog.show();
    markPosts(dialog);
    ok &= expect(estimateComplete(dialog), "automatic estimate completes");
    ok &= expect(
        std::abs(dialog.rotationDegrees()[1]) < 0.001 && std::abs(dialog.rotationDegrees()[2]) < 0.001,
        "selected poles set absolute level");
    dialog.findChild<QDoubleSpinBox*>("rinkLevelingPitch")->setValue(-31.5);
    advanceToPreview(dialog);
    auto* accept = dialog.findChild<QPushButton*>("acceptRinkLevelingButton");
    ok &= expect(waitUntil([&]() { return accept->isEnabled(); }), "preview required before acceptance");
    dialog.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Cancel)->click();
    ok &= expect(
        dialog.result() == QDialog::Rejected && read(game.filePath("_hockeymon/config.yaml")) == config &&
            RinkLevelingDialog::sourceRevision(game.path()) == revision,
        "cancel after estimate and preview changes nothing");
  }
  {
    RinkLevelingDialog dialog(game.path(), {0, -33, 2});
    dialog.show();
    advanceToPreview(dialog);
    auto* accept = dialog.findChild<QPushButton*>("acceptRinkLevelingButton");
    ok &= expect(waitUntil([&]() { return accept->isEnabled(); }), "manual preview completes");
    write(game.filePath("_hockeymon/autooptimiser_out.pto"), pto + "# changed generation\n");
    accept->click();
    ok &= expect(dialog.result() != QDialog::Accepted && !accept->isEnabled(), "reject stale selection");
    write(game.filePath("_hockeymon/autooptimiser_out.pto"), pto);
  }
  {
    RinkLevelingDialog dialog(game.path(), {0, -33, 2});
    advanceToPreview(dialog);
    auto* accept = dialog.findChild<QPushButton*>("acceptRinkLevelingButton");
    ok &= expect(waitUntil([&]() { return accept->isEnabled(); }), "repeat preview completes");
    {
      const auto producer_lock = hm::stitching::try_lock_canvas_constraint_artifacts(game.path().toStdString());
      if (!expect(producer_lock.ok() && *producer_lock, "producer holds the artifact lock before acceptance"))
        return 1;
      accept->click();
      ok &= expect(
          dialog.result() != QDialog::Accepted && RinkLevelingDialog::sourceRevision(game.path()) == revision,
          "acceptance must reject artifact-lock contention even when snapshot hashes still match");
    }
    accept->click();
    ok &= expect(
        dialog.result() == QDialog::Accepted && dialog.rotationDegrees() == std::array<double, 3>{0, -33, 2},
        "accept preserves displayed absolute values");
    ok &= expect(
        read(game.filePath("_hockeymon/config.yaml")) == config,
        "dialog acceptance stages values without publishing config");
  }
  {
    ok &= script(
        bin.filePath("nona"), "printf 'startup warning\\n' >&2\nprintf 'remapping left.png\\n'\nexec sleep 30\n");
    RinkLevelingDialog dialog(game.path(), {0, -33, 2});
    dialog.show();
    advanceToPreview(dialog);
    auto* status = dialog.findChild<QLabel*>("rinkLevelingStatus");
    auto* blend_preview = dialog.findChild<QCheckBox*>("blendRinkLevelingPreviewCheck");
    ok &= expect(
        status && waitUntil([&]() { return status->text().contains("remapping left.png"); }),
        "An active NONA renderer streams its current stage into the dialog");
    blend_preview->click();
    ok &= expect(
        !blend_preview->isEnabled() && !blend_preview->isChecked(),
        "The seam choice cannot change while its preview render is active");
    QElapsedTimer elapsed;
    elapsed.start();
    dialog.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Cancel)->click();
    ok &= expect(
        elapsed.elapsed() < 4000 && dialog.result() == QDialog::Rejected &&
            read(game.filePath("_hockeymon/config.yaml")) == config &&
            RinkLevelingDialog::sourceRevision(game.path()) == revision,
        "cancel stops an active renderer promptly without changing game artifacts");
    ok &= script(bin.filePath("nona"), nona_script);
  }
  {
    RinkLevelingDialog dialog(game.path(), {0, -33, 2});
    advanceToPreview(dialog);
    auto* accept = dialog.findChild<QPushButton*>("acceptRinkLevelingButton");
    ok &= expect(waitUntil([&]() { return accept->isEnabled(); }), "preview before config change completes");
    write(
        game.filePath("_hockeymon/config.yaml"),
        config + "hstream_ui:\n  stitching_calibration:\n    status: pending\n");
    accept->click();
    ok &= expect(dialog.result() != QDialog::Accepted, "changed calibration settings invalidate an open estimate");
    RinkLevelingDialog pending(game.path(), {0, -33, 2});
    ok &= expect(!pending.loadError().isEmpty(), "saved but stale calibration cannot be used for selecting posts");
    write(game.filePath("_hockeymon/config.yaml"), config);
    hm::stitching::StitchCameraSelection changed_camera;
    changed_camera.configuration = "test-camera";
    changed_camera.horizontal_fov = 90;
    changed_camera.vertical_fov = 90;
    RinkLevelingDialog matching(game.path(), {0, -33, 2}, nullptr, changed_camera);
    ok &= expect(matching.loadError().isEmpty(), "matching camera metadata allows leveling");
    QByteArray selected_provenance = provenance;
    selected_provenance.replace("version=8", "version=10");
    selected_provenance +=
        "control-point-resolution=native\ncalibration-frame-selection-policy=players\n"
        "calibration-frame-selection-fingerprint=saved-frames\n";
    for (int version = 10; version <= 29; ++version) {
      QByteArray current_provenance = selected_provenance;
      current_provenance.replace("version=10", "version=" + QByteArray::number(version));
      auto selected_camera = changed_camera;
      if (version >= 12) {
        selected_camera.input_lens.projection = "full-frame-fisheye";
        selected_camera.input_lens.optimization = "fixed";
        current_provenance += "input-lens=" +
            QByteArray::fromStdString(hm::stitching::SerializeStitchInputLens(selected_camera.input_lens)) + '\n';
      }
      if (version % 2)
        current_provenance += "manual-control-points=" + QByteArray(64, 'a') + '\n';
      const bool per_camera = version >= 16 && (version - 16) % 4 < 2;
      if (per_camera) {
        for (const auto& name : {"left.png", "right.png"}) {
          auto& camera = selected_camera.input_cameras[name];
          camera.horizontal_fov = name == std::string("left.png") ? 90 : 100;
          camera.vertical_fov = 70;
          camera.input_lens = selected_camera.input_lens;
        }
        current_provenance += "input-cameras=" +
            QByteArray::fromStdString(hm::stitching::SerializeStitchInputCameras(selected_camera.input_cameras)) + '\n';
      }
      if (version >= 14)
        current_provenance += "control-point-filtering=1,1\n";
      if (version >= 18)
        current_provenance += "control-point-selection=quality-coverage\n";
      if (version >= 22)
        current_provenance += "source-0-width=100\nsource-0-height=100\nsource-1-width=100\nsource-1-height=100\n";
      write(game.filePath("_hockeymon/stitching_canvas_provenance"), current_provenance);
      RinkLevelingDialog selected(game.path(), {0, -33, 2}, nullptr, selected_camera);
      auto* left = static_cast<ScoreboardSelectionCanvas*>(selected.findChild<QWidget*>("rinkLevelingCamera0"));
      auto* right = static_cast<ScoreboardSelectionCanvas*>(selected.findChild<QWidget*>("rinkLevelingCamera1"));
      ok &= expect(
          selected.loadError().isEmpty() && left->imageSize() == source.size() && right->imageSize() == source.size(),
          "promoted automatic and manual calibrations load both camera images for re-leveling");
      advanceToPreview(selected);
      auto* accept = selected.findChild<QPushButton*>("acceptRinkLevelingButton");
      ok &= expect(
          waitUntil([&]() { return accept->isEnabled(); }),
          "automatic and manual calibrations can preview new leveling");
      accept->click();
      ok &= expect(selected.result() == QDialog::Accepted, "re-leveling promoted matches returns the revised angles");
      if (per_camera) {
        selected_camera.input_cameras.at("right.png").horizontal_fov += 1;
        RinkLevelingDialog mismatched(game.path(), {0, -33, 2}, nullptr, selected_camera);
        ok &= expect(!mismatched.loadError().isEmpty(), "Changing either camera's optics must require recalibration");
        auto malformed = current_provenance;
        const int begin = malformed.indexOf("input-cameras=");
        malformed.replace(begin, malformed.indexOf('\n', begin) - begin, "input-cameras={}");
        write(game.filePath("_hockeymon/stitching_canvas_provenance"), malformed);
        RinkLevelingDialog invalid(game.path(), {0, -33, 2});
        ok &= expect(!invalid.loadError().isEmpty(), "Per-camera metadata must remain valid without an expected model");
      }
    }
    QByteArray future_provenance = selected_provenance;
    future_provenance.replace("version=10", "version=26");
    write(game.filePath("_hockeymon/stitching_canvas_provenance"), future_provenance);
    RinkLevelingDialog unsupported(game.path(), {0, -33, 2}, nullptr, changed_camera);
    ok &= expect(!unsupported.loadError().isEmpty(), "unknown future metadata must still be rejected");
    write(game.filePath("_hockeymon/stitching_canvas_provenance"), provenance);
    changed_camera.configuration = "different-camera";
    RinkLevelingDialog mismatched(game.path(), {0, -33, 2}, nullptr, changed_camera);
    ok &= expect(!mismatched.loadError().isEmpty(), "published camera metadata must match the selected camera model");
    QByteArray legacy = provenance;
    legacy.replace("version=8", "version=6");
    write(game.filePath("_hockeymon/stitching_canvas_provenance"), legacy);
    RinkLevelingDialog unverifiable(game.path(), {0, -33, 2}, nullptr, changed_camera);
    ok &= expect(!unverifiable.loadError().isEmpty(), "desktop selection requires verifiable camera metadata");
    write(game.filePath("_hockeymon/stitching_canvas_provenance"), provenance);
  }
  {
    QTemporaryDir staging;
    ok &= staging.isValid() && writeInProgressSnapshot(staging, source, pto);
    const std::array<double, 3> rotation{7, -33, 2};
    RinkLevelingDialog dialog(
        staging.path(),
        rotation,
        nullptr,
        std::nullopt,
        true,
        hm::stitching::StitchProjection::kRectilinear,
        {},
        previewFraming(rotation));
    auto* skip = dialog.findChild<QPushButton*>("skipRinkLevelingButton");
    auto* cancel_calibration = dialog.findChild<QPushButton*>("cancelRinkCalibrationButton");
    auto* preview = dialog.findChild<QPushButton*>("nextRinkLevelingButton");
    auto* accept = dialog.findChild<QPushButton*>("acceptRinkLevelingButton");
    ok &= expect(
        dialog.loadError().isEmpty() && skip && cancel_calibration && preview && accept &&
            !dialog.findChild<QPushButton*>("cancelRinkLevelingButton") &&
            !dialog.findChild<QPushButton*>("estimateRinkLevelingButton"),
        "in-progress selection loads the aligned snapshot and offers Skip and whole-calibration cancellation");
    // The dialog's own work, as the run log receives it. The snapshot was
    // loaded before anyone could set a sink.
    QStringList timing;
    dialog.setTimingSink([&timing](const QString& record) { timing.push_back(record); });
    ok &= expect(
        timing.size() == 1 &&
            QRegularExpression("^HSTREAM_TIMING scope=dialog step=leveling-open ms=[0-9]+\\.[0-9]$")
                .match(timing.value(0))
                .hasMatch(),
        "The snapshot load is reported once, when the sink is set");
    dialog.show();
    markPosts(dialog);
    ok &= expect(estimateComplete(dialog), "in-progress post edits automatically update the estimated angles");
    auto* yaw = dialog.findChild<QDoubleSpinBox*>("rinkLevelingYaw");
    ok &= expect(yaw->value() == 7, "In-progress estimation initializes and preserves configured yaw");
    yaw->setValue(-11);
    ok &= expect(!accept->isEnabled(), "in-progress angles cannot be used before an explicit preview");
    advanceToPreview(dialog);
    ok &= expect(waitUntil([&]() { return accept->isEnabled(); }), "in-progress preview enables Use angles");
    const QByteArray preview_arguments = read(bin.filePath("rink-preview-arguments"));
    ok &= expect(
        preview_arguments.contains("--projection=0\n") && preview_arguments.contains("--fov=AUTO\n") &&
            preview_arguments.contains("--canvas=AUTO\n") && preview_arguments.contains("--crop=0,100,0,100%\n") &&
            preview_arguments.contains("--rotate=-11,") &&
            preview_arguments.contains(".autooptimiser_out.aligned.pto\n") && preview_arguments.contains("LC_ALL=C\n"),
        "in-progress preview shares final projection framing, executable overrides, and C locale before downscaling");
    accept->click();
    ok &= expect(
        dialog.result() == QDialog::Accepted && dialog.rotationDegrees()[0] == -11,
        "in-progress Use angles returns the edited yaw with the estimated pitch and roll");
    ok &= expect(
        timing.size() == 3 &&
            QRegularExpression("^HSTREAM_TIMING scope=dialog step=leveling-preview ms=[0-9]+\\.[0-9] detail=hard$")
                .match(timing.value(1))
                .hasMatch() &&
            QRegularExpression("^HSTREAM_TIMING scope=dialog step=leveling-accept ms=[0-9]+\\.[0-9]$")
                .match(timing.value(2))
                .hasMatch(),
        "One preview and the check at Use angles are each reported once");
  }
  {
    QTemporaryDir staging;
    ok &= staging.isValid() && writeInProgressSnapshot(staging, source, pto) &&
        script(bin.filePath("pano_trafo"), "cat >/dev/null\nsleep 30\n");
    const std::array<double, 3> rotation{0, -33, 2};
    RinkLevelingDialog dialog(
        staging.path(),
        rotation,
        nullptr,
        std::nullopt,
        true,
        hm::stitching::StitchProjection::kRectilinear,
        {},
        previewFraming(rotation));
    dialog.show();
    markPosts(dialog);
    auto* skip = dialog.findChild<QPushButton*>("skipRinkLevelingButton");
    ok &= expect(
        waitUntil([&]() {
          return skip && skip->isEnabled() && !dialog.findChild<QWidget*>("rinkLevelingCamera0")->isEnabled();
        }),
        "Skip leveling stays available while an automatic estimate is running");
    QElapsedTimer elapsed;
    elapsed.start();
    skip->click();
    ok &= expect(
        elapsed.elapsed() < 4000 && dialog.result() == QDialog::Rejected,
        "Skip leveling promptly cancels an active estimator");
    ok &= script(bin.filePath("pano_trafo"), "cat >/dev/null\ncat <<'RAYS'\n" + transformed + "RAYS\n");
  }
  {
    QTemporaryDir staging;
    ok &= staging.isValid() && writeInProgressSnapshot(staging, source, pto);
    const std::array<double, 3> rotation{0, -33, 2};
    RinkLevelingDialog dialog(
        staging.path(),
        rotation,
        nullptr,
        std::nullopt,
        true,
        hm::stitching::StitchProjection::kRectilinear,
        {},
        previewFraming(rotation));
    dialog.show();
    advanceToPreview(dialog);
    auto* accept = dialog.findChild<QPushButton*>("acceptRinkLevelingButton");
    ok &= expect(waitUntil([&]() { return accept->isEnabled(); }), "in-progress manual-angle preview completes");
    write(staging.filePath("autooptimiser_out.pto"), pto + "# changed pending generation\n");
    accept->click();
    ok &= expect(
        dialog.result() != QDialog::Accepted && !accept->isEnabled(),
        "Use angles rejects an in-progress calibration generation that changed after preview");
  }
  {
    QTemporaryDir staging;
    ok &= staging.isValid() && writeInProgressSnapshot(staging, source, pto);
    const std::array<double, 3> rotation{0, -33, 2};
    RinkLevelingDialog dialog(
        staging.path(),
        rotation,
        nullptr,
        std::nullopt,
        true,
        hm::stitching::StitchProjection::kRectilinear,
        {},
        previewFraming(rotation));
    dialog.findChild<QPushButton*>("cancelRinkCalibrationButton")->click();
    ok &= expect(
        dialog.result() == QDialog::Rejected && dialog.calibrationCancellationRequested(),
        "Cancel calibration is distinct from Skip leveling");
  }
  {
    QTemporaryDir staging;
    ok &= staging.isValid() && writeInProgressSnapshot(staging, source, pto);
    const std::array<double, 3> rotation{0, -33, 2};
    RinkLevelingDialog dialog(
        staging.path(),
        rotation,
        nullptr,
        std::nullopt,
        true,
        hm::stitching::StitchProjection::kRectilinear,
        {},
        previewFraming(rotation));
    dialog.closeAfterBackendCompletion();
    ok &= expect(
        dialog.result() == QDialog::Rejected && dialog.closedAfterBackendCompletion() &&
            !dialog.calibrationCancellationRequested(),
        "backend completion closes an open selector without turning it into Skip or user cancellation");
  }
  {
    QImage mismatch(20, 20, QImage::Format_RGB32);
    mismatch.fill(Qt::black);
    mismatch.save(game.filePath("_hockeymon/right.png"));
    RinkLevelingDialog dialog(game.path(), {0, -33, 2});
    ok &= expect(
        !dialog.loadError().isEmpty() && !dialog.findChild<QPushButton*>("nextRinkLevelingButton")->isEnabled(),
        "mismatched camera dimensions fail closed");
  }
  qunsetenv("RINK_PREVIEW_ARGS");
  if (old_pano_trafo.isNull())
    qunsetenv("HM_PANO_TRAFO");
  else
    qputenv("HM_PANO_TRAFO", old_pano_trafo);
  if (old_pano_modify.isNull())
    qunsetenv("HM_PANO_MODIFY");
  else
    qputenv("HM_PANO_MODIFY", old_pano_modify);
  if (old_nona.isNull())
    qunsetenv("HM_NONA");
  else
    qputenv("HM_NONA", old_nona);
  if (old_nona_args.isNull())
    qunsetenv("RINK_NONA_ARGS");
  else
    qputenv("RINK_NONA_ARGS", old_nona_args);
  qputenv("PATH", old_path);
  return ok ? 0 : 1;
}
