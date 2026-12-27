#include "hstream/src/libs/program/ProgramLaunchConfig.h"

#include <unistd.h>

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string_view>

#include <opencv2/imgcodecs.hpp>

#include "hstream/src/libs/program/ProgramBlendSettings.h"
#include "hstream/src/libs/program/ProgramCalibrationGeneration.h"
#include "hstream/src/libs/stitching/CalibrationMatches.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/PlayerFrameInputStore.h"
#include "hstream/src/libs/stitching/PlayerFrameSelection.h"

namespace {
namespace fs = std::filesystem;
void Check(bool condition, const std::string& message) {
  if (!condition)
    throw std::runtime_error(message);
}
void Write(const fs::path& path, const YAML::Node& value) {
  std::ofstream output(path);
  output << value << '\n';
  Check(output.good(), "Cannot write fixture");
}
YAML::Node SelectedPlan(const fs::path& game_dir, YAML::Node& saved, int64_t anchor_ns) {
  namespace st = hm::stitching;
  st::PlayerFrameSelectionPlan plan;
  plan.settings.frame_count = 1;
  for (const char* side : {"left", "right"}) {
    const auto path = game_dir / (std::string(side) + ".mp4");
    if (!fs::exists(path))
      std::ofstream(path) << "camera";
    const auto source = st::BindPlayerFrameSource(path);
    Check(source.ok(), source.status().ToString());
    plan.sources.push_back(*source);
    saved["game"]["videos"][side] = std::vector<std::string>{path.string()};
    saved["game"]["stitching"]["frame_offsets"][side] = 0;
  }
  for (const char* key :
       {"baseline_generation",
        "output_generation",
        "detector_identity",
        "rink_mask_sha256",
        "rink_mask_revision",
        "fieldmask_settings",
        "output_rotation_degrees"})
    plan.context[key] = "retained";
  st::PlayerFrameObservation frame;
  frame.pair.timeline_pts_ns = anchor_ns;
  plan.context["decode_anchor_ns"] = std::to_string(frame.pair.timeline_pts_ns);
  const auto context = st::player_frame_source_context(saved, frame.pair.timeline_pts_ns);
  Check(context.ok(), context.status().ToString());
  plan.context["source_context"] = *context;
  for (int i = 0; i < 2; ++i)
    frame.pair.cameras[i] = {plan.sources[i].path, frame.pair.timeline_pts_ns};
  frame.coverage = {0};
  frame.eligible_people = 1;
  frame.size_band_counts = {1, 0, 0};
  frame.quality = 1;
  plan.selected.push_back(frame);
  const auto fingerprint = st::PlayerFrameSelectionFingerprint(plan);
  Check(fingerprint.ok(), fingerprint.status().ToString());
  plan.fingerprint = *fingerprint;
  return st::PlayerFrameSelectionPlanYaml(plan);
}
hm::stitching::CalibrationMatchSet RetainEditedMatches(const fs::path& game, YAML::Node& saved) {
  namespace st = hm::stitching;
  const auto plan = st::ParsePlayerFrameSelectionPlan(saved["stitching"]["calibration_frame_selection"]);
  Check(plan.ok(), plan.status().ToString());
  st::CalibrationMatchSet set;
  set.selection_fingerprint = plan->fingerprint;
  const auto context = st::CalibrationMatchSourceContext(saved, game);
  Check(context.ok(), context.status().ToString());
  set.source_context = *context;
  const auto matcher = st::resolve_control_point_matcher(saved);
  Check(matcher.ok(), matcher.status().ToString());
  set.matcher = *matcher;
  auto& frame = set.frames.emplace_back();
  for (size_t side = 0; side < 2; ++side) {
    frame.images[side] = game / (side ? "right.png" : "left.png");
    frame.sizes[side] = {8, 8};
    Check(cv::imwrite(frame.images[side].string(), cv::Mat::zeros(frame.sizes[side], CV_8UC3)), "Cannot write still");
    const auto& source = plan->selected.front().pair.cameras[side];
    frame.source_paths[side] = source.path;
    frame.source_seconds[side] = double(source.source_pts_ns) / st::kPlayerFrameSecond;
  }
  frame.matches = {{{1, 2}, {3, 4}, 0.9f}};
  const auto automatic = st::PublishCalibrationMatches(game, set);
  Check(automatic.ok(), automatic.status().ToString());
  set.manual = true;
  set.automatic_fingerprint = *automatic;
  frame.matches.front().left.x = 2;
  const auto edited = st::PublishCalibrationMatches(game, set);
  Check(edited.ok(), edited.status().ToString());
  saved["stitching"]["manual_control_points"] = *edited;
  auto retained = st::LoadCalibrationMatches(game, *edited);
  Check(retained.ok(), retained.status().ToString());
  return *retained;
}
struct Fixture {
  fs::path root;
  Fixture() {
    std::string name = (fs::temp_directory_path() / "hstream-launch-config-XXXXXX").string();
    Check(mkdtemp(name.data()), "Cannot create fixture");
    root = name;
  }
  ~Fixture() {
    std::error_code ignored;
    fs::remove_all(root, ignored);
  }
};
} // namespace

int main(int argc, char** argv) {
  try {
    Check(argc == 5, "Expected baseline, application, camera and inference YAMLs");
    Fixture fixture;
    const auto config_root = fixture.root / "configs", game_root = fixture.root / "games";
    const auto game_dir = game_root / "game", user_dir = fixture.root / ".hstream";
    for (const auto& directory : {config_root, game_dir, game_dir / "_hockeymon", user_dir})
      fs::create_directories(directory);
    fs::copy_file(argv[1], config_root / "baseline.yaml");
    fs::copy_file(argv[2], config_root / "app.yaml");
    fs::copy_file(argv[3], config_root / "play_tracker_config.yaml");
    fs::copy_file(argv[4], config_root / "config_infer_yolov8m_hockey_roles.yaml");
    setenv("HOME", fixture.root.c_str(), 1);
    setenv("HM_CONFIG_ROOT", config_root.c_str(), 1);
    unsetenv("HM_GAME_DIR");
    YAML::Node user = YAML::Load("rink: {camera: {zoom_in_aggressiveness: 37}}");
    user["paths"]["game-root"] = game_root.string();
    user["game"]["videos"] = YAML::Load("{left: [left.mp4], right: [right.mp4]}");
    Write(user_dir / "hstream.yaml", user);
    auto prepare = hm::program::LoadProgramLaunchConfig(
        "game",
        config_root / "app.yaml",
        {"stitching.calibration_frame_count=7"},
        {},
        hm::program::LaunchStages::kPrepareCalibration);
    Check(prepare.ok(), prepare.status().ToString());
    Check(
        prepare->game == game_dir && prepare->saved_game.IsMap() && prepare->saved_game.size() == 0 &&
            prepare->chapters[0].empty() && prepare->chapters[1].empty() && prepare->inference_file.empty() &&
            prepare->configuration.values["stitching"]["calibration_frame_count"].as<int>() == 7,
        "Preparing a fresh calibration did not preserve launch settings or assumed saved sources");
    Check(
        !fs::exists(game_dir / "_hockeymon" / "config.yaml"),
        "Resolving calibration inputs published settings before ownership");
    Check(
        absl::IsFailedPrecondition(hm::program::LoadProgramLaunchConfig("game", config_root / "app.yaml", {}).status()),
        "Saved playback accepted a game with no calibration");
    const auto saved_path = game_dir / "_hockeymon" / "config.yaml";
    Check(
        absl::IsAborted(hm::program::ReserveProgramCalibration(*prepare, "superseded", false, 0).status()) &&
            !fs::exists(saved_path),
        "A stale worker created a calibration on a fresh game");
    Write(saved_path, YAML::Load("rink: {edited: true}"));
    Check(
        absl::IsAborted(hm::program::ReserveProgramCalibration(*prepare, {}, false, 0).status()) &&
            YAML::LoadFile(saved_path.string())["rink"]["edited"].as<bool>(),
        "Calibration reservation overwrote a newer game edit");
    fs::remove(saved_path);
    auto reserved = hm::program::ReserveProgramCalibration(*prepare, {}, false, 0);
    Check(reserved.ok(), reserved.status().ToString());
    auto claimed = YAML::LoadFile(saved_path.string());
    const auto stamp = claimed["hstream_ui"]["stitching_calibration"];
    Check(
        !reserved->alignment_complete && !reserved->owner.empty() && stamp["status"].as<std::string>() == "pending" &&
            stamp["frame_count"].as<int>() == 7 &&
            stamp["backend_generation"]["invalidation_id"].as<std::string>() == reserved->owner,
        "Fresh calibration did not atomically reserve the requested generation and sampling plan");
    Check(
        !static_cast<const YAML::Node&>(claimed)["stitching"]["stitch_frame_time"] &&
            stamp["backend_generation"]["stitch_frame_time"].as<std::string>() == "00:00:00",
        "Reservation pinned an inherited game setting or lost the solve's reference time");
    const auto prepare_options = [&](const std::vector<std::string>& options = {}) {
      return hm::program::LoadProgramLaunchConfig(
          "game", config_root / "app.yaml", options, {}, hm::program::LaunchStages::kPrepareCalibration);
    };
    auto retry = prepare_options();
    Check(retry.ok(), retry.status().ToString());
    Check(
        stamp["backend_generation"]["playback_start_ns"].as<uint64_t>() == 0 &&
            absl::IsAborted(
                hm::program::ReserveProgramCalibration(*retry, reserved->owner, false, 1000000000).status()) &&
            YAML::Dump(claimed) == YAML::Dump(YAML::LoadFile(saved_path.string())),
        "A different Playback start changed the first pair of the same zero-reference solve");
    auto native = YAML::Clone(claimed);
    auto native_claim = native["hstream_ui"]["stitching_calibration"]["backend_generation"];
    native_claim.remove("stitch_frame_time");
    native_claim.remove("playback_start_ns");
    const auto native_binding =
        hm::stitching::bind_stitching_capture_reference(native, reserved->owner, 0, 270000000000);
    Check(native_binding.ok(), native_binding.ToString());
    Write(saved_path, native);
    auto other_reference = prepare_options({"stitching.stitch_frame_time=00:01:00"});
    Check(other_reference.ok(), other_reference.status().ToString());
    Check(
        absl::IsAborted(
            hm::program::ReserveProgramCalibration(*other_reference, reserved->owner, false, 270000000000).status()) &&
            YAML::Dump(native) == YAML::Dump(YAML::LoadFile(saved_path.string())),
        "An AMD retry changed a native solve from Playback start to a different reference");
    auto pending = YAML::Clone(claimed);
    auto pending_stamp = pending["hstream_ui"]["stitching_calibration"];
    pending_stamp.remove("frame_count");
    pending_stamp["backend_generation"].remove("playback_start_ns");
    pending_stamp.remove("control_points");
    pending["stitching"]["calibration_frame_count"] = 3;
    pending["stitching"]["control_point_limit"] = 400;
    Write(saved_path, pending);
    for (const std::string option : {"stitching.calibration_frame_count=7", "stitching.control_point_limit=350"}) {
      auto conflict = prepare_options({option});
      Check(conflict.ok(), conflict.status().ToString());
      Check(
          absl::IsAborted(hm::program::ReserveProgramCalibration(*conflict, reserved->owner, false, 0).status()) &&
              YAML::Dump(pending) == YAML::Dump(YAML::LoadFile(saved_path.string())),
          "An override replaced a pending calibration's private sampling controls");
    }
    pending["stitching"].remove("control_point_limit");
    Write(saved_path, pending);
    auto inherited = prepare_options({"stitching.control_point_limit=425"});
    Check(inherited.ok(), inherited.status().ToString());
    const auto bound = hm::program::ReserveProgramCalibration(*inherited, reserved->owner, false, 123000000);
    Check(bound.ok(), bound.status().ToString());
    const auto bound_stamp = YAML::LoadFile(saved_path.string())["hstream_ui"]["stitching_calibration"];
    Check(
        bound->owner == reserved->owner && bound_stamp["frame_count"].as<int>() == 3 &&
            bound_stamp["control_points"].as<int>() == 425 &&
            bound_stamp["backend_generation"]["playback_start_ns"].as<uint64_t>() == 123000000,
        "Legacy pending calibration did not bind its saved count and effective point budget");
    Write(saved_path, claimed);
    user["stitching"]["stitch_frame_time"] = "00:00:09";
    Write(user_dir / "hstream.yaml", user);
    auto changed = prepare_options();
    Check(changed.ok(), changed.status().ToString());
    Check(
        absl::IsAborted(hm::program::ReserveProgramCalibration(*changed, reserved->owner, false, 0).status()) &&
            YAML::Dump(claimed) == YAML::Dump(YAML::LoadFile(saved_path.string())),
        "A change to the inherited reference time redefined a pending solve");
    auto saved_view = YAML::Clone(claimed);
    auto view_state = saved_view["hstream_ui"]["stitching_calibration"];
    view_state["reframe"]["source_owner"] = reserved->owner;
    view_state["reframe"]["desired_owner"] = "view-owner";
    view_state["reframe"]["source_backend_generation"] = YAML::Clone(stamp["backend_generation"]);
    view_state["invalidation_id"] = "view-owner";
    view_state["stale_from"] = "canvas";
    view_state.remove("backend_generation");
    Write(saved_path, saved_view);
    auto changed_view = prepare_options({"stitching.stitch_frame_time=00:00:15"});
    Check(changed_view.ok(), changed_view.status().ToString());
    Check(
        absl::IsAborted(hm::program::ReserveProgramCalibration(*changed_view, "view-owner", false, 0).status()) &&
            YAML::Dump(saved_view) == YAML::Dump(YAML::LoadFile(saved_path.string())),
        "An explicit runtime override silently changed a saved view's source reference");
    auto reviewed = prepare_options();
    Check(reviewed.ok(), reviewed.status().ToString());
    const auto conflicting_reference =
        hm::program::ReserveProgramCalibration(*reviewed, "view-owner", false, 0, "00:00:15");
    Check(
        absl::IsAborted(conflicting_reference.status()) &&
            YAML::Dump(saved_view) == YAML::Dump(YAML::LoadFile(saved_path.string())),
        "A conflicting --stitch-frame-time must stop a saved view before publishing its reservation");
    const auto view_generation = hm::program::ReserveProgramCalibration(*reviewed, "view-owner", false, 2000000000);
    Check(view_generation.ok(), view_generation.status().ToString());
    Check(
        reviewed->configuration.values["stitching"]["stitch_frame_time"].as<std::string>() == "00:00:00" &&
            !static_cast<const YAML::Node&>(reviewed->saved_game)["stitching"]["stitch_frame_time"],
        "Resuming a saved view lost its source reference or wrote it as a private preference");
    Write(saved_path, claimed);
    user.remove("stitching");
    Write(user_dir / "hstream.yaml", user);
    auto restart = hm::program::LoadProgramLaunchConfig(
        "game", config_root / "app.yaml", {}, {}, hm::program::LaunchStages::kPrepareCalibration);
    Check(restart.ok(), restart.status().ToString());
    const auto resumed = hm::program::ReserveProgramCalibration(*restart, reserved->owner, false, 0);
    Check(resumed.ok(), resumed.status().ToString());
    Check(resumed->owner == reserved->owner && !resumed->alignment_complete, "Retry changed the pending generation");
    auto pending_mask = YAML::Clone(claimed);
    pending_mask["hstream_ui"]["stitching_calibration"]["stale_from"] = "rink-mask";
    pending_mask["hstream_ui"]["stitching_calibration"]["artifacts_invalidated"] = true;
    Write(saved_path, pending_mask);
    auto forced_launch = prepare_options();
    Check(forced_launch.ok(), forced_launch.status().ToString());
    const auto pinned_mask = hm::program::ReserveProgramCalibration(*forced_launch, reserved->owner, true, 0);
    Check(
        absl::IsAborted(pinned_mask.status()) &&
            YAML::Dump(YAML::LoadFile(saved_path.string())) == YAML::Dump(pending_mask),
        "A pinned force request claimed a mask-only generation");
    const auto forced = hm::program::ReserveProgramCalibration(*forced_launch, {}, true, 0);
    Check(forced.ok(), forced.status().ToString());
    Check(
        forced->owner != reserved->owner && forced->cleanup == hm::stitching::StitchingCalibrationCleanup::kAll &&
            forced_launch->saved_game["hstream_ui"]["stitching_calibration"]["stale_from"].as<std::string>() == "input",
        "Standalone force reused a pending alignment");
    auto staged_force = prepare_options();
    Check(staged_force.ok(), staged_force.status().ToString());
    const auto pinned_force = hm::program::ReserveProgramCalibration(*staged_force, forced->owner, true, 0);
    Check(
        pinned_force.ok() && pinned_force->owner == forced->owner &&
            pinned_force->cleanup == hm::stitching::StitchingCalibrationCleanup::kAll,
        "The desktop could not resume its staged forced calibration");
    claimed["hstream_ui"]["stitching_calibration"]["status"] = "complete";
    claimed["hstream_ui"]["stitching_calibration"]["rink_mask_status"] = "pending";
    claimed["game"]["videos"] = YAML::Load("{left: [left.mp4], right: [right.mp4]}");
    claimed["game"]["stitching"]["frame_offsets"] = YAML::Load("{left: 1.25, right: 0}");
    for (const auto& name : hm::stitching::required_stitch_artifact_names())
      std::ofstream(saved_path.parent_path() / name) << "metadata-only fixture";
    std::ofstream(saved_path.parent_path() / "seam_file.png") << "seam";
    const auto provenance = saved_path.parent_path() / hm::stitching::kStitchCanvasProvenanceArtifact;
    const auto write_canvas = [&](bool capped) {
      std::ofstream(provenance)
          << "version=2\nmax-output-width=" << (capped ? 1024 : 0)
          << "\nmax-canvas-dimension=0\nsource-canvas-width=2048\nsource-canvas-height=1024\ncanvas-width="
          << (capped ? 1024 : 2048) << "\ncanvas-height=" << (capped ? 512 : 1024)
          << "\nmax-output-width-applied=" << capped << "\nmax-canvas-dimension-applied=0\n";
    };
    write_canvas(false);
    Write(saved_path, claimed);
    restart = hm::program::LoadProgramLaunchConfig(
        "game", config_root / "app.yaml", {}, {}, hm::program::LaunchStages::kPrepareCalibration);
    Check(restart.ok(), restart.status().ToString());
    const auto mask_resume = hm::program::ReserveProgramCalibration(*restart, reserved->owner, false, 1000000000);
    Check(mask_resume.ok(), mask_resume.status().ToString());
    Check(
        mask_resume->alignment_complete && mask_resume->owner == reserved->owner &&
            mask_resume->cleanup == hm::stitching::StitchingCalibrationCleanup::kNone,
        "Mask-only retry discarded the completed alignment");
    // The same owner can still have an edited document when the mask opens its cameras.
    const auto reserved_sources = YAML::Clone(restart->saved_game);
    for (bool change_offset : {false, true}) {
      auto edited = YAML::Clone(reserved_sources);
      if (change_offset)
        edited["game"]["stitching"]["frame_offsets"]["left"] = 3.25;
      else
        edited["game"]["videos"]["right"] = std::vector<std::string>{"other.mp4"};
      Write(saved_path, edited);
      const auto cameras = hm::program::LoadProgramLaunchConfig(
          "game", config_root / "app.yaml", {}, {}, hm::program::LaunchStages::kStitching);
      Check(cameras.ok(), cameras.status().ToString());
      Check(
          hm::program::ValidateSavedCalibrationSources(*cameras, cameras->saved_game).ok() &&
              absl::IsFailedPrecondition(hm::program::ValidateSavedCalibrationSources(*cameras, reserved_sources)),
          "A camera edit after reservation was accepted for a cached mask");
    }
    Write(saved_path, reserved_sources);
    const auto play = [&](const std::vector<std::string>& options = {}) {
      return hm::program::LoadProgramLaunchConfig(
          "game", config_root / "app.yaml", options, {}, hm::program::LaunchStages::kProgramOrCalibration);
    };
    auto completed = YAML::Clone(claimed);
    completed["rink"]["mask_frame"]["selection"] = "-00:00:01";
    completed["hstream_ui"]["stitching_calibration"]["rink_mask_status"] = "omitted";
    Write(saved_path, completed);
    std::ofstream(saved_path.parent_path() / "rink_mask_0.png") << "previous mask";
    const auto omitted = play();
    Check(
        omitted.ok() && omitted->stages == hm::program::LaunchStages::kPrepareCalibration,
        "Play skipped a previously omitted ice mask");
    completed["hstream_ui"]["stitching_calibration"]["rink_mask_status"] = "complete";
    Write(saved_path, completed);
    const auto ready = play();
    Check(
        ready.ok() && ready->stages == hm::program::LaunchStages::kProgram,
        "Ordinary Play should defer content validation until the actual artifact load");
    const auto equivalent_mask = play({"stitching.rink_mask_frame_time=-1"});
    Check(
        equivalent_mask.ok() && equivalent_mask->stages == hm::program::LaunchStages::kProgram,
        "Equivalent mask times made Play restart calibration");
    const auto changed_mask = play({"stitching.rink_mask_frame_time=auto"});
    Check(
        changed_mask.ok() && changed_mask->stages == hm::program::LaunchStages::kPrepareCalibration,
        "Cached Play ignored a different requested mask frame");
    auto generated = YAML::Clone(completed);
    generated["stitching"]["rink_mask_frame_time"] = "-00:00:01";
    generated["hstream_ui"]["generated_rink_mask_frame_time"]["generated"] = "-00:00:01";
    Write(saved_path, generated);
    user["stitching"]["rink_mask_frame_time"] = "auto";
    Write(user_dir / "hstream.yaml", user);
    const auto inherited_mask = play();
    Check(
        inherited_mask.ok() && inherited_mask->stages == hm::program::LaunchStages::kPrepareCalibration &&
            inherited_mask->configuration.values["stitching"]["rink_mask_frame_time"].as<std::string>() == "auto",
        "A worker's materialized mask selection hid the current Defaults");
    user.remove("stitching");
    Write(user_dir / "hstream.yaml", user);
    Write(saved_path, completed);
    const auto wide = play({"stitching.max_output_width=4096"});
    Check(
        wide.ok() && wide->stages == hm::program::LaunchStages::kProgram,
        "A width that leaves the full canvas unchanged should use the saved alignment");
    write_canvas(true);
    const auto same_width = play({"pipeline.hmstitcher.properties.max-output-width=1024"});
    Check(
        same_width.ok() && same_width->stages == hm::program::LaunchStages::kProgram,
        "The saved canvas was needlessly rebuilt at the same effective limit");
    auto uncapped = play();
    Check(
        uncapped.ok() && uncapped->stages == hm::program::LaunchStages::kPrepareCalibration,
        "Removing the applied width cap did not prepare a full-size canvas");
    auto narrower = play({"pipeline.hmstitcher.properties.max-output-width=512"});
    Check(
        narrower.ok() && narrower->stages == hm::program::LaunchStages::kPrepareCalibration,
        "An oversized saved canvas was selected for ordinary Play");
    const auto rebuild = [&](const YAML::Node& state) {
      Write(saved_path, state);
      auto launch = prepare_options({"stitching.max_output_width=512"});
      Check(launch.ok(), launch.status().ToString());
      const auto pinned = hm::program::ReserveProgramCalibration(*launch, reserved->owner, false, 0);
      Check(
          absl::IsAborted(pinned.status()) && YAML::Dump(YAML::LoadFile(saved_path.string())) == YAML::Dump(state),
          "A pinned calibration was replaced with an incompatible canvas");
      const auto resize = hm::program::ReserveProgramCalibration(*launch, {}, false, 0);
      Check(resize.ok(), resize.status().ToString());
      Check(
          resize->owner != reserved->owner && !resize->alignment_complete &&
              resize->cleanup == hm::stitching::StitchingCalibrationCleanup::kControlPoints,
          "Resizing the canvas did not reserve a fresh solve with the synchronized inputs");
    };
    rebuild(completed);
    auto mask_only = YAML::Clone(completed);
    auto mask_state = mask_only["hstream_ui"]["stitching_calibration"];
    mask_state["status"] = mask_state["rink_mask_status"] = "pending";
    mask_state["stale_from"] = "rink-mask";
    mask_state["artifacts_invalidated"] = true;
    rebuild(mask_only);
    Write(saved_path, completed);
    fs::remove(provenance);
    auto legacy_maps = play();
    Check(
        legacy_maps.ok() && legacy_maps->stages == hm::program::LaunchStages::kPrepareCalibration,
        "Alignment without canvas provenance must regenerate before playback");
    const auto migration = hm::program::ReserveProgramCalibration(*legacy_maps, {}, false, 0);
    Check(
        migration.ok() && !migration->alignment_complete && migration->owner != reserved->owner &&
            migration->cleanup == hm::stitching::StitchingCalibrationCleanup::kControlPoints,
        "Playback selected a provenance-less alignment for reuse");
    Write(saved_path, completed);
    write_canvas(false);
    const auto map = saved_path.parent_path() / "mapping_0001_y.tif";
    fs::remove(map);
    auto missing_map = play();
    Check(
        missing_map.ok() && missing_map->stages == hm::program::LaunchStages::kPrepareCalibration,
        "Missing alignment map did not restart preparation");
    const auto unchanged = YAML::Dump(YAML::LoadFile(saved_path.string()));
    Check(
        absl::IsAborted(hm::program::ReserveProgramCalibration(*missing_map, reserved->owner, false, 0).status()) &&
            unchanged == YAML::Dump(YAML::LoadFile(saved_path.string())),
        "A worker pinned to a missing alignment was allowed to replace it");
    const auto replacement_map = hm::program::ReserveProgramCalibration(*missing_map, {}, false, 0);
    Check(
        replacement_map.ok() && !replacement_map->alignment_complete && replacement_map->owner != reserved->owner &&
            replacement_map->cleanup == hm::stitching::StitchingCalibrationCleanup::kControlPoints &&
            missing_map->saved_game["hstream_ui"]["stitching_calibration"]["status"].as<std::string>() == "pending",
        "A missing map did not reserve a fresh alignment generation");
    auto edited_game = YAML::Clone(completed);
    auto edited_state = edited_game["hstream_ui"]["stitching_calibration"];
    edited_state["frame_count"] = 1;
    edited_state.remove("backend_generation"); // Older completed solves did not reserve these choices.
    edited_game["stitching"]["calibration_frame_count"] = 1;
    edited_game["stitching"]["calibration_frame_selection"] = SelectedPlan(game_dir, edited_game, 0);
    const std::string manual(64, 'a');
    edited_game["stitching"]["manual_control_points"] = manual;
    Write(saved_path, edited_game);
    auto edited_launch = play();
    Check(edited_launch.ok(), edited_launch.status().ToString());
    const auto retained = hm::program::ReserveProgramCalibration(*edited_launch, {}, false, 0);
    Check(retained.ok(), retained.status().ToString());
    Check(
        retained->cleanup == hm::stitching::StitchingCalibrationCleanup::kControlPoints &&
            edited_launch->saved_game["stitching"]["manual_control_points"].as<std::string>() == manual &&
            YAML::Dump(edited_launch->saved_game["stitching"]["calibration_frame_selection"]) ==
                YAML::Dump(edited_game["stitching"]["calibration_frame_selection"]),
        "Replacing missing maps discarded edited matches or selected frames");
    Write(saved_path, completed);
    fs::create_symlink("unrelated-file", map);
    Check(absl::IsFailedPrecondition(play().status()), "Dangling alignment symlink was treated as a missing map");
    fs::remove(map);
    std::ofstream(map) << "map";
    auto no_offset = YAML::Clone(completed);
    no_offset["game"]["stitching"]["frame_offsets"].remove("right");
    Write(saved_path, no_offset);
    auto missing_offset = play();
    Check(
        missing_offset.ok() && missing_offset->stages == hm::program::LaunchStages::kPrepareCalibration,
        "Saved cameras without both offsets skipped synchronization");
    const auto resync = hm::program::ReserveProgramCalibration(*missing_offset, {}, false, 0);
    Check(
        resync.ok() && !resync->alignment_complete && resync->owner != reserved->owner,
        "Missing synchronization reused the completed solve");
    no_offset["game"]["stitching"]["frame_offsets"]["right"] = "bad";
    Write(saved_path, no_offset);
    Check(absl::IsInvalidArgument(play().status()), "Corrupt camera offsets were treated as missing");
    no_offset["stitching"]["frame_offsets"] = YAML::Load("{right: 0.25}");
    no_offset["game"]["stitching"]["frame_offsets"].remove("right");
    Write(saved_path, no_offset);
    const auto inherited_offset = play();
    Check(
        inherited_offset.ok() && inherited_offset->stages == hm::program::LaunchStages::kProgram &&
            inherited_offset->frame_offsets[1] == .25,
        "Legacy synchronization fallback was lost");
    auto old_mask = YAML::Clone(claimed);
    old_mask["hstream_ui"]["stitching_calibration"]["backend_generation"].remove("stitch_frame_time");
    Write(saved_path, old_mask);
    auto mask_config = prepare_options({"stitching.stitch_frame_time=00:02:00"});
    Check(mask_config.ok(), mask_config.status().ToString());
    Check(
        absl::IsAborted(hm::program::ReserveProgramCalibration(*mask_config, reserved->owner, false, 0).status()),
        "An unrecorded historical reference could be replaced during mask-only repair");
    mask_config = prepare_options();
    Check(mask_config.ok(), mask_config.status().ToString());
    const auto historical_mask = hm::program::ReserveProgramCalibration(*mask_config, reserved->owner, false, 0);
    Check(historical_mask.ok(), historical_mask.status().ToString());
    Check(
        historical_mask->alignment_complete &&
            !hm::stitching::bound_stitch_frame_time(YAML::LoadFile(saved_path.string())),
        "A mask repair certified a historical alignment time without evidence");
    auto historical = YAML::Clone(claimed);
    auto history = historical["hstream_ui"]["stitching_calibration"];
    history.remove("invalidation_id");
    history.remove("backend_generation");
    Write(saved_path, historical);
    auto legacy = prepare_options();
    Check(legacy.ok(), legacy.status().ToString());
    auto replacement = hm::program::ReserveProgramCalibration(*legacy, {}, false, 0);
    Check(replacement.ok(), replacement.status().ToString());
    Check(
        !replacement->alignment_complete && replacement->owner != reserved->owner &&
            replacement->cleanup == hm::stitching::StitchingCalibrationCleanup::kAll &&
            YAML::LoadFile(saved_path.string())["hstream_ui"]["stitching_calibration"]["status"].as<std::string>() ==
                "pending",
        "An ownerless completed calibration retained unauthenticated alignment under a new owner");

    auto selected = YAML::Clone(claimed);
    auto selection_stamp = selected["hstream_ui"]["stitching_calibration"];
    selection_stamp["status"] = "pending";
    selection_stamp["frame_count"] = 1;
    selection_stamp.remove("backend_generation"); // A pending reservation from before immutable choices.
    selected["stitching"]["calibration_frame_count"] = 1;
    selected["stitching"]["stitch_frame_time"] = "00:00:05.000";
    selected["stitching"]["calibration_frame_selection"] = SelectedPlan(game_dir, selected, 5 * hm::stitching::kPlayerFrameSecond);
    Write(saved_path, selected);
    auto original_selection = prepare_options({"stitching.stitch_frame_time=00:00:05"});
    Check(original_selection.ok(), original_selection.status().ToString());
    const auto kept_selection = hm::program::ReserveProgramCalibration(*original_selection, reserved->owner, false, 0);
    Check(kept_selection.ok(), kept_selection.status().ToString());
    Check(
        YAML::LoadFile(saved_path.string())["stitching"]["stitch_frame_time"].as<std::string>() == "00:00:05.000",
        "Resuming rewrote the reference spelling bound by a selected-frame plan");

    selected["stitching"].remove("stitch_frame_time");
    selected["stitching"]["calibration_frame_selection"] = SelectedPlan(game_dir, selected, 5 * hm::stitching::kPlayerFrameSecond);
    Check(hm::stitching::validate_player_frame_selection_sources(selected).ok(), "Invalid historical frame selection");
    const auto edited = RetainEditedMatches(game_dir, selected);
    Check(hm::stitching::ValidateCalibrationMatchInputs(edited, selected, game_dir, 1).ok(), "Invalid retained edit");
    Write(saved_path, selected);
    user["stitching"]["stitch_frame_time"] = "00:00:10";
    Write(user_dir / "hstream.yaml", user);
    auto changed_scan = prepare_options();
    Check(changed_scan.ok(), changed_scan.status().ToString());
    Check(
        absl::IsAborted(hm::program::ReserveProgramCalibration(*changed_scan, reserved->owner, false, 0).status()) &&
            YAML::Dump(YAML::LoadFile(saved_path.string())) == YAML::Dump(selected),
        "Changing Defaults moved an inherited pending scan to a new reference");
    auto inherited_selection = prepare_options({"stitching.stitch_frame_time=00:00:05.000"});
    Check(inherited_selection.ok(), inherited_selection.status().ToString());
    const auto kept_inherited = hm::program::ReserveProgramCalibration(*inherited_selection, reserved->owner, false, 0);
    Check(kept_inherited.ok(), kept_inherited.status().ToString());
    const auto after_reserve = YAML::LoadFile(saved_path.string());
    Check(
        hm::stitching::bound_stitch_frame_time(after_reserve) == "00:00:05" &&
            !after_reserve["stitching"]["stitch_frame_time"] &&
            hm::stitching::validate_player_frame_selection_sources(after_reserve).ok(),
        "Reserving the inherited reference invalidated the pending frame selection");
    Check(
        after_reserve["stitching"]["manual_control_points"].as<std::string>() == edited.fingerprint &&
            hm::stitching::ValidateCalibrationMatchInputs(edited, after_reserve, game_dir, 1).ok(),
        "Reserving the inherited reference invalidated edits to the promoted frames");
    auto changed_offsets = YAML::Clone(after_reserve);
    changed_offsets["game"]["stitching"]["frame_offsets"]["right"] = 1;
    Check(
        absl::IsFailedPrecondition(hm::stitching::ValidateCalibrationMatchInputs(edited, changed_offsets, game_dir, 1)),
        "A different synchronized pair retained the same manual matches");
    Write(saved_path, selected);
    user["stitching"]["stitch_frame_time"] = "00:00:05.000";
    Write(user_dir / "hstream.yaml", user);
    auto same_scan = prepare_options();
    Check(same_scan.ok(), same_scan.status().ToString());
    const auto resumed_scan = hm::program::ReserveProgramCalibration(*same_scan, reserved->owner, false, 0);
    Check(resumed_scan.ok(), resumed_scan.status().ToString());
    user.remove("stitching");
    Write(user_dir / "hstream.yaml", user);

    for (const bool in_game : {true, false}) {
      YAML::Node older(YAML::NodeType::Map);
      older["stitching"]["camera_fov"]["horizontal_fov"] = 112;
      Write(saved_path, in_game ? older : YAML::Load("{}"));
      auto explicit_optics = prepare_options(
          in_game ? std::vector<std::string>() : std::vector<std::string>{"stitching.camera_fov.horizontal_fov=112"});
      Check(explicit_optics.ok(), explicit_optics.status().ToString());
      const auto optics_reservation = hm::program::ReserveProgramCalibration(*explicit_optics, {}, false, 0);
      Check(optics_reservation.ok(), optics_reservation.status().ToString());
      const auto camera = hm::stitching::read_stitch_camera_selection(explicit_optics->configuration.values);
      Check(camera.ok(), camera.status().ToString());
      Check(
          !camera->automatic_fov() && camera->horizontal_fov == 112,
          "Automatic recording optics replaced explicitly supplied camera field of view");
    }
    YAML::Node game = YAML::Load(
        "game:\n  videos: {left: [left0.mp4, left1.mp4], right: [right.mp4]}\n"
        "  stitching: {frame_offsets: {left: 2.5, right: 0}}\n"
        "rink: {camera: {zoom_in_aggressiveness: 61}}\n");
    Write(game_dir / "_hockeymon" / "config.yaml", game);
    const auto load = [&](const std::vector<std::string>& options = {}) {
      return hm::program::LoadProgramLaunchConfig("game", config_root / "app.yaml", options);
    };
    auto result = load();
    Check(result.ok(), result.status().ToString());
    Check(
        result->game == game_dir && result->chapters[0].size() == 2 &&
            result->chapters[0][1] == game_dir / "left1.mp4" && result->frame_offsets[0] == 2.5,
        "Saved chapters or fractional synchronization changed");
    Check(result->camera["zoom-in-aggressiveness"].as<int>() == 61, "Game camera tuning did not override user tuning");
    Check(
        result->camera_file == fs::canonical(config_root / "play_tracker_config.yaml"),
        "The camera file the launch read is not named: " + result->camera_file.string());
    // The launch keeps the text of the three files it parsed, byte for byte.
    const auto bytes = [](const fs::path& file) {
      std::ifstream input(file, std::ios::binary);
      return std::string((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    };
    Check(
        !result->application_text.empty() && result->application_text == bytes(config_root / "app.yaml") &&
            !result->camera_text.empty() && result->camera_text == bytes(result->camera_file) &&
            !result->inference_text.empty() && result->inference_text == bytes(result->inference_file),
        "The launch did not keep the text of a file it read");
    Check(!result->tiling, "Baseline must leave two-half detection disabled");
    const auto overlay_path = fixture.root / "run,settings=1.yaml";
    auto overlay = YAML::Load(
        "rink: {camera: {zoom_in_aggressiveness: 77}}\n"
        "game: {videos: {left: ['left,0.mp4', 'left=1.mp4']}}\n"
        "playback: {start_seconds: 60}\n");
    Write(overlay_path, overlay);
    const auto run = hm::program::LoadProgramLaunchConfig(
        "game", config_root / "app.yaml", {"hstream_ui.playback_start_time=00:01:02"}, overlay_path);
    Check(run.ok(), run.status().ToString());
    Check(
        run->camera["zoom-in-aggressiveness"].as<int>() == 77 &&
            run->chapters[0] == std::vector<fs::path>{game_dir / "left,0.mp4", game_dir / "left=1.mp4"} &&
            run->configuration.values["playback"]["start_seconds"].as<double>() == 62 &&
            run->configuration.ranks.at("playback.start_seconds") == 3 &&
            YAML::Dump(run->saved_game) == YAML::Dump(game),
        "The run must preserve ordered filenames, apply explicit options last and retain the saved calibration");
    Check(
        hm::program::ValidateSavedCalibrationSources(*result, result->saved_game).ok() &&
            absl::IsFailedPrecondition(hm::program::ValidateSavedCalibrationSources(*run, run->saved_game)),
        "The timed mask must use the ordered chapters of the completed alignment");
    const auto shifted = hm::program::LoadProgramLaunchConfig(
        "game", config_root / "app.yaml", {"game.stitching.frame_offsets.left=5.25"});
    Check(
        shifted.ok() &&
            absl::IsFailedPrecondition(hm::program::ValidateSavedCalibrationSources(*shifted, shifted->saved_game)),
        "Mask-only recovery must reject a launch that changes the saved physical camera offset");
    const auto run_blend = [&](const char* settings, const std::vector<std::string>& options) {
      Write(overlay_path, YAML::Load(settings));
      return hm::program::LoadProgramLaunchConfig("game", config_root / "app.yaml", options, overlay_path);
    };
    const auto native_blend = run_blend(
        "pipeline: {hmstitcher: {blend-mode: alpha, blend-feather-fraction: 0.13}}",
        {"stitching.blend_mode=laplacian,stitching.blend_feather_fraction=0.31"});
    Check(
        native_blend.ok() && native_blend->blend.mode == "alpha" && native_blend->blend.feather_fraction == 0.13,
        "Native blend spellings must win over canonical spellings at the same launch rank");
    const auto override_blend = run_blend(
        "pipeline: {hmstitcher: {blend-mode: alpha, blend-feather-fraction: 0.13}}",
        {"pipeline.hmstitcher.blend-mode=laplacian,pipeline.hmstitcher.blend-feather-fraction=0.31"});
    Check(
        override_blend.ok() && override_blend->blend.mode == "laplacian" &&
            override_blend->blend.feather_fraction == 0.31,
        "A later explicit value must replace the same spelling");
    const auto inherited_blend =
        run_blend("pipeline: {hmstitcher: {blend-mode: null, blend-feather-fraction: null}}", {});
    Check(
        inherited_blend.ok() && inherited_blend->blend.mode == result->blend.mode &&
            inherited_blend->blend.feather_fraction == result->blend.feather_fraction,
        "YAML null in the launch blend layer must inherit the saved setting");
    const auto custom_app = config_root / "custom-application.yaml";
    auto structural = YAML::LoadFile((config_root / "app.yaml").string());
    structural["hmstitcher"]["blend-mode"] = "alpha";
    structural["hmstitcher"]["blend-feather-fraction"] = 0.23;
    Write(custom_app, structural);
    const auto app_blend = hm::program::LoadProgramLaunchConfig("game", custom_app, {});
    Check(
        app_blend.ok() && app_blend->blend.mode == "alpha" && app_blend->blend.feather_fraction == 0.23,
        "An effective structural blend must reach the stitcher");
    const auto reset_blend = hm::program::LoadProgramLaunchConfig("game", custom_app, {}, overlay_path);
    Check(
        reset_blend.ok() && reset_blend->blend.mode == result->blend.mode &&
            reset_blend->blend.feather_fraction == result->blend.feather_fraction,
        "An explicit null must remove the structural blend from the effective configuration");
    const auto invalid_overlay = [&](const fs::path& path) {
      return !hm::program::LoadProgramLaunchConfig("game", config_root / "app.yaml", {}, path).ok();
    };
    const auto text_application = config_root / "app.txt";
    fs::copy_file(config_root / "app.yaml", text_application);
    Check(
        !hm::program::LoadProgramLaunchConfig("game", text_application, {}, overlay_path).ok(),
        "Settings overlay applied to a legacy application filename");
    const auto symlink = fixture.root / "overlay-link";
    fs::create_symlink(overlay_path, symlink);
    Check(invalid_overlay(symlink), "Overlay file symlink accepted");
    fs::resize_file(overlay_path, 16 * 1024 * 1024 + 1);
    Check(invalid_overlay(overlay_path), "Oversize settings overlay accepted");
    for (const char* invalid : {"[left, right]", "bad: [unterminated"}) {
      std::ofstream(overlay_path) << invalid;
      Check(invalid_overlay(overlay_path), "Malformed or non-map settings overlay accepted");
    }

    // These are the angles actually passed to vpplaytracker's native camera
    // constructor, including the mean used by every living box.
    auto expect_camera_angles =
        [&](const YAML::Node& overrides, const std::vector<std::string>& options, float left, float right) {
          Write(game_dir / "_hockeymon" / "config.yaml", hm::config::MergeNodes(YAML::Clone(game), overrides, false));
          const auto loaded = load(options);
          Check(loaded.ok(), loaded.status().ToString());
          Check(loaded->tracker_edge_angles == std::make_pair(left, right), "Incorrect tracker edge rotation");
          for (const auto& box : loaded->camera["live-boxes"])
            Check(
                box["arena-angle-from-vertical"].as<float>() == 0.5f * (left + right),
                "A Program living box did not receive the native representative angle");
        };
    expect_camera_angles(YAML::Load("{}"), {}, 10, 10);
    expect_camera_angles(YAML::Load("rink: {camera: {fixed_edge_rotation_angle: [1.25, -2.5]}}"), {}, 1.25f, -2.5f);
    expect_camera_angles(
        YAML::Load(
            "pipeline: {ds-playtracker: {fixed-edge-rotation-angle: 3,"
            " fixed-edge-rotation-angle-right: 4}, hmplaycropper: {fixed-edge-rotation-angle: 90}}"),
        {},
        3,
        4);
    expect_camera_angles(
        YAML::Load("pipeline: {ds-playtracker: {fixed-edge-rotation-angle-right: 4}}"),
        {"rink.camera.fixed_edge_rotation_angle=2.5"},
        2.5f,
        2.5f);
    expect_camera_angles(
        YAML::Load("rink: {camera: {fixed_edge_rotation_angle: [12, 21]}}"),
        {"pipeline.ds-playtracker.fixed-edge-rotation-angle=-7"},
        -7,
        -7);
    expect_camera_angles(YAML::Load("rink: {camera: {fixed_edge_rotation_angle: null}}"), {}, 10, 10);
    expect_camera_angles(
        YAML::Load(
            "pipeline: {ds-playtracker: {fixed_edge_rotation_angle_left: 8,"
            " private-properties: {fixed-edge-rotation-angle-right: 5},"
            " properties: {fixed_edge_rotation_angle_right: -3}}}"),
        {},
        8,
        -3);
    expect_camera_angles(
        YAML::Load(
            "pipeline: {ds-playtracker: {properties: {plugin-private-config: "
            "'fixed-edge-rotation-angle=20;fixed-edge-rotation-angle-left=-5'}}}"),
        {},
        -5,
        20);
    expect_camera_angles(
        YAML::Load(
            "pipeline: {ds-playtracker: {properties: {plugin-private-config: "
            "'fixed-edge-rotation-angle=20;fixed_edge_rotation_angle_left=-5'}}}"),
        {},
        -5,
        20);
    expect_camera_angles(
        YAML::Load(
            "pipeline: {ds-playtracker: {properties: {plugin-private-config: "
            "'fixed_edge_rotation_angle=20'}}}"),
        {},
        10,
        10);
    expect_camera_angles(
        YAML::Load("pipeline: {ds-playtracker: {private-properties: {fixed_edge_rotation_angle_left: 181}}}"),
        {},
        181,
        10);
    expect_camera_angles(
        YAML::Load(
            "pipeline: {ds-playtracker: {properties: {fixed_edge_rotation_angle_left: -180,"
            " fixed-edge-rotation-angle-right: 180}}}"),
        {},
        -180,
        180);
    expect_camera_angles(
        YAML::Load("pipeline: {ds-playtracker: {properties: {fixed_edge_rotation_angle: ' 0x1p+3 '}}}"), {}, 8, 8);
    expect_camera_angles(
        YAML::Load(
            "stitching: {projection_framing: {rotation_degrees: [0, 4, 0]}}\n"
            "pipeline: {ds-playtracker: {properties: {fixed-edge-rotation-angle-right: 81}}}"),
        {},
        0,
        0);
    Write(game_dir / "_hockeymon" / "config.yaml", game);
    Check(!load({"rink.camera.fixed_edge_rotation_angle=invalid"}).ok(), "Malformed fixed-edge angle accepted");

    for (const char* value : {"181", "-181", "180.0000001", "-180.0000001", "1suffix", "nan", "1e500"}) {
      auto invalid = YAML::Clone(game);
      invalid["pipeline"]["ds-playtracker"]["properties"]["fixed_edge_rotation_angle_right"] = value;
      Write(game_dir / "_hockeymon" / "config.yaml", invalid);
      Check(!load().ok(), std::string("Invalid typed tracker angle accepted: ") + value);
    }

    auto flipped_game = YAML::Clone(game);
    flipped_game["stitching"]["input_cameras"]["left1.mp4"] =
        YAML::Load("{horizontal_fov: 110, vertical_fov: 70, input_lens: {}, flip_horizontal: true}");
    flipped_game["stitching"]["input_cameras"]["left1.mp4"]["input_lens"] =
        YAML::LoadFile((config_root / "baseline.yaml").string())["stitching"]["camera_configs"]["auto"]["input_lens"];
    Write(game_dir / "_hockeymon" / "config.yaml", flipped_game);
    const auto flipped = load();
    Check(flipped.ok(), flipped.status().ToString());
    Check(
        flipped->flips[0] == hm::media::FrameFlip{true, false} && !flipped->flips[1].enabled(),
        "The first selected chapter must identify the camera after sorting its playlist");
    // Filename gaps are advisory. UI confirmation must remain usable on AMD;
    // unattended runners keep their existing noninteractive launch behavior.
    auto missing_chapter = YAML::Clone(game);
    missing_chapter["game"]["videos"]["left"] = YAML::Load("[GX010001.MP4, GX020001.MP4, GX030001.MP4]");
    missing_chapter["game"]["videos"]["right"] = YAML::Load("[GH010002.MP4, GH030002.MP4]");
    Write(game_dir / "_hockeymon" / "config.yaml", missing_chapter);
    const auto warned = load();
    Check(warned.ok() && warned->chapters[1].size() == 2, "Chapter warnings must not reject an AMD launch");
    Write(game_dir / "_hockeymon" / "config.yaml", game);

    game["pipeline"]["primary-gie"]["tiled-inference"] =
        YAML::Load("{enable: 1, tiles: 4, overlap: 0.3, merge-iou: 0.6}");
    Write(game_dir / "_hockeymon" / "config.yaml", game);
    const auto restored_tiling = load();
    Check(
        restored_tiling.ok() && restored_tiling->tiling && restored_tiling->tiling->overlap == 0.3 &&
            restored_tiling->tiling->merge_iou == 0.6f,
        "Saved quadrant selector must retain the two-half enable/overlap/merge preferences");
    const auto disabled_tiling = load({"pipeline.primary-gie.tiled-inference.enable=0"});
    Check(disabled_tiling.ok() && !disabled_tiling->tiling, "Explicit launch override must disable saved tiling");
    Check(load({"pipeline.primary-gie.batch-size=2"}).ok(), "Two-half batch override rejected");
    for (const char* conflict : {"pipeline.primary-gie.batch-size=1", "pipeline.primary-gie.batch-size=4"})
      Check(!load({conflict}).ok(), "Conflicting saved tiling batch accepted");
    game.remove("pipeline");
    Write(game_dir / "_hockeymon" / "config.yaml", game);
    auto overridden = load({"rink.camera.zoom_in_aggressiveness=83"});
    Check(
        overridden.ok() && overridden->camera["zoom-in-aggressiveness"].as<int>() == 83,
        "Launch override did not reach the Program camera");
    Check(
        overridden->saved_game["rink"]["camera"]["zoom_in_aggressiveness"].as<int>() == 61 &&
            YAML::Dump(overridden->saved_game) == YAML::Dump(game),
        "Launch overrides changed the saved game snapshot used for calibration admission");

    // The AMD launch path uses the same editable defaults overlay as NVIDIA.
    const auto defaults_path = fixture.root / ".config/hstream-ui/defaults.yaml";
    fs::create_directories(defaults_path.parent_path());
    game["hstream_ui"]["stitching_calibration"]["frame_count"] = 4;
    Write(game_dir / "_hockeymon" / "config.yaml", game);
    user["pipeline"]["hmstitcher"]["blend-mode"] = "gpu-hard-seam";
    Write(user_dir / "hstream.yaml", user);
    Write(
        defaults_path,
        YAML::Load(
            "rink: {camera: {zoom_in_aggressiveness: 48}}\n"
            "stitching: {blend_mode: alpha, blend_feather_fraction: 0.3, calibration_frame_count: 6}"));
    result = load();
    Check(
        result.ok() && result->camera["zoom-in-aggressiveness"].as<int>() == 61 && result->blend.mode == "alpha" &&
            result->configuration.values["stitching"]["calibration_frame_count"].as<int>() == 4,
        "Game must override Defaults and old native aliases must not override Defaults on AMD");
    game["rink"]["camera"].remove("zoom_in_aggressiveness");
    Write(game_dir / "_hockeymon" / "config.yaml", game);
    result = load();
    Check(
        result.ok() && result->camera["zoom-in-aggressiveness"].as<int>() == 48,
        "AMD camera must inherit UI defaults above legacy preferences");
    auto defaults_camera = YAML::LoadFile(argv[3]);
    defaults_camera["play-tracker"]["zoom-in-aggressiveness"] = 29;
    Write(defaults_path.parent_path() / "default-camera.yaml", defaults_camera);
    Write(defaults_path, YAML::Load("pipeline: {ds-playtracker: {config-file: default-camera.yaml}}"));
    result = load();
    Check(
        result.ok() && result->camera["zoom-in-aggressiveness"].as<int>() == 29,
        "Native Defaults references must resolve beside defaults.yaml");
    YAML::Node frozen_user;
    frozen_user["schema"] = 1;
    frozen_user["source_path"] = defaults_path.string();
    frozen_user["values"] = YAML::LoadFile(defaults_path.string());
    frozen_user["values"]["paths"]["game-root"] = game_root.string();
    const auto frozen_path = fixture.root / "frozen-user.yaml";
    Write(frozen_path, frozen_user);
    Write(defaults_path, YAML::Load("rink: {camera: {zoom_in_aggressiveness: 97}}"));
    setenv("HSTREAM_USER_CONFIG_SNAPSHOT", frozen_path.c_str(), 1);
    result = load();
    Check(
        result.ok() && result->camera["zoom-in-aggressiveness"].as<int>() == 29,
        "AMD frozen user tuning must ignore later edits and preserve relative native-reference provenance");
    unsetenv("HSTREAM_USER_CONFIG_SNAPSHOT");
    Write(defaults_path, YAML::Load("{}"));
    result = load();
    Check(
        result.ok() &&
            result->camera["zoom-in-aggressiveness"].as<int>() ==
                YAML::LoadFile(argv[1])["rink"]["camera"]["zoom_in_aggressiveness"].as<int>(),
        "Empty defaults must restore baseline tuning, not legacy tuning");
    Write(defaults_path, YAML::Load("[]"));
    Check(!load().ok(), "Invalid UI defaults must fail closed on AMD");
    fs::remove(defaults_path);
    user["pipeline"].remove("hmstitcher");
    Write(user_dir / "hstream.yaml", user);
    game["rink"]["camera"]["zoom_in_aggressiveness"] = 61;
    Write(game_dir / "_hockeymon" / "config.yaml", game);

    // Explicit native files preserve same-layer camera values. Higher launch
    // canonical values still win, using the shared NVIDIA mapping contract.
    auto custom_camera = YAML::LoadFile(argv[3]);
    custom_camera["play-tracker"]["zoom-in-aggressiveness"] = 29;
    Write(game_dir / "custom-camera.yaml", custom_camera);
    game["pipeline"]["ds-playtracker"]["config-file"] = "custom-camera.yaml";
    auto custom_inference = YAML::LoadFile(argv[4]);
    custom_inference["property"]["network-mode"] = 2;
    Write(game_dir / "custom-infer.yaml", custom_inference);
    game["pipeline"]["primary-gie"]["config-file"] = "custom-infer.yaml";
    Write(game_dir / "_hockeymon" / "config.yaml", game);
    result = load();
    Check(result.ok(), result.status().ToString());
    Check(
        result->camera["zoom-in-aggressiveness"].as<int>() == 29 &&
            result->camera_file == game_dir / "custom-camera.yaml" &&
            result->camera_text == bytes(game_dir / "custom-camera.yaml") &&
            result->inference_file == game_dir / "custom-infer.yaml" &&
            result->inference_text == bytes(game_dir / "custom-infer.yaml") &&
            result->inference["property"]["network-mode"].as<int>() == 2,
        "Game-relative native selection was ignored");
    overridden = load({"rink.camera.zoom_in_aggressiveness=83"});
    Check(
        overridden.ok() && overridden->camera["zoom-in-aggressiveness"].as<int>() == 83,
        "Higher canonical layer did not override the selected native camera");
    {
      // A camera file that a desktop save generated and the game still records, and that is not there: the
      // launch reads the file's recorded base in its place, and the saved game keeps the name.
      const std::string camera_key = "pipeline.ds-playtracker.config-file";
      const std::string gone = "_hockeymon/hstream-ui/play_tracker_config_gone.yaml";
      auto generated = YAML::Clone(game);
      generated["pipeline"]["ds-playtracker"]["config-file"] = gone;
      generated["hstream_ui"]["generated_runtime_keys"].push_back(camera_key);
      generated["hstream_ui"]["generated_runtime_values"][camera_key] = gone;
      generated["hstream_ui"]["playtracker_config_base"] = "custom-camera.yaml";
      Write(game_dir / "_hockeymon" / "config.yaml", generated);
      // What the launch says on its error output, while this is in scope.
      struct Heard {
        std::ostringstream text;
        std::streambuf* terminal = std::cerr.rdbuf(text.rdbuf());
        ~Heard() {
          std::cerr.rdbuf(terminal);
        }
      };
      const std::string cannot =
          "Play-tracker file " + gone + " cannot be read. A save generated it from this game's settings";
      std::string said;
      {
        Heard heard;
        const auto prepared = hm::program::LoadProgramLaunchConfig(
            "game", config_root / "app.yaml", {}, {}, hm::program::LaunchStages::kPrepareCalibration);
        said = heard.text.str();
        Check(prepared.ok(), prepared.status().ToString());
      }
      Check(
          said.find("Play-tracker file ") == std::string::npos,
          "A launch that prepares the calibration reads no camera file and must say nothing of one: " + said);
      {
        Heard heard;
        (void)load();
        said = heard.text.str();
      }
      Check(
          said == cannot + ", so its recorded base custom-camera.yaml is used instead.\n",
          "A Program launch must say once what it reads in place of the generated camera file: " + said);
      const auto based = load();
      Check(based.ok(), based.status().ToString());
      Check(
          based->camera_file == game_dir / "custom-camera.yaml" &&
              based->camera["zoom-in-aggressiveness"].as<int>() == 29 &&
              based->configuration.ranks.at(camera_key) == 2 && YAML::Dump(based->saved_game) == YAML::Dump(generated),
          "A generated camera file that is gone did not give way to its recorded base, at the game's rank");
      generated["hstream_ui"]["playtracker_config_base"] = YAML::Node(YAML::NodeType::Null);
      Write(game_dir / "_hockeymon" / "config.yaml", generated);
      const auto inherited = load();
      Check(inherited.ok(), inherited.status().ToString());
      // The file below the game is the bundled one; the game's own tuning, written beside the name, is above it.
      Check(
          inherited->camera_file == fs::canonical(config_root / "play_tracker_config.yaml") &&
              inherited->camera["zoom-in-aggressiveness"].as<int>() == 61 &&
              !inherited->configuration.ranks.count(camera_key) &&
              YAML::Dump(inherited->saved_game) == YAML::Dump(generated),
          "A generated camera file with no base did not give way to the configuration the game inherits");
      // A name that the record no longer holds is somebody's own reference, and a missing one still fails.
      generated["hstream_ui"]["generated_runtime_values"][camera_key] = "_hockeymon/hstream-ui/other.yaml";
      Write(game_dir / "_hockeymon" / "config.yaml", generated);
      Check(
          absl::IsNotFound(load().status()), "A missing camera file that no save generated must still stop the launch");
      Write(game_dir / "_hockeymon" / "config.yaml", game);
    }
    game["pipeline"]["hmstitcher"]["blend-mode"] = "laplacian";
    game["pipeline"]["hmstitcher"]["blend-feather-fraction"] = 0.12;
    Write(game_dir / "_hockeymon" / "config.yaml", game);
    // stitching.use_cuda_pano_n picks hm-cupano's N-camera stitcher over the two-camera one: the
    // baseline's value unless a higher layer names one, with the stitcher's own key outranking
    // the canonical key of its layer only.
    result = load();
    Check(
        result.ok() && !result->use_cuda_pano_n && !YAML::LoadFile(argv[1])["stitching"]["use_cuda_pano_n"].as<bool>(),
        "The baseline's stitcher is the two-camera one");
    overridden = load({"stitching.use_cuda_pano_n=true"});
    Check(overridden.ok() && overridden->use_cuda_pano_n, "The launch's N-camera stitcher choice was ignored");
    Check(
        overridden.ok() && result.ok() && overridden->blend.mode == result->blend.mode &&
            overridden->blend.feather_fraction == result->blend.feather_fraction &&
            overridden->chapters == result->chapters,
        "The stitcher choice changed something else of the launch");
    const auto no_boolean = load({"stitching.use_cuda_pano_n=sometimes"});
    Check(
        !no_boolean.ok() &&
            no_boolean.status().message() == "stitching.use_cuda_pano_n is 'sometimes': it has to be true or false",
        "A stitcher choice that is no boolean was not refused by its key and value");
    for (const std::string property : {"use-cuda-pano-n", "use_cuda_pano_n"}) {
      game["pipeline"]["hmstitcher"][property] = 1;
      Write(game_dir / "_hockeymon" / "config.yaml", game);
      result = load();
      Check(result.ok() && result->use_cuda_pano_n, "Saved native " + property + " was ignored");
      overridden = load({"stitching.use_cuda_pano_n=false"});
      Check(overridden.ok() && !overridden->use_cuda_pano_n, "Lower native " + property + " overrode launch choice");
      overridden = load({"stitching.use_cuda_pano_n=false", "pipeline.hmstitcher." + property + "=1"});
      Check(overridden.ok() && overridden->use_cuda_pano_n, "Native " + property + " lost same-layer precedence");
      game["pipeline"]["hmstitcher"].remove(property);
    }
    game["stitching"]["use_cuda_pano_n"] = true;
    Write(game_dir / "_hockeymon" / "config.yaml", game);
    result = load();
    Check(result.ok() && result->use_cuda_pano_n, "Saved canonical use_cuda_pano_n was ignored");
    game["stitching"].remove("use_cuda_pano_n");
    for (const char* alias : {"use-cuda-pano-n", "use_cuda_pano_n"}) {
      for (const bool enabled : {false, true}) {
        game["pipeline"]["hmstitcher"]["private-properties"][alias] = enabled ? 1 : 0;
        Write(game_dir / "_hockeymon" / "config.yaml", game);
        result = load();
        Check(result.ok() && result->use_cuda_pano_n == enabled, "Saved private stitcher alias was ignored");
        overridden = load({enabled ? "stitching.use_cuda_pano_n=false" : "stitching.use_cuda_pano_n=true"});
        Check(overridden.ok() && overridden->use_cuda_pano_n == !enabled, "Private stitcher alias overrode CLI choice");
      }
      game["pipeline"]["hmstitcher"]["private-properties"].remove(alias);
    }
    Write(game_dir / "_hockeymon" / "config.yaml", game);
    // The resolver on layers no launch supplies. The baseline has to hold the key, a YAML null
    // inherits, and within one layer the stitcher's own key outranks its private properties, which
    // outrank the canonical key. A refusal names the spelling that held the value.
    const YAML::Node no_layer(YAML::NodeType::Map);
    const auto pano_n = [&](const char* baseline, const char* higher = "{}") {
      return hm::program::ResolveProgramUseCudaPanoN(
          {YAML::Load(baseline), YAML::Load(higher), no_layer}, no_layer, {});
    };
    Check(!pano_n("{}").ok(), "A baseline without stitching.use_cuda_pano_n was accepted");
    auto layered = pano_n("stitching: {use_cuda_pano_n: true}", "stitching: {use_cuda_pano_n: null}");
    Check(layered.ok() && layered->enabled && layered->rank == 0, "A null stitcher choice did not inherit");
    layered = pano_n("stitching: {use_cuda_pano_n: true}", "stitching: {use_cuda_pano_n: false}");
    Check(layered.ok() && !layered->enabled && layered->rank == 1, "A higher layer's stitcher choice lost");
    layered = pano_n(
        "{stitching: {use_cuda_pano_n: false}, pipeline: {hmstitcher: {private-properties: {use_cuda_pano_n: 1}}}}");
    Check(layered.ok() && layered->enabled, "A private stitcher alias lost to its layer's canonical key");
    layered = pano_n("pipeline: {hmstitcher: {use_cuda_pano_n: 0, private-properties: {use-cuda-pano-n: 1}}}");
    Check(layered.ok() && !layered->enabled, "The stitcher's own key lost to its layer's private alias");
    layered = pano_n(
        "stitching: {use_cuda_pano_n: false}", "pipeline: {hmstitcher: {private-properties: {use-cuda-pano-n: 2}}}");
    Check(
        !layered.ok() &&
            layered.status().message() ==
                "pipeline.hmstitcher.private-properties.use-cuda-pano-n is '2': it has to be true or false",
        "A refused stitcher choice did not name the spelling that held it");
    layered = pano_n("stitching: {use_cuda_pano_n: false}", "pipeline: {hmstitcher: {use-cuda-pano-n: [true]}}");
    Check(
        !layered.ok() &&
            layered.status().message() ==
                "pipeline.hmstitcher.use-cuda-pano-n is not a value: it has to be true or false",
        "A stitcher choice that is no scalar was not refused by its key");
    // The desktop sends the calibration's map renderer with its other options. This launch plays
    // a saved calibration and renders no maps, so it resolves the key with the rest and reads
    // nothing else from it: either renderer leaves the launch what it was.
    result = load();
    for (const char* renderer : {"native", "hugin"}) {
      overridden = load({std::string("stitching.canvas_renderer=") + renderer});
      Check(overridden.ok(), overridden.status().ToString());
      Check(
          overridden->configuration.values["stitching"]["canvas_renderer"].as<std::string>("") == renderer &&
              overridden->blend.mode == result->blend.mode && overridden->chapters == result->chapters &&
              overridden->frame_offsets == result->frame_offsets,
          "The map renderer option changed a launch that renders no maps");
    }
    // A value that names no renderer fails this launch by name, as it fails the NVIDIA one:
    // from an option, and from the saved game, where a null does not inherit either.
    const auto refused = [](const auto& launch) {
      return absl::IsInvalidArgument(launch.status()) &&
          launch.status().message().find("stitching.canvas_renderer must be \"native\" or \"hugin\"") !=
          std::string_view::npos;
    };
    Check(refused(load({"stitching.canvas_renderer=enblend"})), "An unknown map renderer option was accepted");
    for (const char* saved : {"enblend", "~"}) {
      game["stitching"]["canvas_renderer"] = YAML::Load(saved);
      Write(game_dir / "_hockeymon" / "config.yaml", game);
      Check(refused(load()), std::string("A saved map renderer of ") + saved + " was accepted");
    }
    game.remove("stitching");
    Write(game_dir / "_hockeymon" / "config.yaml", game);
    Check(load().ok(), "Removing the saved map renderer did not restore the launch");
    overridden = load({"stitching.blend_mode=alpha,stitching.blend_feather_fraction=0.3"});
    Check(
        overridden.ok() && overridden->blend.mode == "alpha" && overridden->blend.feather_fraction == 0.3,
        "Lower native blend alias overrode the launch layer");
    overridden = load({"stitching.blend_mode=alpha,pipeline.hmstitcher.blend-mode=hard-seam"});
    Check(overridden.ok() && overridden->blend.mode == "gpu-hard-seam", "Native blend lost its same-layer precedence");
    overridden = load({"pipeline.hmstitcher.blend-mode=gpu-hard-seam", "stitching.blend_mode=alpha"});
    Check(
        overridden.ok() && overridden->blend.mode == "gpu-hard-seam",
        "Separate launch groups changed native alias precedence");
    Check(
        !load({"pipeline.primary-gie.config-file=/missing/explicit-infer.yaml"}).ok(),
        "Missing explicit inference selection fell back");
    for (const auto* mode : {"detections", "tracks"}) {
      const auto replay = load(
          {std::string("telemetry.reuse.mode=") + mode,
           "telemetry.reuse.database=/historical.db",
           "pipeline.primary-gie.config-file=/missing/explicit-infer.yaml",
           "pipeline.primary-gie.tiled-inference.enable=1,pipeline.primary-gie.batch-size=1"});
      Check(replay.ok(), replay.status().ToString());
      Check(
          replay->inference.IsMap() && replay->inference.size() == 0 && !replay->tiling,
          "Replay must await the recorded vocabulary without reading current detector settings");
    }

    {
      // A launch repairs a frame selection that a legacy YAML round-trip reformatted, in the saved
      // file, when it reads the game. A cleanup reads the same file and leaves it: it makes the
      // repair in the document it publishes, so that a cleanup it refuses changes nothing.
      namespace st = hm::stitching;
      const auto legacy_dir = game_root / "legacy";
      const auto legacy_path = legacy_dir / "_hockeymon" / "config.yaml";
      fs::create_directories(legacy_path.parent_path());
      YAML::Node legacy;
      auto plan = st::ParsePlayerFrameSelectionPlan(SelectedPlan(legacy_dir, legacy, 5 * st::kPlayerFrameSecond));
      Check(plan.ok(), plan.status().ToString());
      plan->context["output_rotation_degrees"] = "0.000000";
      const auto fingerprint = st::PlayerFrameSelectionFingerprint(*plan);
      Check(fingerprint.ok(), fingerprint.status().ToString());
      plan->fingerprint = *fingerprint;
      const auto image = legacy_dir / "selected.png";
      Check(cv::imwrite(image.string(), cv::Mat::zeros(cv::Size(8, 4), CV_8UC3)), "Cannot write a selected input");
      const auto retained = st::PublishPlayerFrameInputs(legacy_dir, *plan, {{image, image}});
      Check(retained.ok(), retained.ToString());
      auto selection = st::PlayerFrameSelectionPlanYaml(*plan);
      selection["context"]["output_rotation_degrees"] = "0.0";
      legacy["stitching"]["calibration_frame_selection"] = selection;
      legacy["hstream_ui"]["stitching_calibration"] =
          YAML::Load("{status: pending, invalidation_id: capture, control_points: 750, frame_count: 1}");
      const auto degrees_after = [&](hm::program::LaunchStages stages) {
        Write(legacy_path, legacy);
        const auto launch = hm::program::LoadProgramLaunchConfig("legacy", config_root / "app.yaml", {}, {}, stages);
        Check(launch.ok(), launch.status().ToString());
        const auto saved = YAML::LoadFile(legacy_path.string());
        return saved["stitching"]["calibration_frame_selection"]["context"]["output_rotation_degrees"]
            .as<std::string>();
      };
      Check(
          degrees_after(hm::program::LaunchStages::kCleanStitching) == "0.0",
          "A cleanup repaired a legacy frame selection in the saved file when it read the game");
      Check(
          degrees_after(hm::program::LaunchStages::kPrepareCalibration) == "0.000000",
          "A launch did not repair a legacy frame selection when it read the game");
    }

    {
      // A game without a frame selection has nothing to repair. A launch that reads it leaves the
      // file as a person wrote it, comment and all.
      const auto plain_path = game_root / "plain" / "_hockeymon" / "config.yaml";
      fs::create_directories(plain_path.parent_path());
      const std::string written = "# a comment a person wrote\nstitching: {control_point_limit: 300}\n";
      for (const auto stages :
           {hm::program::LaunchStages::kPrepareCalibration, hm::program::LaunchStages::kProgramOrCalibration}) {
        std::ofstream(plain_path) << written;
        const auto launch = hm::program::LoadProgramLaunchConfig("plain", config_root / "app.yaml", {}, {}, stages);
        std::ifstream after(plain_path);
        const std::string saved{std::istreambuf_iterator<char>(after), {}};
        Check(
            saved == written,
            "A launch rewrote the settings of a game without a frame selection when it read the game: " +
                launch.status().ToString());
      }
    }

    {
      // A config.yaml that holds no document is a game without settings for a cleanup alone, which
      // keeps the document as it read it. A launch is told that its game layer is no map, as before.
      const auto empty_dir = game_root / "empty";
      fs::create_directories(empty_dir / "_hockeymon");
      std::ofstream(empty_dir / "_hockeymon" / "config.yaml") << "# No game overrides\n";
      const auto stages = [&](hm::program::LaunchStages stage) {
        return hm::program::LoadProgramLaunchConfig("empty", config_root / "app.yaml", {}, {}, stage);
      };
      const auto cleanup = stages(hm::program::LaunchStages::kCleanStitching);
      Check(cleanup.ok(), cleanup.status().ToString());
      Check(cleanup->saved_game.IsNull(), "A cleanup did not keep the empty document it read");
      const auto launch = stages(hm::program::LaunchStages::kStitching);
      Check(
          absl::IsInvalidArgument(launch.status()) &&
              launch.status().message() == "Program configuration layers must be YAML maps",
          "A launch took an empty config.yaml for a game without settings: " + launch.status().ToString());
    }

    // Older calibrations store synchronization in the top-level section; null
    // in the newer location must not hide that saved data.
    game["stitching"]["frame_offsets"] = YAML::Clone(game["game"]["stitching"]["frame_offsets"]);
    game["game"]["stitching"]["frame_offsets"] = YAML::Load("{left: null, right: null}");
    Write(game_dir / "_hockeymon" / "config.yaml", game);
    result = load();
    Check(result.ok() && result->frame_offsets[0] == 2.5, "Legacy synchronization was not loaded");
    for (const auto* bad : {"-.1", ".nan", ".inf", "null", "[]"}) {
      game["stitching"]["frame_offsets"]["left"] = YAML::Load(bad);
      Write(game_dir / "_hockeymon" / "config.yaml", game);
      Check(!load().ok(), "Invalid synchronization accepted");
    }
    game["stitching"]["frame_offsets"]["left"] = 0;
    game["game"]["videos"]["right"] = YAML::Load("[]");
    Write(game_dir / "_hockeymon" / "config.yaml", game);
    Check(!load().ok(), "Missing saved chapters accepted");
    setenv("HM_CONFIG_ROOT", (fixture.root / "absent").c_str(), 1);
    Check(!load().ok(), "Invalid explicit config root fell back");
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
