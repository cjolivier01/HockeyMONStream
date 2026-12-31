#pragma once

#include <optional>
#include <string>

#include "src/apps/hstream-cli/amd_sides/CalibrationLaunch.h"
#include "yaml-cpp/yaml.h"

// What the AMD start-up reads of a view edit, before the application claims its game.
//
// A view is the panorama's projection with its parameters, its framing (the field of view, the canvas, the
// crop and the three leveling angles) and the width limit. On a completed calibration whose mapping is
// Hugin's, a change of the view alone does not make the alignment again: a request is saved beside the
// calibration (`hstream_ui.stitching_calibration.reframe`, with the state pending from the stage `canvas`
// under the request's owner), and the next launch frames the saved alignment again: the stitcher's worker
// runs `pano_modify` on the optimized project and makes the projection, the maps, the seam and the panorama
// again, with the control points and the lenses kept (docs/preserve-stitching-alignment-design.md;
// hm::stitching::reframe_stitching). A desktop's Save stages the request. The application's configurator
// stages one itself where a launch's layers give another view than the saved one on a calibration that is
// complete (Configurator::complete_configuration, the block that calls PrepareStitchingReframeIntentLocked):
// the canvas width by an option is the one setting of a view a calibrating line may name
// (kOpenCalibrationSettings).
//
// All of it is the shared configurator's, the shared stitcher's and the stitching library's own work. What
// is the start-up's to know is whether the request is this launch's to play. The configurator validates a
// request under the game's two locks once it holds the game, with the library's whole validation, which
// hashes both stills. The start-up reads less, without a lock: that the record reads, its owner against the
// launch's, the mapping and the automatic canvas, and a reframe's tools by the renderer. A request that no
// longer validates then ends the launch behind the claim, before anything of the game is removed: a reframe
// has no cleanup, and its original generation stays published until the replacement commits.
// docs/gpu-backend-one-application-plan.md, unit 30g.
namespace hm::application::amd {

// The saved request as far as the start-up reads it.
struct ViewEditRecord {
  // The record is there and not null (hm::stitching::HasStitchingReframeIntent): a record that does not
  // read is a request too, which has to fail before anything else is made of the game.
  bool present = false;
  // Why the record does not read, in the stitching library's words for the same finding; empty where it
  // reads.
  std::string unread;
  // The owner the request is to be played under, and the owner of the solve it frames again.
  std::string desired_owner;
  std::string source_owner;
};

// Reads it from a game's saved settings: the checks the library's validation begins with (its version, its
// three owners and generation, its four maps, its two stills' hashes), and no more.
ViewEditRecord ReadViewEditRecord(const YAML::Node& saved);

// What of a line decides whether it plays a saved request.
struct ViewEditLine {
  // The owner the line names (`--clean-expected-invalidation-id`), where it names one.
  std::optional<std::string> owner;
  // `--force-reconfigure`: the configurator cancels the request first and makes the alignment again.
  bool forced = false;
  // The line's reference is another time than the game's: the configurator's reconciliation publishes a
  // calibration pending from its input.
  bool another_reference = false;
  // The launch's own options or overlay name the canvas width: the configurator would stage the request
  // again for that width.
  bool names_the_width = false;
};

// The owner the configurator plays a launch's calibration under where a request is saved: the line's where
// it names one, else the saved state's own where that is pending under an owner, else none
// (complete_configuration: `effective_invalidation_id`).
std::string OwnerAViewEditIsPlayedUnder(
    const std::optional<std::string>& line_owner,
    const std::string& saved_status,
    const std::string& saved_owner);

// Why a game's saved request is not this line's to play, in a few words; nothing where it is, and nothing
// where the game saves none. `name` is the game's. In this order: a forced line and a line of another
// reference, which make another calibration of the game than the request's; a line that names the width; a
// record that does not read; a state that is not pending under the request's owner, or is pending from
// another stage than the one that frames; an owner that is not the launch's.
std::optional<std::string> SavedViewEditNotPlayed(
    const YAML::Node& saved,
    const ViewEditLine& line,
    const std::string& name);

// What a reframe asks of the settings a launch resolves.
struct ViewEditSettings {
  // The settings read. Where they do not, the reframe's own reading refuses them in its words.
  bool read = false;
  // The mapping is Hugin's, with the optimizer.
  bool nona = false;
  bool autooptimizer = false;
  // The canvas is the automatic one, and the crop is by the picture's content.
  bool auto_canvas = false;
  bool content_crop = false;
  // The renderer the settings name is the in-process one.
  bool in_process = false;
  // The saved state asks for the review of the view (`review_pending`): the library then frames a view
  // that did not change, and does not ask for the automatic canvas of such a view.
  bool review_pending = false;
};

// Reads them: `document` is the launch as the configurator resolves it, `saved` the game's saved settings.
ViewEditSettings ReadViewEditSettings(const YAML::Node& document, const YAML::Node& saved);

// Why the stitching library would not frame a saved alignment again under those settings, in its own
// words; nothing where it would, as far as this reads, and nothing where the settings did not read.
std::optional<std::string> ViewEditNotFramed(const ViewEditSettings& settings);

// The first of Hugin's tools a reframe runs that is not found: `pano_modify`; then `pano_trafo` where the
// in-process renderer makes the maps, or `nona` and `enblend` where Hugin's does and for a crop by the
// content, which those two render whatever renderer the settings name. Each by the stitching library's rule
// for a tool (HuginProject::ResolveExecutable: HM_PANO_MODIFY, HM_PANO_TRAFO, HM_NONA, HM_ENBLEND, else the
// PATH). Nothing where each is found. A view the in-process renderer declines goes to `nona` and `enblend`
// too, which is known only once the view is rendered: a reframe that then finds one missing leaves the
// game's generation and its request as they were.
std::optional<std::string> ViewEditToolMissing(const ViewEditSettings& settings);

// Why a calibration that is complete is no source of a view edit the configurator would stage for a view
// its launch changes (the canvas width by the line): in the library's words where it has them. The saved
// state has to say `complete` under an owner, with the claim of the solve that made it
// (`backend_generation.invalidation_id`). Nothing where it is one, as far as this reads.
std::optional<std::string> CompleteCalibrationIsNoSource(const YAML::Node& saved);

// The start-up's question of a launch whose game saves a request: why it is not opened, as a refusal's
// words; nothing where the request is this launch's to play. `names_the_width` as ViewEditLine has it.
//   calibrating a game whose view edit is pending: GAME ...
std::optional<std::string> SavedViewEditNotOpened(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    bool another_reference,
    bool names_the_width);

} // namespace hm::application::amd
