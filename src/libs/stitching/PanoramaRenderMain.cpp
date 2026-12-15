// Renders one staged stitching project with the native renderer, for comparing
// its artifacts with nona's and enblend's and for timing it without a pipeline.
//
//   panorama-render DIRECTORY
//
// DIRECTORY holds autooptimiser_out.pto, left.png and right.png, and receives
// mapping_000N{,_x,_y}.tif, seam_file.png and panorama.tif. Exit status 2 means
// the renderer declined the project and 1 that it failed; calibration answers
// both by running nona and enblend. A render replaces those eight files, and
// one that declines or fails removes them, so the tool refuses a game's
// published state directory: copy the project and the two stills to a
// directory of their own.

#include <filesystem>
#include <iostream>

#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/PanoramaRender.h"

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "Usage: " << argv[0] << " DIRECTORY\n";
    return 64;
  }
  const std::filesystem::path directory = std::filesystem::absolute(argv[1]);
  if (std::filesystem::exists(directory / hm::stitching::kStitchGenerationArtifact)) {
    std::cerr << directory.string() << " holds a published calibration, which a render here would replace or remove\n";
    return 64;
  }
  const auto pano_trafo = hm::stitching::HuginProject::ResolveExecutable("HM_PANO_TRAFO", "pano_trafo");
  if (!pano_trafo.ok()) {
    std::cerr << pano_trafo.status() << '\n';
    return 1;
  }
  hm::stitching::PanoramaArtifactOptions options;
  options.transform = hm::stitching::PanoTrafoTransform(*pano_trafo, directory / "autooptimiser_out.pto");
  const absl::Status status = hm::stitching::RenderPanoramaArtifacts(directory, options);
  if (status.ok())
    return 0;
  std::cerr << status << '\n';
  return hm::stitching::IsPanoramaRenderDeclined(status) ? 2 : 1;
}
