#include <QtCore/QFileInfo>
#include "hstream/src/libs/stitching/PlaybackRinkMap.h"
#include "src/apps/hstream-ui/ProjectionCropDialog.h"
#include "src/apps/hstream-ui/RinkLevelingDialog.h"

#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QTemporaryDir>
#include <QtCore/QThread>
#include <QtWidgets/QApplication>
#include <QtWidgets/QLabel>

#include <iostream>

namespace {

bool expect(bool condition, const char* message) {
  if (!condition)
    std::cerr << message << '\n';
  return condition;
}

QByteArray read(const QString& path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool write(const QString& path, const QByteArray& bytes, bool executable = false) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile file(path);
  return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() &&
      (!executable || file.setPermissions(file.permissions() | QFileDevice::ExeOwner));
}

bool wait_for_preview(ProjectionCropDialog* dialog) {
  QElapsedTimer timer;
  timer.start();
  while (timer.elapsed() < 30000) {
    QApplication::processEvents();
    // The revision is there before the render; the picture is what proves it.
    const auto* canvas = static_cast<ProjectionCropCanvas*>(dialog->findChild<QWidget*>("projectionCropCanvas"));
    if (!dialog->sourceRevision().isEmpty() && canvas && !canvas->imageRect().isEmpty())
      return true;
    if (canvas && canvas->accessibleDescription().contains("unavailable"))
      break;
    QThread::msleep(10);
  }
  const auto* status = dialog->findChild<QLabel*>("projectionCropStatus");
  std::cerr << "Crop preview failed: " << (status ? status->text().toStdString() : "missing status") << '\n';
  return false;
}

bool test_large_still_revision() {
  QTemporaryDir directory;
  if (!directory.isValid())
    return false;
  for (const char* name :
       {"left.png",
        "right.png",
        "autooptimiser_out.pto",
        ".autooptimiser_out.aligned.pto",
        "stitching_canvas_provenance",
        "config.yaml"}) {
    if (!write(directory.filePath("_hockeymon/" + QString(name)), "x"))
      return false;
  }
  QFile still(directory.filePath("_hockeymon/right.png"));
  if (!still.open(QIODevice::ReadWrite) || !still.resize(512LL * 1024 * 1024 + 1))
    return false;
  still.close();
  // Stored rink maps depend on this SHA-256 of each filename, decimal byte length and file contents.
  const auto playback_revision = hm::stitching::RinkMapCalibrationRevision(directory.path().toStdString());
  if (!expect(
          playback_revision.ok() &&
              *playback_revision == "bfdcca7924419ef20cfd6503360c96c3fc64a30579b18c962559686c49139d70",
          "Streaming must preserve the saved rink-map revision for all camera bytes"))
    return false;
  return expect(
      !RinkLevelingDialog::sourceRevision(directory.path()).isEmpty() &&
          !RinkLevelingDialog::inProgressSourceRevision(directory.filePath("_hockeymon")).isEmpty(),
      "Both saved and live calibration must hash a camera still larger than 512 MiB");
}

bool test_snapshot_paths() {
  QTemporaryDir game(QDir::tempPath() + "/hstream preview images-XXXXXX");
  QTemporaryDir tools;
  QImage image(800, 400, QImage::Format_RGB32);
  image.fill(Qt::gray);
  if (!expect(
          game.isValid() && tools.isValid() && QDir(game.path()).mkpath("_hockeymon") &&
              image.save(game.filePath("_hockeymon/left.png")) && image.save(game.filePath("_hockeymon/right.png")),
          "Cannot create camera image fixtures"))
    return false;
  const QByteArray metadata =
      "version=9\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=800\nsource-canvas-height=400\n"
      "canvas-width=800\ncanvas-height=400\nmax-output-width-applied=0\nmax-canvas-dimension-applied=0\n"
      "mapping-backend=nona\nprojection=cylindrical\nprojection-parameters=none\n"
      "projection-auto-fov=0\nprojection-horizontal-fov=180\nprojection-auto-canvas=1\nprojection-auto-crop=0\n"
      "camera-configuration=gopro-hero-11\ncamera-horizontal-fov=108\ncamera-vertical-fov=90\n"
      "control-point-matcher=akaze-hamming\nakaze-calibration-fingerprint=absent\n"
      "projection-rotation-0=0\nprojection-rotation-1=0\nprojection-rotation-2=0\n"
      "projection-crop-0=0\nprojection-crop-1=1\nprojection-crop-2=0\nprojection-crop-3=1\n"
      "control-point-resolution=native\n";
  if (!expect(
          write(
              game.filePath("_hockeymon/config.yaml"),
              "hstream_ui:\n  stitching_calibration:\n    status: complete\n") &&
              write(game.filePath("_hockeymon/stitching_canvas_provenance"), metadata) &&
              write(
                  tools.filePath("pano_modify"),
                  "#!/bin/sh\ncase \"$*\" in\n*--crop=AUTO*) cp full.pto auto.pto;;\n"
                  "*) cp autooptimiser_out.pto full.pto;;\nesac\n",
                  true) &&
              write(
                  tools.filePath("nona"),
                  "#!/bin/sh\nif grep -q 'n\"/' full.pto; then exit 9; fi\ncp left.png full.png\n",
                  true),
          "Cannot create preview tool fixtures"))
    return false;
  const QByteArray original_path = qgetenv("PATH");
  qputenv("PATH", tools.path().toUtf8() + ":/usr/bin:/bin");
  bool ok = true;
  const hm::stitching::StitchCameraSelection camera{"gopro-hero-11", 108, 90};
  for (bool absolute : {false, true}) {
    const QByteArray prefix = absolute ? game.filePath("_hockeymon/").toUtf8() : QByteArray();
    const QByteArray project =
        "p f1 w800 h400 v180 S0,800,120,360 n\"PNG\"\n"
        "i w800 h400 f0 v90 y-30 p0 r0 n\"" +
        prefix +
        "left.png\"\n"
        "i w800 h400 f0 v90 y30 p0 r0 n\"" +
        prefix + "right.png\"\n";
    ok &= write(game.filePath("_hockeymon/autooptimiser_out.pto"), project);
    ok &= write(game.filePath("_hockeymon/.autooptimiser_out.aligned.pto"), project);
    for (bool in_progress : {false, true}) {
      const auto preview_directory = in_progress ? game.filePath("_hockeymon") : game.path();
      {
        // The dialogs are modal and never open together. The crop dialog's
        // estimate reads the saved masks under the artifact lock the leveling
        // dialog tries, and is out of the game once its dialog has gone.
        ProjectionCropDialog crop(preview_directory, {}, "cylindrical", {}, camera, {}, nullptr, in_progress);
        ok &= expect(wait_for_preview(&crop), "Relative and absolute projects must render saved and in-progress crops");
      }
      RinkLevelingDialog leveling(
          preview_directory, {}, nullptr, camera, in_progress, hm::stitching::StitchProjection::kCylindrical);
      ok &= expect(leveling.loadError().isEmpty(), "Relative and absolute projects must load for rink leveling");
      ok &= expect(
          read(game.filePath("_hockeymon/autooptimiser_out.pto")) == project &&
              read(game.filePath("_hockeymon/.autooptimiser_out.aligned.pto")) == project,
          "Preview preparation must preserve the published calibration projects");
    }
  }
  qputenv("PATH", original_path);
  return ok;
}

// Optional read-only smoke against a real game, using installed Hugin tools.
bool test_game(const QString& directory, const QString& staging = {}, const QString& screenshot = {}) {
  const auto config = YAML::Load(read(QDir(directory).filePath("_hockeymon/config.yaml")).toStdString());
  const auto framing = hm::stitching::read_stitch_projection_framing(config);
  const auto camera = hm::stitching::read_stitch_camera_selection(config);
  const std::string projection_name = config["stitching"]["projection"].as<std::string>();
  const auto projection = hm::stitching::ParseStitchProjection(projection_name);
  if (!framing.ok() || !camera.ok() || !projection.ok())
    return false;
  const auto parameters = hm::stitching::read_stitch_projection_parameters(config, *projection);
  if (!parameters.ok())
    return false;
  const bool in_progress = !staging.isEmpty();
  const QString source = in_progress ? staging : directory;
  const auto revision = [&] {
    return in_progress ? RinkLevelingDialog::inProgressSourceRevision(staging)
                       : RinkLevelingDialog::sourceRevision(directory);
  };
  const auto before = revision();
  bool ready = false;
  {
    ProjectionCropDialog crop(
        source, *framing, QString::fromStdString(projection_name), *parameters, *camera, {}, nullptr, in_progress);
    crop.show();
    ready = wait_for_preview(&crop);
    if (!screenshot.isEmpty() && !crop.grab().save(screenshot))
      return false;
  }
  RinkLevelingDialog leveling(
      source, framing->rotation_degrees, nullptr, *camera, in_progress, *projection, *parameters, *framing);
  if (!leveling.loadError().isEmpty())
    std::cerr << "Leveling preview failed: " << leveling.loadError().toStdString() << '\n';
  if (revision() != before)
    std::cerr << "Source calibration changed while opening previews\n";
  return expect(
      ready && leveling.loadError().isEmpty() && !before.isEmpty() && revision() == before,
      "Real-game crop and leveling previews must load without changing source artifacts");
}

} // namespace

int main(int argc, char** argv) {
  QApplication application(argc, argv);
  if (argc == 5 && QString::fromLocal8Bit(argv[1]) == "--in-progress")
    return test_game(argv[2], argv[3], argv[4]) ? 0 : 1;
  if (argc == 2)
    return test_game(argv[1]) ? 0 : 1;
  return test_snapshot_paths() && test_large_still_revision() ? 0 : 1;
}
