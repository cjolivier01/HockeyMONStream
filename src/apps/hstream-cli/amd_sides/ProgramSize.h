#pragma once

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "yaml-cpp/yaml.h"

// Program's size on AMD. The configurator sizes Program's picture from the stitched canvas alone and
// writes it into the cropper's section over every layer: for the reference game 5792 by 3258. The AMD
// launcher renders Program inside a box its own settings name, 3840 by 2160 as shipped, and that is what
// AMD ships. So in the one application the cropper's size is the configurator's fitted inside the
// launcher's box: in the configurator's shape, even, and never enlarged (hm::fit_encoder_dimensions).
// Model preparation writes it into the pipeline's document before the application parses it, which is the
// one place an AMD side is handed that document between the configurator's write and the parse.
//
// Where the launcher's box comes from, and where this differs from the launcher: the launcher ranks
// `video_out.output_width` and `output_height` by layer against `runtime.amd.output.width` and `height`,
// takes each of the first that is a number of a higher layer, and keeps the configured shape where only
// one is given (program/ProgramOutputConfig.cpp). The resolved document has no layers. Here the box is
// `video_out`'s where both of its numbers are numbers, in whichever layer, and `runtime.amd.output`'s
// otherwise; one number of `video_out` alone changes nothing.
//
// What the write leaves as the configurator made it from the larger size: the fit of an H.264 archive
// under `video_out.prefer_h264`, and the render sink's box.
// docs/gpu-backend-one-application-plan.md, unit 25.
namespace hm::application::amd {

struct ProgramBox {
  int width = 0;
  int height = 0;
};

// The launcher's Program box of a resolved document. An error by the key's name where
// `runtime.amd.output` is not two positive even numbers, or where `video_out`'s two are numbers and not
// positive and even.
absl::StatusOr<ProgramBox> LauncherProgramBox(const YAML::Node& document);

// Fits the size the configurator wrote into `pipeline.hmplaycropper` inside the launcher's box of
// `document`: `output-width` and `output-height`, and `runtime-output-max-width` and
// `runtime-output-max-height` where the configurator wrote those for a canvas that is sized as the run
// begins. Each pair is written as the configurator writes it, as text. A pair that is not there is left
// out; a section that is not there is left alone. An error where one number of a pair is there without
// the other, or is no positive number.
absl::Status FitProgramSize(const YAML::Node& document, YAML::Node pipeline);

} // namespace hm::application::amd
