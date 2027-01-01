#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "absl/status/statusor.h"
#include "src/apps/hstream-cli/amd_sides/ProgramLaunch.h"

// What the AMD start-up reads of the scoreboard's own camera before the application claims its game. Nothing
// here writes anything, takes a lock, opens a decoder or starts a program.
//
// The board's own camera asks no seam either: the configurator hands the camera's settings to the shared
// cropper (`scoreboard-camera`, and the game's clock as `scoreboard-camera-timeline`), and the cropper
// decodes the recording itself (scoreboard/CameraSession, with the VA decoder of the launch's device),
// which the AMD launcher's shared graph does too. What is the start-up's is the rule of units 24 to 30d: a
// launch that would end behind the claim for something its own settings show is refused before it. For a
// camera that is:
// - what the camera's own reader refuses (hm::scoreboard::ResolveCameraConfig, which the launcher asks before
//   it opens its cameras and the cropper when it starts): a source that is neither files nor a live address,
//   a crop that does not fit its source, an offset that does not read, bounds that are none, and of each file
//   what its header shows without a codec opened: a file that is not there, that is no recording of the kind,
//   whose picture is not the size the crop was chosen on, or whose codec is not the chapter's before it;
// - a live camera: the application's game is a recorded one, and the configurator ends such a launch where it
//   positions the pipeline ("Scoreboard source must be recorded for recorded games and live for live games");
// - a filter the cropper cannot read. The launcher's resolver refuses a filter other than `bilinear` and a
//   sharpening other than nought for every board in use, and hands the cropper those two written out; the
//   configurator hands them as they are spelled, and the cropper reads them again. What is left for the
//   cropper alone is a sharpening that the launcher reads as nought and the cropper cannot read as a
//   number (`0x0`): the launcher plays it, and the application's cropper would refuse its settings when it
//   starts, behind the claim, the configurator's writes and model preparation;
// - a board the cropper cannot place: where the board is drawn the cropper makes its plan at its first
//   picture, and the library refuses one whose aspect-adjusted side falls under two pixels (a crop twenty
//   times as wide as high at the smallest scale the desktop offers); the launcher's resolver checks the two
//   requested sizes alone. Asked with the library's own functions (CameraPlanNotMade);
// - a recording that has ended before the launch's start: the first picture finds no frame of it, and the
//   run ends there. The first picture's time is at or after the start, so a start that lies, with the offset,
//   at or past the recording's length by its headers is certain to end so; a start nearer than that is the
//   run's, and so is a recording that ends later in the run.
// A camera behind a calibration is refused by name, whatever the launch's sinks: no launch has played one.
// The graph that plays behind a calibration is positioned with the camera's clock as a pipeline made again
// is, which a launch of a calibrated game does not reach. Under an archive or a preview the sentence is the
// one of a calibration under outputs; behind a view framed again (unit 30g) it is the view edit's own.
//
// The cropper's statements are written here a second time (PlayCropperPriv::ConfigureScoreboardCamera,
// gst-videoprep/playcropper/ScoreboardCamera.cpp: the document is loaded; `resize_filter` as a string other
// than `bilinear` or `sharpen_amount` as a double other than nought is "Independent scoreboard requires
// bilinear sampling without sharpening"; a value that does not read is "Invalid scoreboard camera
// configuration: " with the reader's words) and so are the configurator's that make the document
// (Configurator::apply_scoreboard_perspective: the camera's map, `rink.scoreboard.resize_filter`,
// `rink.scoreboard.sharpen_amount` and the game's directory, in that order). No test holds either to its
// source: the cropper's package gives a test of another package no source to read. A change of those
// statements is made here in the same change.
//
// What only the decoder finds is not asked: a recording whose picture is HDR or interlaced, or whose profile
// the device does not decode, ends the run at the camera's first picture in the decoder's words, as it ends
// the launcher's.
// docs/gpu-backend-one-application-plan.md, unit 31i.
namespace hm::application::amd {

// Whether a launch's scoreboard comes from the board's own camera (`rink.scoreboard.camera.enabled`). A
// switch that does not read is no camera here: the launcher's resolvers refuse it (ScoreboardLaunch.h).
bool HasScoreboardCamera(const hm::config::ProgramConfiguration& configuration);

// A recorded camera as both programs read it.
struct ScoreboardCamera {
  // The lengths of the recording's chapters added up, by their headers, in nanoseconds.
  int64_t length_ns = 0;
  // `start_offset`, in nanoseconds: the recording is sampled at the game's time plus it. A negative one
  // leaves the picture without a board until the recording's first frame.
  int64_t start_offset_ns = 0;
};

// The recorded camera of a launch that has one, read with the launcher's and the cropper's own reader; an
// error in that reader's words. A live camera is not read here: LiveCameraNotPlayed is asked first.
absl::StatusOr<ScoreboardCamera> ReadScoreboardCamera(const ProgramLaunch& launch);

// Why a launch's camera is not played for being a live one (`rink.scoreboard.camera.uri` is set), as the
// words of a refusal; nothing for a recorded one.
std::optional<std::string> LiveCameraNotPlayed(const ProgramLaunch& launch);

// What the cropper would say of the camera's settings when it starts, of the document the configurator
// hands it; nothing where it takes them. The cropper's own words.
std::optional<std::string> CropperRefusesTheCamera(const ProgramLaunch& launch);

// Why a recording has ended before a launch that starts at `start_ns`, as the words of a refusal; nothing
// where the start, with the offset, lies before the recording's length.
std::optional<std::string> RecordingEndedBeforeTheStart(const ScoreboardCamera& camera, uint64_t start_ns);

// What the cropper would say where it makes the drawn board's plan, at its first picture
// (PlayCropperPriv::RenderScoreboardCamera: scoreboard::MakePlan, and program::FitCombinedScoreboardPlan where
// the generated graphic is shown beside the board), as the words of a refusal; nothing where the plan is
// made and where the board is not drawn. Asked with the library's own two functions of what the launcher's
// resolver and the camera's reader resolve for the launch: the camera's region, Program's size, the board's
// two sizes, its place, its flips and the display. Nothing either where one of them refuses the launch: its
// words are said by the question that comes first. A board whose aspect-adjusted side falls under two pixels
// ends the run at its first picture in the library's sentence; the launcher's resolver checks the two sizes
// alone.
std::optional<std::string> CameraPlanNotMade(const ProgramLaunch& launch);

// What Program's line asks of a camera.
struct CameraLine {
  // The start-up sees the launch calibrate first.
  bool calibrates = false;
  // The launch writes an archive or shows a preview.
  bool outputs = false;
  // Where the launch plays from, in nanoseconds, where the line names it (`--start-time`); else the
  // settings' own playback start.
  std::optional<uint64_t> start_ns;
  // The start-up sees the launch frame a saved alignment again (unit 30g).
  bool reframes = false;
};

// Why a resolved Program launch whose scoreboard is the board's own camera is not opened, as the words of a
// refusal; nothing where it is, and nothing for a launch with no camera in use. In this order: a camera
// behind a view framed again; a camera behind a calibration, under an archive or a preview and without; a
// live camera;
// what the camera's reader refuses, under "a Program launch the AMD launcher refuses: "; what the cropper
// would refuse at its start, under "a launch the application refuses once the game is claimed: "; a board
// whose plan the cropper cannot make at its first picture; a recording that has ended before the start.
std::optional<std::string> ScoreboardCameraNotOpened(const ProgramLaunch& launch, const CameraLine& line);

} // namespace hm::application::amd
