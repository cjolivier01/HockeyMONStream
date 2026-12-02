#pragma once

#include <filesystem>
#include <fstream>
#include <stdexcept>

#include <opencv2/imgcodecs.hpp>
#include "hstream/src/libs/stitching/HomographyMaps.h"

namespace hm::stitcher::test {

// Write a saved calibration with a known translation. The two 64-pixel-wide
// exclusive strips let tests identify each camera without depending on blending.
inline void WriteSavedGame(const std::filesystem::path& game, int right_offset = 192) {
  const int width = 256 + right_offset;
  const auto state = game / "_hockeymon";
  std::filesystem::create_directories(state);
  cv::Mat left(192, 384, CV_8UC3, cv::Scalar(30, 90, 170));
  cv::Mat right(128, 256, CV_8UC3, cv::Scalar(90, 50, 70));
  if (!cv::imwrite((state / "left.png").string(), left) || !cv::imwrite((state / "right.png").string(), right))
    throw std::runtime_error("Could not write calibration snapshots");

  // Preserve the dependency order of a saved project.
  for (const auto* name : {"hm_project.pto", "autooptimiser_out.pto"}) {
    std::ofstream project(state / name);
    project << "p f0 w" << width << " h192\n";
  }
  std::vector<stitching::FeatureMatch> matches;
  for (float y = 8; y < 120; y += 20)
    for (float x = 8; x < 190; x += 25)
      matches.push_back({{x + right_offset, y + 32}, {x, y}, 1.0f});
  auto maps =
      stitching::CreateOpenCvMappingFiles(state, left, right, matches, stitching::MappingBackend::kOpenCvAffineRansac);
  if (!maps.ok())
    throw std::runtime_error(maps.status().ToString());
  if (maps->canvas_width != width || maps->canvas_height != 192)
    throw std::runtime_error("Unexpected calibration canvas");

  // Version two recovers each camera's calibration size from its saved PNG.
  std::ofstream(state / "stitching_canvas_provenance")
      << "version=2\nmax-output-width=0\nmax-canvas-dimension=0\n"
         "source-canvas-width="
      << width << "\nsource-canvas-height=192\ncanvas-width=" << width
      << "\ncanvas-height=192\n"
         "max-output-width-applied=0\nmax-canvas-dimension-applied=0\n";
}

} // namespace hm::stitcher::test
