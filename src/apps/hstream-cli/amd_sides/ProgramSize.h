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
// Where the launcher's box comes from (program/ProgramOutputConfig.cpp, ResolveProgramOutputConfig): the
// configured size is `runtime.amd.output.width` and `height`; `video_out.output_width` and
// `output_height` are left to the program where they hold nothing or `auto`, and each that holds a number
// replaces the configured one where a higher layer names it; one of the two alone takes the other from
// the configured shape, cut to the even number below; and what is not a positive even size ends the
// launch. The step follows that on the resolved document, which has no layers: a number of `video_out` is
// taken as named above `runtime.amd.output`, as it is wherever a launch, a game or an account names the
// one and the baseline the other. Where the layers say otherwise the two sizes differ, and where a
// number is written in a way the launcher reads and this does not the step refuses what the launcher
// plays: the start-up, which has the layers, refuses a Program line whose size by the launcher's own
// function is not the step's (ProgramLaunch.h, ProgramNotPlayedWhateverItsCalibration). The program built
// to capture the configurator's document is not held so: its launches do not pass that reading.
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
// `runtime.amd.output` is not two positive even numbers, where one of `video_out`'s two keys is not there,
// where one of them holds something that is neither nothing, `auto` nor a positive even number, and where
// one of them alone leaves no size in the configured shape.
absl::StatusOr<ProgramBox> LauncherProgramBox(const YAML::Node& document);

// Fits the size the configurator wrote into `pipeline.hmplaycropper` inside the launcher's box of
// `document`: `output-width` and `output-height`, and `runtime-output-max-width` and
// `runtime-output-max-height` where the configurator wrote those for a canvas that is sized as the run
// begins. Each pair is written as the configurator writes it, as text. A pair that is not there is left
// out; a section that is not there is left alone. An error where one number of a pair is there without
// the other, or is no positive number.
absl::Status FitProgramSize(const YAML::Node& document, YAML::Node pipeline);

} // namespace hm::application::amd
