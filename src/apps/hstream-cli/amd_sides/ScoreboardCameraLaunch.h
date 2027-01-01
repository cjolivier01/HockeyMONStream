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
//   configurator hands them as they are spelled, and the cropper reads them again. Two things are left for
//   the cropper alone, and the launcher plays both. A sharpening that the launcher reads as nought and the
//   cropper cannot read as a number (`0x0`). And a filter or a sharpening of a board that is not in use,
//   neither drawn nor read: the launcher's resolver returns before it reads the two and hands its cropper no
//   camera, while the configurator hands the application's cropper the camera whenever its switch is on.
//   The application's cropper would refuse its settings when it starts, behind the claim, the
//   configurator's writes and model preparation;
// - a board the cropper cannot place: where the board is drawn the cropper makes its plan at its first
//   picture, and the library refuses one whose aspect-adjusted side falls under two pixels (a crop twenty
//   times as wide as high at the smallest scale the desktop offers); the launcher's resolver checks the two
//   requested sizes alone. Asked with the library's own functions (CameraPlanNotMade);
// - a recording that has ended before the launch's start, wherever something asks the camera for a frame.
//   Where the board is drawn or read the first picture finds no frame of it, and the run ends there. Under
//   the variable of the layout's editor (`HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR`) the cropper asks the camera
//   of a board that is neither drawn nor read too, for the editor's picture: by its code a camera that gives
//   no frame there is marked failed and the run plays on without it, and no launch has played that, so it is
//   refused in a sentence of its own. Where nothing asks the camera (a board neither drawn nor read, and no
//   variable) the recording's end is not asked. The first picture's time is at or after the start, so a
//   start that lies, with the offset, at or past the recording's length by its headers is certain to find no
//   frame; a start nearer than that, inside the recording's last frame among it, is the run's, and so is a
//   recording that ends later in the run.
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
// `rink.scoreboard.sharpen_amount` and the game's directory, in that order). The configurator's four stand,
// each once, in configurator.cpp: kCropperDocumentStatements names them, and amd_scoreboard_launch_test,
// which reads that source, holds each to standing once there. The cropper's two are held by no test: the
// cropper's package gives a test of another package no source to read. A change of those statements of the
// cropper is made here in the same change.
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

// The configurator's statements that CropperRefusesTheCamera writes a second time, as they stand in
// configurator.cpp.
inline constexpr const char* kCropperDocumentStatements[] = {
    "prepared[\"camera\"] = YAML::Clone(*camera);",
    "prepared[\"resize_filter\"] = config_[\"rink\"][\"scoreboard\"][\"resize_filter\"];",
    "prepared[\"sharpen_amount\"] = config_[\"rink\"][\"scoreboard\"][\"sharpen_amount\"];",
    "prepared[\"game_directory\"] = resolved_game_dir().string();",
};

// What asks a launch's camera for a frame at the first picture.
enum class CameraAsked {
  // Nothing: the board is neither drawn nor read, and no variable asks for the editor's picture.
  kByNothing,
  // The board, which is drawn or read: a camera that gives no frame ends the run there.
  kByTheBoard,
  // The layout's editor alone, of a board neither drawn nor read: by the cropper's code a camera that gives
  // no frame is marked failed and the run plays on.
  kByTheEditorAlone,
};

// Whether a launch's board is drawn or read, as the cropper decides which picture asks the camera
// (PlayCropperPriv::GenerateOutput: the board's own picture is shown, or a reader is there), by the
// launcher's resolver for the shared cropper, which gives no board for a launch that neither draws nor reads
// one. Settings a resolver refuses are a board in use here: their words are said by the question that comes
// first.
bool BoardIsDrawnOrRead(const ProgramLaunch& launch);

// Why a recording has ended before a launch that starts at `start_ns`, as the words of a refusal; nothing
// where the start, with the offset, lies before the recording's length, and nothing where nothing asks the
// camera. Asked by the board, the run would end at its first picture; asked by the editor alone, the
// sentence says what the cropper's code does there and that no launch has played it.
std::optional<std::string> RecordingEndedBeforeTheStart(
    const ScoreboardCamera& camera,
    uint64_t start_ns,
    CameraAsked asked = CameraAsked::kByTheBoard);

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
  // The variable of the layout's editor asks for a paused run's picture (PausedLayoutFrame::Requested): the
  // cropper then asks the camera for a frame at every picture, of a board neither drawn nor read too.
  bool editor = false;
};

// Why a resolved Program launch whose scoreboard is the board's own camera is not opened, as the words of a
// refusal; nothing where it is, and nothing for a launch with no camera in use. In this order: a camera
// behind a view framed again; a camera behind a calibration, under an archive or a preview and without; a
// live camera;
// what the camera's reader refuses, under "a Program launch the AMD launcher refuses: "; what the cropper
// would refuse at its start, under "a launch the application refuses once the game is claimed: "; a board
// whose plan the cropper cannot make at its first picture; a recording that has ended before the start,
// where the board or the layout's editor asks the camera.
std::optional<std::string> ScoreboardCameraNotOpened(const ProgramLaunch& launch, const CameraLine& line);

} // namespace hm::application::amd
