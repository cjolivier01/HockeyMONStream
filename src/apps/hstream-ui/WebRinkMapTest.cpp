#include <signal.h>
#include <tiffio.h>
#include <QtCore/QElapsedTimer>
#include <QtCore/QProcess>
#include <QtCore/QTemporaryDir>
#include <QtGui/QGuiApplication>
#include <QtGui/QImage>
#include <fstream>
#include <iostream>
#include <sstream>
#include "hstream/src/libs/stitching/RinkMap.h"
#include "src/apps/hstream-ui/RinkMapBackend.h"
#include "src/apps/hstream-ui/WebJobSpec.h"

namespace fs = std::filesystem;
namespace {
void require(bool value, const char* message) {
  if (!value)
    throw std::runtime_error(message);
}
void placement(const fs::path& path, float left) {
  fs::create_directories(path.parent_path());
  TIFF* file = TIFFOpen(path.c_str(), "w");
  require(file, "Cannot create TIFF fixture");
  TIFFSetField(file, TIFFTAG_IMAGEWIDTH, 900);
  TIFFSetField(file, TIFFTAG_IMAGELENGTH, 1200);
  TIFFSetField(file, TIFFTAG_SAMPLESPERPIXEL, 1);
  TIFFSetField(file, TIFFTAG_BITSPERSAMPLE, 8);
  TIFFSetField(file, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(file, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_MINISBLACK);
  TIFFSetField(file, TIFFTAG_COMPRESSION, COMPRESSION_LZW);
  TIFFSetField(file, TIFFTAG_XRESOLUTION, 1.0);
  TIFFSetField(file, TIFFTAG_YRESOLUTION, 1.0);
  TIFFSetField(file, TIFFTAG_XPOSITION, left);
  TIFFSetField(file, TIFFTAG_YPOSITION, 300.0);
  std::vector<unsigned char> row(900);
  for (uint32_t y = 0; y < 1200; ++y)
    require(TIFFWriteScanline(file, row.data(), y, 0) >= 0, "Cannot write TIFF fixture");
  TIFFClose(file);
}
QJsonObject invoke(
    const QString& binary,
    const fs::path& root,
    const char* operation,
    const QJsonObject& payload,
    bool success = true) {
  fs::remove(root / "operation-result.json");
  hm::web::WriteObject(
      root / "operation-request.json",
      {{"schema", 1},
       {"run_id", "rink-map-contract"},
       {"operation", operation},
       {"root", QString::fromStdString(root.string())},
       {"game_dir", "game"},
       {"payload", payload}});
  QProcess process;
  process.start(binary, {"--request", QString::fromStdString((root / "operation-request.json").string())});
  require(process.waitForFinished(30000), "Rink adapter timed out");
  if ((process.exitCode() == 0) != success) {
    std::cerr << process.readAllStandardError().constData();
    throw std::runtime_error("Unexpected rink-map adapter outcome");
  }
  return hm::web::ReadObject(root / "operation-result.json").value("result").toObject();
}
} // namespace

int main(int argc, char** argv) {
  QGuiApplication app(argc, argv);
  try {
    require(argc == 2, "Pass native adapter binary");
    QTemporaryDir temporary;
    const fs::path root(temporary.path().toStdString()), game = root / "game";
    fs::create_directories(game / "_hockeymon");
    QImage image(3600, 1800, QImage::Format_RGB32);
    image.fill(Qt::gray);
    for (const char* name : {"left.png", "right.png"})
      require(image.save(QString::fromStdString((game / "_hockeymon" / name).string())), "Cannot save image");
    const std::string pto =
        "p f2 w3600 h1800 v360 n\"PNG\"\n"
        "i w3600 h1800 f4 v360 y0 p0 r0 n\"left.png\"\n"
        "i w3600 h1800 f4 v360 y0 p0 r0 n\"right.png\"\n";
    for (const char* name : {"autooptimiser_out.pto", "hm_project.pto"})
      std::ofstream(game / "_hockeymon" / name) << pto;
    for (const char* name : {"mapping_0000.tif", "mapping_0000_x.tif", "mapping_0000_y.tif"})
      placement(game / "_hockeymon" / name, 900);
    for (const char* name : {"mapping_0001.tif", "mapping_0001_x.tif", "mapping_0001_y.tif"})
      placement(game / "_hockeymon" / name, 1800);
    std::ofstream(game / "_hockeymon/seam_file.png") << "fixture";
    std::ofstream(game / "_hockeymon/config.yaml")
        << "hstream_ui:\n  stitching_calibration:\n    status: complete\n"
           "stitching:\n  projection_framing:\n    rotation_degrees: [0, 0, 0]\n";
    std::ofstream(game / "_hockeymon/stitching_canvas_provenance")
        << "version=3\nmax-output-width=1800\nmax-canvas-dimension=0\nsource-canvas-width=7200\nsource-canvas-height=3600\n"
           "canvas-width=1800\ncanvas-height=1200\nmax-output-width-applied=1\nmax-canvas-dimension-applied=0\n"
           "mapping-backend=nona\nprojection=equirectangular\n";
    std::ofstream(game / "_hockeymon/config.yaml") << "hstream_ui:\n  stitching_calibration:\n    status: complete\n"
                                                      "stitching:\n  projection_framing:\n    auto_crop: false\n";
    const auto unlevelled = CheckRinkMapSetup(QString::fromStdString(game.string()));
    require(
        unlevelled.code() == absl::StatusCode::kFailedPrecondition &&
            std::string(unlevelled.message()).find("Level the rink first") != std::string::npos,
        "Missing saved rotation must explain the leveling prerequisite, not throw a YAML error");
    std::ofstream(game / "_hockeymon/config.yaml")
        << "hstream_ui:\n  stitching_calibration:\n    status: complete\n"
           "stitching:\n  projection_framing:\n    rotation_degrees: [0, 0, 0]\n";
    const auto missing = invoke(argv[1], root, "rink-map-check", {});
    require(!missing.value("ready").toBool(true), "Missing map must not be ready");
    const auto receipt = hm::web::ReadObject(root / "operation-result.json");
    require(receipt.value("artifacts").toArray().size() == 1, "Readiness must publish metadata only");
    invoke(argv[1], root, "rink-map-check", {{"ready", true}}, false);
    const auto opened = invoke(argv[1], root, "rink-map-read", {});
    require(opened.value("fit").toObject().value("state") == "partial", "Empty map must stay partial");
    auto document = opened.value("document").toObject();
    require(
        document.value("dimensions_m").toArray()[3].toDouble() == 3.3528,
        "Rink defaults must preserve baseline precision");
    QJsonArray observations;
    const auto dims = document.value("dimensions_m").toArray();
    const hm::stitching::RinkLayout layout{
        dims[0].toDouble(), dims[1].toDouble(), dims[2].toDouble(), dims[3].toDouble(), dims[4].toDouble()};
    for (const char* feature : {"goal-left-near", "goal-left-far", "goal-right-near", "goal-right-far"}) {
      const auto point = hm::stitching::RinkFeaturePoint(layout, feature);
      require(point.ok(), "Expected shared rink feature");
      cv::Vec3d ray(point->x - 3, point->y + 19, -7);
      ray /= cv::norm(ray);
      constexpr double pi = 3.14159265358979323846;
      observations.append(
          QJsonObject{
              {"feature", feature},
              {"label", feature},
              {"camera", 0},
              {"line", false},
              {"arc", false},
              {"automatic", false},
              {"enabled", true},
              {"confidence", 1},
              {"mask_revision", ""},
              {"pixels",
               QJsonArray{QJsonArray{
                   1799.5 - std::atan2(ray[1], ray[0]) * 1800 / pi, 899.5 - std::asin(ray[2]) * 1800 / pi}}}});
    }
    document.insert("observations", observations);
    const QJsonObject draft{{"snapshot", opened.value("snapshot")}, {"document", document}};
    const auto fitted = invoke(argv[1], root, "rink-map-update", draft);
    require(
        fitted.value("fit").toObject().value("state") == "ready",
        "Four exact corners must fit through actual pano_trafo");
    require(!fs::exists(game / "_hockeymon/rink-map.yaml"), "Updating must not save a draft");
    const auto saved = invoke(argv[1], root, "rink-map-save", draft);
    require(
        saved.value("saved").toBool() && fs::exists(game / "_hockeymon/rink-map.yaml"),
        "Save must publish reviewed native observations");
    invoke(argv[1], root, "rink-map-save", draft, false);
    const auto check = invoke(argv[1], root, "rink-map-check", {});
    auto reopened = invoke(argv[1], root, "rink-map-read", {});
    require(check.value("ready") == reopened.value("playback_verified"), "Readiness must share playback validation");
    require(
        reopened.value("document").toObject().value("observations").toArray().size() == 4,
        "Read must retain exact saved marks");
    {
      // A job that prepares the missing ice mask, stopped. Whoever supervises the job signals the
      // job alone: the mask run is the job's own child in a group of its own, and what that run is
      // sent is the job's to choose (RinkMaskPreparer, hm::run_command). A stand-in for hstream-cli
      // writes down how it was started and each signal it is sent. It has claimed the game, which
      // it notes in a file, and gives the claim back only where it ends an interrupt in order: a
      // termination ends it with its claim, as it ends NVIDIA's runner.
      // Nothing here waits on a pace. The stand-in has its handlers before it notes its claim, the
      // job is terminated only once that note is there, each note is renamed into place whole, and
      // the notes are read after the job has ended, which is after its run has. The two minutes
      // below are bounds a run that passes does not come near. The one time of the product's that
      // counts is the baseline's for an interrupt, thirty seconds, in which the stand-in, which
      // sleeps a fiftieth of a second a turn, has to take one interrupt and leave.
      QTemporaryDir stand_in;
      require(stand_in.isValid(), "Cannot create the stand-in's directory");
      const fs::path here(stand_in.path().toStdString());
      const fs::path runner = here / "hstream-cli";
      std::ofstream(runner)
          << "#!/usr/bin/env python3\n"
             "import os, signal, sys, time\n"
             "here = os.path.dirname(os.path.abspath(sys.argv[0]))\n"
             "def note(name, text):\n"
             "    with open(os.path.join(here, name + '.part'), 'w') as out:\n"
             "        out.write(text)\n"
             "    os.rename(os.path.join(here, name + '.part'), os.path.join(here, name))\n"
             "at_start = 'ignored' if signal.getsignal(signal.SIGINT) == signal.SIG_IGN else 'default'\n"
             "note('process', '%d %d %d %s\\n' % (os.getpid(), os.getpgrp(), os.getppid(), at_start))\n"
             "signals = []\n"
             "def interrupted(number, frame):\n"
             "    signals.append('interrupt')\n"
             "def terminated(number, frame):\n"
             "    signals.append('termination')\n"
             "    note('signals', ''.join(name + '\\n' for name in signals))\n"
             "    os._exit(143)\n"
             "signal.signal(signal.SIGINT, interrupted)\n"
             "signal.signal(signal.SIGTERM, terminated)\n"
             "note('claimed', 'claimed\\n')\n"
             "while not signals:\n"
             "    time.sleep(0.02)\n"
             "os.remove(os.path.join(here, 'claimed'))\n"
             "note('signals', ''.join(name + '\\n' for name in signals))\n"
             "sys.exit(130)\n";
      fs::permissions(runner, fs::perms::owner_all);
      const auto noted = [&](const char* name) {
        std::ifstream file(here / name);
        return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
      };
      fs::remove(root / "operation-result.json");
      hm::web::WriteObject(
          root / "operation-request.json",
          {{"schema", 1},
           {"run_id", "rink-map-contract"},
           {"operation", "rink-map-update"},
           {"root", QString::fromStdString(root.string())},
           {"game_dir", "game"},
           {"payload",
            QJsonObject{
                {"snapshot", reopened.value("snapshot")},
                {"document", reopened.value("document")},
                {"use_mask", true}}},
           {"runtime",
            QJsonObject{
                {"cli", QString::fromStdString(runner.string())},
                {"root", stand_in.path()},
                {"config", stand_in.filePath("ds_hockey_app_config.yaml")}}}});
      QProcess job;
      job.start(argv[1], {"--request", QString::fromStdString((root / "operation-request.json").string())});
      require(job.waitForStarted(120000), "The job that prepares the mask must start");
      const auto job_process = job.processId();
      QElapsedTimer waited;
      waited.start();
      while (!fs::exists(here / "claimed"))
        if (job.waitForFinished(10) || job.state() == QProcess::NotRunning || waited.elapsed() > 120000) {
          std::cerr << job.readAllStandardError().constData();
          throw std::runtime_error("A job that prepares the missing mask must start its mask run");
        }
      // The job alone, as its supervisor signals its direct child.
      require(::kill(static_cast<pid_t>(job_process), SIGTERM) == 0, "Cannot terminate the job");
      require(job.waitForFinished(120000), "A terminated job must end by itself");
      const std::string sent = noted("signals");
      long long process = 0, group = 0, parent = 0;
      std::string at_start;
      std::istringstream(noted("process")) >> process >> group >> parent >> at_start;
      std::cout << "The terminated job's mask run: its interrupt at the start " << at_start << "; it was sent:";
      for (const char c : sent)
        std::cout << (c == '\n' ? ' ' : c);
      std::cout << "; the job's status " << job.exitCode() << '\n';
      require(
          job.exitStatus() == QProcess::NormalExit && job.exitCode() == 130,
          "A terminated job must end by itself with the status of a cancelled operation");
      require(
          sent.rfind("interrupt\n", 0) == 0,
          "The first signal a terminated job sends its mask run must be the interrupt");
      require(
          sent.find("termination") == std::string::npos,
          "A mask run that ends an interrupt in order must be sent no termination");
      require(
          !fs::exists(here / "claimed"),
          "A mask run that is interrupted must end in order and give back what it claimed");
      require(at_start == "ignored", "A job must start its mask run with the interrupt ignored");
      require(
          process > 0 && group == process && parent == job_process,
          "The mask run must be the job's own child and lead a group of its own");
      const auto answer = hm::web::ReadObject(root / "operation-result.json");
      require(
          answer.value("state").toString() == "cancelled" && !answer.value("runner_succeeded").toBool(true) &&
              answer.value("error").toString().contains("Rink mask preparation stopped") &&
              answer.value("artifacts").toArray().isEmpty(),
          "A terminated job must answer as a cancelled operation does");
    }
    auto wrong = reopened.value("document").toObject();
    wrong.insert("rays", QJsonArray{});
    invoke(argv[1], root, "rink-map-update", {{"snapshot", reopened.value("snapshot")}, {"document", wrong}}, false);
    std::ofstream(game / "_hockeymon/autooptimiser_out.pto", std::ios::app) << "# changed\n";
    invoke(
        argv[1],
        root,
        "rink-map-save",
        {{"snapshot", reopened.value("snapshot")}, {"document", reopened.value("document")}},
        false);
    require(
        !invoke(argv[1], root, "rink-map-check", {}).value("ready").toBool(true),
        "Changed calibration must invalidate readiness");
    std::cout << "Web rink map real-Hugin tests passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
