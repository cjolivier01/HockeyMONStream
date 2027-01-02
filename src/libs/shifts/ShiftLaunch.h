#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/shifts/ShiftOverlays.h"

// What a scan reads in the launch configuration a run archived in its telemetry database: what the run drew
// into its own picture, whether its Program picture is the cropped one, and what binds the run to its
// recordings. A key the launch lacks is read as the product was before that key existed.
// docs/shift-detection.md, "Digits the run drew".
namespace hm::shifts {

struct RunLaunch {
  // False where the run archived no configuration: every member below is then what an absent key gives.
  bool archived = false;
  // The Program picture is the whole canvas, turned: the run was launched without the Program crop
  // (`resolved.pipeline.hmplaycropper.no-crop`).
  bool no_crop = false;
  // What the launch drew on its players or burnt into the picture, each as a few words with the key that
  // says so: boxes, the play tracker's marks, an analytics layer whose feature ran, a rink map.
  std::vector<std::string> drew;
  ScoreboardLaunch scoreboard;
  // The Program output's size (`output-width`, `output-height` of the cropper); 0 where the launch states none.
  int output_width = 0, output_height = 0;
  // The launch keys the rectangles are made from, as one line for the evidence. It holds no team's name.
  std::string overlay_keys;
  // The detector's engine or its inference file is a BF16 one, by its name or by what the file declares.
  bool bf16_detector = false;
  // The label file's name and the class count of the archived inference file; empty and 0 where not stated.
  std::string detector_labels;
  int64_t detector_classes = 0;
  // The stitcher's two offsets (`resolved.pipeline.hmstitcher.left-frame-offset-ns`, `right-`), which a
  // launch writes as numbers or as decimal text.
  std::optional<int64_t> offset_left_ns, offset_right_ns;
  // `resolved.stitching.input_start_times`: a chapter's file name and its start as the launch writes it.
  std::vector<std::pair<std::string, std::string>> source_starts;
  // The file name of each camera's first chapter (`resolved.game.videos.left`, `.right`).
  std::string first_chapter_left, first_chapter_right;
};

// Reads the text of an archived launch configuration; an empty text is a run that archived none.
// FailedPrecondition for a text that is no YAML map: nothing can be said of what such a run drew.
absl::StatusOr<RunLaunch> ReadRunLaunch(const std::string& text);

// The rectangles of the launch in a picture of that size: the brand mark, always, and the scoreboard's. They
// are shares of the Program output where the launch states its size, and of the picture's own size where it
// does not, which is the larger rectangle.
std::vector<OverlayRectangle> LaunchRectangles(const RunLaunch& launch, int picture_width, int picture_height);

} // namespace hm::shifts
