#pragma once

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "yaml-cpp/yaml.h"

// Program's size on AMD. The configurator sizes Program's picture from the stitched canvas alone and
// writes it into the cropper's section over every layer: for the reference game 5792 by 3258. The AMD
// launcher renders Program at the size its own settings name, a box of 3840 by 2160 as shipped, and reads
// nothing of the canvas for it: both of its runners, and that is what AMD ships. So in the one
// application the cropper's size is the launcher's box, written in place of whatever the configurator
// wrote, on every canvas (unit 25d):
// - a canvas whose Program covers the box, and one whose Program is smaller, which is enlarged onto it;
// - `no-crop`, where the whole panorama is mapped onto the box, each axis by itself;
// - a box of any shape: the camera's rectangle, which is 16 by 9, is mapped onto it;
// - a canvas the configurator did not know, for which it wrote a ceiling and no size: the box is written
//   as the size there too, so that the cropper never sizes itself from its first picture.
// In each the cropper is given what the launcher's shared graph gives its own (program/StreamingProgram.cpp:
// the box and `no-crop`), so the picture is the launcher's, also where the launcher's is distorted: under
// `no-crop` and in a box that is not 16 by 9. The size is the box and nothing else is read for it. The
// configurator's size fitted inside the box is another size: its width is 16:9 of the canvas's even
// height cut to a whole even number, which has the box's shape only where that height is a multiple of
// 18, so on most canvases the fit is 3838 by 2160.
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
// What the write leaves as the configurator made it from its own size: the fit of an H.264 archive
// under `video_out.prefer_h264`, and the render sink's box.
// docs/gpu-backend-one-application-plan.md, units 25 and 25d.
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

// Gives `pipeline.hmplaycropper` the launcher's box of `document` as its size: `output-width` and
// `output-height` are written as the box's two numbers, whatever the configurator wrote there and where
// it wrote neither. Where the configurator wrote a ceiling for a canvas that is sized as the run begins
// (`runtime-output-max-width`, `runtime-output-max-height`), that pair is written as the box as well: no
// number of the section stays the configurator's, and a cropper that has a size uses no ceiling. A
// ceiling that is not there is not made. Each number is written as the configurator writes one, as text.
// A section that is not there is left alone, and no box is asked for. An error, with nothing written,
// where the box does not read, and where the configurator wrote a pair it did not write whole: one number
// of a pair without the other, or one that is no positive number.
absl::Status FitProgramSize(const YAML::Node& document, YAML::Node pipeline);

} // namespace hm::application::amd
