#include "hstream/src/libs/stitching/StitchingCalibrationControls.h"

#include <opencv2/imgcodecs.hpp>
#include <unistd.h>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <stdexcept>

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/PlayerFrameSelection.h"

namespace {
std::filesystem::path saved_state(const std::filesystem::path& game) {
  const auto state = game / "_hockeymon";
  std::filesystem::create_directories(state);
  return state;
}
} // namespace

namespace {
namespace st = hm::stitching;
namespace fs = std::filesystem;
void require(bool value, const char* message) {
  if (!value)
    throw std::runtime_error(message);
}
template <class T>
T take(absl::StatusOr<T> value) {
  if (!value.ok())
    throw std::runtime_error(value.status().ToString());
  return std::move(*value);
}
void check(const absl::Status& status) {
  if (!status.ok())
    throw std::runtime_error(status.ToString());
}
void write(const fs::path& path, const std::string& text) {
  fs::create_directories(path.parent_path());
  std::ofstream(path) << text;
}

YAML::Node selected_plan(int count) {
  st::PlayerFrameSelectionPlan plan;
  plan.settings.frame_count = count;
  plan.sources = {{"/selected/left.mp4", 1, 0}, {"/selected/right.mp4", 1, 0}};
  for (const char* key :
       {"source_context",
        "baseline_generation",
        "output_generation",
        "detector_identity",
        "rink_mask_sha256",
        "rink_mask_revision",
        "fieldmask_settings",
        "output_rotation_degrees"})
    plan.context[key] = "retained";
  for (int i = 0; i < count; ++i) {
    st::PlayerFrameObservation frame;
    frame.pair.timeline_pts_ns = i * st::kPlayerFrameSecond;
    for (int camera = 0; camera < 2; ++camera)
      frame.pair.cameras[camera] = {plan.sources[camera].path, frame.pair.timeline_pts_ns};
    frame.coverage = {0};
    frame.eligible_people = 1;
    frame.size_band_counts = {1, 0, 0};
    frame.quality = 1;
    plan.selected.push_back(frame);
  }
  plan.fingerprint = take(st::PlayerFrameSelectionFingerprint(plan));
  return st::PlayerFrameSelectionPlanYaml(plan);
}

YAML::Node baseline(bool selected = false, bool manual = false) {
  auto result = YAML::Clone(take(hm::baseline_config::load()).values);
  result["stitching"]["camera_config"] = "manual";
  result["stitching"]["camera_automation"]["fov"] = false;
  result["stitching"]["camera_automation"]["lens"] = false;
  result["stitching"]["control_point_matcher"] = "akaze";
  result["stitching"]["calibration_frame_count"] = 2;
  auto state = result["hstream_ui"]["stitching_calibration"];
  state["status"] = "complete";
  state["invalidation_id"] = "source-owner";
  state["frame_count"] = 2;
  state["control_points"] = 1500;
  if (selected) {
    result["stitching"]["calibration_frame_selection"] = selected_plan(2);
    result["stitching"]["calibration_frame_inputs_fingerprint"] =
        result["stitching"]["calibration_frame_selection"]["fingerprint"].as<std::string>();
  }
  if (manual) {
    result["stitching"]["manual_control_points"] = std::string(64, 'a');
    state["match_snapshot"] = "manual-evidence";
  }
  result["stitching"]["frame_offsets"]["left"] = 7;
  result["rink"]["mask_frame"]["input_id"] = std::string(64, 'b');
  return result;
}

st::StitchingCalibrationPlan prepare(
    const fs::path& game,
    const YAML::Node& before,
    YAML::Node& desired,
    bool sources = false) {
  return take(
      st::PrepareStitchingCalibrationControlsLocked(
          game,
          take(st::ReadStitchingCalibrationState(before, before)),
          take(st::ReadStitchingCalibrationControls(desired)),
          before,
          desired,
          "new-owner",
          false,
          sources,
          false,
          false,
          desired));
}

void legacy_camera_geometry(const fs::path& game, const std::string& extension) {
  const auto state = saved_state(game);
  const std::string recording = "right." + extension;
  const cv::Mat large(180, 320, CV_8UC3, cv::Scalar::all(0)), small(90, 160, CV_8UC3, cv::Scalar::all(0));
  require(
      cv::imwrite((state / "left.png").string(), large) && cv::imwrite((state / "right.png").string(), large),
      "Could not create representative calibration frames");
  require(cv::imwrite((game / "native.png").string(), small), "Could not create native camera frame");
  const std::string encode = "ffmpeg -nostdin -v error -i '" + (game / "native.png").string() +
      "' -frames:v 1 -c:v libx264 -pix_fmt yuv420p '" + (game / recording).string() + "'";
  require(std::system(encode.c_str()) == 0, "Could not create right camera recording");
  auto before = baseline(true, true);
  before["game"]["videos"]["right"] = YAML::Load("[" + recording + "]");
  auto desired = YAML::Clone(before);
  const auto repair = prepare(game, before, desired);
  require(
      repair.required && repair.start_stage == "input" && repair.cleanup == st::StitchingCalibrationCleanup::kAll &&
          !repair.retain_selected_frames && !repair.retain_manual_matches &&
          desired["stitching"]["frame_offsets"]["left"].as<int>() == 7,
      "Legacy resized capture must restart at native inputs and preserve the audio synchronization");
  require(cv::imwrite((state / "right.png").string(), small), "Could not restore native right frame dimensions");
  before = baseline();
  before["game"]["videos"]["right"] = YAML::Load("[" + recording + "]");
  desired = YAML::Clone(before);
  require(!prepare(game, before, desired).required, "Native-size legacy input must remain reusable");
}

void matrix(const fs::path& game) {
  // Play stages a runtime owner before the CLI reserves its worker tuple.
  for (const int64_t reference : {int64_t{0}, int64_t{-1'000'000'000}}) {
    auto before = baseline();
    before["stitching"]["control_point_matcher"] = "akaze-hamming";
    const auto choices = take(st::read_stitching_backend_choices(before));
    auto source = before["hstream_ui"]["stitching_calibration"];
    source["status"] = "pending";
    check(st::reserve_stitching_backend_generation_in_config(before, "source-owner", choices));
    check(st::bind_stitching_capture_reference(before, "source-owner", reference, 5'000'000'000));
    source["status"] = "complete";
    before["stitching"]["stitch_frame_time"] = *st::bound_stitch_frame_time(before);
    auto saved = YAML::Clone(before);
    saved["stitching"].remove("stitch_frame_time");
    const auto controls = take(st::ReadStitchingCalibrationControls(before));
    const auto stage = [&](const YAML::Node& effective, YAML::Node& game_config) {
      return st::PrepareStitchingCalibrationControlsLocked(
          game, take(st::ReadStitchingCalibrationState(effective, effective)), controls, effective, effective,
          "new-owner", false, false, false, false, game_config);
    };
    require(!take(stage(before, saved)).required, "Unchanged Play unexpectedly requested a new solve");
    check(st::reserve_stitching_backend_generation_in_config(saved, "new-owner", choices));
    require(
        !saved["stitching"]["stitch_frame_time"] &&
            st::bound_stitch_frame_time(saved) == st::bound_stitch_frame_time(before),
        "Runtime reservation lost a completed solve's inherited reference");
    check(st::validate_stitching_capture_reference(saved, "new-owner", reference, 11'000'000'000));
    saved["hstream_ui"]["stitching_calibration"]["status"] = "pending";
    saved["hstream_ui"]["stitching_calibration"]["stale_from"] = "input";
    require(
        st::validate_stitching_capture_reference(saved, "new-owner", reference, 5'000'000'000).ok() &&
            absl::IsAborted(st::bind_stitching_capture_reference(saved, "new-owner", reference, 11'000'000'000)),
        "Missing-map recovery accepted a different capture after unchanged Play");

    for (const auto* stage_name : {"input", "features"}) {
      auto pending = YAML::Clone(before);
      auto state = pending["hstream_ui"]["stitching_calibration"];
      state["status"] = "pending";
      state["stale_from"] = stage_name;
      state["artifacts_invalidated"] = true;
      auto retry = YAML::Clone(pending);
      retry["stitching"].remove("stitch_frame_time");
      const auto plan = take(stage(pending, retry));
      require(
          plan.required && plan.start_stage == stage_name && plan.cleanup == st::StitchingCalibrationCleanup::kNone,
          "Retry must resume the pending stage with its retained inputs");
      check(st::reserve_stitching_backend_generation_in_config(retry, "new-owner", choices));
      require(
          st::validate_stitching_capture_reference(retry, "new-owner", reference, 5'000'000'000).ok() &&
              absl::IsAborted(st::bind_stitching_capture_reference(retry, "new-owner", reference, 11'000'000'000)),
          "Unchanged Play lost the pending capture's original Playback start");

      auto new_sources = YAML::Clone(pending);
      require(prepare(game, pending, new_sources, true).start_stage == "input", "New sources must restart capture");
      check(st::reserve_stitching_backend_generation_in_config(new_sources, "new-owner", choices));
      check(st::bind_stitching_capture_reference(new_sources, "new-owner", reference, 11'000'000'000));
    }

    auto inconsistent = YAML::Clone(before);
    inconsistent["hstream_ui"]["stitching_calibration"]["backend_generation"]["control_point_matcher"] = "loftr";
    auto untouched = YAML::Clone(inconsistent);
    require(
        !stage(inconsistent, untouched).ok() && YAML::Dump(untouched) == YAML::Dump(inconsistent),
        "Play cannot adopt a capture clock from a different backend tuple");

    auto edited = YAML::Clone(before);
    edited["stitching"]["stitch_frame_time"] = "00:00:07";
    require(prepare(game, before, edited).required, "Changing the reference must request a new solve");
    check(st::reserve_stitching_backend_generation_in_config(edited, "new-owner", choices));
    require(!st::bound_stitch_frame_time(edited), "A new solve inherited the replaced capture's reference");
    check(st::bind_stitching_capture_reference(edited, "new-owner", 7'000'000'000, 11'000'000'000));
  }
  for (const char* document : {"", "{}", "{stitching: {}}", "{hstream_ui: {}}", "{rink: {mask_frame: {}}}"}) {
    auto sparse = YAML::Load(document);
    const auto original = YAML::Dump(sparse);
    require(
        !st::InvalidateStitchingSourceInputs(sparse) && YAML::Dump(sparse) == original,
        "Missing optional source keys must be safe and leave sparse configs unchanged");
    const auto saved = take(st::ReadStitchingCalibrationState(sparse, baseline()));
    require(
        !saved.control_points_present && !saved.frame_count_present && saved.status.empty(),
        "Missing saved calibration bookkeeping must remain absent without invalid YAML nodes");
  }
  {
    auto defaults = baseline();
    YAML::Node private_config;
    private_config["pipeline"]["hmstitcher"]["properties"]["max-output-width"] = 1280;
    require(
        take(st::ResolveStitchingCalibrationMaxWidth(private_config, defaults)) == 1280,
        "Private native width alias must override the canonical baseline");
    private_config["stitching"]["max_output_width"] = YAML::Node(YAML::NodeType::Null);
    require(
        take(st::ResolveStitchingCalibrationMaxWidth(private_config, defaults)) == 0,
        "Explicit canonical Auto must override legacy width aliases");
  }
  {
    auto before = baseline(), desired = YAML::Clone(before);
    desired["stitching"]["sync_method"] = "imu";
    desired["stitching"]["projection_framing"]["crop"] = std::vector<double>{0.1, 0.9, 0.1, 0.9};
    const auto plan = prepare(game, before, desired);
    require(
        plan.required && !plan.alignment_reused && plan.start_stage == "input" &&
            plan.cleanup == st::StitchingCalibrationCleanup::kAll,
        "Synchronization plus view changes must solve new inputs instead of reusing stale alignment");
  }
  {
    auto before = baseline(), desired = YAML::Clone(before);
    const auto plan = prepare(game, before, desired);
    require(
        !plan.required && plan.cleanup == st::StitchingCalibrationCleanup::kNone &&
            desired["hstream_ui"]["stitching_calibration"]["status"].as<std::string>() == "complete" &&
            desired["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>() == "new-owner" &&
            !st::bound_stitch_frame_time(desired),
        "Unchanged Play must reserve an owner without requesting calibration");
  }
  for (const auto& name :
       {"budget", "matcher", "provider", "camera", "backend", "count", "sync", "time", "sources", "starts"}) {
    auto before = baseline(true, true), desired = YAML::Clone(before);
    const std::string kind(name);
    if (kind == "budget")
      desired["hstream_ui"]["stitching_calibration"]["control_points"] = 1600;
    if (kind == "matcher")
      desired["stitching"]["control_point_matcher"] = "superpoint-lightglue";
    if (kind == "provider")
      desired["stitching"]["control_point_execution_provider"] = "cpu";
    if (kind == "camera")
      desired["stitching"]["camera_fov"]["horizontal_fov"] = 100;
    if (kind == "backend") {
      desired["stitching"]["mapping_backend"] = "opencv-magsac";
      desired["stitching"]["projection"] = "rectilinear";
    }
    if (kind == "count")
      desired["stitching"]["calibration_frame_count"] = 3;
    if (kind == "starts")
      desired["stitching"]["input_start_times"]["right.mp4"] = 108;
    if (kind == "sync")
      desired["stitching"]["sync_method"] = "imu";
    if (kind == "time") {
      desired["stitching"]["stitch_frame_time"] = "00:00:01";
      const auto original = YAML::Dump(desired);
      const auto result = st::PrepareStitchingCalibrationControlsLocked(
          game,
          take(st::ReadStitchingCalibrationState(before, before)),
          take(st::ReadStitchingCalibrationControls(desired)),
          before,
          desired,
          "new-owner",
          false,
          false,
          false,
          false,
          desired);
      require(
          !result.ok() && YAML::Dump(desired) == original,
          "Conflicting selected reference time must fail without mutation");
      before["stitching"].remove("calibration_frame_selection");
      before["stitching"].remove("calibration_frame_inputs_fingerprint");
      desired["stitching"].remove("calibration_frame_selection");
      desired["stitching"].remove("calibration_frame_inputs_fingerprint");
    }
    const auto plan = prepare(game, before, desired, kind == "sources");
    const bool input = kind == "count" || kind == "sync" || kind == "time" || kind == "sources" || kind == "starts";
    const bool features = kind == "budget" || kind == "matcher" || kind == "provider";
    require(
        plan.required &&
            plan.start_stage ==
                (input          ? "input"
                     : features ? "features"
                                : "canvas"),
        "Shared planner selected the wrong dependency stage");
    require(
        plan.retain_selected_frames == (kind != "count" && kind != "time" && kind != "sources" && kind != "starts"),
        "Shared planner changed exact selected-frame retention");
    require(plan.retain_manual_matches == (kind == "backend"), "Shared planner changed manual-match retention");
    const auto cleanup = kind == "count" || kind == "time" || kind == "sources" || kind == "starts"
        ? st::StitchingCalibrationCleanup::kAll
        : st::StitchingCalibrationCleanup::kControlPoints;
    require(plan.cleanup == cleanup, "Shared planner selected the wrong cleanup scope");
    if (kind == "sources" || kind == "starts")
      require(
          !desired["rink"]["mask_frame"]["input_id"] && !desired["stitching"]["frame_offsets"],
          "Source-role edits retained incompatible mask or synchronization ownership");
  }
  {
    auto before = baseline(), desired = YAML::Clone(before);
    desired["stitching"]["projection_framing"]["crop"] = std::vector<double>{0.1, 0.9, 0.1, 0.9};
    const auto original = YAML::Dump(desired);
    const auto result = st::PrepareStitchingCalibrationControlsLocked(
        game,
        take(st::ReadStitchingCalibrationState(before, before)),
        take(st::ReadStitchingCalibrationControls(desired)),
        before,
        desired,
        "new-owner",
        false,
        false,
        false,
        false,
        desired);
    require(
        !result.ok() && YAML::Dump(desired) == original,
        "A view change without verified saved alignment must not fall back to a fresh solve");
  }
  {
    auto before = baseline();
    before["hstream_ui"]["stitching_calibration"]["status"] = "pending";
    before["hstream_ui"]["stitching_calibration"]["stale_from"] = "input";
    auto desired = YAML::Clone(before);
    desired["stitching"]["projection_framing"]["crop"] = std::vector<double>{0.1, 0.9, 0.1, 0.9};
    const auto plan = prepare(game, before, desired);
    require(
        plan.required && !plan.alignment_reused && plan.start_stage == "input" &&
            plan.cleanup == st::StitchingCalibrationCleanup::kAll,
        "An uncalibrated source must accept geometry controls without claiming a saved alignment");
  }
  {
    auto before = baseline();
    before["hstream_ui"]["stitching_calibration"]["status"] = "pending";
    before["hstream_ui"]["stitching_calibration"]["stale_from"] = "features";
    before["hstream_ui"]["stitching_calibration"]["artifacts_invalidated"] = true;
    auto desired = YAML::Clone(before);
    const auto plan = prepare(game, before, desired);
    require(
        plan.required && plan.start_stage == "features" && plan.cleanup == st::StitchingCalibrationCleanup::kNone,
        "Already cleaned pending features must resume without deleting retained inputs");
  }
}

void cleanup(const fs::path& game) {
  auto before = baseline(), desired = YAML::Clone(before);
  desired["hstream_ui"]["stitching_calibration"]["control_points"] = 1600;
  const auto plan = prepare(game, before, desired);
  write(saved_state(game) / "config.yaml", YAML::Dump(desired));
  for (const char* name : {"left.png", "right.png", "hm_project.pto", "mapping_0000.tif", "rink_mask_0.png"})
    write(saved_state(game) / name, "old artifact");
  write(saved_state(game) / "player-frame-inputs" / "historical" / "input.png", "immutable input");
  write(saved_state(game) / "rink-mask-input" / "historical" / "manifest.yaml", "immutable provenance");
  check(st::clean_stitching_artifacts_from_control_points(game.string(), plan.owner));
  require(
      fs::exists(saved_state(game) / "left.png") && fs::exists(saved_state(game) / "right.png") &&
          !fs::exists(saved_state(game) / "hm_project.pto") && !fs::exists(saved_state(game) / "mapping_0000.tif") &&
          !fs::exists(saved_state(game) / "rink_mask_0.png"),
      "Native cleanup retained the wrong dependency artifacts");
  auto superseded = YAML::LoadFile((saved_state(game) / "config.yaml").string());
  superseded["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "newer-owner";
  write(saved_state(game) / "config.yaml", YAML::Dump(superseded));
  require(
      !st::CompleteStitchingCalibrationCleanup(game, plan, desired).ok(), "Superseded cleanup completed a stale owner");
  superseded["hstream_ui"]["stitching_calibration"]["invalidation_id"] = plan.owner;
  superseded["stitching"]["sync_method"] = "imu";
  write(saved_state(game) / "config.yaml", YAML::Dump(superseded));
  require(
      !st::CompleteStitchingCalibrationCleanup(game, plan, desired).ok(),
      "A changed control must reject cleanup completion even if its owner is unchanged");
  superseded["stitching"]["sync_method"] = desired["stitching"]["sync_method"];
  write(saved_state(game) / "config.yaml", YAML::Dump(superseded));
  check(st::CompleteStitchingCalibrationCleanup(game, plan, desired));
  require(
      YAML::LoadFile(
          (saved_state(game) / "config.yaml").string())["hstream_ui"]["stitching_calibration"]["artifacts_invalidated"]
          .as<bool>(),
      "Native cleanup did not publish its checked completion");
  require(
      fs::exists(saved_state(game) / "player-frame-inputs" / "historical" / "input.png") &&
          fs::exists(saved_state(game) / "rink-mask-input" / "historical" / "manifest.yaml"),
      "Cleanup deleted immutable historical input bundles");
}
} // namespace

void manual_clean() {
  for (const char* kind : {"unchanged", "count", "time", "count-time", "points", "sync"}) {
    auto config = baseline(true, true);
    const auto before = take(st::ReadStitchingCalibrationState(config, config));
    auto desired = before.controls;
    const std::string change(kind);
    if (change == "count" || change == "count-time")
      desired.frame_count = 3;
    if (change == "time" || change == "count-time")
      desired.frame_time = "00:00:09";
    if (change == "points")
      desired.control_points = 1777;
    if (change == "sync")
      desired.sync_method = desired.sync_method == "audio" ? "imu" : "audio";
    const auto original = YAML::Dump(config);
    const auto result = st::ApplyStitchingCalibrationInputEdits(before, desired, false, false, config);
    if (change == "time") {
      require(!result.ok() && YAML::Dump(config) == original, "Selected time conflict must reject without mutation");
      continue;
    }
    const bool retained = take(result);
    require(
        retained == (change == "unchanged" || change == "points" || change == "sync"),
        "Clean input retention differs from Play");
    require(
        bool(config["stitching"]["calibration_frame_selection"]) == retained, "Old selected plan survived count edit");
    require(
        bool(config["stitching"]["manual_control_points"]) == (change == "unchanged"),
        "Manual matches outlived input edit");
    st::RemoveManualStitchingCleanConfigKeys(config);
    const auto reloaded = take(st::ReadStitchingCalibrationState(config, config));
    require(
        reloaded.controls.frame_count == desired.frame_count &&
            reloaded.controls.control_points == desired.control_points &&
            config["stitching"]["calibration_frame_count"].as<int>() == desired.frame_count,
        "Clean reload restored stale native sampling aliases");
  }
  const auto original = YAML::Load(R"(
stitching:
  frame_offsets: {left: 12, right: 34}
  control_points: [[1, 2, 3, 4]]
  camera_config: manual
  auto_input_lens_frozen: true
  camera_fov: {horizontal_fov: 121.5}
  mapping_backend: nona
  projection_framing: {auto_fov: false, horizontal_fov: 202, auto_crop: false, crop: [0.1, 0.9, 0.2, 0.8], rotation_degrees: [0, -5, 2]}
game:
  name: Keep this game
  videos: {left: [cam1/source.MP4], right: [cam2/source.MP4]}
  stitching: {frame_offsets: {right: 34}, control_points: [[4, 3, 2, 1]], source_identity: {version: 1}}
hstream_ui:
  projection_crop_geometry: reviewed
  stitching_calibration: {control_points: 1700, frame_count: 3, status: complete, invalidation_id: old, backend_generation: old, reframe: true}
  generated_stitching_backend_choices:
    mapping_backend: nona
    projection_framing: {horizontal_fov: 202, auto_crop: false, crop: [0.1, 0.9, 0.2, 0.8]}
    previous_projection_framing: {horizontal_fov: 200, rotation_degrees: [0, -20, 3]}
rink:
  scoreboard: {enable: true, perspective_polygon: [1, 2, 3, 4]}
  stitched_output_generation: old
  ice_contours_mask_count: 1
  tracking: {cam_ignore_largest_count: 2}
pipeline:
  hmplaycropper: {scoreboard-perspective-polygon: [1, 2, 3, 4]}
  hmstitcher: {properties: {shadow-lift: 35}}
)");
  for (bool retain : {false, true}) {
    auto config = YAML::Clone(original);
    if (retain)
      config["stitching"]["calibration_frame_selection"] = selected_plan(3);
    const auto selection = YAML::Dump(config["stitching"]["calibration_frame_selection"]);
    st::RemoveManualStitchingCleanConfigKeys(config);
    require(
        bool(config["stitching"]["frame_offsets"]) == retain,
        "Clean must retain offsets exactly when paired inputs are retained");
    require(
        bool(config["game"]["stitching"]["frame_offsets"]) == retain,
        "Legacy offsets must share retained-input ownership");
    require(
        bool(config["game"]["stitching"]["source_identity"]) == retain,
        "Clean must forget what the roles and offsets were inferred from exactly when it forgets the offsets");
    {
      // Browser staging accepts a cleaned game only if cleaning it again changes nothing.
      auto again = YAML::Clone(config);
      st::RemoveManualStitchingCleanConfigKeys(again);
      require(YAML::Dump(again) == YAML::Dump(config), "Cleaning a cleaned game must change nothing");
    }
    require(
        !config["stitching"]["control_points"] && !config["hstream_ui"]["stitching_calibration"]["status"],
        "Clean must retire prior solve state");
    require(
        !config["stitching"]["projection_framing"]["crop"] &&
            !config["hstream_ui"]["generated_stitching_backend_choices"]["previous_projection_framing"]
                   ["rotation_degrees"],
        "Clean must retire current and generated framing reviews");
    require(
        config["rink"]["scoreboard"]["perspective_polygon"].IsNull() &&
            !config["pipeline"]["hmplaycropper"]["scoreboard-perspective-polygon"],
        "Clean must shadow inherited scoreboard geometry");
    require(
        config["stitching"]["auto_input_lens_frozen"].as<bool>() &&
            config["stitching"]["camera_fov"]["horizontal_fov"].as<double>() == 121.5 &&
            config["stitching"]["projection_framing"]["horizontal_fov"].as<int>() == 202,
        "Clean must preserve operator optics and output controls");
    require(
        config["hstream_ui"]["stitching_calibration"]["control_points"].as<int>() == 1700 &&
            config["hstream_ui"]["stitching_calibration"]["frame_count"].as<int>() == 3,
        "Clean must preserve stored sampling choices");
    require(
        YAML::Dump(config["stitching"]["calibration_frame_selection"]) == selection &&
            config["game"]["videos"]["left"][0].as<std::string>() == "cam1/source.MP4" &&
            config["pipeline"]["hmstitcher"]["properties"]["shadow-lift"].as<int>() == 35,
        "Clean must preserve retained evidence, original recordings and processing controls");
  }
}

int main() {
  char path[] = "/tmp/stitching-controls-test-XXXXXX";
  const char* root = ::mkdtemp(path);
  if (!root)
    return 1;
  try {
    manual_clean();
    matrix(root);
    for (const std::string extension : {"mp4", "mkv", "avi"})
      legacy_camera_geometry(fs::path(root) / extension, extension);
    cleanup(root);
    fs::remove_all(root);
    std::cout << "Shared calibration dependency, retention and guarded cleanup cases passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    fs::remove_all(root);
    return 1;
  }
}
