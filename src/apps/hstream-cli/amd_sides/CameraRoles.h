#pragma once

#include <optional>
#include <string>

#include "absl/status/statusor.h"
#include "src/apps/hstream-cli/amd_sides/LaunchForms.h"
#include "src/apps/hstream-cli/amd_sides/ProgramLaunch.h"

// Whether the application keeps the camera roles a game saves, asked before the game is claimed.
//
// A game's Left and Right are saved with the frame offsets its cameras were synchronized to
// (`game.videos`, `game.stitching.frame_offsets`). Roles that were inferred, and not chosen in the desktop,
// expire: for a game whose cameras stand in directories of their own (`cam1`, `cam2`, ...) at every start,
// and for a game of two cameras in its root while its calibration is stale from its input. A record of what
// the roles were inferred and synchronized from keeps them (`game.stitching.source_identity`: the
// recordings, each camera's start and flips, the synchronization method, the rink model, the offsets); where
// the record is not there, or no longer describes what the launch has, the application removes the saved
// roles, the offsets and the record once it holds the game and publishes the game's settings, then infers
// the roles with the rink model, synchronizes the cameras by the method the launch's settings resolve, and
// publishes what it found with a new record (hm::stitching::GatherCalibrationPlaylists). Whether a
// calibration is due was decided before that. So where the cameras found are the ones the saved alignment
// was made with, the launch plays the saved alignment with them. Where they are other recordings, the
// stitcher finds that when it loads the saved maps, by the recordings' names, and calibrates in the launch's
// own graph, behind the claim: such a launch was asked none of the questions of a launch that calibrates,
// and the start-up does not see it (read in the configurator and the stitcher; no launch was made for it).
//
// The AMD launcher reads no record and plays the saved roles and offsets. So for such a game the saved
// cameras are not the launch's, and three things the start-up reads of them are another launch's:
//
// - the places of a calibration's frames, which are counted behind the saved offsets
//   (CalibrationLaunch.h, CalibrationFrameOutsideRecording): not asked, as they are not asked for other
//   source starts, where the cameras are synchronized again too;
// - a detection benchmark and a player scan, which make nothing of a game: the application would publish
//   the game's cameras twice in such a launch;
// - a materialization, whose frame plan names its pairs by the saved synchronization, and which is the one
//   line the application starts without making sure of the rink model.
//
// Those three lines are refused by the game's name, with what to do instead. The stitching benchmark is
// not: the application gathers its cameras without a writer (Configurator::prepare_stitching_benchmark), so
// it infers and synchronizes in memory at every such launch, and writes nothing of the game. Every other
// line goes on: the preparation is the one a new game's first start makes, before any graph. No graph of
// the launch calibrates for it where the cameras found are the saved ones; where they are others the
// stitcher calibrates behind the claim, as said above.
//
// The question is the stitching library's own (hm::stitching::generated_camera_roles_expired), asked as the
// gathering asks it: of the launch's resolved settings, of the roles they select, of the recordings the
// game's directory holds and of the name the record gives the rink model. It writes nothing. The recordings
// are listed, and each chapter's size and time read, only for a game whose roles can expire at all: one
// with a camera's directory, or one whose calibration is stale from its input.
//
// What it cannot say: a rink model that is not on the host has no name, and a model named by hand
// (HM_RINK_ONNX_MODEL) is given none, so the roles of such a game expire at every start, here as in the
// application. The application fetches a missing model before it claims a game, for every line but a
// materialization's, and the record may then hold: the start-up answers for the host as it is.
// docs/gpu-backend-one-application-plan.md, unit 31h.
namespace hm::application::amd::cameras {

// What the application does with the camera roles a game saves.
struct SavedRoles {
  // It removes them with their offsets once it holds the game, and infers and synchronizes again.
  bool found_again = false;
  // Why, as a clause of a refusal's words; empty where the roles are kept.
  std::string why;
  // The rink model is named by hand, so that no record can hold: playing the game once changes nothing.
  bool model_named_by_hand = false;
};

// What the application does with the saved roles of a resolved launch's game. `forced` is the line's
// `--force-reconfigure`, with which the gathering selects no saved role that was inferred: such a launch
// infers them in any case, and nothing is found again that was kept. Roles the desktop chose, a game
// without saved roles and a game whose layout cannot expire are kept. An error where the game's recordings
// cannot be listed; settings that do not read are another question's, and say nothing here.
absl::StatusOr<SavedRoles> SeeSavedRoles(const ProgramLaunch& launch, bool forced);

// The name the record gives the rink model, as the gathering names it: the model's file's name in the
// models' store; nothing where the model is named by hand or is not on the host.
std::string RecordedRinkModel();

// The lines that read a game's saved cameras and prepare none.
enum class Reader { kDetectionBenchmark, kPlayerScan, kMaterialization };

// Why such a line is not taken for a game whose cameras would be found again, or nothing where the roles
// are kept. `game` is the game's name.
std::optional<forms::NotTaken> ReadsCamerasFoundAgain(const SavedRoles& roles, const std::string& game, Reader reader);

} // namespace hm::application::amd::cameras
