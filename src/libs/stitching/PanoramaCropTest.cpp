#include "hstream/src/libs/stitching/PanoramaCrop.h"

#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <tiffio.h>
#include <unistd.h>

#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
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

bool seam_preserves_exclusive_pixels(
    const fs::path& state,
    const rink::MappingCanvasPlacement& placement,
    const cv::Mat& seam) {
  if (seam.size() != cv::Size(placement.width, placement.height))
    return false;
  std::array<cv::Mat, 2> mapped;
  for (size_t i = 0; i < mapped.size(); ++i) {
    const std::string prefix = "mapping_000" + std::to_string(i);
    auto* tiff = TIFFOpen((state / (prefix + ".tif")).c_str(), "r");
    if (!tiff)
      return false;
    float x = 0, y = 0, x_resolution = 1, y_resolution = 1;
    TIFFGetField(tiff, TIFFTAG_XPOSITION, &x);
    TIFFGetField(tiff, TIFFTAG_YPOSITION, &y);
    TIFFGetField(tiff, TIFFTAG_XRESOLUTION, &x_resolution);
    TIFFGetField(tiff, TIFFTAG_YRESOLUTION, &y_resolution);
    TIFFClose(tiff);
    const auto coordinates = cv::imread((state / (prefix + "_x.tif")).string(), cv::IMREAD_UNCHANGED);
    const cv::Rect area(
        cv::Point(cvRound(x * x_resolution - placement.left), cvRound(y * y_resolution - placement.top)),
        coordinates.size());
    if (coordinates.type() != CV_16UC1 || (area & cv::Rect(cv::Point(), seam.size())) != area)
      return false;
    mapped[i] = cv::Mat::zeros(seam.size(), CV_8UC1);
    cv::compare(coordinates, 65535, mapped[i](area), cv::CMP_NE);
  }
  const int missed_left = cv::countNonZero((mapped[0] & ~mapped[1]) & (seam != 0));
  const int missed_right = cv::countNonZero((mapped[1] & ~mapped[0]) & (seam != 255));
  if (missed_left || missed_right)
    std::cerr << "Cropped seam lost " << missed_left << " left and " << missed_right << " right pixels\n";
  return missed_left == 0 && missed_right == 0;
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
  // The stable load snapshot below goes to local scratch: keep it in this test's directory.
  setenv("HSTREAM_RUNTIME_CACHE_DIR", root.c_str(), 1);
  const fs::path pto_gen = root / "pto_gen";
  std::ofstream(pto_gen) << R"(#!/bin/sh
cat > hm_project.pto <<PTO
p f2 w1600 h800 v150 E0 R0 n"TIFF_m c:NONE r:CROP"
m i0
i w300 h200 f0 v75 a0 b0 c0 d0 e0 p0 r0 y-35 n"left.png"
i w300 h200 f0 v75 a0 b0 c0 d0 e0 p0 r${HM_TEST_PANORAMA_RIGHT_ROLL:-0} y35 n"right.png"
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
  const std::array<cv::Rect2d, 8> detections{
      cv::Rect2d(210, 140, 20, 20), // Left camera with black padding and painted ice.
      cv::Rect2d(1340, 330, 20, 20), // Right camera with all ice erased.
      cv::Rect2d(665, 390, 20, 120), // Both maps exist, with only a narrow strip on the right.
      cv::Rect2d(690, 640, 5, 105), // NONA writes an entirely unmapped right TIFF.
      cv::Rect2d(680, 220, 20, 120), // The right TIFF rectangle overlaps left-only pixels.
      cv::Rect2d(740, 400, 25, 105), // TIFF placement rationals round in opposite directions.
      cv::Rect2d(680, 220, 20, 120), // Diagnostic fallback when Enblend fails.
      cv::Rect2d(665, 390, 20, 120)}; // Enblend succeeds with a malformed seam artifact.
  const auto failed_enblend = root / "failed_enblend";
  std::ofstream(failed_enblend) << "#!/bin/sh\nexit 1\n";
  fs::permissions(failed_enblend, fs::perms::owner_exec, fs::perm_options::add);
  const auto malformed_enblend = root / "malformed_enblend";
  std::ofstream(malformed_enblend) << "#!/bin/sh\nenblend \"$@\" || exit $?\nprintf 'bad mask' > seam_file.tif\n";
  fs::permissions(malformed_enblend, fs::perms::owner_exec, fs::perm_options::add);
  for (size_t scenario = 0; scenario < detections.size(); ++scenario) {
    const auto game = root / ("crop-" + std::to_string(scenario == 6 ? 4 : scenario));
    fs::create_directory(game);
    if (scenario >= 2) {
      // The seam cases need 100 pixels above and on each side on this 1600 x 800
      // canvas to exercise narrow, missing and overlapping camera contributions.
      const auto state = hm::game_storage::StateDirectory(game);
      fs::create_directories(state);
      std::ofstream(state / "config.yaml") << "stitching:\n"
                                              "  auto_crop_horizontal_margin_fraction: 0.0625\n"
                                              "  auto_crop_vertical_margin_fraction: 0.125\n";
    }
    rink::HuginProject::Options options;
    options.horizontal_fov = 75;
    options.projection = rink::StitchProjection::kEquirectangular;
    options.projection_framing.auto_fov = false;
    options.projection_framing.horizontal_fov = 150;
    options.projection_framing.auto_canvas = false;
    options.projection_framing.auto_crop = true;
    options.analyze_crop = [&](const fs::path&, const cv::Mat& preview) {
      rink::PanoramaCropContent content;
      content.scoreboard = detections[scenario];
      if (scenario == 0) {
        content.ice = cv::Mat::zeros(preview.size(), CV_8U);
        content.ice(cv::Rect(220, 150, 10, 10)).setTo(255);
        content.reviewed_ice = true;
      } else if (scenario == 1) {
        content.ice = cv::Mat::zeros(preview.size(), CV_8U);
        content.brush_edits = cv::Mat::zeros(preview.size(), CV_8U);
        content.brush_edits(cv::Rect(220, 150, 10, 10)).setTo(1);
        content.reviewed_ice = true;
      }
      return content;
    };
    if (scenario == 3)
      setenv("HM_TEST_PANORAMA_RIGHT_ROLL", "20", 1);
    if (scenario == 6) {
      ok &= expect(
          fs::exists(hm::game_storage::StateDirectory(game) / "panorama.tif"),
          "The previous generation must have a saved preview before testing diagnostic fallback");
      setenv("HM_ENBLEND", failed_enblend.c_str(), 1);
      setenv("HM_ALLOW_HARD_SEAM_FALLBACK", "1", 1);
    }
    if (scenario == 7)
      setenv("HM_ENBLEND", malformed_enblend.c_str(), 1);
    const auto result = rink::HuginProject::Configure(game, root / "left.png", root / "right.png", matches, options);
    unsetenv("HM_TEST_PANORAMA_RIGHT_ROLL");
    if (scenario == 6) {
      unsetenv("HM_ENBLEND");
      unsetenv("HM_ALLOW_HARD_SEAM_FALLBACK");
    }
    if (scenario == 7) {
      unsetenv("HM_ENBLEND");
      ok &= expect(
          !result.ok() && result.message().find("hard-seam fallback is disabled") != std::string_view::npos &&
              !fs::exists(hm::game_storage::StateDirectory(game) / "seam_file.png"),
          "A malformed Enblend seam must fail without opting into diagnostic fallback");
      continue;
    }
    if (!result.ok()) {
      std::cerr << result << '\n';
      return false;
    }
    const auto placement = rink::read_mapping_canvas_placement_locked(game);
    // In the first scene, ice starts at x=220 while the board starts at x=210.
    // Pad from the board on the left (210 - 160) and above (140 - 80).
    const auto expected_size = scenario < 2
        ? cv::Size(340, 100)
        : cv::Size(detections[scenario].width + 200, detections[scenario].height + 100);
    ok &= expect(
        placement.ok() && cv::Size(placement->width, placement->height) == expected_size,
        "The runtime canvas must include the exact padding around a detection");
    const auto state = hm::game_storage::StateDirectory(game);
    const auto panorama =
        scenario == 6 ? cv::Mat() : cv::imread((state / "panorama.tif").string(), cv::IMREAD_UNCHANGED);
    ok &= expect(
        scenario == 6 ? !fs::exists(state / "panorama.tif") : panorama.size() == expected_size,
        "The saved panorama must match playback when Enblend succeeds");
    if (scenario == 0) {
      ok &= expect(
          placement.ok() && placement->left == 50 && placement->top == 60 && panorama.size() == expected_size &&
              panorama.type() == CV_8UC4 && panorama.at<cv::Vec4b>(0, 160)[3] == 0 &&
              panorama.at<cv::Vec4b>(90, 160)[2] > 0,
          "The edge crop must retain the black margin and camera pixel position");
      setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
      const auto loaded = rink::lock_stitching_artifacts_for_load(game.string());
      unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
      ok &= expect(
          loaded.ok() && loaded->artifact_lock,
          "A reviewed crop must validate and load through the stable filesystem snapshot");
    }
    const auto seam = cv::imread((state / "seam_file.png").string(), cv::IMREAD_GRAYSCALE);
    if (scenario < 2 || scenario == 3) {
      ok &= expect(
          seam.size() == expected_size && cv::countNonZero(seam != (scenario == 1 ? 255 : 0)) == 0,
          "A single-camera panorama must select the contributing camera");
      const auto reusable = rink::check_canvas_constraint_locked(game, 0);
      ok &= expect(
          reusable.ok() && reusable->artifacts_compatible && !reusable->requires_regeneration,
          "The full compatibility check must accept a saved single-camera crop");
    }
    if (scenario == 2) {
      const auto right_edge = cv::imread((state / "mapping_0001_x.tif").string(), cv::IMREAD_UNCHANGED);
      ok &= expect(
          right_edge.type() == CV_16UC1 && right_edge.cols > 1 && right_edge.cols < 32 &&
              cv::countNonZero(right_edge != 65535) > 0 && !seam.empty(),
          "A narrow redundant camera contribution must survive materialization with a usable seam");
    }
    if (scenario == 3) {
      const auto empty = cv::imread((state / "mapping_0001_x.tif").string(), cv::IMREAD_UNCHANGED);
      ok &= expect(
          empty.size() == cv::Size(1, 1) && empty.type() == CV_16UC1 && empty.at<uint16_t>(0, 0) == 65535,
          "An emitted all-unmapped camera must become a single empty map sample");
      fs::remove(state / "seam_file.png");
      setenv("HM_ALLOW_HARD_SEAM_FALLBACK", "1", 1);
      const auto repaired = rink::maybe_create_default_seam_file(game.string(), 0);
      unsetenv("HM_ALLOW_HARD_SEAM_FALLBACK");
      const auto weights = cv::imread((state / "seam_file.png").string(), cv::IMREAD_GRAYSCALE);
      ok &= expect(
          repaired.ok() && weights.size() == expected_size && cv::countNonZero(weights) == 0,
          "Runtime seam repair must choose the only camera with pixels across the entire crop");
      const auto seam_path = state / "seam_file.png";
      std::ofstream(seam_path) << "invalid PNG";
      const auto seam_mode = fs::perms::owner_read | fs::perms::group_read;
      fs::permissions(seam_path, seam_mode);
      setenv("HM_ALLOW_HARD_SEAM_FALLBACK", "1", 1);
      const auto group_repair = rink::maybe_create_default_seam_file(game.string(), 0);
      ok &= expect(
          group_repair.ok() && fs::status(seam_path).permissions() == seam_mode,
          "Runtime seam repair must preserve the saved seam permissions");
      fs::remove(seam_path);
      const auto provenance = state / rink::kStitchCanvasProvenanceArtifact;
      std::ofstream(provenance) << "invalid provenance";
      const auto stale = rink::maybe_create_default_seam_file(game.string(), 0);
      ok &= expect(!stale.ok() && !fs::exists(seam_path), "Seam repair must reject malformed crop provenance");
      fs::remove(provenance);
      fs::create_symlink("missing-provenance", provenance);
      const auto dangling = rink::maybe_create_default_seam_file(game.string(), 0);
      unsetenv("HM_ALLOW_HARD_SEAM_FALLBACK");
      ok &= expect(!dangling.ok() && !fs::exists(seam_path), "Seam repair must reject a dangling provenance symlink");
    }
    if (scenario >= 4) {
      ok &= expect(
          placement.ok() && seam_preserves_exclusive_pixels(state, *placement, seam),
          "The cropped seam must select the only mapped camera at every exclusive pixel");
    }
    ok &= expect(
        fs::exists(state / rink::kPanoramaCropMaskArtifact) == (scenario < 2),
        "Reviewed ice must be committed with its exact maps");
    if (scenario == 1) {
      const auto retained = cv::imread((state / rink::kPanoramaCropMaskArtifact).string(), cv::IMREAD_UNCHANGED);
      ok &= expect(
          !retained.empty() && retained.type() == CV_8UC3 && retained.at<cv::Vec3b>(150, 220) == cv::Vec3b(0, 1, 0),
          "Erasing all reviewed ice still permits and retains a scoreboard-only crop");
    }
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
  const fs::path home = fs::temp_directory_path() / ("hstream-crop-home-" + std::to_string(getpid()));
  fs::create_directories(home / ".config/hstream-ui");
  setenv("HOME", home.c_str(), 1);
  unsetenv("XDG_CONFIG_HOME");
  unsetenv("HSTREAM_USER_CONFIG_SNAPSHOT");
  const auto shipped = rink::LoadPanoramaCropMargins({});
  if (!expect(
          shipped.ok() && shipped->horizontal == 0.1 && shipped->vertical == 0.1,
          "The baseline must supply both Auto Crop margins"))
    return 1;

  const cv::Size preview(1000, 500), canvas(4000, 2000);
  rink::PanoramaCropContent content;
  ok &= expect(
      rink::PanoramaCropBounds(content, preview, canvas, *shipped) == std::array<int, 4>{0, 4000, 0, 2000},
      "No detections must keep the full panorama");
  content.scoreboard = cv::Rect2d(500, 300, 100, 30);
  ok &= expect(
      rink::PanoramaCropBounds(content, {1600, 400}, {4320, 1080}, *shipped) == std::array<int, 4>{918, 2052, 702, 891},
      "An exact lower edge at row 891 must not round up to an extra row");
  content.scoreboard = cv::Rect2d(5, 20, 20, 30);
  ok &= expect(
      rink::PanoramaCropBounds(content, preview, canvas, *shipped) == std::array<int, 4>{0, 500, 0, 200},
      "Scoreboard alone must get headroom and side margins, with no bottom padding");
  content.ice = cv::Mat::zeros(preview, CV_8U);
  content.ice(cv::Rect(200, 200, 500, 150)).setTo(255);
  content.scoreboard = cv::Rect2d(400, 100, 20, 30);
  ok &= expect(
      rink::PanoramaCropBounds(content, preview, canvas, *shipped) == std::array<int, 4>{400, 3200, 200, 1400} &&
          rink::PanoramaCropBounds(content, preview, {8000, 4000}, *shipped) ==
              std::array<int, 4>{800, 6400, 400, 2800},
      "Doubling the full canvas doubles each margin, even with the same preview");
  ok &= expect(
      rink::PanoramaCropBounds(content, preview, {1001, 501}, *shipped) == std::array<int, 4>{100, 801, 50, 351},
      "Round margins to the nearest pixel and content edges outwards");
  ok &= expect(
      rink::PanoramaCropBounds(content, preview, canvas, {0, 0}) == std::array<int, 4>{800, 2800, 400, 1400},
      "Zero margins keep the exact content bounds");
  content.scoreboard = cv::Rect2d(150, 100, 20, 30);
  ok &= expect(
      rink::PanoramaCropBounds(content, preview, canvas, *shipped) == std::array<int, 4>{200, 3200, 200, 1400},
      "Pad from the scoreboard on the left and the rink on the right");
  content.scoreboard = cv::Rect2d(780, 100, 20, 30);
  ok &= expect(
      rink::PanoramaCropBounds(content, preview, canvas, *shipped) == std::array<int, 4>{400, 3600, 200, 1400},
      "Pad from the rink on the left and the scoreboard on the right");
  content.scoreboard = cv::Rect2d(400, 340, 20, 30);
  ok &= expect(
      rink::PanoramaCropBounds(content, preview, canvas, *shipped) == std::array<int, 4>{400, 3200, 800, 1480},
      "Keep ice above the padded top and stop at the lower scoreboard edge without padding");
  content.scoreboard = cv::Rect2d(50, 100, 20, 30);
  content.ice.at<unsigned char>(399, 900) = 255;
  ok &= expect(
      rink::PanoramaCropBounds(content, preview, canvas, *shipped) == std::array<int, 4>{0, 4000, 200, 1600},
      "An outlying board and disjoint painted ice pixels must both survive");
  content.scoreboard.reset();
  ok &= expect(
      rink::PanoramaCropBounds(content, preview, canvas, *shipped) == std::array<int, 4>{400, 4000, 600, 1600},
      "Ice alone must determine the complete crop with margin");

  const auto defaults = home / ".config/hstream-ui/defaults.yaml";
  std::ofstream(defaults)
      << "stitching: {auto_crop_horizontal_margin_fraction: 0.05, auto_crop_vertical_margin_fraction: 0.2}\n";
  const auto state = home / "_hockeymon";
  fs::create_directory(state);
  std::ofstream(state / "config.yaml") << "stitching: {auto_crop_vertical_margin_fraction: 0.125}\n";
  const auto tuned = rink::LoadPanoramaCropMargins(state);
  ok &= expect(
      tuned.ok() &&
          rink::PanoramaCropBounds(content, preview, canvas, *tuned) == std::array<int, 4>{600, 3804, 550, 1600},
      "The game can change the vertical margin while inheriting the user's horizontal fraction");
  for (auto value : {"-0.001", "1.01", ".nan", ".inf", "null", "bad", "[0.1]"}) {
    std::ofstream(state / "config.yaml") << "stitching: {auto_crop_horizontal_margin_fraction: " << value << "}\n";
    const auto invalid = rink::LoadPanoramaCropMargins(state);
    ok &= expect(
        !invalid.ok() &&
            invalid.status().message().find("auto_crop_horizontal_margin_fraction") != std::string_view::npos,
        "Invalid Auto Crop settings must identify the offending key");
  }
  fs::remove(defaults);
  const cv::Size small(320, 240);
  rink::PanoramaCropEvidence evidence;
  evidence.ice = cv::Mat::zeros(small, CV_8UC1);
  evidence.coverage = evidence.ice.clone();
  evidence.brush_edits = evidence.ice.clone();
  evidence.playback_brush_edits = evidence.ice.clone();
  evidence.scoreboard = cv::Rect2d(70, 70, 20, 20);
  evidence.coverage(cv::Rect(50, 50, 120, 120)).setTo(255);
  evidence.ice.at<uint8_t>(70, 80) = 255;
  evidence.brush_edits.at<uint8_t>(70, 80) = 1;
  evidence.brush_edits.at<uint8_t>(70, 90) = 2;
  evidence.brush_edits.at<uint8_t>(60, 290) = 2;
  evidence.playback_brush_edits.at<uint8_t>(70, 100) = 2;
  const auto reviewed = rink::DetectPanoramaCropContent(cv::Mat::zeros(small, CV_8UC3), evidence, {}, true);
  ok &= expect(
      reviewed.ok() && reviewed->ice.at<uint8_t>(70, 80) == 255 && reviewed->ice.at<uint8_t>(60, 290) == 255,
      "Older brush edits apply outside the latest reviewed coverage and yield to newer paint inside it");
  ok &= expect(
      reviewed.ok() && reviewed->brush_edits.at<uint8_t>(70, 80) == 2 &&
          reviewed->brush_edits.at<uint8_t>(70, 90) == 1 && reviewed->brush_edits.at<uint8_t>(60, 290) == 2 &&
          reviewed->brush_edits.at<uint8_t>(70, 100) == 2 && reviewed->ice.at<uint8_t>(70, 100) == 255,
      "The brush artifact must retain the same review precedence for the next playback inference");
  ok &= check_materialized_panorama();
  fs::remove_all(home);
  return ok ? 0 : 1;
}
