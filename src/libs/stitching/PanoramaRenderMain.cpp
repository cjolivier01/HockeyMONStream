// Renders one staged stitching project with the native renderer, for comparing
// its artifacts with nona's and enblend's and for timing it without a pipeline.
//
//   panorama-render [--held-stills] DIRECTORY
//
// DIRECTORY holds autooptimiser_out.pto, left.png and right.png, and receives
// mapping_000N{,_x,_y}.tif, seam_file.png and panorama.tif. Exit status 2 means
// the renderer declined the project and 1 that it failed; calibration answers
// both by running nona and enblend. A render replaces those eight files, and
// one that declines or fails removes them, so the tool refuses a game's
// published state directory: copy the project and the two stills to a
// directory of their own.
//
// With --held-stills the tool decodes the stills itself, to the frames they
// were encoded from, and hands the render those a solve that still holds its
// frames hands it: 8-bit BGR or BGRA and 16-bit BGR. The kind is the decoded
// frame's: a still that decodes to any other kind, and one that does not
// decode, is left to the render, as a solve leaves it. A palette still of
// fewer than 8 bits decodes to 8-bit BGR and is handed over, though the render
// declines that file. For the stills calibration writes, the eight files and
// the exit status are the same with the option and without it, and the render
// of a still that was handed over takes its time without the decode.

#include <filesystem>
#include <iostream>
#include <string>
#include <utility>

#include <opencv2/imgcodecs.hpp>

#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/PanoramaRender.h"

int main(int argc, char** argv) {
  const bool held_stills = argc == 3 && std::string(argv[1]) == "--held-stills";
  if (argc != 2 && !held_stills) {
    std::cerr << "Usage: " << argv[0] << " [--held-stills] DIRECTORY\n";
    return 64;
  }
  const std::filesystem::path directory = std::filesystem::absolute(argv[argc - 1]);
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
  if (held_stills) {
    // What a frame reader returned for a still, where that is a frame a solve hands over: 8-bit
    // BGR or BGRA, or 16-bit BGR. The render takes no other kind from memory.
    const char* const names[] = {"left.png", "right.png"};
    for (size_t camera = 0; camera < options.stills.size(); ++camera) {
      cv::Mat frame = cv::imread((directory / names[camera]).string(), cv::IMREAD_UNCHANGED);
      if (!frame.empty() && (frame.type() == CV_8UC3 || frame.type() == CV_8UC4 || frame.type() == CV_16UC3))
        options.stills[camera] = std::move(frame);
    }
  }
  const absl::Status status = hm::stitching::RenderPanoramaArtifacts(directory, options);
  if (status.ok())
    return 0;
  std::cerr << status << '\n';
  return hm::stitching::IsPanoramaRenderDeclined(status) ? 2 : 1;
}
