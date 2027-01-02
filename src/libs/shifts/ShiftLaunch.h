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
// recordings. docs/shift-detection.md, "Digits the run drew".
//
// Two documents are read, the configurator's and the AMD launcher's. Both are `hstream-run-configuration-v1`
// with the launch's settings under `resolved`, and they differ in what the cropper's section,
// `resolved.pipeline.hmplaycropper`, says. A setting of the cropper has up to six places in that section: its
// own key, and the same name among the section's `properties` and `private-properties`, each spelled with
// dashes or with underscores.
//
// The configurator's, which the NVIDIA application archives, holds the cropper's keys as the run used them:
// the configurator maps the canonical settings (`plot`, `apply_camera`, `rink.scoreboard`) onto that section
// before it archives. The application reads a key of the section under either spelling and hands the cropper
// the section's `private-properties` after its own keys, where the last entry wins. So there a switch is on
// where a place of the section turns it on, and a canonical setting is read only for a setting that no place
// of the section states.
//
// The AMD launcher's (`program/ProgramRunConfiguration`, which this reader tells by its
// `input-layers.defaults`, as the other readers of an archived launch do) holds the settings as the layers
// were merged. That launcher resolves what its cropper is given when it starts: for each setting it takes the
// canonical key or one of the section's places, by rules of its own that go by the layer that wrote each. A
// scan does not repeat that resolution. Every place counts there: a switch is on where the canonical setting
// or a place of the section turns it on, and the scoreboard's scale, size and position are the ones that mark
// more. So a launch whose layers contradict each other can be read as drawn, or as uncropped, where its run
// was not. shift_overlays_test makes such documents with the launcher's own functions and holds what is read
// of each to what the launcher hands its cropper for the same launch.
//
// The play tracker's marks are read by the play tracker's own `show`, in the configurator's document alone.
// With `show` on, that element draws what each frame carries as drawing into the panorama, in place, and the
// cropper cuts the Program picture out of that panorama; its own marks are such a drawing where its `draw` is
// on. A launch whose play tracker's section (`resolved.pipeline.ds-playtracker`) turns `show` on in one of
// its places counts as drawn, whatever the frames carried, and so does one that hands the play tracker its
// private settings as one text, which can say the same. The AMD launcher gives its play tracker no `show`,
// whatever its document states, so that section is not read in its document. The cropper's
// `plot-play-tracking` is not read, and neither of the canonical switches that map onto it and onto the play
// tracker's `draw` (`plot.debug_play_tracker`, which is read for the boxes, and `plot.plot_moving_boxes`) is
// read for the marks: the cropper reads that key for the window its own `show` opens, and nothing of it is
// in the Program picture.
//
// A document of any other kind is not read. A key the launch lacks is read as the product was before that
// key existed.
namespace hm::shifts {

struct RunLaunch {
  // False where nothing says what the run drew: it archived no configuration, or a document of another kind
  // (`other_kind`). Every member below is then what an absent key gives.
  bool archived = false;
  // The run archived a document, and it is no `hstream-run-configuration-v1` with its settings under
  // `resolved`.
  bool other_kind = false;
  // The document is the AMD launcher's: its cropper's section is not what the run used.
  bool amd_launcher = false;
  // The Program picture is the whole canvas, turned: the run was launched without the Program crop. The key
  // that says so: the cropper's `no-crop`, as the document spells it and with the group it stands in, or the
  // canonical `apply_camera.crop_output_image`, which is the other way round.
  bool no_crop = false;
  std::string no_crop_key;
  // The launch hands the cropper its private settings as one text (`plugin-private-config`), which stands in
  // place of the private settings made from the section's keys and is not read: nothing says whether that
  // run was cropped, whether its cropper drew the players' boxes or where its scoreboard stood. The key, as
  // the document spells it and with the group it stands in; empty where the launch states no such text.
  std::string cropper_text_key;
  // What the launch drew on its players or burnt into the picture, each as a few words with the key that
  // says so: the players' boxes, what the play tracker's own `show` puts into the panorama, a play tracker
  // whose private settings are one text, an analytics layer whose feature ran, a rink map, and the
  // application's drawing element.
  std::vector<std::string> drew;
  ScoreboardLaunch scoreboard;
  // The Program output's size (`output-width`, `output-height` of the cropper in the configurator's
  // document); 0 where the launch states none, where two places of the section state a side differently, and
  // for the AMD launcher's document, which does not hold the size its run resolved.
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
