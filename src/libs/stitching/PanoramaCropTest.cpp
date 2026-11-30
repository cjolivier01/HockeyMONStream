#include "hstream/src/libs/stitching/PanoramaCrop.h"

#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <unistd.h>

#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/MappingCanvasPlacement.h"

namespace rink = hm::stitching;
namespace fs = std::filesystem;

namespace {
bool expect(bool result, const char* message) {
  if (!result)
    std::cerr << message << '\n';
  return result;
}

bool check_materialized_panorama() {
  for (const char* program : {"pano_modify", "nona", "enblend"}) {
    if (!rink::HuginProject::ResolveExecutable("", program).ok()) {
      std::cout << "Skipping materialization test without " << program << '\n';
      return true;
    }
  }
  const fs::path root = fs::temp_directory_path() / ("hstream-panorama-crop-test-" + std::to_string(getpid()));
  fs::create_directories(root);
  struct Cleanup {
    fs::path path;
    ~Cleanup() {
      fs::remove_all(path);
    }
  } cleanup{root};
  const fs::path pto_gen = root / "pto_gen";
  std::ofstream(pto_gen) << R"(#!/bin/sh
cat > hm_project.pto <<'PTO'
p f2 w1600 h800 v150 E0 R0 n"TIFF_m c:NONE r:CROP"
m i0
i w300 h200 f0 v75 a0 b0 c0 d0 e0 p0 r0 y-35 n"left.png"
i w300 h200 f0 v75 a0 b0 c0 d0 e0 p0 r0 y35 n"right.png"
# control points
PTO
)";
  fs::permissions(pto_gen, fs::perms::owner_exec, fs::perm_options::add);
  const auto optimizer = root / "autooptimiser";
  std::ofstream(optimizer)
      << "#!/bin/sh\ncp hm_project.pto autooptimiser_out.pto\n"
         "printf '%s\\n' 'Average (rms) distance between Controlpoints' 'after 1 iteration(s): 1 units'\n";
  fs::permissions(optimizer, fs::perms::owner_exec, fs::perm_options::add);
  setenv("HM_PTO_GEN", pto_gen.c_str(), 1);
  setenv("HM_AUTOOPTIMISER", optimizer.c_str(), 1);

  cv::Mat left(200, 300, CV_8UC3, cv::Scalar(0, 0, 175));
  cv::Mat right(200, 300, CV_8UC3, cv::Scalar(175, 0, 0));
  if (!cv::imwrite((root / "left.png").string(), left) || !cv::imwrite((root / "right.png").string(), right))
    return false;
  std::vector<rink::FeatureMatch> matches;
  for (int y = 20; y < 160; y += 30)
    for (int x = 120; x < 230; x += 25)
      matches.push_back({{float(x), float(y)}, {float(x - 100), float(y)}, 1.0f});

  bool ok = true;
  for (int camera : {0, 1, 2}) {
    const auto game = root / ("crop-" + std::to_string(camera));
    fs::create_directory(game);
    rink::HuginProject::Options options;
    options.horizontal_fov = 75;
    options.projection = rink::StitchProjection::kEquirectangular;
    options.projection_framing.auto_fov = false;
    options.projection_framing.horizontal_fov = 150;
    options.projection_framing.auto_canvas = false;
    options.projection_framing.auto_crop = true;
    options.analyze_crop = [camera](const fs::path&, const cv::Mat& preview) {
      rink::PanoramaCropContent content;
      const std::array<cv::Rect2d, 3> detections{
          cv::Rect2d(210, 140, 20, 20), cv::Rect2d(1340, 330, 20, 20), cv::Rect2d(665, 390, 20, 20)};
      content.scoreboard = detections[camera];
      if (camera == 0) {
        content.ice = cv::Mat::zeros(preview.size(), CV_8U);
        content.ice(cv::Rect(220, 150, 10, 10)).setTo(255);
        content.reviewed_ice = true;
      }
      return content;
    };
    const auto result = rink::HuginProject::Configure(game, root / "left.png", root / "right.png", matches, options);
    if (!result.ok()) {
      std::cerr << result << '\n';
      return false;
    }
    const auto placement = rink::read_mapping_canvas_placement_locked(game);
    ok &= expect(
        placement.ok() && placement->width == 220 && placement->height == 220,
        "The runtime canvas must include the exact padding around a detection");
    const auto state = hm::game_storage::StateDirectory(game);
    const auto panorama = cv::imread((state / "panorama.tif").string(), cv::IMREAD_UNCHANGED);
    ok &= expect(
        panorama.size() == cv::Size(220, 220), "The saved panorama must cover the same crop and padding as playback");
    if (camera == 0) {
      ok &= expect(
          panorama.size() == cv::Size(220, 220) && panorama.type() == CV_8UC4 &&
              panorama.at<cv::Vec4b>(0, 100)[3] == 0 && panorama.at<cv::Vec4b>(110, 110)[2] > 0,
          "The edge crop must retain the black margin and camera pixel position");
    }
    const auto seam = cv::imread((state / "seam_file.png").string(), cv::IMREAD_GRAYSCALE);
    if (camera < 2) {
      ok &= expect(
          !seam.empty() && seam.at<unsigned char>(0, 0) == (camera == 0 ? 0 : 255),
          "A single-camera panorama must select the contributing camera");
    } else {
      const auto right_edge = cv::imread((state / "mapping_0001_x.tif").string(), cv::IMREAD_UNCHANGED);
      ok &= expect(
          right_edge.type() == CV_16UC1 && right_edge.cols > 1 && right_edge.cols < 32 &&
              cv::countNonZero(right_edge != 65535) > 0 && !seam.empty(),
          "A narrow redundant camera contribution must survive materialization with a usable seam");
    }
    ok &= expect(
        fs::exists(state / rink::kPanoramaCropMaskArtifact) == (camera == 0),
        "Reviewed ice must be committed with its exact maps");
  }
  for (bool detect_to_edges : {false, true}) {
    const auto game = root / (detect_to_edges ? "full-detection" : "full-fallback");
    fs::create_directory(game);
    rink::HuginProject::Options options;
    options.horizontal_fov = 75;
    options.projection = rink::StitchProjection::kEquirectangular;
    options.projection_framing = {false, 150, false, true};
    options.analyze_crop = [detect_to_edges](const fs::path&, const cv::Mat& preview) {
      rink::PanoramaCropContent content;
      if (detect_to_edges)
        content.ice = cv::Mat(preview.size(), CV_8UC1, cv::Scalar(255));
      return content;
    };
    const auto result = rink::HuginProject::Configure(game, root / "left.png", root / "right.png", matches, options);
    if (!result.ok()) {
      std::cerr << result << '\n';
      return false;
    }
    const auto placement = rink::read_mapping_canvas_placement_locked(game);
    ok &= expect(
        placement.ok() && placement->width == 1600 && placement->height == 800,
        "Auto full coverage must retain the uncropped PTO canvas, including black edges");
  }
  unsetenv("HM_PTO_GEN");
  unsetenv("HM_AUTOOPTIMISER");
  return ok;
}
} // namespace

int main() {
  bool ok = true;
  const cv::Size preview(1000, 500), canvas(4000, 2000);
  rink::PanoramaCropContent content;
  ok &= expect(
      rink::PanoramaCropBounds(content, preview, canvas) == std::array<int, 4>{0, 4000, 0, 2000},
      "No detections must keep the full panorama");
  content.scoreboard = cv::Rect2d(5, 20, 20, 30);
  ok &= expect(
      rink::PanoramaCropBounds(content, preview, canvas) == std::array<int, 4>{0, 200, 0, 300},
      "Scoreboard only: expand outwards by 100 canvas pixels and clamp");
  content.ice = cv::Mat::zeros(preview, CV_8U);
  content.ice(cv::Rect(200, 200, 500, 150)).setTo(255);
  content.ice.at<unsigned char>(399, 900) = 255;
  ok &= expect(
      rink::PanoramaCropBounds(content, preview, canvas) == std::array<int, 4>{0, 3704, 0, 1700},
      "The union must contain even disjoint painted ice pixels");
  content.scoreboard.reset();
  ok &= expect(
      rink::PanoramaCropBounds(content, preview, canvas) == std::array<int, 4>{700, 3704, 700, 1700},
      "Ice only must determine the complete crop with margin");
  const cv::Size small(320, 240);
  rink::PanoramaCropEvidence evidence;
  evidence.ice = cv::Mat::zeros(small, CV_8UC1);
  evidence.coverage = evidence.ice.clone();
  evidence.brush_edits = evidence.ice.clone();
  evidence.scoreboard = cv::Rect2d(70, 70, 20, 20);
  evidence.coverage(cv::Rect(50, 50, 120, 120)).setTo(255);
  evidence.ice.at<uint8_t>(70, 80) = 255;
  evidence.brush_edits.at<uint8_t>(70, 80) = 1;
  evidence.brush_edits.at<uint8_t>(60, 290) = 2;
  const auto reviewed = rink::DetectPanoramaCropContent(cv::Mat::zeros(small, CV_8UC3), evidence, {}, true);
  ok &= expect(
      reviewed.ok() && reviewed->ice.at<uint8_t>(70, 80) == 255 && reviewed->ice.at<uint8_t>(60, 290) == 255,
      "Older brush edits apply outside the latest reviewed coverage and yield to newer paint inside it");
  return ok && check_materialized_panorama() ? 0 : 1;
}
