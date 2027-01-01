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
  // The width limit of the view the request asks for (`desired_view.max_output_width`; nought is no limit,
  // and a view that names none asks for none). Nothing where it does not read as a whole number.
  std::optional<unsigned long long> desired_width = 0;
};

// Reads it from a game's saved settings: the checks the library's validation begins with (its version, its
// three owners and generation, its four maps, its two stills' hashes), and no more.
ViewEditRecord ReadViewEditRecord(const YAML::Node& saved);

// What of a line decides whether it plays a saved request.
struct ViewEditLine {
  // The owner the line names (`--clean-expected-invalidation-id`), where it names one.
  std::optional<std::string> owner;
  // `--force-reconfigure`: the configurator cancels the request first and makes the alignment again whole
  // (complete_configuration, where a forced line or a clean supersedes the view request). Such a line
  // plays no request and is asked nothing of it.
  bool forced = false;
  // The line's reference is another time than the game's: the configurator's reconciliation publishes a
  // calibration pending from its input.
  bool another_reference = false;
  // The canvas width the launch's own options or overlay name (`stitching.max_output_width`), where they
  // name one. The configurator keeps a request where the launch asks for the view the request asks for, and
  // stages it again for another (hm::stitching::PrepareStitchingReframeIntentLocked, where a request
  // exists): a line that names the request's own width is the request's own line, as after a stop or a
  // failing tool inside a view edit the configurator staged from that line; one that names another is not.
  // Nothing where the line names none; a width that does not read is another than any request's.
  std::optional<unsigned long long> width;
  bool width_unread = false;
};

// The owner the configurator plays a launch's calibration under where a request is saved: the line's where
// it names one, else the saved state's own where that is pending under an owner, else none
// (complete_configuration: `effective_invalidation_id`).
std::string OwnerAViewEditIsPlayedUnder(
    const std::optional<std::string>& line_owner,
    const std::string& saved_status,
    const std::string& saved_owner);

// Why a game's saved request is not this line's to play, in a few words; nothing where it is, and nothing
// where the game saves none, and nothing for a forced line, which cancels the request and plays none.
// `name` is the game's. In this order: a line of another reference, which asks for another calibration of
// the game than the request's; a record that does not read; a line that names another width than the
// request's; a state that is not pending under the request's owner, or is pending from another stage than
// the one that frames; an owner that is not the launch's.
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
};

// Reads them: `document` is the launch as the configurator resolves it.
ViewEditSettings ReadViewEditSettings(const YAML::Node& document);

// Why the application would not frame a saved alignment again under those settings, in the stitching
// library's words; nothing where it would, as far as this reads, and nothing where the settings did not
// read. A canvas that is not the automatic one is refused under the saved review too (`review_pending`):
// the library's reframe and its validation frame an unchanged view of a fixed canvas for a review, which
// the desktop's Save stages, but the call the configurator makes for every launch that finds a request
// passes no review of an unchanged view (hm::stitching::PrepareStitchingReframeIntentLocked), and ends such
// a launch once it has the game.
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
// (`backend_generation.invalidation_id`) and that solve's two numbers, each positive (`control_points`,
// `frame_count`). Nothing where it is one, as far as this reads: the claim against the game's own choices,
// the maps' record, both stills' hashes and a frame plan's retained pictures are the library's to hold
// once the configurator has the game, and a launch they refuse ends there with nothing published.
std::optional<std::string> CompleteCalibrationIsNoSource(const YAML::Node& saved);

// A launch against the layers below its line, as the application's configurator compares the two where a
// calibration is saved as complete and the line is not forced (Configurator::complete_configuration, the
// block that calls hm::stitching::PrepareStitchingReframeIntentLocked; StitchingReframe.cpp,
// prepare_reframe_intent_locked). THE LAYERS, NOT THE MAPS: the baseline, the account's settings and the
// game's own file as it is saved, resolved with neither the line's options nor its overlay
// (ProgramLaunch::BelowTheLine); the launch is the same layers with the choices an earlier calibration
// generated into the game's settings taken back and the line's own rank over them (ProgramLaunch::Restored).
//
//   THE SOLVE first. Where a choice of the solve is not the layers' own, the configurator stages nothing
//   and publishes nothing there. Saved maps that are then not the launch's are not reusable, and the
//   stitcher makes the alignment again from its input, under an owner it reserves: a solve, not a view
//   edit.
//   THE VIEW then: the projection, its parameters, its framing and the width limit. Where the launch's is
//   not the layers' own, a view edit is staged WHATEVER THE SAVED MAPS ARE OF; where it is, one is staged
//   only if the saved maps' limits are not the launch's.
//
// A game the AMD launcher calibrated holds no width of its own (the launcher makes the maps at the width
// its line names and writes none into the game's settings) and no filter of the control points (the
// baseline has both off). So the launcher's own test line, which names both filters on, differs in the
// solve on such a game; and a line without the filters that names a width differs in the view, at the maps'
// own width too, once: the configurator writes the view it frames into the game's settings.
//
// Not read here of the solve, because no layer of a launch the start-up opens can make it differ between
// the two: the saved calibration's two numbers, the frame plan's and the manual points' fingerprints, the
// videos, the offsets, the source's projection and rotation, and the reference (a line's other reference
// is asked before this). And one that cannot be read before the claim: the cameras' optics as the
// configurator resolves them from the recordings before it compares. A game whose recordings no longer give
// the saved optics is a solve the configurator finds once it holds the game.
struct LaunchAgainstItsLayers {
  // The settings read. Where they do not, nothing is said of the launch here: what does not read is another
  // question's to refuse.
  bool read = false;
  // The first choice of the solve the launch's settings give that the layers below the line do not, as
  // "CHOICE: the launch's VALUE, the layers' VALUE"; nothing where each is the layers' own. In the order of
  // the library's snapshot: the matcher, the mapping, the optimizer's switch, the control points'
  // selection, their resolution, their filtering, the provider.
  std::optional<std::string> other_solve;
  // The choice of the view that is not the layers' own, likewise, of the projection, its parameters and its
  // framing; nothing where each is. The width is beside it.
  std::optional<std::string> other_view;
  // The width limit of the launch and of the layers below the line (0: none).
  int width = 0;
  int own_width = 0;
  // The saved maps' record names other limits than the launch's: its width limit is not the launch's
  // number, or its canvas limit is not this host's (hm::stitching::live_stitch_max_canvas_dimension). The
  // two numbers as the record names them, not whether the canvas fits: maps made under a limit that did
  // not narrow them are of that limit. Where the view is the layers' own the configurator stages a view
  // edit for this alone. Nothing where the game has no record or it does not read.
  bool other_limits = false;
};

// Reads it of a resolved launch, with the stitching library's reader for each choice and the launcher's for
// the width.
LaunchAgainstItsLayers CompareLaunchWithItsLayers(const ProgramLaunch& launch);

// What the configurator makes of such a launch.
enum class ViewOfALaunch {
  // Nothing: the solve and the view are the layers' own and the saved maps are the launch's.
  kPlayed,
  // A view edit: the configurator publishes the game pending from the stage that frames, with a request,
  // under the line's owner or a new one, and the launch frames the saved alignment again.
  kFramedAgain,
  // A choice of the solve is not the layers' own and the saved maps are not the launch's: the stitcher makes
  // the alignment again from its input.
  kSolvedAgain,
  // A choice of the solve is not the layers' own and the saved maps are the launch's: nothing is staged and
  // the maps are reused. Whether the launch then plays is the calibration's other rules' to say (a changed
  // choice against the saved calibration's claim: ChoiceIsNotTheSavedCalibrations).
  kOtherSolveSameMaps,
};

// `other_canvas` says that the saved maps do not fit the launch's limits, as the launcher asks it
// (hm::program::SavedProgramCanvasMatchesLaunch): where a choice of the solve is not the layers' own it
// decides between the stitcher's solve and the maps reused. It has no say in a view edit, which the
// configurator stages by the view and by the record's own numbers (`other_limits`).
ViewOfALaunch ViewTheConfiguratorMakes(const LaunchAgainstItsLayers& compared, bool other_canvas);

// The start-up's question of a launch whose game saves a request: why it is not opened, as a refusal's
// words; nothing where the request is this launch's to play. `names_the_width` says that the launch's own
// options or overlay name the canvas width, which is then read from the launch's settings (ViewEditLine).
//   calibrating a game whose view edit is pending: GAME ...
std::optional<std::string> SavedViewEditNotOpened(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    bool another_reference,
    bool names_the_width);

} // namespace hm::application::amd
