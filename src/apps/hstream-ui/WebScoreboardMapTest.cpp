#include "hstream/src/libs/media/TestMp4.h"
#include "hstream/src/libs/media/VideoStill.h"
#include "hstream/src/libs/scoreboard/LayoutFrame.h"
#include "hstream/src/libs/scoreboard/LayoutFrameEligibility.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/HuginProject.h"

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <sys/stat.h>
#include <tiffio.h>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QProcess>

#include <fstream>

namespace {
namespace fs = std::filesystem;
using hm::media::test::Check;
using hm::media::test::Ffmpeg;
QString q(const fs::path& path) {
  return QString::fromStdString(path.string());
}

QJsonObject Media(const fs::path& path) {
  struct stat s{};
  Check(stat(path.c_str(), &s) == 0, "Missing test recording");
  const auto ns = [](const timespec& t) { return QString::number(qint64(t.tv_sec) * 1000000000 + t.tv_nsec); };
  return {
      {"path", q(path)},
      {"identity",
       QJsonObject{
           {"dev", QString::number(s.st_dev)},
           {"ino", QString::number(s.st_ino)},
           {"size", QString::number(s.st_size)},
           {"mtime_ns", ns(s.st_mtim)},
           {"ctime_ns", ns(s.st_ctim)}}}};
}

void PositionedTiff(const fs::path& path, int x, int width, int channels) {
  std::unique_ptr<TIFF, decltype(&TIFFClose)> t(TIFFOpen(path.c_str(), "w"), &TIFFClose);
  Check(bool(t), "Cannot write mapping placement");
  TIFFSetField(t.get(), TIFFTAG_IMAGEWIDTH, width);
  TIFFSetField(t.get(), TIFFTAG_IMAGELENGTH, 32);
  TIFFSetField(t.get(), TIFFTAG_SAMPLESPERPIXEL, channels);
  TIFFSetField(t.get(), TIFFTAG_BITSPERSAMPLE, 8);
  TIFFSetField(t.get(), TIFFTAG_PHOTOMETRIC, channels == 1 ? PHOTOMETRIC_MINISBLACK : PHOTOMETRIC_RGB);
  TIFFSetField(t.get(), TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(t.get(), TIFFTAG_XRESOLUTION, 1.f);
  TIFFSetField(t.get(), TIFFTAG_YRESOLUTION, 1.f);
  TIFFSetField(t.get(), TIFFTAG_XPOSITION, float(x));
  TIFFSetField(t.get(), TIFFTAG_YPOSITION, 7.f);
  std::vector<uint8_t> row(width * channels);
  for (int y = 0; y < 32; ++y)
    Check(TIFFWriteScanline(t.get(), row.data(), y) >= 0, "Cannot write placement row");
}

YAML::Node Calibration(const fs::path& game) {
  auto state = game / "_hockeymon";
  fs::create_directories(state);
  for (const char* name : {"hm_project.pto", "autooptimiser_out.pto"})
    std::ofstream(state / name) << name << '\n';
  for (int camera = 0; camera < 2; ++camera) {
    const auto prefix = camera ? "mapping_0001" : "mapping_0000";
    PositionedTiff(state / (std::string(prefix) + ".tif"), 11 + 48 * camera, 64, 1);
    cv::Mat xs(32, 64, CV_16UC1), ys(32, 64, CV_16UC1);
    for (int y = 0; y < 32; ++y)
      for (int x = 0; x < 64; ++x) {
        xs.at<uint16_t>(y, x) = x + 3;
        ys.at<uint16_t>(y, x) = y + 5;
      }
    Check(
        cv::imwrite((state / (std::string(prefix) + "_x.tif")).string(), xs) &&
            cv::imwrite((state / (std::string(prefix) + "_y.tif")).string(), ys),
        "Cannot write native mapping coordinates");
  }
  cv::Mat seam(32, 112, CV_8UC1, cv::Scalar(0));
  seam.colRange(56, 112).setTo(255);
  Check(cv::imwrite((state / "seam_file.png").string(), seam), "Cannot write seam");
  std::ofstream(state / "stitching_canvas_provenance") << R"(version=26
max-output-width=0
max-canvas-dimension=0
source-canvas-width=112
source-canvas-height=32
canvas-width=112
canvas-height=32
max-output-width-applied=0
max-canvas-dimension-applied=0
mapping-backend=nona
projection=equirectangular
projection-parameters=none
projection-auto-fov=1
projection-horizontal-fov=125
projection-auto-canvas=1
projection-auto-crop=0
camera-configuration=auto
camera-horizontal-fov=125
camera-vertical-fov=70
control-point-matcher=superpoint-lightglue
akaze-calibration-fingerprint=not-applicable
projection-rotation-0=0
projection-rotation-1=0
projection-rotation-2=0
projection-crop-0=0
projection-crop-1=1
projection-crop-2=0
projection-crop-3=1
control-point-resolution=native
calibration-frame-selection=none
calibration-frame-diagnostics=none
input-lens=)" << hm::stitching::SerializeStitchInputLens({})
                                                       << R"(
control-point-filtering=1,1
control-point-selection=quality-coverage
source-0-width=96
source-0-height=48
source-1-width=80
source-1-height=64
)";
  auto lock = hm::stitching::HuginProject::RecoverAndLock(game);
  Check(lock.ok(), lock.status().ToString());
  auto generation = hm::stitching::HuginProject::GenerationId(game, **lock);
  Check(generation.ok(), generation.status().ToString());
  auto output = hm::stitching::stitched_output_generation_id(*generation, 0, 112, 32);
  Check(output.ok(), output.status().ToString());
  YAML::Node cfg = YAML::Load(R"(
game:
  videos: {left: [desktop-left.mp4], right: [desktop-right.mp4]}
  stitching: {frame_offsets: {left: 1, right: 2}}
rink:
  scoreboard: {perspective_polygon: [[40,8],[79,8],[79,23],[40,23]]}
)");
  cfg["rink"]["stitched_output_generation"] = *output;
  return cfg;
}

void Recording(const fs::path& path, const std::string& size, int phase, int fps = 25) {
  const auto scene = "nullsrc=s=" + size + ":r=" + std::to_string(fps) + ":d=0.4,geq=lum='40+mod(2*X+Y+41*N+" +
      std::to_string(phase) + ",150)':cb=128:cr=128";
  Ffmpeg({"-f", "lavfi", "-i", scene, "-c:v", "libx264", "-bf", "0", "-qp", "0", path.string()});
}

void CheckReadiness(
    const fs::path& game,
    YAML::Node cfg,
    YAML::Node settings,
    const fs::path& left,
    const fs::path& right) {
  const auto state = game / "_hockeymon";
  auto videos = cfg["game"]["videos"];
  videos["left"][0] = left.string();
  videos["right"][0] = right.string();
  const auto check = [&] {
    std::ofstream(state / "config.yaml") << cfg;
    return hm::scoreboard::CheckLayoutFrameEligibility(game, settings);
  };
  const auto ready = [&] {
    const auto status = check();
    Check(status.ok(), status.ToString());
  };
  ready();
  const auto corrupt = game / "corrupt.mp4";
  std::ofstream(corrupt) << "Wrong recording header";
  videos["right"][0] = corrupt.string();
  Check(check().message().find("Check the selected game recordings") != std::string::npos, "Invalid header admitted");

  const auto rotated = game / "rotated.mp4";
  videos["right"][0] = rotated.string();
  Ffmpeg({"-display_rotation", "180", "-i", right.string(), "-c", "copy", rotated.string()});
  ready();
  Ffmpeg({"-y", "-display_rotation", "90", "-i", right.string(), "-c", "copy", rotated.string()});
  Check(absl::IsFailedPrecondition(check()), "Rotated recording with different display dimensions admitted");
  const auto wrong_rate = game / "24fps.mp4";
  Ffmpeg({"-f", "lavfi", "-i", "color=size=80x64:rate=24:duration=0.4", "-c:v", "libx264", wrong_rate.string()});
  videos["right"][0] = wrong_rate.string();
  Check(absl::IsInvalidArgument(check()), "Incompatible calibrated camera clocks admitted");

  videos["right"][0] = right.string();
  cfg["game"]["stitching"]["frame_offsets"]["right"] = 10;
  Check(absl::IsOutOfRange(check()), "Synchronization beyond the last frame admitted");
  videos["right"].push_back(left.string());
  Check(absl::IsFailedPrecondition(check()), "Wrong dimensions in the selected second chapter admitted");
  videos["right"][1] = right.string();
  ready();
  settings["camera"]["preview_max_source_pixels"] = 4800;
  Check(absl::IsResourceExhausted(check()), "Selected calibrated recording exceeds source pixel limit");

  // A saved, generation-matched panorama remains usable after its originals have been archived.
  videos["left"][0] = "archived-left.mp4";
  videos["right"][0] = "archived-right.mp4";
  videos["right"][1] = "archived-second.mp4";
  Check(cv::imwrite((state / "s.png").string(), cv::Mat::zeros(32, 112, CV_8UC3)), "Cannot write panorama PNG");
  Check(!check().ok(), "Generic snapshot enabled a game with missing playback sources");
  cfg["rink"]["ice_contours_mask_count"] = 1;
  Check(cv::imwrite((state / "rink_mask_0.png").string(), cv::Mat::ones(32, 112, CV_8UC1)), "Cannot create rink mask");
  ready();
  fs::remove(state / "s.png");
  PositionedTiff(state / "panorama.tif", 11, 112, 3);
  Check(!check().ok(), "An alignment TIFF was treated as the playback start");
  fs::remove(state / "panorama.tif");
  fs::remove(state / "rink_mask_0.png");
}

cv::Mat Run(
    const fs::path& binary,
    const fs::path& root,
    const YAML::Node& cfg,
    QJsonObject groups,
    QJsonArray allowed,
    bool success,
    int64_t playback_start_ns = 0) {
  auto state = root / "game/_hockeymon";
  std::ofstream(state / "config.yaml") << cfg;
  const auto png = root / "scoreboard-layout-frame.png";
  fs::remove(png);
  fs::remove(root / "operation-data.json");
  fs::remove(root / "operation-result.json");
  QJsonObject req{
      {"schema", 1},
      {"run_id", "mapped-frame"},
      {"operation", "scoreboard-layout-frame"},
      {"root", q(root)},
      {"game_dir", "game"},
      {"payload",
       QJsonObject{
           {"flip_horizontal", false},
           {"flip_vertical", false},
           {"playback_start_ns", QString::number(playback_start_ns)}}},
      {"authorized_media", allowed},
      {"runtime", QJsonObject{{"program_media", groups}}}};
  QFile file(q(root / "request.json"));
  Check(file.open(QIODevice::WriteOnly | QIODevice::Truncate), "Cannot create web request");
  file.write(QJsonDocument(req).toJson());
  file.close();
  QProcess job;
  job.start(q(binary), {"--request", q(root / "request.json")});
  Check(job.waitForFinished(30000), "Native layout job did not complete");
  const auto errors = job.readAllStandardError().toStdString();
  Check(
      job.exitStatus() == QProcess::NormalExit && (job.exitCode() == 0) == success,
      "Unexpected native result: " + errors);
  Check(
      fs::exists(png) == success && !fs::exists(state / "s.png") && !fs::exists(state / "panorama.tif"),
      "Incorrect publication");
  return success ? cv::imread(png.string()) : cv::Mat{};
}

void CheckViews(
    const cv::Mat& board,
    const fs::path& left,
    const fs::path& right,
    int left_frame,
    int right_frame,
    int64_t right_period_ns = 40000000) {
  Check(board.size() == cv::Size(40, 16), "Incorrect perspective crop dimensions");
  for (int camera = 0; camera < 2; ++camera) {
    const auto s = hm::media::ReadVideoStill(
        (camera ? right : left).string(),
        false,
        camera ? right_period_ns * right_frame : 40000000LL * left_frame,
        256,
        10000,
        1000000000,
        {});
    Check(s.ok(), s.status().ToString());
    // Use the parts of the board only this camera can see, independently of seam blending.
    const int begin = camera ? 24 : 0, end = camera ? 40 : 8;
    for (int y = 0; y < 16; ++y)
      for (int x = begin; x < end; ++x) {
        const int u = 40 + x - (camera ? 48 : 0) + 3, v = 8 + y + 5;
        const uint8_t expected = s->rgba[(v * s->width + u) * 4];
        const cv::Vec3b value = board.at<cv::Vec3b>(y, x);
        for (int c = 0; c < 3; ++c)
          Check(
              std::abs(int(value[c]) - expected) <= 2,
              "Mapped board differs from the synchronized original camera at " + std::to_string(x) + "," +
                  std::to_string(y) + " expected " + std::to_string(expected) + " got " + std::to_string(value[c]));
      }
  }
}
} // namespace

int main(int argc, char** argv) {
  try {
    Check(argc == 2 || argc == 3, "Expected a baseline and an optional web job");
    const auto baseline = fs::absolute(argv[1]);
    qputenv("HM_CONFIG_ROOT", q(baseline.parent_path()).toUtf8());
    hm::media::test::Directory temp;
    const auto root = temp.path / "run";
    const auto game = root / "game";
    const auto left = temp.path / "upload-a.mp4", right = temp.path / "upload-b.mp4";
    auto cfg = Calibration(game);
    Recording(left, "96x48", 0);
    Recording(right, "80x64", 23);
    hm::scoreboard::LayoutFrameProgramInputs inputs;
    inputs.sources = {{"left", {left.string()}}, {"right", {right.string()}}};
    auto settings = YAML::LoadFile(baseline.string())["rink"]["scoreboard"];
    CheckReadiness(game, YAML::Clone(cfg), YAML::Clone(settings), left, right);
    auto read = [&](int64_t start = 0) {
      std::ofstream(game / "_hockeymon/config.yaml") << cfg;
      return hm::scoreboard::ReadLayoutFrame(game, settings, 0, {}, &inputs, start);
    };
    const auto lp = Media(left), rp = Media(right);
    QJsonObject groups{{"left", QJsonArray{lp}}, {"right", QJsonArray{rp}}};
    const QJsonArray admitted{q(left), q(right)};
    // The shared reader runs on both backends. Where the web adapter is built,
    // check that its descriptor pins reproduce the same frame for both offsets.
    auto verify = [&](int lf, int rf, int64_t start = 0) {
      auto frame = read(start);
      Check(frame.ok(), frame.status().ToString());
      cv::Mat bgr;
      cv::cvtColor(cv::Mat(frame->height, frame->width, CV_8UC4, frame->rgba.data()), bgr, cv::COLOR_RGBA2BGR);
      CheckViews(bgr, left, right, lf, rf);
      if (argc == 3) {
        const auto published = Run(fs::absolute(argv[2]), root, cfg, groups, admitted, true, start);
        Check(cv::norm(published, bgr, cv::NORM_INF) == 0, "Native web adapter published different board pixels");
      }
    };
    verify(1, 2);
    verify(4, 5, 100000000);
    Check(!read(500000000).ok(), "Playback start outside both recordings was accepted");
    // Mixed-rate playback consumes one slow frame and two fast frames per pair.
    const auto fast = temp.path / "50fps.mp4";
    Recording(fast, "80x64", 8, 50);
    const auto original = inputs.sources["right"];
    inputs.sources["right"] = {fast.string()};
    auto mixed = read(100000000);
    Check(mixed.ok(), mixed.status().ToString());
    cv::Mat pixels;
    cv::cvtColor(cv::Mat(mixed->height, mixed->width, CV_8UC4, mixed->rgba.data()), pixels, cv::COLOR_RGBA2BGR);
    CheckViews(pixels, left, fast, 4, 8, 20000000);
    inputs.sources["right"] = original;
    // A start on the next chapter advances both cameras past the first ten frames.
    for (const auto* role : {"left", "right"})
      cfg["game"]["videos"][role].push_back(cfg["game"]["videos"][role][0].as<std::string>());
    inputs.sources["left"].push_back(left.string());
    inputs.sources["right"].push_back(right.string());
    auto chapter = read(400000000);
    Check(chapter.ok(), chapter.status().ToString());
    cv::cvtColor(cv::Mat(chapter->height, chapter->width, CV_8UC4, chapter->rgba.data()), pixels, cv::COLOR_RGBA2BGR);
    CheckViews(pixels, left, right, 1, 2);
    for (const auto* role : {"left", "right"}) {
      cfg["game"]["videos"][role].remove(1);
      inputs.sources[role].pop_back();
    }
    cfg["game"]["stitching"]["frame_offsets"]["left"] = 0.4;
    cfg["game"]["stitching"]["frame_offsets"]["right"] = 0.0;
    verify(1, 1);
    // Replace one recording after both headers have been opened. Matching
    // geometry and even byte-for-byte matching contents must not hide a change.
    const auto name = temp.path / "replaceable.mp4", replacement = temp.path / "replacement.mp4";
    fs::copy_file(left, name);
    fs::copy_file(left, replacement);
    auto replacing = inputs;
    replacing.sources["left"] = {name.string()};
    bool changed = false;
    const auto frame = hm::scoreboard::ReadLayoutFrame(
        game,
        settings,
        0,
        [&] {
          if (!changed) {
            bool have_left = false, have_right = false;
            for (const auto& entry : fs::directory_iterator("/proc/self/fd")) {
              std::error_code ec;
              const auto target = fs::read_symlink(entry.path(), ec);
              have_left |= target == name;
              have_right |= target == right;
            }
            if (have_left && have_right) {
              fs::rename(replacement, name);
              changed = true;
            }
          }
          return false;
        },
        &replacing);
    Check(changed && absl::IsAborted(frame.status()), "Paired layout capture accepted a replaced recording");
    std::swap(inputs.sources["left"], inputs.sources["right"]);
    Check(!read().ok(), "Swapped source geometries admitted");
    std::swap(inputs.sources["left"], inputs.sources["right"]);
    inputs.sources["right"].clear();
    Check(!read().ok(), "Missing source admitted");
    if (argc != 3)
      return 0;
    const auto binary = fs::absolute(argv[2]);
    auto swapped = groups;
    swapped["left"] = QJsonArray{rp};
    swapped["right"] = QJsonArray{lp};
    Run(binary, root, cfg, swapped, admitted, false);
    Run(binary, root, cfg, groups, QJsonArray{q(left)}, false);
    auto absent = YAML::Clone(cfg);
    absent["game"]["videos"]["right"].push_back("unavailable-second-chapter.mp4");
    Run(binary, root, absent, groups, admitted, false);
    fs::remove(right);
    Run(binary, root, cfg, groups, admitted, false);
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
