#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/PlayerFrameSelection.h"
#include "hstream/src/libs/stitching/TransactionState.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <string>
#include <thread>

#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <yaml-cpp/yaml.h>

#include "src/libs/common/testdata/Yaml11FrameTimes.h"

namespace {
std::filesystem::path saved_state(const std::filesystem::path& game) {
  const auto state = game / "_hockeymon";
  std::filesystem::create_directories(state);
  return state;
}
} // namespace

namespace {

namespace fs = std::filesystem;

bool expect(bool condition, const char* message) {
  if (!condition)
    std::cerr << "FAIL: " << message << '\n';
  return condition;
}

int update_key(const fs::path& root, const std::string& key) {
  auto lock = hm::stitching::GameConfigTransactionLock::Acquire(root);
  if (!lock.ok())
    return 1;
  YAML::Node config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
  config["writers"][key] = true;
  return hm::stitching::publish_game_config(root, YAML::Dump(config) + "\n").ok() ? 0 : 2;
}

bool test_reserved_playback_start() {
  using namespace hm::stitching;
  auto game = YAML::Load(R"(
hstream_ui:
  stitching_calibration:
    status: pending
    invalidation_id: owner
    backend_generation: {invalidation_id: owner}
    frame_count: 3
)");
  bool ok = expect(
      absl::IsFailedPrecondition(validate_stitching_capture_reference(game, "owner", -1000000000, 123)),
      "A multi-frame circular solve requires its wrap position");
  ok &= expect(
      bind_stitching_capture_reference(game, "owner", -1000000000, 123).ok() &&
          validate_stitching_capture_reference(game, "owner", -1000000000, 123).ok() &&
          absl::IsAborted(validate_stitching_capture_reference(game, "owner", -1000000000, 124)),
      "Changing Playback start moved the claimed circular frame sequence");
  auto forward = YAML::Clone(game);
  forward["hstream_ui"]["stitching_calibration"]["backend_generation"].remove("stitch_frame_time");
  forward["hstream_ui"]["stitching_calibration"]["backend_generation"].remove("playback_start_ns");
  ok &= expect(
      bind_stitching_capture_reference(forward, "owner", 1000000000, 123).ok() &&
          validate_stitching_capture_reference(forward, "owner", 1000000000, 124).ok() &&
          absl::IsAborted(validate_stitching_capture_reference(forward, "owner", 0, 123)),
      "A forward solve binds the reference and leaves Playback start free");
  auto state = game["hstream_ui"]["stitching_calibration"];
  state["frame_count"] = 1;
  ok &= expect(
      validate_stitching_capture_reference(game, "owner", -1000000000, 124).ok(),
      "A single end-relative frame has no wrap");
  state["stale_from"] = "rink-mask";
  state["artifacts_invalidated"] = true;
  ok &= expect(
      validate_stitching_capture_reference(game, "owner", 0, 124).ok(),
      "A mask-only retry must keep its own seek position");
  state.remove("stale_from");
  state["backend_generation"].remove("stitch_frame_time");
  state["backend_generation"].remove("playback_start_ns");
  auto scan = game["stitching"]["calibration_frame_selection"]["context"];
  scan["decode_anchor_ns"] = 5000000000LL;
  ok &= expect(
      validate_stitching_capture_reference(game, "owner", 5000000000LL, 124).ok() &&
          absl::IsAborted(validate_stitching_capture_reference(game, "owner", 0, 124)),
      "A forward selection owns the scan's decode anchor");
  scan["scan_clock"] = "wrapped-elapsed-v1";
  scan["scan_reference_ns"] = -1000000000LL;
  scan["scan_playback_start_ns"] = 123;
  ok &= expect(
      validate_stitching_capture_reference(game, "owner", -1000000000LL, 124).ok() &&
          absl::IsAborted(validate_stitching_capture_reference(game, "owner", 5000000000LL, 124)),
      "A wrapped selection owns its signed reference independently of Playback start");
  ok &= expect(
      bind_stitching_capture_reference(game, "owner", -1000000000LL, 124).ok() &&
          bound_stitch_frame_time(game) == "-00:00:01" &&
          !state["backend_generation"]["playback_start_ns"] &&
          validate_stitching_capture_reference(game, "owner", -1000000000LL, 125).ok(),
      "Binding selected pairs keeps the signed scan reference independently of Playback start");
  state["backend_generation"].remove("stitch_frame_time");
  scan.remove("scan_reference_ns");
  ok &= expect(
      absl::IsFailedPrecondition(validate_stitching_capture_reference(game, "owner", 5000000000LL, 124)),
      "A wrapped scan's resolved anchor cannot supply a missing signed reference");
  return ok;
}

bool test_player_frame_selection_state(const fs::path& root) {
  using namespace hm::stitching;
  fs::create_directories(root);
  YAML::Node config;
  // Generation fixtures use a fixed synthetic camera, independent of the
  // installed baseline's evolving camera presets.
  config["stitching"]["camera_config"] = "gopro-mission-1";
  config["stitching"]["camera_configs"]["gopro-mission-1"] =
      YAML::Load("{display_name: Synthetic camera, horizontal_fov: 127.2, vertical_fov: 95}");
  PlayerFrameSelectionPlan plan;
  plan.settings.frame_count = 1;
  PlayerFrameObservation anchor;
  anchor.pair.timeline_pts_ns = 9007199254740993ULL; // Integer precision beyond a double's exact range.
  for (size_t index = 0; index < 2; ++index) {
    const fs::path source = root / (index ? "right.mp4" : "left.mp4");
    std::ofstream(source) << "local camera chapter";
    auto binding = BindPlayerFrameSource(source);
    if (!binding.ok())
      return expect(false, "player source fixture must bind");
    plan.sources.push_back(*binding);
    anchor.pair.cameras[index] = {binding->path, 7000000003ULL + index, static_cast<uint32_t>(index), 17};
    config["game"]["videos"][index ? "right" : "left"].push_back(source.string());
    const fs::path later_source = root / (index ? "right-later.mp4" : "left-later.mp4");
    std::ofstream(later_source) << "later local camera chapter";
    const auto later_binding = BindPlayerFrameSource(later_source);
    if (!later_binding.ok())
      return expect(false, "later player source fixture must bind");
    plan.sources.push_back(*later_binding);
    config["game"]["videos"][index ? "right" : "left"].push_back(later_source.string());
    config["game"]["stitching"]["frame_offsets"][index ? "right" : "left"] = index ? 0.1250000001 : 0.0;
  }
  plan.selected.push_back(anchor);
  for (const char* key :
       {"baseline_generation",
        "output_generation",
        "detector_identity",
        "rink_mask_sha256",
        "rink_mask_revision",
        "fieldmask_settings",
        "output_rotation_degrees"})
    plan.context[key] = "fixture";
  plan.context["decode_anchor_ns"] = std::to_string(anchor.pair.timeline_pts_ns);
  const auto context = player_frame_source_context(config, anchor.pair.timeline_pts_ns);
  if (!context.ok())
    return expect(false, "player context must accept frozen fractional synchronization offsets");
  plan.context["source_context"] = *context;
  auto fingerprint = PlayerFrameSelectionFingerprint(plan);
  if (!fingerprint.ok())
    return expect(false, "player plan fixture must fingerprint");
  plan.fingerprint = *fingerprint;
  config["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(plan);
  bool ok = expect(validate_player_frame_selection_sources(config).ok(), "unchanged selected sources must validate");
  const auto with_plan_context = player_frame_source_context(config, anchor.pair.timeline_pts_ns);
  const auto decoded_context = YAML::Load(*context);
  ok &= expect(
      with_plan_context.ok() && *with_plan_context == *context &&
          decoded_context["decode_anchor_ns"].as<uint64_t>() == anchor.pair.timeline_pts_ns &&
          decoded_context["right"]["frame_offset"].as<double>() == 0.1250000001,
      "generated plan must not perturb camera context or lose integer anchor/fractional offset precision");
  const std::string original_plan = YAML::Dump(config["stitching"]["calibration_frame_selection"]);
  for (int change = 0; change < 5; ++change) {
    YAML::Node changed = YAML::Clone(config);
    if (change == 0) {
      changed["stitching"]["camera_fov"]["horizontal_fov"] = 126.0;
    } else if (change == 1) {
      write_stitch_camera_selection(changed, {"another-camera", 110.0, 80.0});
    } else if (change == 2) {
      changed["stitching"]["control_point_matcher"] = "akaze-hamming";
      changed["stitching"]["control_point_resolution"] = "2k";
      changed["hstream_ui"]["stitching_calibration"]["control_points"] = 500;
    } else if (change == 3) {
      changed["stitching"]["projection"] = "rectilinear";
      changed["stitching"]["mapping_backend"] = "opencv-magsac";
    } else {
      changed["stitching"]["projection_framing"]["rotation_degrees"] = YAML::Load("[0, -5, 2]");
      changed["stitching"]["projection_framing"]["crop"] = YAML::Load("[0.1, 0.9, 0.2, 0.8]");
    }
    const auto retained_fingerprint = player_frame_selection_fingerprint(changed);
    ok &= expect(
        validate_player_frame_selection_sources(changed).ok() && retained_fingerprint.ok() &&
            *retained_fingerprint == plan.fingerprint &&
            YAML::Dump(changed["stitching"]["calibration_frame_selection"]) == original_plan,
        "solve geometry changes must replay the same player plan without rewriting its provenance or fingerprint");
    if (change <= 1) {
      const auto changed_context = player_frame_source_context(changed, anchor.pair.timeline_pts_ns);
      ok &= expect(
          changed_context.ok() && !ValidatePlayerFrameSourceContext(plan, *changed_context).ok(),
          "scan completion and initial candidate handoff must still reject a changed baseline camera geometry");
    }
  }
  for (int change = 0; change < 5; ++change) {
    YAML::Node changed = YAML::Clone(config);
    if (change == 0)
      changed["game"]["stitching"]["frame_offsets"]["right"] = 0.1250000002;
    else if (change == 1) {
      YAML::Node reversed(YAML::NodeType::Sequence);
      reversed.push_back((root / "left-later.mp4").string());
      reversed.push_back((root / "left.mp4").string());
      changed["game"]["videos"]["left"] = reversed;
    } else if (change == 2)
      changed["game"]["videos"]["left"].push_back("a-later-chapter.mp4");
    else if (change == 3)
      changed["stitching"]["stitch_frame_time"] = "00:00:12";
    else
      changed["game"]["videos"]["left"][0] = (root / "right.mp4").string();
    const auto validated = validate_player_frame_selection_sources(changed);
    ok &= expect(
        !validated.ok() && validated.message().find("saved player frames were preserved") != std::string::npos &&
            YAML::Dump(changed["stitching"]["calibration_frame_selection"]) == original_plan,
        "changed replay sources, chapter order, synchronization or anchor must fail without discarding the plan");
  }
  auto inherited = YAML::Clone(config);
  auto claim = inherited["hstream_ui"]["stitching_calibration"];
  claim["invalidation_id"] = "selected";
  claim["backend_generation"]["invalidation_id"] = "selected";
  claim["backend_generation"]["stitch_frame_time"] = "00:00:09";
  const auto inherited_context = player_frame_source_context(inherited, anchor.pair.timeline_pts_ns);
  inherited["stitching"]["stitch_frame_time"] = "00:00:09";
  const auto explicit_context = player_frame_source_context(inherited, anchor.pair.timeline_pts_ns);
  ok &= expect(
      inherited_context.ok() && explicit_context.ok() && *inherited_context == *context &&
          *explicit_context != *context,
      "Binding an inherited solve reference changed a previously scanned frame selection");
  // A plan is recorded at the reference's spelling. The web service's YAML writer leaves a number in a plain
  // time's place, and the number says which spelling it replaced: the plan of a file written again so still
  // describes its frames. Each row is the library's own result.
  const auto recorded_at = [&](const std::string& written) {
    YAML::Node stated = YAML::Clone(config);
    stated["stitching"]["stitch_frame_time"] = written;
    PlayerFrameSelectionPlan recorded = plan;
    recorded.context["source_context"] = player_frame_source_context(stated, anchor.pair.timeline_pts_ns).value();
    recorded.fingerprint = PlayerFrameSelectionFingerprint(recorded).value();
    stated["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(recorded);
    return std::pair(stated, recorded);
  };
  size_t rewritten_rows = 0, lost = 0;
  for (size_t index = 0; index < std::size(hm::testdata::kYaml11FrameTimes); index += 8) {
    const auto& row = hm::testdata::kYaml11FrameTimes[index];
    if (std::string(row.left) == row.written)
      continue;
    ++rewritten_rows;
    auto [rewritten, recorded] = recorded_at(row.written);
    rewritten["stitching"]["stitch_frame_time"] = YAML::Load(row.left);
    const auto rebuilt = player_frame_source_context(rewritten, anchor.pair.timeline_pts_ns);
    if (validate_player_frame_selection_sources(rewritten).ok() && rebuilt.ok() &&
        ValidatePlayerFrameSourceContext(recorded, *rebuilt).ok())
      continue;
    if (!lost++)
      std::cerr << "A plan recorded at " << row.written << " was lost when the file held " << row.left << '\n';
  }
  ok &= expect(
      lost == 0 && rewritten_rows >= 100,
      "A selected-frame plan must survive the web service's writer turning its reference into a number");
  {
    auto [rewritten, recorded] = recorded_at("00:01:01.029");
    ok &= expect(validate_player_frame_selection_sources(rewritten).ok(), "The recorded plan must validate");
    // Another time, as a number: today's refusal.
    for (const char* another : {"61.028", "61.03", "61.028999999999996x", "61.0285", "5.5", "36000"}) {
      rewritten["stitching"]["stitch_frame_time"] = YAML::Load(another);
      const auto validated = validate_player_frame_selection_sources(rewritten);
      ok &= expect(
          !validated.ok() && validated.message().find("saved player frames were preserved") != std::string::npos,
          "Another reference left as a number must fail without discarding the plan");
    }
    // The comparison stays one of spellings. A plan recorded at 00:00:08 does not match 8.0, which a writer
    // leaves of 00:00:08.000, as it does not match that text itself; a launch refuses such a change of the
    // setting before it scans.
    auto [whole, whole_plan] = recorded_at("00:00:08");
    for (const char* other_spelling : {"00:00:08.000", "8.0"}) {
      whole["stitching"]["stitch_frame_time"] = YAML::Load(other_spelling);
      const auto validated = validate_player_frame_selection_sources(whole);
      ok &= expect(
          !validated.ok() && validated.message().find("saved player frames were preserved") != std::string::npos,
          "The same reference spelled another way stays a changed context, as text and as the number left of it");
    }
    auto [zeros, zeros_plan] = recorded_at("00:00:08.000");
    zeros["stitching"]["stitch_frame_time"] = YAML::Load("8.0");
    ok &= expect(
        validate_player_frame_selection_sources(zeros).ok(),
        "A reference written with its three zeros and left as 8.0 must still match its plan");
  }
  const auto moved_anchor = player_frame_source_context(config, anchor.pair.timeline_pts_ns + 1);
  ok &= expect(moved_anchor.ok() && *moved_anchor != *context, "one nanosecond of decode anchor must change context");
  PlayerFrameSelectionPlan changed_anchor = plan;
  changed_anchor.context["decode_anchor_ns"] = std::to_string(anchor.pair.timeline_pts_ns + 1);
  changed_anchor.fingerprint = PlayerFrameSelectionFingerprint(changed_anchor).value();
  YAML::Node inconsistent_anchor = YAML::Clone(config);
  inconsistent_anchor["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(changed_anchor);
  ok &= expect(
      !validate_player_frame_selection_sources(inconsistent_anchor).ok(),
      "the saved decode anchor must match the immutable source context even with a recomputed plan fingerprint");
  YAML::Node invalid = YAML::Clone(config);
  invalid["stitching"]["calibration_frame_selection"]["selected"][0]["timeline_pts_ns"] = 9;
  ok &= expect(!player_frame_selection_fingerprint(invalid).ok(), "edited plans must not retain their old fingerprint");

  config["stitching"]["control_point_matcher"] = "superpoint-lightglue";
  config["stitching"]["mapping_backend"] = "opencv-magsac";
  config["stitching"]["projection"] = "rectilinear";
  config["stitching"]["run_autooptimizer"] = false;
  config["hstream_ui"]["stitching_calibration"]["status"] = "pending";
  config["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "player-plan-generation";
  config["stitching"]["control_point_selection"] = "legacy";
  StitchingBackendChoices choices{"superpoint-lightglue", "opencv-magsac", "rectilinear", false};
  choices.calibration_frame_selection_fingerprint = plan.fingerprint;
  ok &= expect(
      reserve_stitching_backend_generation_in_config(config, "player-plan-generation", choices).ok() &&
          validate_stitching_backend_generation(config, "player-plan-generation", choices).ok(),
      "worker generation must reserve the exact selected plan fingerprint");
  PlayerFrameSelectionPlan replacement = plan;
  replacement.context["detector_identity"] = "a-different-detector";
  replacement.fingerprint = PlayerFrameSelectionFingerprint(replacement).value();
  YAML::Node changed_plan = YAML::Clone(config);
  changed_plan["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(replacement);
  ok &= expect(
      absl::IsAborted(validate_stitching_backend_generation(changed_plan, "player-plan-generation", choices)),
      "a worker must not publish after its selected frame plan changed");
  auto changed_choices = choices;
  changed_choices.calibration_frame_selection_fingerprint = replacement.fingerprint;
  ok &= expect(
      absl::IsAborted(
          reserve_stitching_backend_generation_in_config(changed_plan, "player-plan-generation", changed_choices)),
      "a competing selection must not replace an existing worker claim");
  YAML::Node cleared = YAML::Clone(config);
  cleared["stitching"].remove("calibration_frame_selection");
  ok &= expect(
      player_frame_selection_fingerprint(cleared).ok() && player_frame_selection_fingerprint(cleared)->empty() &&
          validate_player_frame_selection_sources(cleared).ok() &&
          absl::IsAborted(validate_stitching_backend_generation(cleared, "player-plan-generation", choices)),
      "clearing a plan restores ordinary selection while fencing an active selected-frame worker");
  fs::remove(plan.sources.front().path);
  const auto loaded = player_frame_selection_fingerprint(config);
  ok &= expect(
      loaded.ok() && *loaded == plan.fingerprint && !validate_player_frame_selection_sources(config).ok(),
      "loading existing artifact provenance must not require media; extracting a selected generation must");
  return ok;
}

} // namespace

int main() {
  ::setenv("HM_TEST_FORCE_TRANSACTION_RECOVERY_SCAN", "1", 1);
  bool ok = true;
  const fs::path root = fs::temp_directory_path() / ("game-config-test-" + std::to_string(::getpid()));
  fs::remove_all(root);
  fs::create_directories(root);
  std::ofstream(saved_state(root) / "config.yaml") << "unrelated:\n  keep: true\n";
  ok &= test_player_frame_selection_state(root / "player-selection");
  ok &= test_reserved_playback_start();

  using hm::stitching::ControlPointSelection;
  const auto historic_selection = hm::stitching::read_saved_control_point_selection(YAML::Load("{}"));
  ok &= expect(
      historic_selection.ok() && *historic_selection == hm::stitching::ControlPointSelection::kLegacy,
      "Only historical missing selections resolve to Legacy");
  const auto retained_selection = hm::stitching::read_saved_control_point_selection(
      YAML::Load(
          "hstream_ui: {stitching_calibration: {reframe: {source_solver: {control_point_selection: quality-coverage}}}}"));
  ok &= expect(
      retained_selection.ok() && *retained_selection == ControlPointSelection::kQualityCoverage,
      "A retained view must recover its mode from the frozen solver when the private key is absent");
  const auto selection_default = hm::stitching::read_control_point_selection(YAML::Node());
  ok &= expect(
      selection_default.ok() && *selection_default == ControlPointSelection::kQualityCoverage,
      "Missing match selection must resolve the new baseline mode");
  for (const char* mode : {"legacy", "quality-coverage"}) {
    const auto config = YAML::Load(std::string("stitching: {control_point_selection: ") + mode + "}");
    const auto selection = hm::stitching::read_control_point_selection(config);
    ok &= expect(
        selection.ok() && std::string(hm::stitching::ControlPointSelectionName(*selection)) == mode,
        "Explicit selection must round trip independently of the baseline");
  }
  ok &= expect(
      !hm::stitching::read_control_point_selection(YAML::Load("stitching: {control_point_selection: both}")).ok(),
      "Both is a matrix expansion, never a runnable selection mode");
  using hm::stitching::ControlPointFiltering;
  using hm::stitching::ControlPointMatcher;
  using hm::stitching::read_control_point_filtering;
  const auto default_filters = read_control_point_filtering(YAML::Node());
  ok &=
      expect(default_filters.ok() && *default_filters == ControlPointFiltering{}, "Both geometric filters default on");
  for (const auto filters :
       {ControlPointFiltering{false, false},
        ControlPointFiltering{false, true},
        ControlPointFiltering{true, false},
        ControlPointFiltering{true, true}}) {
    YAML::Node config;
    hm::stitching::write_control_point_filtering(config, filters);
    const auto parsed = read_control_point_filtering(config);
    ok &= expect(parsed.ok() && *parsed == filters, "Filter settings must round trip independently");
  }
  for (const std::string invalid :
       {"[]", "false", "{epipolar_ransac: nope}", "{homography_consistency: []}", "{typo: true}"})
    ok &= expect(
        !read_control_point_filtering(YAML::Load("stitching: {control_point_filtering: " + invalid + "}")).ok(),
        "Malformed geometric filter settings must fail explicitly");
  YAML::Node filtering_private = YAML::Load("stitching: {control_point_filtering: {epipolar_ransac: false}}");
  const std::string before_filtering = YAML::Dump(filtering_private);
  YAML::Node filtering_effective;
  hm::stitching::write_control_point_filtering(filtering_effective, {false, false});
  const auto materialized = hm::stitching::materialize_control_point_filtering(filtering_private, filtering_effective);
  ok &= expect(
      materialized.ok() && *materialized &&
          read_control_point_filtering(filtering_private).value() == ControlPointFiltering{false, false},
      "Worker config must materialize inherited filtering settings");
  hm::stitching::restore_generated_control_point_filtering(filtering_private);
  ok &= expect(
      YAML::Dump(filtering_private["stitching"]) == YAML::Dump(YAML::Load(before_filtering)["stitching"]),
      "Restoring filter choices must retain partial private overrides");
  using hm::stitching::resolve_control_point_matcher;
  using hm::stitching::read_control_point_limit;
  const auto inherited_limit = read_control_point_limit(YAML::Node());
  ok &= expect(inherited_limit.ok() && *inherited_limit == 1500, "the bundled baseline owns the control-point budget");
  const auto sparse_limit = read_control_point_limit(YAML::Load("stitching: {blend_mode: alpha}\n"));
  ok &= expect(sparse_limit.ok() && *sparse_limit == 1500, "a sparse stitching map must inherit the baseline budget");
  YAML::Node limit_config = YAML::Load("stitching: {control_point_limit: 250}\n");
  ok &= expect(read_control_point_limit(limit_config).value() == 250, "explicit canonical budget overrides baseline");
  limit_config["hstream_ui"]["stitching_calibration"]["control_points"] = 75;
  ok &= expect(read_control_point_limit(limit_config).value() == 75, "saved native calibration retains its budget");
  limit_config["hstream_ui"]["stitching_calibration"]["control_points"] = 0;
  ok &= expect(!read_control_point_limit(limit_config).ok(), "invalid saved budgets cannot silently use the baseline");
  limit_config = YAML::Load("stitching: {control_point_limit: null}\n");
  ok &= expect(!read_control_point_limit(limit_config).ok(), "an explicit null budget is a configuration error");
  // The shipped baseline owns the matcher default; there is no compiled-in
  // fallback, so dropping or renaming the key must fail loudly here.
  const auto shipped = resolve_control_point_matcher(YAML::Node());
  ok &= expect(
      shipped.ok() && *shipped == ControlPointMatcher::kAkazeHamming,
      "configs/baseline.yaml must declare akaze-hamming as the shipped control-point matcher");
  YAML::Node declaring_overlay;
  declaring_overlay["stitching"]["control_point_matcher"] = "loftr";
  const auto overridden = resolve_control_point_matcher(declaring_overlay);
  ok &= expect(
      overridden.ok() && *overridden == ControlPointMatcher::kLoFTR,
      "a layer that declares the matcher must override the baseline");
  YAML::Node supplied_baseline;
  supplied_baseline["stitching"]["control_point_matcher"] = "dedode-lightglue";
  const auto inherited = resolve_control_point_matcher(YAML::Node(), supplied_baseline);
  ok &= expect(
      inherited.ok() && *inherited == ControlPointMatcher::kDeDoDeLightGlue,
      "an inheriting layer must resolve from the supplied baseline rather than from disk");
  YAML::Node baseline_without_key(YAML::NodeType::Map);
  baseline_without_key["stitching"]["projection"] = "cylindrical";
  ok &= expect(
      !resolve_control_point_matcher(YAML::Node(), baseline_without_key).ok(),
      "a supplied baseline that omits the matcher must be a configuration error");
  YAML::Node non_scalar_matcher;
  non_scalar_matcher["stitching"]["control_point_matcher"] = YAML::Load("[bad, type]");
  ok &= expect(!resolve_control_point_matcher(non_scalar_matcher).ok(), "a non-scalar matcher must be rejected");

  // The renderer of a calibration's maps, seam and panorama has no compiled-in value either: the
  // shipped baseline names it, a document that declares one overrides it, and anything that is
  // not one of the two renderers fails with the key in the message.
  using hm::stitching::CanvasRenderer;
  using hm::stitching::read_canvas_renderer;
  const auto shipped_renderer = read_canvas_renderer(YAML::Node());
  ok &= expect(
      shipped_renderer.ok() && *shipped_renderer == CanvasRenderer::kNative,
      "configs/baseline.yaml must declare the native renderer as the shipped canvas renderer");
  for (const auto& [text, renderer] :
       {std::pair{"hugin", CanvasRenderer::kHugin},
        std::pair{"native", CanvasRenderer::kNative},
        std::pair{"Hugin", CanvasRenderer::kHugin}}) {
    const auto declared = read_canvas_renderer(YAML::Load(std::string("stitching: {canvas_renderer: ") + text + "}"));
    ok &= expect(declared.ok() && *declared == renderer, "a declared canvas renderer must override the baseline");
  }
  for (const char* inherits : {"{}", "stitching: {}", "stitching: {blend_mode: alpha}"}) {
    const auto inherited_renderer = read_canvas_renderer(YAML::Load(inherits));
    ok &= expect(
        inherited_renderer.ok() && *inherited_renderer == *shipped_renderer,
        "a document without a canvas renderer must inherit the baseline's");
  }
  for (const char* invalid : {"enblend", "nona", "''", "null", "[native]", "{native: true}"}) {
    const auto rejected =
        read_canvas_renderer(YAML::Load(std::string("stitching: {canvas_renderer: ") + invalid + "}"));
    ok &= expect(
        absl::IsInvalidArgument(rejected.status()) &&
            rejected.status().message().find("stitching.canvas_renderer must be \"native\" or \"hugin\"") !=
                std::string_view::npos,
        "a canvas renderer that is neither native nor hugin must fail by name instead of choosing one");
  }
  ok &= expect(
      std::string(hm::stitching::CanvasRendererName(CanvasRenderer::kNative)) == "native" &&
          std::string(hm::stitching::CanvasRendererName(CanvasRenderer::kHugin)) == "hugin",
      "canvas renderer names must be the values the configuration and both interfaces use");

  using hm::stitching::ControlPointResolution;
  YAML::Node resolution_private(YAML::NodeType::Map);
  const auto alternate_resolution = ControlPointResolution::k1K;
  const std::string alternate_name = hm::stitching::ControlPointResolutionName(alternate_resolution);
  YAML::Node reduced_config;
  reduced_config["stitching"]["control_point_resolution"] = alternate_name;
  auto materialized_resolution =
      hm::stitching::materialize_control_point_resolution(resolution_private, reduced_config);
  ok &= expect(
      materialized_resolution.ok() && *materialized_resolution &&
          hm::stitching::read_control_point_resolution(resolution_private).value() == alternate_resolution,
      "worker resolution must materialize a different size inherited from another layer");
  ok &= expect(
      hm::stitching::restore_generated_control_point_resolution(resolution_private) &&
          hm::stitching::read_control_point_resolution(resolution_private).value() ==
              hm::stitching::DefaultControlPointResolution() &&
          !resolution_private["stitching"]["control_point_resolution"].IsDefined(),
      "generated resolution must not pin an inherited setting as a game override");
  resolution_private["stitching"]["control_point_resolution"] = alternate_name;
  auto displaced = hm::stitching::materialize_control_point_resolution(resolution_private, YAML::Node());
  ok &= expect(
      displaced.ok() && *displaced && hm::stitching::restore_generated_control_point_resolution(resolution_private) &&
          hm::stitching::read_control_point_resolution(resolution_private).value() == alternate_resolution,
      "temporary auto resolution must restore a displaced explicit override");
  ok &= expect(
      !hm::stitching::read_control_point_resolution(YAML::Load("stitching: {control_point_resolution: []}")).ok(),
      "invalid resolution YAML must fail explicitly");

  using hm::onnx::ExecutionProvider;
  YAML::Node provider_private(YAML::NodeType::Map);
  const YAML::Node cpu_config = YAML::Load("stitching: {control_point_execution_provider: cpu}");
  auto materialized_provider =
      hm::stitching::materialize_control_point_execution_provider(provider_private, cpu_config);
  ok &= expect(
      materialized_provider.ok() && *materialized_provider &&
          hm::stitching::read_control_point_execution_provider(provider_private).value() == ExecutionProvider::kCpu,
      "worker provider must materialize CPU execution inherited from another layer");
  ok &= expect(
      hm::stitching::restore_generated_control_point_execution_provider(provider_private) &&
          hm::stitching::read_control_point_execution_provider(provider_private).value() == ExecutionProvider::kCuda,
      "generated provider must not pin an inherited setting as a game override");
  provider_private["stitching"]["control_point_execution_provider"] = "cpu";
  auto displaced_provider = hm::stitching::materialize_control_point_execution_provider(provider_private, YAML::Node());
  ok &= expect(
      displaced_provider.ok() && *displaced_provider &&
          hm::stitching::restore_generated_control_point_execution_provider(provider_private) &&
          hm::stitching::read_control_point_execution_provider(provider_private).value() == ExecutionProvider::kCpu,
      "temporary CUDA provider must restore a displaced_provider explicit CPU override");
  ok &= expect(
      !hm::stitching::read_control_point_execution_provider(
           YAML::Load("stitching: {control_point_execution_provider: []}"))
           .ok(),
      "invalid provider YAML must fail explicitly");

  const YAML::Node camera_config = YAML::Load(R"(
stitching:
  camera_configs:
    gopro-hero-11:
      display_name: GoPro Hero 11
      horizontal_fov: 108
      vertical_fov: 90
    gopro-mission-1:
      display_name: GoPro Mission 1
      horizontal_fov: 127.2
      vertical_fov: 95
    insta-ace-pro-2:
      display_name: Insta Ace Pro 2
      horizontal_fov: 108
      vertical_fov: 90
  camera_config: gopro-mission-1
)");
  const auto camera_configurations = hm::stitching::read_stitch_camera_configurations(camera_config);
  const auto default_camera = hm::stitching::read_stitch_camera_selection(camera_config);
  ok &= expect(
      camera_configurations.ok() && camera_configurations->size() == 3 &&
          (*camera_configurations)[0].id == "gopro-hero-11" &&
          (*camera_configurations)[0].display_name == "GoPro Hero 11" &&
          (*camera_configurations)[0].horizontal_fov == 108.0 && (*camera_configurations)[0].vertical_fov == 90.0 &&
          (*camera_configurations)[1].id == "gopro-mission-1" &&
          (*camera_configurations)[1].display_name == "GoPro Mission 1" &&
          (*camera_configurations)[1].horizontal_fov == 127.2 && (*camera_configurations)[1].vertical_fov == 95.0 &&
          (*camera_configurations)[2].id == "insta-ace-pro-2" &&
          (*camera_configurations)[2].display_name == "Insta Ace Pro 2" &&
          (*camera_configurations)[2].horizontal_fov == 108.0 && (*camera_configurations)[2].vertical_fov == 90.0,
      "all baseline camera configurations and source FOV defaults must parse in display order");
  ok &= expect(
      default_camera.ok() && default_camera->configuration == "gopro-mission-1" &&
          default_camera->horizontal_fov == 127.2 && default_camera->vertical_fov == 95.0,
      "the selected camera configuration must resolve its default source FOVs");
  YAML::Node overridden_camera_config = YAML::Clone(camera_config);
  overridden_camera_config["stitching"]["camera_config"] = "gopro-mission-1";
  overridden_camera_config["stitching"]["camera_fov"]["horizontal_fov"] = 126.5;
  const auto overridden_camera = hm::stitching::read_stitch_camera_selection(overridden_camera_config);
  ok &= expect(
      overridden_camera.ok() && overridden_camera->configuration == "gopro-mission-1" &&
          overridden_camera->horizontal_fov == 126.5 && overridden_camera->vertical_fov == 95.0,
      "a per-game source FOV may override one axis while inheriting the selected camera's other axis");
  YAML::Node lens_profile = YAML::Clone(camera_config);
  lens_profile["stitching"]["camera_configs"]["gopro-mission-1"]["input_lens"] = YAML::Load(
      "{projection: full-frame-fisheye, optimization: refine, distortion: [0, 0.02, 0], center_offset: [-0.001, 0.14]}");
  const auto inherited_lens = hm::stitching::read_stitch_camera_selection(lens_profile);
  ok &= expect(
      inherited_lens.ok() && inherited_lens->input_lens.projection == "full-frame-fisheye" &&
          inherited_lens->input_lens.distortion[1] == 0.02 && inherited_lens->input_lens.center_offset[1] == 0.14,
      "selected camera must supply input-lens defaults");
  lens_profile["stitching"]["input_lens"]["optimization"] = "fixed";
  const auto partial_lens = hm::stitching::read_stitch_camera_selection(lens_profile);
  ok &= expect(
      partial_lens.ok() && partial_lens->input_lens.optimization == "fixed" &&
          partial_lens->input_lens.projection == "full-frame-fisheye" && partial_lens->input_lens.distortion[1] == 0.02,
      "partial game lens overrides must retain other camera-profile defaults");
  lens_profile["stitching"]["input_lens"] = hm::stitching::WriteStitchInputLens({});
  const auto reset_lens = hm::stitching::read_stitch_camera_selection(lens_profile);
  ok &= expect(
      reset_lens.ok() && reset_lens->input_lens == hm::stitching::StitchInputLens{},
      "explicit neutral game lens must override a corrected camera profile");
  lens_profile["stitching"].remove("input_lens");
  lens_profile["stitching"]["camera_config"] = "gopro-hero-11";
  const auto switched_lens = hm::stitching::read_stitch_camera_selection(lens_profile);
  ok &= expect(
      switched_lens.ok() && switched_lens->input_lens == hm::stitching::StitchInputLens{},
      "switching camera profiles must select that camera's lens defaults");
  lens_profile["stitching"]["camera_configs"]["gopro-hero-11"]["input_lens"]["projection"] = "bad";
  ok &= expect(
      !hm::stitching::read_stitch_camera_configurations(lens_profile).ok(),
      "invalid camera-profile lens defaults must fail validation");
  YAML::Node private_camera_config(YAML::NodeType::Map);
  if (overridden_camera.ok())
    hm::stitching::write_stitch_camera_selection(private_camera_config, *overridden_camera);
  const auto private_camera = hm::stitching::read_stitch_camera_selection(private_camera_config);
  ok &= expect(
      private_camera.ok() && overridden_camera.ok() && *private_camera == *overridden_camera &&
          private_camera_config["stitching"]["camera_config"].as<std::string>() == "gopro-mission-1" &&
          private_camera_config["stitching"]["camera_fov"]["horizontal_fov"].as<double>() == 126.5 &&
          private_camera_config["stitching"]["camera_fov"]["vertical_fov"].as<double>() == 95.0,
      "the resolved camera and both per-game FOV values must round-trip without shared preset definitions");
  for (const YAML::Node& invalid_camera : {
           YAML::Load("stitching: {camera_configs: []}"),
           YAML::Load(
               "stitching: {camera_configs: {Bad_ID: {display_name: Bad, horizontal_fov: 108, vertical_fov: "
               "90}}}"),
           YAML::Load("stitching: {camera_configs: {bad: {display_name: Bad, horizontal_fov: 0, vertical_fov: 90}}}"),
           YAML::Load(
               "stitching: {camera_configs: {bad: {display_name: Bad, horizontal_fov: 108, vertical_fov: "
               ".nan}}}"),
           YAML::Load("stitching: {camera_config: missing}"),
           YAML::Load("stitching: {camera_config: Bad_ID, camera_fov: {horizontal_fov: 108, vertical_fov: 90}}"),
           YAML::Load("stitching: {camera_fov: {horizontal_fov: 108, unsupported: 90}}"),
       }) {
    ok &= expect(
        !hm::stitching::read_stitch_camera_selection(invalid_camera).ok(),
        "malformed camera presets, unknown selections, source FOVs, and override keys must be rejected");
  }

  YAML::Node projection_config;
  projection_config["stitching"]["projection_parameters"]["general-panini"].push_back(100);
  projection_config["stitching"]["projection_parameters"]["general-panini"].push_back(0);
  projection_config["stitching"]["projection_parameters"]["general-panini"].push_back(0);
  auto panini_parameters = hm::stitching::read_stitch_projection_parameters(
      projection_config, hm::stitching::StitchProjection::kGeneralPanini);
  ok &= expect(
      panini_parameters.ok() && *panini_parameters == std::vector<double>({100.0, 0.0, 0.0}),
      "General Panini projection parameters must parse in Hugin order");
  YAML::Node missing_projection_config;
  auto default_panini_parameters = hm::stitching::read_stitch_projection_parameters(
      missing_projection_config, hm::stitching::StitchProjection::kGeneralPanini);
  ok &= expect(
      default_panini_parameters.ok() && *default_panini_parameters == std::vector<double>({100.0, 0.0, 0.0}),
      "older configs must migrate to General Panini's 100,0,0 defaults");
  YAML::Node invalid_projection_config = YAML::Clone(projection_config);
  invalid_projection_config["stitching"]["projection_parameters"]["general-panini"][0] = 151;
  ok &= expect(
      !hm::stitching::read_stitch_projection_parameters(
           invalid_projection_config, hm::stitching::StitchProjection::kGeneralPanini)
           .ok(),
      "out-of-range General Panini projection parameters must be rejected");
  invalid_projection_config = YAML::Clone(projection_config);
  invalid_projection_config["stitching"]["projection_parameters"]["general-panini"].remove(2);
  ok &= expect(
      !hm::stitching::read_stitch_projection_parameters(
           invalid_projection_config, hm::stitching::StitchProjection::kGeneralPanini)
           .ok(),
      "General Panini projection parameters with the wrong count must be rejected");
  invalid_projection_config = YAML::Clone(projection_config);
  invalid_projection_config["stitching"]["projection_parameters"]["panini"].push_back(1);
  ok &= expect(
      !hm::stitching::read_stitch_projection_parameters(
           invalid_projection_config, hm::stitching::StitchProjection::kGeneralPanini)
           .ok(),
      "fixed Panini projections must reject unsupported adjustable parameters");
  invalid_projection_config = YAML::Node(YAML::NodeType::Map);
  invalid_projection_config["stitching"]["projection_parameters"]["general_panini"] = YAML::Load("[100, 0, 0]");
  ok &= expect(
      !hm::stitching::read_stitch_projection_parameters(
           invalid_projection_config, hm::stitching::StitchProjection::kGeneralPanini)
           .ok(),
      "projection parameter maps must reject non-canonical keys instead of silently ignoring their values");
  YAML::Node biplane_config;
  biplane_config["stitching"]["projection_parameters"]["biplane"] = YAML::Load("[45, 0]");
  const auto biplane_sharp =
      hm::stitching::read_stitch_projection_parameters(biplane_config, hm::stitching::StitchProjection::kBiplane);
  biplane_config["stitching"]["projection_parameters"]["biplane"] = YAML::Load("[45, 1]");
  const auto biplane_rounded =
      hm::stitching::read_stitch_projection_parameters(biplane_config, hm::stitching::StitchProjection::kBiplane);
  biplane_config["stitching"]["projection_parameters"]["biplane"] = YAML::Load("[45, 0.5]");
  const auto biplane_fractional =
      hm::stitching::read_stitch_projection_parameters(biplane_config, hm::stitching::StitchProjection::kBiplane);
  ok &= expect(
      biplane_sharp.ok() && biplane_rounded.ok() && !biplane_fractional.ok(),
      "Biplane corners must accept only the exact Hugin boolean values 0 and 1");
  const bool projection_parameter_precision_valid =
      hm::stitching::ValidateStitchProjectionParameters(
          hm::stitching::StitchProjection::kAlbersEqualAreaConic, {0.01, 60.02})
          .ok() &&
      hm::stitching::ValidateStitchProjectionParameters(hm::stitching::StitchProjection::kBiplane, {45.12, 1.0}).ok() &&
      hm::stitching::ValidateStitchProjectionParameters(hm::stitching::StitchProjection::kTriplane, {60.12}).ok() &&
      hm::stitching::ValidateStitchProjectionParameters(
          hm::stitching::StitchProjection::kGeneralPanini, {100.12, 0.01, -0.01})
          .ok();
  const bool projection_parameter_precision_invalid =
      !hm::stitching::ValidateStitchProjectionParameters(
           hm::stitching::StitchProjection::kAlbersEqualAreaConic, {0.001, 60.0})
           .ok() &&
      !hm::stitching::ValidateStitchProjectionParameters(hm::stitching::StitchProjection::kBiplane, {45.001, 0.0})
           .ok() &&
      !hm::stitching::ValidateStitchProjectionParameters(hm::stitching::StitchProjection::kTriplane, {60.001}).ok() &&
      !hm::stitching::ValidateStitchProjectionParameters(
           hm::stitching::StitchProjection::kGeneralPanini, {100.001, 0.0, 0.0})
           .ok();
  invalid_projection_config = YAML::Clone(projection_config);
  invalid_projection_config["stitching"]["projection_parameters"]["general-panini"][0] = 100.123456789;
  const bool high_precision_yaml_rejected =
      !hm::stitching::read_stitch_projection_parameters(
           invalid_projection_config, hm::stitching::StitchProjection::kGeneralPanini)
           .ok();
  ok &= expect(
      projection_parameter_precision_valid && projection_parameter_precision_invalid && high_precision_yaml_rejected,
      "adjustable projection parameters must reject precision that Hugin cannot round-trip");

  const YAML::Node rink_profiles = YAML::Load(R"(
stitching:
  rink_configs:
    vallco: {display_name: Vallco, rotation_degrees: [0, -35, 0]}
    sharks-ice: {display_name: Sharks Ice, rotation_degrees: [0, -25, 0]}
  rink_config: vallco
)");
  const auto profiles = hm::stitching::read_stitch_rink_configurations(rink_profiles);
  ok &= expect(profiles.ok() && profiles->size() == 2, "rink profiles must retain both named venue defaults");
  for (const auto& [id, pitch] : std::vector<std::pair<std::string, double>>{{"vallco", -35}, {"sharks-ice", -25}}) {
    YAML::Node inherited = YAML::Clone(rink_profiles);
    inherited["stitching"]["rink_config"] = id;
    for (bool explicit_null : {false, true}) {
      if (explicit_null)
        inherited["stitching"]["projection_framing"]["rotation_degrees"] = YAML::Node(YAML::NodeType::Null);
      auto framing = hm::stitching::read_stitch_projection_framing(inherited);
      ok &= expect(
          framing.ok() && framing->rotation_degrees == std::array<double, 3>{0, pitch, 0} &&
              framing->rotation_inherited,
          "missing and null rotation must inherit the selected rink pitch");
      if (!framing.ok())
        continue;
      framing->horizontal_fov = 160;
      hm::stitching::write_stitch_projection_framing(inherited, *framing);
      ok &= expect(
          !inherited["stitching"]["projection_framing"]["rotation_degrees"],
          "saving another framing field must not freeze a venue default as a private override");
      YAML::Node changed_profile = YAML::Clone(inherited);
      changed_profile["stitching"]["rink_configs"][id]["rotation_degrees"][1] = pitch + 2;
      const auto changed = hm::stitching::read_stitch_projection_framing(changed_profile);
      ok &= expect(
          changed.ok() && changed->rotation_degrees[1] == pitch + 2 && *changed != *framing,
          "inherited angles must follow profile edits and invalidate geometry comparisons");
    }
    for (double override_pitch : {0.0, pitch, -12.0}) {
      YAML::Node overridden = YAML::Clone(inherited);
      overridden["stitching"]["projection_framing"]["rotation_degrees"] = std::vector<double>{0, override_pitch, 0};
      const auto explicit_framing = hm::stitching::read_stitch_projection_framing(overridden);
      ok &= expect(
          explicit_framing.ok() && explicit_framing->rotation_degrees[1] == override_pitch &&
              !explicit_framing->rotation_inherited,
          "an explicit game rotation, including zero or a value equal to the default, must win");
      if (explicit_framing.ok()) {
        hm::stitching::write_stitch_projection_framing(overridden, *explicit_framing);
        overridden["stitching"]["rink_config"] = id == "vallco" ? "sharks-ice" : "vallco";
        const auto changed_venue = hm::stitching::read_stitch_projection_framing(overridden);
        ok &= expect(
            changed_venue.ok() && *changed_venue == *explicit_framing && !changed_venue->rotation_inherited,
            "saving and changing venues must preserve an explicit rotation override");
      }
    }
  }
  for (const std::string invalid :
       {"rink_config: unknown",
        "rink_config: []",
        "rink_configs: []",
        "rink_configs: {vallco: {display_name: Vallco}}",
        "rink_configs: {vallco: {display_name: '', rotation_degrees: [0, -35, 0]}}",
        "rink_configs: {vallco: {display_name: Vallco, rotation_degrees: [0, .inf, 0]}}",
        "rink_configs: {vallco: {display_name: Vallco, rotation_degrees: [0, -35]}}",
        "rink_configs: {Vallco: {display_name: Vallco, rotation_degrees: [0, -35, 0]}}",
        "rink_configs: {vallco: {display_name: Vallco, rotation_degrees: [0, -35, 0], left: -30}}"}) {
    YAML::Node malformed = YAML::Load("stitching: {" + invalid + "}");
    if (!malformed["stitching"]["rink_config"])
      malformed["stitching"]["rink_config"] = "vallco";
    ok &= expect(
        !hm::stitching::read_stitch_projection_framing(malformed).ok(),
        "unknown selections and malformed profiles must fail before calibration");
  }

  YAML::Node overlay_rink = YAML::Clone(rink_profiles);
  overlay_rink["stitching"]["rink_configs"]["vallco"]["rotation_degrees"][1] = -40;
  YAML::Node private_rink = YAML::Load("stitching: {rink_config: vallco}");
  const auto context_materialized = hm::stitching::materialize_stitch_rink_context(private_rink, overlay_rink);
  const auto worker_rink = hm::stitching::read_stitch_projection_framing(private_rink);
  ok &= expect(
      context_materialized.ok() && *context_materialized && worker_rink.ok() && worker_rink->rotation_inherited &&
          worker_rink->rotation_degrees[1] == -40,
      "worker-visible context must resolve inherited custom overlay defaults");
  const auto same_context = hm::stitching::materialize_stitch_rink_context(private_rink, overlay_rink);
  ok &= expect(same_context.ok() && !*same_context, "repeated runtime context materialization must be stable");
  YAML::Node edited_context = YAML::Clone(private_rink);
  edited_context["stitching"]["rink_configs"]["vallco"]["rotation_degrees"][1] = -42;
  hm::stitching::restore_generated_stitch_rink_context(edited_context);
  ok &= expect(
      hm::stitching::read_stitch_projection_framing(edited_context)->rotation_degrees[1] == -42,
      "editing a generated profile must become private intent without being overwritten");
  const bool context_restored = hm::stitching::restore_generated_stitch_rink_context(private_rink);
  ok &= expect(
      context_restored && !private_rink["stitching"]["rink_configs"] &&
          private_rink["stitching"]["rink_config"].as<std::string>() == "vallco",
      "the next layered load must restore private selection without freezing overlay profile defaults");
  overlay_rink["stitching"]["rink_configs"]["vallco"]["rotation_degrees"][1] = -41;
  const auto refreshed_context = hm::stitching::materialize_stitch_rink_context(private_rink, overlay_rink);
  ok &= expect(
      refreshed_context.ok() && hm::stitching::read_stitch_projection_framing(private_rink)->rotation_degrees[1] == -41,
      "changed overlay defaults must reach the next worker generation");

  YAML::Node changed_selection = YAML::Clone(private_rink);
  changed_selection["stitching"]["rink_config"] = "sharks-ice";
  const bool selection_restored = hm::stitching::restore_generated_stitch_rink_context(changed_selection);
  ok &= expect(
      selection_restored && !changed_selection["stitching"]["rink_configs"] &&
          changed_selection["stitching"]["rink_config"].as<std::string>() == "sharks-ice",
      "editing only the selection must preserve it while restoring untouched inherited profile definitions");
  YAML::Node changed_sharks_default = YAML::Clone(overlay_rink);
  changed_sharks_default["stitching"]["rink_config"] = "sharks-ice";
  changed_sharks_default["stitching"]["rink_configs"]["sharks-ice"]["rotation_degrees"][1] = -28;
  const auto selection_refreshed =
      hm::stitching::materialize_stitch_rink_context(changed_selection, changed_sharks_default);
  const auto refreshed_selection_view = hm::stitching::read_stitch_projection_framing(changed_selection);
  ok &= expect(
      selection_refreshed.ok() && refreshed_selection_view.ok() && refreshed_selection_view->rotation_inherited &&
          refreshed_selection_view->rotation_degrees[1] == -28,
      "a selection-only edit must still follow subsequent shared profile updates");

  auto default_framing = hm::stitching::read_stitch_projection_framing(YAML::Node());
  const auto rink_view = hm::stitching::read_stitch_projection_framing(
      YAML::Load("stitching: {projection_framing: {rotation_degrees: [0, -35, 3], crop: [0.02, 0.98, 0.54, 1]}}"));
  ok &= expect(rink_view.ok(), "camera-space leveling and a normalized crop must parse");
  if (rink_view.ok()) {
    YAML::Node round_trip;
    hm::stitching::write_stitch_projection_framing(round_trip, *rink_view);
    const auto parsed = hm::stitching::read_stitch_projection_framing(round_trip);
    ok &= expect(parsed.ok() && *parsed == *rink_view, "projection leveling and crop must round-trip exactly");
    auto changed = *rink_view;
    changed.rotation_degrees[1] += 1;
    ok &= expect(changed != *rink_view, "leveling changes must invalidate map and generation comparisons");
    changed = *rink_view;
    changed.crop[0] += 0.01;
    ok &= expect(changed != *rink_view, "crop changes must invalidate map and generation comparisons");
  }
  for (const std::string view :
       {"rotation_degrees: [0, 1]",
        "rotation_degrees: [0, .nan, 0]",
        "rotation_degrees: [0, 181, 0]",
        "crop: [0, 1, 0]",
        "crop: [-0.1, 1, 0, 1]",
        "crop: [0.9, 0.1, 0, 1]",
        "crop: [0, 1, 0.5, 0.5]",
        "crop: [0, 1, 0, .inf]",
        "auto_crop: true, crop: [0, 1, 0.5, 1]"}) {
    ok &= expect(
        !hm::stitching::read_stitch_projection_framing(YAML::Load("stitching: {projection_framing: {" + view + "}}"))
             .ok(),
        "invalid leveling and crop configurations must fail before Hugin runs");
  }
  ok &= expect(
      default_framing.ok() && !default_framing->auto_fov && default_framing->horizontal_fov == 180.0 &&
          default_framing->auto_canvas && !default_framing->auto_crop,
      "older configs must default to fixed 180-degree FOV, automatic canvas, and uncropped projection bounds");
  for (unsigned mask = 0; mask < 8; ++mask) {
    const hm::stitching::StitchProjectionFraming expected{
        (mask & 1U) != 0, mask & 1U ? 185.0 : 180.0, (mask & 2U) != 0, (mask & 4U) != 0};
    YAML::Node framing_config(YAML::NodeType::Map);
    hm::stitching::write_stitch_projection_framing(framing_config, expected);
    const auto parsed = hm::stitching::read_stitch_projection_framing(framing_config);
    ok &= expect(
        parsed.ok() && *parsed == expected,
        "every Auto FOV/Canvas/Crop checkbox permutation must round-trip with 180/185-degree values");
  }
  for (const YAML::Node& invalid_framing : {
           YAML::Load("stitching: {projection_framing: invalid}"),
           YAML::Load("stitching: {projection_framing: {unknown: true}}"),
           YAML::Load("stitching: {projection_framing: {auto_fov: maybe}}"),
           YAML::Load("stitching: {projection_framing: {horizontal_fov: invalid}}"),
           YAML::Load("stitching: {projection_framing: {horizontal_fov: 0}}"),
           YAML::Load("stitching: {projection_framing: {horizontal_fov: 361}}"),
           YAML::Load("stitching: {projection_framing: {horizontal_fov: .nan}}"),
       }) {
    ok &= expect(
        !hm::stitching::read_stitch_projection_framing(invalid_framing).ok(),
        "malformed projection framing values and unknown keys must be rejected");
  }
  const auto panini_zero_limit = hm::stitching::MaximumStitchProjectionHorizontalFov(
      hm::stitching::StitchProjection::kGeneralPanini, {0.0, 0.0, 0.0});
  const auto panini_standard_limit = hm::stitching::MaximumStitchProjectionHorizontalFov(
      hm::stitching::StitchProjection::kGeneralPanini, {100.0, 0.0, 0.0});
  const auto panini_cylindrical_limit = hm::stitching::MaximumStitchProjectionHorizontalFov(
      hm::stitching::StitchProjection::kGeneralPanini, {150.0, 0.0, 0.0});
  const auto biplane_limit =
      hm::stitching::MaximumStitchProjectionHorizontalFov(hm::stitching::StitchProjection::kBiplane, {45.0, 0.0});
  const auto triplane_limit =
      hm::stitching::MaximumStitchProjectionHorizontalFov(hm::stitching::StitchProjection::kTriplane, {60.0});
  ok &= expect(
      panini_zero_limit.ok() && std::abs(*panini_zero_limit - 160.0) < 1e-9 && panini_standard_limit.ok() &&
          std::abs(*panini_standard_limit - 319.9135435412871) < 1e-9 && panini_cylindrical_limit.ok() &&
          std::abs(*panini_cylindrical_limit - 180.00763969192198) < 1e-9 && biplane_limit.ok() &&
          *biplane_limit == 224.0 && triplane_limit.ok() && *triplane_limit == 299.0,
      "parameterized projection FOV limits must match libpano's dynamic formulas");

  auto first_lock = hm::stitching::GameConfigTransactionLock::Acquire(root);
  ok &= expect(first_lock.ok(), "first game-config transaction must lock");
  const auto unavailable_lock = hm::stitching::GameConfigTransactionLock::TryAcquire(root);
  ok &= expect(
      first_lock.ok() && absl::IsUnavailable(unavailable_lock.status()),
      "nonblocking config transactions must report an active publisher");
  std::atomic<bool> reader_finished{false};
  std::atomic<bool> reader_succeeded{false};
  std::thread waiter([&]() {
    auto loaded = hm::stitching::load_game_config_file(saved_state(root) / "config.yaml");
    reader_succeeded = loaded.ok() && loaded->has_value();
    reader_finished = true;
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  ok &= expect(!reader_finished.load(), "a runtime config read must wait for an in-progress rink/config publication");
  if (first_lock.ok())
    first_lock->reset();
  waiter.join();
  ok &= expect(reader_succeeded.load(), "a waiting runtime config read must resume with a complete generation");
  auto available_lock = hm::stitching::GameConfigTransactionLock::TryAcquire(root);
  ok &= expect(available_lock.ok(), "nonblocking config transactions must recover and lock when idle");
  if (available_lock.ok())
    available_lock->reset();
  const fs::path symlinked_game_root = root.parent_path() / (root.filename().string() + "-symlink");
  fs::create_directory_symlink(root, symlinked_game_root);
  const auto symlinked_game_read =
      hm::stitching::load_game_config_file(saved_state(symlinked_game_root) / "config.yaml");
  ok &= expect(
      symlinked_game_read.ok() && symlinked_game_read->has_value(),
      "config recovery must follow and pin a caller-selected symlinked game directory");
  fs::remove(symlinked_game_root);

  const pid_t first = ::fork();
  if (first == 0)
    _exit(update_key(root, "first"));
  const pid_t second = ::fork();
  if (second == 0)
    _exit(update_key(root, "second"));
  int first_status = 0;
  int second_status = 0;
  ::waitpid(first, &first_status, 0);
  ::waitpid(second, &second_status, 0);
  ok &= expect(
      WIFEXITED(first_status) && WEXITSTATUS(first_status) == 0 && WIFEXITED(second_status) &&
          WEXITSTATUS(second_status) == 0,
      "concurrent config writers must both publish successfully");
  YAML::Node merged = YAML::LoadFile((saved_state(root) / "config.yaml").string());
  ok &= expect(
      merged["unrelated"]["keep"].as<bool>() && merged["writers"]["first"].as<bool>() &&
          merged["writers"]["second"].as<bool>(),
      "serialized disjoint config updates must preserve every key");
  struct stat metadata{};
  ok &= expect(
      ::stat((saved_state(root) / "config.yaml").c_str(), &metadata) == 0 && (metadata.st_mode & 0777) == 0600,
      "atomically published private config must be owner-only");

  YAML::Node absent_baseline;
  YAML::Node first_save(YAML::NodeType::Map);
  first_save["pipeline"]["generated"] = true;
  YAML::Node concurrently_created(YAML::NodeType::Map);
  concurrently_created["hstream_ui"]["keep"] = true;
  concurrently_created["pipeline"]["remote"] = true;
  const YAML::Node first_merged =
      hm::stitching::apply_game_config_diff(absent_baseline, first_save, concurrently_created);
  ok &= expect(
      first_merged["pipeline"]["generated"].as<bool>() && first_merged["pipeline"]["remote"].as<bool>() &&
          first_merged["hstream_ui"]["keep"].as<bool>(),
      "a first save after an absent baseline must preserve concurrent siblings in the same map");

  YAML::Node removed_selection(YAML::NodeType::Map);
  removed_selection["hstream_ui"]["video_roles"]["right"] = YAML::Node(YAML::NodeType::Sequence);
  YAML::Node original_selection(YAML::NodeType::Map);
  original_selection["hstream_ui"]["video_roles"]["right"].push_back("A.mp4");
  original_selection["game"]["stitching"]["frame_offsets"]["right"] = 90;
  YAML::Node concurrent_selection = YAML::Clone(removed_selection);
  concurrent_selection["hstream_ui"]["video_roles"]["right"].push_back("B.mp4");
  concurrent_selection["game"]["stitching"]["frame_offsets"]["right"] = 91;
  concurrent_selection["concurrent"]["keep"] = true;
  const YAML::Node rollback_merged =
      hm::stitching::merge_game_config_rollback(removed_selection, original_selection, concurrent_selection);
  ok &= expect(
      rollback_merged["hstream_ui"]["video_roles"]["right"].size() == 2 &&
          rollback_merged["hstream_ui"]["video_roles"]["right"][0].as<std::string>() == "A.mp4" &&
          rollback_merged["hstream_ui"]["video_roles"]["right"][1].as<std::string>() == "B.mp4" &&
          rollback_merged["game"]["stitching"]["frame_offsets"]["right"].as<int>() == 91 &&
          rollback_merged["concurrent"]["keep"].as<bool>(),
      "rollback merging must restore removed sequence entries without overwriting same-path concurrent updates");

  YAML::Node auto_published(YAML::NodeType::Map);
  YAML::Node pre_auto(YAML::NodeType::Map);
  pre_auto["hstream_ui"]["video_roles"]["left"].push_back("A.mp4");
  YAML::Node post_auto(YAML::NodeType::Map);
  post_auto["hstream_ui"]["video_roles"]["left"].push_back("B.mp4");
  const YAML::Node absent_sequence_merged =
      hm::stitching::merge_game_config_rollback(auto_published, pre_auto, post_auto);
  ok &= expect(
      absent_sequence_merged["hstream_ui"]["video_roles"]["left"].size() == 2 &&
          absent_sequence_merged["hstream_ui"]["video_roles"]["left"][0].as<std::string>() == "A.mp4" &&
          absent_sequence_merged["hstream_ui"]["video_roles"]["left"][1].as<std::string>() == "B.mp4",
      "rollback merging must restore a sequence deleted by the baseline alongside a newer sequence");

  YAML::Node ordered_baseline(YAML::NodeType::Sequence);
  ordered_baseline.push_back("C.mp4");
  YAML::Node ordered_desired(YAML::NodeType::Sequence);
  ordered_desired.push_back("A.mp4");
  ordered_desired.push_back("C.mp4");
  YAML::Node ordered_latest(YAML::NodeType::Sequence);
  ordered_latest.push_back("B.mp4");
  ordered_latest.push_back("C.mp4");
  const YAML::Node ordered_merged =
      hm::stitching::merge_game_config_rollback(ordered_baseline, ordered_desired, ordered_latest);
  ok &= expect(
      ordered_merged.size() == 3 && ordered_merged[0].as<std::string>() == "B.mp4" &&
          ordered_merged[1].as<std::string>() == "A.mp4" && ordered_merged[2].as<std::string>() == "C.mp4",
      "rollback merging must preserve the latest sequence's relative order around restored entries");

  const fs::path visible_user_directory = saved_state(root) / "hstream-rink-ABC123";
  fs::create_directories(visible_user_directory);
  std::ofstream(visible_user_directory / "notes.txt") << "operator-owned\n";
  const fs::path visible_user_file = saved_state(root) / "hstream-rink-DEF456";
  std::ofstream(visible_user_file) << "operator-owned\n";
  const fs::path visible_user_symlink = saved_state(root) / "hstream-rink-GHI789";
  fs::create_symlink(visible_user_file, visible_user_symlink);
  ok &= expect(
      hm::stitching::mark_transaction_recovery_pending(saved_state(root), hm::stitching::TransactionJournalKind::kRink)
              .ok() &&
          hm::stitching::load_game_config_file(saved_state(root) / "config.yaml").ok() &&
          fs::exists(visible_user_directory / "notes.txt") && fs::is_regular_file(visible_user_file) &&
          fs::is_symlink(visible_user_symlink),
      "rink recovery must ignore unauthenticated visible directory, file, and symlink prefix collisions");

  const fs::path interrupted = saved_state(root) / ".hstream-rink-interrupted";
  fs::create_directories(interrupted / "previous");
  std::ofstream(interrupted / "previous" / "config.yaml") << "recovered:\n  old: true\n";
  std::ofstream(interrupted / "previous" / "rink_mask_0.png") << "old-mask";
  std::ofstream(interrupted / "new-files") << "config.yaml\nrink_mask_0.png\n";
  std::ofstream(interrupted / "state") << "PREPARED\n";
  std::ofstream(saved_state(root) / "config.yaml") << "interrupted: true\n";
  std::ofstream(saved_state(root) / "rink_mask_0.png") << "new-mask";
  const fs::path rollback_state_target = root / "rink-rollback-state-target";
  std::ofstream(rollback_state_target) << "preserved\n";
  fs::create_symlink(rollback_state_target, interrupted / "state.rolled_back");
  ::setenv("HM_TEST_RINK_DISABLE_LINK_CLONE", "1", 1);
  auto recovered_read = hm::stitching::load_game_config_file(saved_state(root) / "config.yaml");
  ::unsetenv("HM_TEST_RINK_DISABLE_LINK_CLONE");
  ok &= expect(
      recovered_read.ok() && recovered_read->has_value(),
      "recovery-aware config reads must recover a prepared rink transaction");
  if (recovered_read.ok() && recovered_read->has_value()) {
    auto recovered_lock = hm::stitching::GameConfigTransactionLock::Acquire(root);
    ok &= expect(recovered_lock.ok(), "config update after recovery must lock");
    if (recovered_lock.ok()) {
      YAML::Node config = **recovered_read;
      config["after_recovery"] = true;
      ok &= expect(
          hm::stitching::publish_game_config(root, YAML::Dump(config) + "\n").ok(),
          "a config update after rink recovery must publish");
    }
  }
  YAML::Node recovered = YAML::LoadFile((saved_state(root) / "config.yaml").string());
  ok &= expect(
      recovered["recovered"]["old"].as<bool>() && recovered["after_recovery"].as<bool>() && !recovered["interrupted"],
      "rink recovery must precede and preserve the subsequent config mutation");
  ok &= expect(
      [&]() {
        std::ifstream input(rollback_state_target, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()) == "preserved\n";
      }(),
      "rink rollback state publication must replace a journal symlink without following it");
  ok &= expect(!fs::exists(interrupted), "recovered rink journal must be removed");
  fs::remove(rollback_state_target);

  const fs::path symlinked_transaction = saved_state(root) / ".hstream-rink-symlinked-transaction";
  const fs::path transaction_target = root / "rink-transaction-symlink-target";
  fs::create_directories(transaction_target / "previous");
  fs::copy_file(saved_state(root) / "config.yaml", transaction_target / "previous" / "config.yaml");
  fs::copy_file(saved_state(root) / "rink_mask_0.png", transaction_target / "previous" / "rink_mask_0.png");
  std::ofstream(transaction_target / "new-files") << "config.yaml\nrink_mask_0.png\n";
  std::ofstream(transaction_target / "state") << "PREPARED\n";
  fs::create_directory_symlink(transaction_target, symlinked_transaction);
  const std::string config_before_symlinked_transaction = [&]() {
    std::ifstream input(saved_state(root) / "config.yaml", std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  }();
  const auto symlinked_transaction_read = hm::stitching::load_game_config_file(saved_state(root) / "config.yaml");
  ok &= expect(
      absl::IsFailedPrecondition(symlinked_transaction_read.status()) &&
          fs::is_symlink(fs::symlink_status(symlinked_transaction)) &&
          [&]() {
            std::ifstream input(transaction_target / "state", std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()) == "PREPARED\n";
          }() &&
          [&]() {
            std::ifstream input(saved_state(root) / "config.yaml", std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()) ==
                config_before_symlinked_transaction;
          }(),
      "config recovery must reject a symlinked transaction directory without mutating either generation");
  fs::remove(symlinked_transaction);
  fs::remove_all(transaction_target);

  const fs::path symlinked_previous = saved_state(root) / ".hstream-rink-symlinked-previous";
  const fs::path previous_target = root / "rink-previous-symlink-target";
  fs::create_directories(symlinked_previous);
  fs::create_directories(previous_target);
  fs::copy_file(saved_state(root) / "config.yaml", previous_target / "config.yaml");
  fs::copy_file(saved_state(root) / "rink_mask_0.png", previous_target / "rink_mask_0.png");
  fs::create_directory_symlink(previous_target, symlinked_previous / "previous");
  std::ofstream(symlinked_previous / "new-files") << "config.yaml\nrink_mask_0.png\n";
  std::ofstream(symlinked_previous / "state") << "PREPARED\n";
  const auto symlinked_previous_read = hm::stitching::load_game_config_file(saved_state(root) / "config.yaml");
  ok &= expect(
      absl::IsFailedPrecondition(symlinked_previous_read.status()) && fs::exists(symlinked_previous) &&
          fs::is_symlink(fs::symlink_status(symlinked_previous / "previous")) &&
          fs::is_regular_file(previous_target / "config.yaml"),
      "config recovery must reject a symlinked rollback directory without consuming its target");
  fs::remove_all(symlinked_previous);
  fs::remove_all(previous_target);

  const auto root_config_contents = [&]() {
    std::ifstream input(saved_state(root) / "config.yaml", std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  };
  const fs::path missing_previous = saved_state(root) / ".hstream-rink-missing-previous";
  fs::create_directories(missing_previous);
  std::ofstream(missing_previous / "new-files") << "config.yaml\nrink_mask_0.png\n";
  std::ofstream(missing_previous / "state") << "PREPARED\n";
  const std::string config_before_missing_previous = root_config_contents();
  const auto missing_previous_read = hm::stitching::load_game_config_file(saved_state(root) / "config.yaml");
  ok &= expect(
      absl::IsFailedPrecondition(missing_previous_read.status()) && fs::exists(missing_previous) &&
          root_config_contents() == config_before_missing_previous,
      "config recovery must reject a prepared journal without backups before mutating committed files");
  fs::remove_all(missing_previous);

  const fs::path unmanifested_backup = saved_state(root) / ".hstream-rink-unmanifested-backup";
  fs::create_directories(unmanifested_backup / "previous");
  fs::copy_file(saved_state(root) / "config.yaml", unmanifested_backup / "previous" / "config.yaml");
  std::ofstream(unmanifested_backup / "previous" / "s.png") << "unmanifested";
  std::ofstream(unmanifested_backup / "new-files") << "config.yaml\nrink_mask_0.png\n";
  std::ofstream(unmanifested_backup / "state") << "PREPARED\n";
  const std::string config_before_unmanifested_backup = root_config_contents();
  const auto unmanifested_backup_read = hm::stitching::load_game_config_file(saved_state(root) / "config.yaml");
  ok &= expect(
      absl::IsInvalidArgument(unmanifested_backup_read.status()) && fs::exists(unmanifested_backup) &&
          root_config_contents() == config_before_unmanifested_backup && !fs::exists(saved_state(root) / "s.png"),
      "config recovery must reject an unmanifested validly named backup before root mutation");
  fs::remove_all(unmanifested_backup);

  const fs::path oversized_backup = saved_state(root) / ".hstream-rink-oversized-backup";
  fs::create_directories(oversized_backup / "previous");
  fs::copy_file(saved_state(root) / "config.yaml", oversized_backup / "previous" / "config.yaml");
  fs::copy_file(saved_state(root) / "rink_mask_0.png", oversized_backup / "previous" / "rink_mask_0.png");
  const bool oversized_backup_created =
      ::truncate((oversized_backup / "previous" / "config.yaml").c_str(), 16LL * 1024LL * 1024LL + 1) == 0;
  std::ofstream(oversized_backup / "new-files") << "config.yaml\nrink_mask_0.png\n";
  std::ofstream(oversized_backup / "state") << "PREPARED\n";
  const std::string config_before_oversized_backup = root_config_contents();
  const auto oversized_backup_read = hm::stitching::load_game_config_file(saved_state(root) / "config.yaml");
  ok &= expect(
      oversized_backup_created && absl::IsFailedPrecondition(oversized_backup_read.status()) &&
          fs::exists(oversized_backup) && root_config_contents() == config_before_oversized_backup,
      "config recovery must reject an oversized backup before deleting the committed generation");
  fs::remove_all(oversized_backup);

  const fs::path over_count = saved_state(root) / ".hstream-rink-over-count";
  fs::create_directories(over_count / "previous");
  {
    std::ofstream manifest(over_count / "new-files");
    manifest << "config.yaml\n";
    for (size_t index = 0; index < 65; ++index)
      manifest << "rink_mask_" << index << ".png\n";
  }
  std::ofstream(over_count / "state") << "PREPARED\n";
  const std::string config_before_over_count = root_config_contents();
  const auto over_count_read = hm::stitching::load_game_config_file(saved_state(root) / "config.yaml");
  ok &= expect(
      absl::IsResourceExhausted(over_count_read.status()) && fs::exists(over_count) &&
          root_config_contents() == config_before_over_count,
      "config recovery must reject over-count rink journals before staging any restore");
  fs::remove_all(over_count);

  const fs::path symlinked_manifest = saved_state(root) / ".hstream-rink-symlinked-manifest";
  const fs::path manifest_target = root / "rink-manifest-symlink-target";
  fs::create_directories(symlinked_manifest / "previous");
  fs::copy_file(saved_state(root) / "config.yaml", symlinked_manifest / "previous" / "config.yaml");
  fs::copy_file(saved_state(root) / "rink_mask_0.png", symlinked_manifest / "previous" / "rink_mask_0.png");
  std::ofstream(manifest_target) << "config.yaml\nrink_mask_0.png\n";
  fs::create_symlink(manifest_target, symlinked_manifest / "new-files");
  std::ofstream(symlinked_manifest / "state") << "PREPARED\n";
  const std::string config_before_symlinked_manifest = [&]() {
    std::ifstream input(saved_state(root) / "config.yaml", std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  }();
  const auto symlinked_manifest_read = hm::stitching::load_game_config_file(saved_state(root) / "config.yaml");
  ok &= expect(
      absl::IsFailedPrecondition(symlinked_manifest_read.status()) && fs::exists(symlinked_manifest) &&
          fs::is_symlink(fs::symlink_status(symlinked_manifest / "new-files")) &&
          [&]() {
            std::ifstream input(saved_state(root) / "config.yaml", std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()) ==
                config_before_symlinked_manifest;
          }(),
      "config recovery must reject a symlinked manifest before removing committed artifacts");
  fs::remove_all(symlinked_manifest);
  fs::remove(manifest_target);

  const fs::path unreadable = saved_state(root) / ".hstream-rink-unreadable";
  fs::create_directories(unreadable / "previous");
  fs::copy_file(saved_state(root) / "config.yaml", unreadable / "previous" / "config.yaml");
  fs::copy_file(saved_state(root) / "rink_mask_0.png", unreadable / "previous" / "rink_mask_0.png");
  std::ofstream(unreadable / "new-files") << "config.yaml\nrink_mask_0.png\n";
  std::ofstream(unreadable / "state") << "PREPARED\n";
  const std::string config_before_unreadable_recovery = [&]() {
    std::ifstream input(saved_state(root) / "config.yaml", std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  }();
  fs::permissions(unreadable / "previous", fs::perms::owner_exec, fs::perm_options::replace);
  const auto unreadable_read = hm::stitching::load_game_config_file(saved_state(root) / "config.yaml");
  ok &= expect(
      !unreadable_read.ok() && fs::exists(unreadable) && fs::is_regular_file(saved_state(root) / "config.yaml") &&
          [&]() {
            std::ifstream input(saved_state(root) / "config.yaml", std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()) ==
                config_before_unreadable_recovery;
          }(),
      "failed config backup enumeration must preserve the journal and committed config");
  fs::permissions(unreadable / "previous", fs::perms::owner_all, fs::perm_options::replace);
  fs::remove_all(unreadable);

  const fs::path symlinked_backup = saved_state(root) / ".hstream-rink-symlinked-backup";
  const fs::path symlinked_backup_target = root / "config-backup-symlink-target.yaml";
  fs::create_directories(symlinked_backup / "previous");
  fs::copy_file(saved_state(root) / "config.yaml", symlinked_backup_target);
  fs::create_symlink(symlinked_backup_target, symlinked_backup / "previous" / "config.yaml");
  fs::copy_file(saved_state(root) / "rink_mask_0.png", symlinked_backup / "previous" / "rink_mask_0.png");
  std::ofstream(symlinked_backup / "new-files") << "config.yaml\nrink_mask_0.png\n";
  std::ofstream(symlinked_backup / "state") << "PREPARED\n";
  const std::string config_before_symlinked_backup = [&]() {
    std::ifstream input(saved_state(root) / "config.yaml", std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  }();
  const auto symlinked_backup_read = hm::stitching::load_game_config_file(saved_state(root) / "config.yaml");
  ok &= expect(
      !symlinked_backup_read.ok() && fs::exists(symlinked_backup) &&
          fs::is_symlink(fs::symlink_status(symlinked_backup / "previous" / "config.yaml")) &&
          [&]() {
            std::ifstream input(saved_state(root) / "config.yaml", std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()) ==
                config_before_symlinked_backup;
          }(),
      "config recovery must reject a symlinked rollback backup before mutating the committed config");
  fs::remove_all(symlinked_backup);
  fs::remove(symlinked_backup_target);

  const fs::path fifo_state = saved_state(root) / ".hstream-rink-fifo-state";
  fs::create_directories(fifo_state);
  ok &= expect(::mkfifo((fifo_state / "state").c_str(), 0600) == 0, "FIFO transaction-state fixture must be created");
  const auto fifo_state_read = hm::stitching::load_game_config_file(saved_state(root) / "config.yaml");
  ok &= expect(
      absl::IsFailedPrecondition(fifo_state_read.status()) && fs::exists(fifo_state),
      "config recovery must reject a FIFO state without blocking");
  fs::remove_all(fifo_state);

  std::ofstream(saved_state(root) / "config.yaml") << "generation: old\n";
  std::ofstream(saved_state(root) / "rink_mask_0.png") << "old-mask-zero";
  std::ofstream(saved_state(root) / "rink_mask_1.png") << "old-mask-one";
  std::ofstream(saved_state(root) / "s.png") << "old-stitched-snapshot";
  absl::StatusOr<size_t> oversized_invalidation = absl::FailedPreconditionError("fixture lock unavailable");
  const bool oversized_mask_created =
      ::truncate((saved_state(root) / "rink_mask_0.png").c_str(), 128LL * 1024LL * 1024LL + 1) == 0;
  {
    auto oversized_lock = hm::stitching::GameConfigTransactionLock::Acquire(root);
    if (oversized_lock.ok()) {
      ::setenv("HM_TEST_RINK_DISABLE_LINK_CLONE", "1", 1);
      oversized_invalidation = hm::stitching::publish_game_config_without_rink_masks(
          root, "generation: oversized-must-not-publish\n", /*remove_stitched_snapshot=*/false);
      ::unsetenv("HM_TEST_RINK_DISABLE_LINK_CLONE");
    }
  }
  ok &= expect(
      oversized_mask_created && absl::IsFailedPrecondition(oversized_invalidation.status()) &&
          YAML::LoadFile((saved_state(root) / "config.yaml").string())["generation"].as<std::string>() == "old",
      "rink rollback publication must reject oversized masks before portable copying");
  std::ofstream(saved_state(root) / "rink_mask_0.png", std::ios::trunc) << "old-mask-zero";
  const fs::path invalidation_symlink_target = root / "snapshot-symlink-target.png";
  std::error_code invalidation_symlink_error;
  fs::rename(saved_state(root) / "s.png", invalidation_symlink_target, invalidation_symlink_error);
  fs::create_symlink(invalidation_symlink_target, saved_state(root) / "s.png", invalidation_symlink_error);
  absl::StatusOr<size_t> symlinked_invalidation = absl::FailedPreconditionError("fixture lock unavailable");
  {
    auto symlinked_invalidation_lock = hm::stitching::GameConfigTransactionLock::Acquire(root);
    if (symlinked_invalidation_lock.ok()) {
      symlinked_invalidation = hm::stitching::publish_game_config_without_rink_masks(
          root, "generation: new\n", /*remove_stitched_snapshot=*/true);
    }
  }
  ok &= expect(
      !invalidation_symlink_error && absl::IsFailedPrecondition(symlinked_invalidation.status()) &&
          fs::is_symlink(fs::symlink_status(saved_state(root) / "s.png")) &&
          [&]() {
            std::ifstream input(invalidation_symlink_target, std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()) ==
                "old-stitched-snapshot";
          }() &&
          YAML::LoadFile((saved_state(root) / "config.yaml").string())["generation"].as<std::string>() == "old",
      "rink invalidation must reject a symlinked snapshot without mutating its target or config");
  fs::remove(saved_state(root) / "s.png", invalidation_symlink_error);
  fs::rename(invalidation_symlink_target, saved_state(root) / "s.png", invalidation_symlink_error);
  ok &= expect(!invalidation_symlink_error, "symlinked invalidation fixture must restore the regular snapshot");
  struct stat original_snapshot_metadata{};
  ok &= expect(
      ::stat((saved_state(root) / "s.png").c_str(), &original_snapshot_metadata) == 0,
      "rink invalidation snapshot fixture must have a stable inode");
  auto invalidation_lock = hm::stitching::GameConfigTransactionLock::Acquire(root);
  ok &= expect(invalidation_lock.ok(), "rink invalidation test must acquire the config transaction");
  if (invalidation_lock.ok()) {
    ::setenv("HM_TEST_RINK_INVALIDATION_FAIL_AFTER_REMOVE", "1", 1);
    const auto failed = hm::stitching::publish_game_config_without_rink_masks(
        root, "generation: new\n", /*remove_stitched_snapshot=*/true);
    ::unsetenv("HM_TEST_RINK_INVALIDATION_FAIL_AFTER_REMOVE");
    ok &= expect(!failed.ok(), "injected rink invalidation failure must abort publication");
    const YAML::Node rolled_back = YAML::LoadFile((saved_state(root) / "config.yaml").string());
    struct stat restored_snapshot_metadata{};
    ok &= expect(
        rolled_back["generation"].as<std::string>() == "old" &&
            fs::is_regular_file(saved_state(root) / "rink_mask_0.png") &&
            fs::is_regular_file(saved_state(root) / "rink_mask_1.png") &&
            fs::is_regular_file(saved_state(root) / "s.png") &&
            ::stat((saved_state(root) / "s.png").c_str(), &restored_snapshot_metadata) == 0 &&
            restored_snapshot_metadata.st_ino != original_snapshot_metadata.st_ino &&
            restored_snapshot_metadata.st_dev == original_snapshot_metadata.st_dev &&
            [&]() {
              std::ifstream input(saved_state(root) / "s.png", std::ios::binary);
              return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()) ==
                  "old-stitched-snapshot";
            }(),
        "failed rink invalidation must restore an independent copy of the complete prior config/canvas generation");
    const auto published = hm::stitching::publish_game_config_without_rink_masks(
        root, "generation: new\n", /*remove_stitched_snapshot=*/true);
    ok &= expect(
        published.ok() && *published == 3 &&
            YAML::LoadFile((saved_state(root) / "config.yaml").string())["generation"].as<std::string>() == "new" &&
            !fs::exists(saved_state(root) / "rink_mask_0.png") && !fs::exists(saved_state(root) / "rink_mask_1.png") &&
            !fs::exists(saved_state(root) / "s.png"),
        "successful canvas invalidation must atomically publish config and remove every canvas-relative artifact");
    struct stat invalidated_metadata{};
    ok &= expect(
        ::stat((saved_state(root) / "config.yaml").c_str(), &invalidated_metadata) == 0 &&
            (invalidated_metadata.st_mode & 0777) == 0600,
        "rink invalidation must publish the replacement private config as owner-only");

    ok &= expect(
        hm::stitching::validate_no_pending_live_stitched_output_authorization_file_locked(
            saved_state(root) / "config.yaml")
            .ok(),
        "Hugin publication validation must allow a config without a live authorization");
    ok &= expect(
        hm::stitching::publish_game_config(root, "rink:\n  stitched_output_pending_generation: pending-generation\n")
            .ok(),
        "incomplete live authorization fixture must publish");
    ok &= expect(
        absl::IsInvalidArgument(
            hm::stitching::validate_no_pending_live_stitched_output_authorization_file_locked(
                saved_state(root) / "config.yaml")),
        "Hugin publication validation must reject an incomplete live authorization");
    const auto live_owner = hm::stitching::current_live_stitched_output_owner_process();
    ok &= expect(live_owner.ok(), "live authorization fixture must identify its owner process");
    const size_t boot_separator = live_owner.ok() ? live_owner->rfind(':') : std::string::npos;
    ok &= expect(
        boot_separator != std::string::npos && boot_separator != live_owner->find(':') &&
            hm::stitching::live_stitched_output_owner_process_is_active(*live_owner).value_or(false),
        "the current process identity must include and match the Linux boot identity");
    if (boot_separator != std::string::npos) {
      const std::string legacy_owner = live_owner->substr(0, boot_separator);
      const std::string wrong_boot_owner = legacy_owner + ":different-linux-boot";
      ok &= expect(
          !hm::stitching::live_stitched_output_owner_process_is_active(legacy_owner).value_or(true),
          "a legacy owner identity without a boot ID must not retain publication authority");
      ok &= expect(
          !hm::stitching::live_stitched_output_owner_process_is_active(wrong_boot_owner).value_or(true),
          "an owner identity from another Linux boot must not retain publication authority");
    }
    int owner_pipe[2] = {-1, -1};
    const bool owner_pipe_created = ::pipe(owner_pipe) == 0;
    const pid_t zombie_owner = owner_pipe_created ? ::fork() : -1;
    if (zombie_owner == 0) {
      ::close(owner_pipe[0]);
      const auto identity = hm::stitching::current_live_stitched_output_owner_process();
      const ssize_t written =
          identity.ok() ? ::write(owner_pipe[1], identity->data(), identity->size()) : static_cast<ssize_t>(-1);
      _exit(identity.ok() && written == static_cast<ssize_t>(identity->size()) ? 0 : 1);
    }
    std::string zombie_identity;
    if (zombie_owner > 0) {
      ::close(owner_pipe[1]);
      char buffer[256];
      ssize_t read_size = 0;
      while ((read_size = ::read(owner_pipe[0], buffer, sizeof(buffer))) > 0)
        zombie_identity.append(buffer, static_cast<size_t>(read_size));
      ::close(owner_pipe[0]);
    } else if (owner_pipe_created) {
      ::close(owner_pipe[0]);
      ::close(owner_pipe[1]);
    }
    siginfo_t zombie_info{};
    int zombie_wait_result = -1;
    if (zombie_owner > 0) {
      do {
        zombie_wait_result = ::waitid(P_PID, zombie_owner, &zombie_info, WEXITED | WNOWAIT);
      } while (zombie_wait_result != 0 && errno == EINTR);
    }
    const auto zombie_active = zombie_identity.empty()
        ? absl::StatusOr<bool>(absl::InternalError("Zombie owner fixture did not report an identity"))
        : hm::stitching::live_stitched_output_owner_process_is_active(zombie_identity);
    int zombie_status = 0;
    if (zombie_owner > 0)
      ::waitpid(zombie_owner, &zombie_status, 0);
    ok &= expect(
        zombie_owner > 0 && zombie_wait_result == 0 && zombie_info.si_pid == zombie_owner && zombie_active.ok() &&
            !*zombie_active && WIFEXITED(zombie_status) && WEXITSTATUS(zombie_status) == 0,
        "an exited but unreaped owner process must not retain publication authority");
    ok &= expect(
        hm::stitching::publish_game_config(
            root,
            "rink:\n  stitched_output_pending_generation: pending-generation\n"
            "  stitched_output_pending_authorization_id: pending-authorization\n"
            "  stitched_output_pending_owner_process: " +
                (live_owner.ok() ? *live_owner : std::string("invalid")) + "\n")
            .ok(),
        "complete live authorization fixture must publish");
    ok &= expect(
        absl::IsAborted(
            hm::stitching::validate_no_pending_live_stitched_output_authorization_file_locked(
                saved_state(root) / "config.yaml")),
        "Hugin publication validation must fence artifact replacement during a live authorization");
    ok &= expect(
        hm::stitching::publish_game_config(
            root,
            "rink:\n  stitched_output_pending_generation: pending-generation\n"
            "  stitched_output_pending_authorization_id: pending-authorization\n"
            "  stitched_output_pending_owner_process: 999999999:1\n")
            .ok(),
        "crashed live authorization fixture must publish");
    ok &= expect(
        hm::stitching::validate_no_pending_live_stitched_output_authorization_file_locked(
            saved_state(root) / "config.yaml")
            .ok(),
        "a dead owner process must not permanently fence artifact publication");
  }
  if (invalidation_lock.ok())
    invalidation_lock->reset();

  YAML::Node backend_generation(YAML::NodeType::Map);
  backend_generation["stitching"]["camera_config"] = "gopro-mission-1";
  backend_generation["stitching"]["camera_configs"] = YAML::Clone(camera_config["stitching"]["camera_configs"]);
  backend_generation["stitching"]["control_point_matcher"] = "superpoint-lightglue";
  // Historical claims without a resolution field always mean native, including on Jetson.
  backend_generation["stitching"]["control_point_resolution"] = "native";
  backend_generation["stitching"]["control_point_selection"] = "legacy";
  backend_generation["stitching"]["mapping_backend"] = "opencv-magsac";
  backend_generation["stitching"]["projection"] = "rectilinear";
  backend_generation["stitching"]["run_autooptimizer"] = false;
  backend_generation["hstream_ui"]["stitching_calibration"]["status"] = "pending";
  backend_generation["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "backend-generation-a";
  YAML::Node legacy_backend_claim = backend_generation["hstream_ui"]["stitching_calibration"]["backend_generation"];
  legacy_backend_claim["invalidation_id"] = "backend-generation-a";
  legacy_backend_claim["control_point_matcher"] = "superpoint-lightglue";
  legacy_backend_claim["mapping_backend"] = "opencv-magsac";
  legacy_backend_claim["run_autooptimizer"] = false;
  ok &= expect(
      hm::stitching::publish_game_config(root, YAML::Dump(backend_generation) + "\n").ok(),
      "backend-generation fixture must publish");
  const hm::stitching::StitchingBackendChoices magsac_choices{
      "superpoint-lightglue", "opencv-magsac", "rectilinear", false, {}, {}, {}, ControlPointResolution::kNative};
  const hm::stitching::StitchingBackendChoices affine_choices{
      "superpoint-lightglue", "opencv-affine-ransac", "rectilinear", false};
  const absl::Status reserved =
      hm::stitching::reserve_stitching_backend_generation(root, "backend-generation-a", magsac_choices);
  auto claimed = hm::stitching::load_game_config_file(saved_state(root) / "config.yaml");
  ok &= expect(
      reserved.ok() && claimed.ok() && claimed->has_value() &&
          (**claimed)["hstream_ui"]["stitching_calibration"]["backend_generation"]["projection"].as<std::string>() ==
              "rectilinear" &&
          hm::stitching::validate_stitching_backend_generation(**claimed, "backend-generation-a", magsac_choices).ok(),
      "a calibration generation must migrate, reserve, and validate one immutable worker backend tuple");
  if (claimed.ok() && claimed->has_value()) {
    auto changed_selection = YAML::Clone(**claimed);
    changed_selection["stitching"]["control_point_selection"] = "quality-coverage";
    ok &= expect(
        absl::IsAborted(
            hm::stitching::validate_stitching_backend_generation(
                changed_selection, "backend-generation-a", magsac_choices)),
        "Changing match selection must fence an admitted legacy worker");
  }
  const absl::Status conflicting_reservation =
      hm::stitching::reserve_stitching_backend_generation(root, "backend-generation-a", affine_choices);
  auto after_conflict = hm::stitching::load_game_config_file(saved_state(root) / "config.yaml");
  ok &= expect(
      absl::IsAborted(conflicting_reservation) && after_conflict.ok() && after_conflict->has_value() &&
          (**after_conflict)["hstream_ui"]["stitching_calibration"]["backend_generation"]["mapping_backend"]
                  .as<std::string>() == "opencv-magsac",
      "a competing backend tuple must not replace the generation's first reservation");
  if (after_conflict.ok() && after_conflict->has_value()) {
    YAML::Node manual_generation = YAML::Clone(**after_conflict);
    manual_generation["stitching"]["manual_control_points"] = std::string(64, 'a');
    ok &= expect(
        absl::IsAborted(
            hm::stitching::validate_stitching_backend_generation(
                manual_generation, "backend-generation-a", magsac_choices)),
        "automatic workers must reject a concurrent manual replacement");
    auto manual_choices = magsac_choices;
    manual_choices.manual_control_point_fingerprint = std::string(64, 'a');
    manual_generation["hstream_ui"]["stitching_calibration"].remove("backend_generation");
    ok &= expect(
        hm::stitching::reserve_stitching_backend_generation_in_config(
            manual_generation, "backend-generation-a", manual_choices)
                .ok() &&
            hm::stitching::validate_stitching_backend_generation(
                manual_generation, "backend-generation-a", manual_choices)
                .ok() &&
            manual_generation["hstream_ui"]["stitching_calibration"]["backend_generation"]["manual_control_points"]
                    .as<std::string>() == std::string(64, 'a'),
        "manual identity must be reserved in the immutable backend tuple");
    for (bool clear : {false, true}) {
      auto changed_manual = YAML::Clone(manual_generation);
      if (clear)
        changed_manual["stitching"].remove("manual_control_points");
      else
        changed_manual["stitching"]["manual_control_points"] = std::string(64, 'b');
      ok &= expect(
          absl::IsAborted(
              hm::stitching::validate_stitching_backend_generation(
                  changed_manual, "backend-generation-a", manual_choices)),
          "a manual worker must reject replacement or removal of its saved match set");
    }
    auto automatic_again = YAML::Clone(manual_generation);
    automatic_again["stitching"].remove("manual_control_points");
    automatic_again["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "automatic-again";
    ok &= expect(
        hm::stitching::reserve_stitching_backend_generation_in_config(
            automatic_again, "automatic-again", magsac_choices)
                .ok() &&
            hm::stitching::validate_stitching_backend_generation(automatic_again, "automatic-again", magsac_choices)
                .ok(),
        "a new automatic generation must clear the previous manual claim identity");
    manual_generation["stitching"]["manual_control_points"] = YAML::Null;
    ok &= expect(
        !hm::stitching::manual_control_point_fingerprint(manual_generation).ok(),
        "an explicit null manual reference cannot silently enable automatic matching");
    manual_generation["stitching"]["manual_control_points"] = "not-a-fingerprint";
    ok &= expect(
        !hm::stitching::manual_control_point_fingerprint(manual_generation).ok(),
        "malformed manual references cannot fall back to automatic matching");
    YAML::Node provider_mismatch = YAML::Clone(**after_conflict);
    provider_mismatch["stitching"]["control_point_execution_provider"] = "cpu";
    ok &= expect(
        absl::IsAborted(
            hm::stitching::validate_stitching_backend_generation(
                provider_mismatch, "backend-generation-a", magsac_choices)),
        "a worker must not publish after its execution provider changed concurrently");
    for (const char* key : {"epipolar_ransac", "homography_consistency"}) {
      YAML::Node filtering_mismatch = YAML::Clone(**after_conflict);
      filtering_mismatch["stitching"]["control_point_filtering"][key] = false;
      ok &= expect(
          absl::IsAborted(
              hm::stitching::validate_stitching_backend_generation(
                  filtering_mismatch, "backend-generation-a", magsac_choices)),
          "A worker must not publish after either geometric filter changed concurrently");
      auto changed_choices = magsac_choices;
      changed_choices.control_point_filtering = read_control_point_filtering(filtering_mismatch).value();
      ok &= expect(
          absl::IsAborted(
              hm::stitching::reserve_stitching_backend_generation_in_config(
                  filtering_mismatch, "backend-generation-a", changed_choices)),
          "New geometric filter choices cannot take over an existing generation");
    }
    YAML::Node resolution_mismatch = YAML::Clone(**after_conflict);
    resolution_mismatch["stitching"]["control_point_resolution"] = "1k";
    ok &= expect(
        absl::IsAborted(
            hm::stitching::validate_stitching_backend_generation(
                resolution_mismatch, "backend-generation-a", magsac_choices)),
        "a worker must not publish after its resolution changed concurrently");
    auto reduced_choices = magsac_choices;
    reduced_choices.control_point_resolution = ControlPointResolution::k1K;
    ok &= expect(
        absl::IsAborted(
            hm::stitching::reserve_stitching_backend_generation_in_config(
                resolution_mismatch, "backend-generation-a", reduced_choices)),
        "a new resolution must not take over an existing native generation");
    resolution_mismatch["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "resolution-generation";
    ok &= expect(
        hm::stitching::reserve_stitching_backend_generation_in_config(
            resolution_mismatch, "resolution-generation", reduced_choices)
            .ok(),
        "a fresh generation can reserve 1K input");
    YAML::Node worker_mismatch = YAML::Clone(**after_conflict);
    worker_mismatch["stitching"]["projection"] = "general-panini";
    YAML::Node camera_worker_mismatch = YAML::Clone(**after_conflict);
    camera_worker_mismatch["stitching"]["camera_fov"]["horizontal_fov"] = 109.0;
    YAML::Node camera_claim_mismatch = YAML::Clone(**after_conflict);
    camera_claim_mismatch["hstream_ui"]["stitching_calibration"]["backend_generation"]["camera_fov"]["vertical_fov"] =
        91.0;
    YAML::Node inactive_worker_framing = YAML::Clone(**after_conflict);
    inactive_worker_framing["stitching"]["projection_framing"]["auto_crop"] = true;
    YAML::Node inactive_claim_framing = YAML::Clone(**after_conflict);
    inactive_claim_framing["hstream_ui"]["stitching_calibration"]["backend_generation"]["projection_framing"]
                          ["auto_crop"] = true;
    ok &= expect(
        absl::IsAborted(
            hm::stitching::validate_stitching_backend_generation(
                worker_mismatch, "backend-generation-a", magsac_choices)) &&
            hm::stitching::validate_stitching_backend_generation(
                inactive_worker_framing, "backend-generation-a", magsac_choices)
                .ok() &&
            hm::stitching::validate_stitching_backend_generation(
                inactive_claim_framing, "backend-generation-a", magsac_choices)
                .ok() &&
            absl::IsAborted(
                hm::stitching::validate_stitching_backend_generation(
                    camera_worker_mismatch, "backend-generation-a", magsac_choices)) &&
            absl::IsAborted(
                hm::stitching::validate_stitching_backend_generation(
                    camera_claim_mismatch, "backend-generation-a", magsac_choices)),
        "generation validation must fence the projection and camera/FOV tuple but ignore framing unused by OpenCV "
        "backends");
  }

  YAML::Node camera_override_generation(YAML::NodeType::Map);
  camera_override_generation["stitching"]["control_point_selection"] = "legacy";
  camera_override_generation["stitching"]["camera_configs"] = YAML::Clone(camera_config["stitching"]["camera_configs"]);
  camera_override_generation["stitching"]["control_point_matcher"] = "superpoint-lightglue";
  camera_override_generation["stitching"]["mapping_backend"] = "opencv-magsac";
  camera_override_generation["stitching"]["projection"] = "rectilinear";
  camera_override_generation["stitching"]["run_autooptimizer"] = false;
  camera_override_generation["stitching"]["camera_config"] = "gopro-mission-1";
  camera_override_generation["stitching"]["camera_fov"]["horizontal_fov"] = 126.5;
  camera_override_generation["hstream_ui"]["stitching_calibration"]["status"] = "pending";
  camera_override_generation["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "camera-override-generation";
  hm::stitching::StitchingBackendChoices overridden_camera_choices{
      "superpoint-lightglue", "opencv-magsac", "rectilinear", false};
  overridden_camera_choices.camera = {"gopro-mission-1", 126.5, 95.0};
  const absl::Status camera_override_reserved = hm::stitching::reserve_stitching_backend_generation_in_config(
      camera_override_generation, "camera-override-generation", overridden_camera_choices);
  YAML::Node removed_camera_override = YAML::Clone(camera_override_generation);
  removed_camera_override["stitching"].remove("camera_fov");
  YAML::Node nulled_camera_override = YAML::Clone(camera_override_generation);
  nulled_camera_override["stitching"]["camera_fov"]["horizontal_fov"] = YAML::Node(YAML::NodeType::Null);
  ok &= expect(
      camera_override_reserved.ok() &&
          hm::stitching::validate_stitching_backend_generation(
              camera_override_generation, "camera-override-generation", overridden_camera_choices)
              .ok() &&
          absl::IsAborted(
              hm::stitching::validate_stitching_backend_generation(
                  removed_camera_override, "camera-override-generation", overridden_camera_choices)) &&
          absl::IsAborted(
              hm::stitching::validate_stitching_backend_generation(
                  nulled_camera_override, "camera-override-generation", overridden_camera_choices)),
      "removing or nulling a camera FOV override during calibration must restore the baseline preset and fence "
      "publication of stale maps");

  auto changed_lens_generation = YAML::Clone(camera_override_generation);
  changed_lens_generation["stitching"]["input_lens"]["projection"] = "full-frame-fisheye";
  ok &= expect(
      absl::IsAborted(
          hm::stitching::validate_stitching_backend_generation(
              changed_lens_generation, "camera-override-generation", overridden_camera_choices)),
      "a changed input lens must prevent publication of stale calibration maps");
  auto lens_choices = overridden_camera_choices;
  lens_choices.camera.input_lens.projection = "full-frame-fisheye";
  changed_lens_generation["hstream_ui"]["stitching_calibration"].remove("backend_generation");
  ok &= expect(
      hm::stitching::reserve_stitching_backend_generation_in_config(
          changed_lens_generation, "camera-override-generation", lens_choices)
              .ok() &&
          hm::stitching::validate_stitching_backend_generation(
              changed_lens_generation, "camera-override-generation", lens_choices)
              .ok(),
      "new calibration generations must preserve their claimed input lens");

  YAML::Node parameter_generation(YAML::NodeType::Map);
  parameter_generation["stitching"]["control_point_selection"] = "legacy";
  parameter_generation["stitching"]["camera_config"] = "gopro-mission-1";
  parameter_generation["stitching"]["control_point_matcher"] = "superpoint-lightglue";
  parameter_generation["stitching"]["camera_configs"] = YAML::Clone(camera_config["stitching"]["camera_configs"]);
  parameter_generation["stitching"]["mapping_backend"] = "nona";
  parameter_generation["stitching"]["projection"] = "general-panini";
  parameter_generation["stitching"]["run_autooptimizer"] = true;
  parameter_generation["stitching"]["projection_parameters"]["general-panini"].push_back(100);
  parameter_generation["stitching"]["projection_parameters"]["general-panini"].push_back(0);
  parameter_generation["stitching"]["projection_parameters"]["general-panini"].push_back(0);
  parameter_generation["hstream_ui"]["stitching_calibration"]["status"] = "pending";
  parameter_generation["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "backend-generation-b";
  const hm::stitching::StitchingBackendChoices panini_choices{
      "superpoint-lightglue", "nona", "general-panini", true, {100.0, 0.0, 0.0}};
  const absl::Status parameter_reserved = hm::stitching::reserve_stitching_backend_generation_in_config(
      parameter_generation, "backend-generation-b", panini_choices);
  YAML::Node changed_parameters = YAML::Clone(parameter_generation);
  changed_parameters["stitching"]["projection_parameters"]["general-panini"][0] = 120;
  YAML::Node changed_framing = YAML::Clone(parameter_generation);
  changed_framing["stitching"]["projection_framing"]["auto_crop"] = true;
  ok &= expect(
      parameter_reserved.ok() &&
          parameter_generation["hstream_ui"]["stitching_calibration"]["backend_generation"]["projection_framing"]
                              ["horizontal_fov"]
                                  .as<double>() == 180.0 &&
          parameter_generation["hstream_ui"]["stitching_calibration"]["backend_generation"]["camera_config"]
                  .as<std::string>() == "gopro-mission-1" &&
          parameter_generation["hstream_ui"]["stitching_calibration"]["backend_generation"]["camera_fov"]
                              ["horizontal_fov"]
                                  .as<double>() == 127.2 &&
          absl::IsAborted(
              hm::stitching::validate_stitching_backend_generation(
                  changed_parameters, "backend-generation-b", panini_choices)) &&
          absl::IsAborted(
              hm::stitching::validate_stitching_backend_generation(
                  changed_framing, "backend-generation-b", panini_choices)),
      "projection parameter and framing changes must be fenced by the immutable calibration generation claim");

  YAML::Node rink_generation = YAML::Clone(parameter_generation);
  rink_generation["hstream_ui"]["stitching_calibration"].remove("backend_generation");
  rink_generation["stitching"]["rink_configs"] = YAML::Clone(rink_profiles["stitching"]["rink_configs"]);
  rink_generation["stitching"]["rink_config"] = "vallco";
  auto rink_choices = panini_choices;
  rink_choices.projection_framing = *hm::stitching::read_stitch_projection_framing(rink_generation);
  const auto rink_reserved = hm::stitching::reserve_stitching_backend_generation_in_config(
      rink_generation, "backend-generation-b", rink_choices);
  YAML::Node changed_rink = YAML::Clone(rink_generation);
  changed_rink["stitching"]["rink_config"] = "sharks-ice";
  YAML::Node edited_rink = YAML::Clone(rink_generation);
  edited_rink["stitching"]["rink_configs"]["vallco"]["rotation_degrees"][1] = -34;
  ok &= expect(
      rink_reserved.ok() &&
          hm::stitching::validate_stitching_backend_generation(rink_generation, "backend-generation-b", rink_choices)
              .ok() &&
          absl::IsAborted(
              hm::stitching::validate_stitching_backend_generation(
                  changed_rink, "backend-generation-b", rink_choices)) &&
          absl::IsAborted(
              hm::stitching::validate_stitching_backend_generation(edited_rink, "backend-generation-b", rink_choices)),
      "a selected rink or inherited default change must fence stale map publication");

  const fs::path leveling_root = root.parent_path() / (root.filename().string() + "-leveling-rotation");
  fs::remove_all(leveling_root);
  fs::create_directories(leveling_root);
  YAML::Node leveling_generation = YAML::Clone(parameter_generation);
  YAML::Node leveling_calibration = leveling_generation["hstream_ui"]["stitching_calibration"];
  leveling_calibration["invalidation_id"] = "leveling-generation";
  leveling_calibration.remove("backend_generation");
  leveling_generation["unrelated"]["keep"] = true;
  hm::stitching::StitchingBackendChoices leveling_choices = panini_choices;
  leveling_choices.projection_framing.rotation_inherited = true;
  const absl::Status leveling_reserved = hm::stitching::reserve_stitching_backend_generation_in_config(
      leveling_generation, "leveling-generation", leveling_choices);
  std::ofstream(saved_state(leveling_root) / "config.yaml") << YAML::Dump(leveling_generation) << '\n';
  const std::array<double, 3> selected_leveling{12.5, -31.25, 1.75};
  const auto applied_leveling = hm::stitching::apply_stitching_leveling_rotation(
      leveling_root, "leveling-generation", leveling_choices, selected_leveling);
  auto applied_leveling_config = hm::stitching::load_game_config_file(saved_state(leveling_root) / "config.yaml");
  bool applied_leveling_valid = false;
  if (applied_leveling.ok() && applied_leveling_config.ok() && applied_leveling_config->has_value()) {
    const auto framing = hm::stitching::read_stitch_projection_framing(**applied_leveling_config);
    applied_leveling_valid = framing.ok() && framing->rotation_degrees == selected_leveling &&
        !framing->rotation_inherited && applied_leveling->projection_framing.rotation_degrees == selected_leveling &&
        !applied_leveling->projection_framing.rotation_inherited &&
        hm::stitching::validate_stitching_backend_generation(
            **applied_leveling_config, "leveling-generation", *applied_leveling)
            .ok() &&
        absl::IsAborted(hm::stitching::validate_stitching_backend_generation(
            **applied_leveling_config, "leveling-generation", leveling_choices)) &&
        (**applied_leveling_config)["unrelated"]["keep"].as<bool>();
  }
  ok &= expect(
      leveling_reserved.ok() && applied_leveling_valid,
      "interactive leveling must atomically replace the worker rotation and generation claim while preserving config");
  const auto repeated_leveling = applied_leveling.ok()
      ? hm::stitching::apply_stitching_leveling_rotation(
            leveling_root, "leveling-generation", *applied_leveling, selected_leveling)
      : absl::StatusOr<hm::stitching::StitchingBackendChoices>(
            absl::FailedPreconditionError("initial leveling fixture failed"));
  auto opencv_leveling_choices = leveling_choices;
  opencv_leveling_choices.mapping_backend = "opencv-magsac";
  ok &= expect(
      repeated_leveling.ok() &&
          absl::IsAborted(
              hm::stitching::apply_stitching_leveling_rotation(
                  leveling_root, "superseded-generation", leveling_choices, selected_leveling)
                  .status()) &&
          absl::IsFailedPrecondition(
              hm::stitching::apply_stitching_leveling_rotation(
                  leveling_root, "leveling-generation", opencv_leveling_choices, selected_leveling)
                  .status()) &&
          absl::IsInvalidArgument(
              hm::stitching::apply_stitching_leveling_rotation(
                  leveling_root,
                  "leveling-generation",
                  leveling_choices,
                  {0.0, std::numeric_limits<double>::quiet_NaN(), 0.0})
                  .status()),
      "interactive leveling must be idempotent and reject stale generations, other backends, and invalid angles");

  const std::string crop_pto =
      "p f19 w800 h400 v180 P\"100 0 0\" S80,720,0,400\n"
      "i w100 h100 f0 v90 y-30 p0 r0\n"
      "i w100 h100 f0 v90 y30 p0 r0\n";
  const auto crop_geometry = hm::stitching::projection_crop_geometry(crop_pto, leveling_choices.projection_framing);
  auto cropped_framing = leveling_choices.projection_framing;
  cropped_framing.auto_crop = false;
  cropped_framing.crop = {0, 1, 0.2, 0.9};
  auto rotated_framing = cropped_framing;
  rotated_framing.rotation_degrees[1] += 1;
  const std::string scaled_pto =
      "p f19 w400 h200 v180 P\"100 0 0\" S0,400,40,180\n"
      "i w100 h100 f0 v90 y-30 p0 r0\n"
      "i w100 h100 f0 v90 y30 p0 r0\n";
  auto different_parameters = crop_pto;
  different_parameters.replace(different_parameters.find("100 0 0"), 7, "100 5 0");
  auto different_alignment = crop_pto;
  different_alignment.replace(different_alignment.find("y30"), 3, "y31");
  ok &= expect(
      !crop_geometry.empty() && hm::stitching::projection_crop_geometry(scaled_pto, cropped_framing) == crop_geometry &&
          hm::stitching::projection_crop_geometry(crop_pto, rotated_framing) != crop_geometry &&
          hm::stitching::projection_crop_geometry(different_parameters, cropped_framing) != crop_geometry &&
          hm::stitching::projection_crop_geometry(different_alignment, cropped_framing) != crop_geometry,
      "Crop reviews must survive crop/resolution edits and expire on rotation, projection parameters or alignment changes");
  if (applied_leveling.ok()) {
    const auto selected_crop = hm::stitching::apply_stitching_crop_selection(
        leveling_root, "leveling-generation", *applied_leveling, cropped_framing, crop_geometry);
    const auto crop_config = YAML::LoadFile((saved_state(leveling_root) / "config.yaml").string());
    ok &= expect(
        selected_crop.ok() && hm::stitching::projection_crop_reviewed(crop_config, crop_geometry) &&
            !hm::stitching::projection_crop_reviewed(crop_config, "different-geometry") &&
            crop_config["unrelated"]["keep"].as<bool>() &&
            hm::stitching::validate_stitching_backend_generation(crop_config, "leveling-generation", *selected_crop)
                .ok() &&
            selected_crop->projection_framing.rotation_degrees == selected_leveling &&
            selected_crop->projection_framing.crop == cropped_framing.crop,
        "Crop choice and review must persist atomically without changing leveling or unrelated settings");
    ok &= expect(
        absl::IsAborted(
            hm::stitching::apply_stitching_crop_selection(
                leveling_root, "stale-owner", *applied_leveling, cropped_framing, crop_geometry)
                .status()),
        "A stale calibration cannot save its crop selection");
  }

  const fs::path writer_bounds_root = root.parent_path() / (root.filename().string() + "-writer-bounds");
  fs::remove_all(writer_bounds_root);
  fs::create_directories(writer_bounds_root);
  std::ofstream(saved_state(writer_bounds_root) / "config.yaml") << "generation: old\n";
  for (size_t index = 0; index < hm::stitching::kMaximumRinkTransactionArtifacts; ++index)
    std::ofstream(saved_state(writer_bounds_root) / ("rink_mask_" + std::to_string(index) + ".png")) << "mask\n";
  absl::StatusOr<size_t> over_count_invalidation = absl::FailedPreconditionError("fixture lock unavailable");
  absl::StatusOr<size_t> bounded_invalidation = absl::FailedPreconditionError("fixture lock unavailable");
  auto writer_bounds_lock = hm::stitching::GameConfigTransactionLock::Acquire(writer_bounds_root);
  if (writer_bounds_lock.ok()) {
    over_count_invalidation = hm::stitching::publish_game_config_without_rink_masks(
        writer_bounds_root, "generation: rejected\n", /*remove_stitched_snapshot=*/false);
    fs::remove(
        saved_state(writer_bounds_root) /
        ("rink_mask_" + std::to_string(hm::stitching::kMaximumRinkTransactionArtifacts - 1) + ".png"));
    bounded_invalidation = hm::stitching::publish_game_config_without_rink_masks(
        writer_bounds_root, "generation: accepted\n", /*remove_stitched_snapshot=*/false);
  }
  ok &= expect(
      writer_bounds_lock.ok() && absl::IsResourceExhausted(over_count_invalidation.status()) &&
          bounded_invalidation.ok() && *bounded_invalidation == hm::stitching::kMaximumRinkTransactionArtifacts - 1 &&
          YAML::LoadFile((saved_state(writer_bounds_root) / "config.yaml").string())["generation"].as<std::string>() ==
              "accepted",
      "rink invalidation writer must reject over-limit manifests and accept the exact artifact-count boundary");
  if (writer_bounds_lock.ok())
    writer_bounds_lock->reset();
  fs::remove_all(writer_bounds_root);

  // Starting fresh ignores the former flat layout and inventories only owned state.
  const fs::path fresh = root / "fresh-layout";
  fs::create_directory(fresh);
  std::ofstream(fresh / "config.yaml") << "old_layout: true\n";
  std::ofstream(fresh / "left.mp4") << "original recording";
  const auto absent = hm::stitching::load_game_config_file(fresh / "_hockeymon" / "config.yaml");
  ok &= expect(absent.ok() && !absent->has_value(), "flat game settings must not enter a fresh state layout");
  {
    auto fresh_lock = hm::stitching::GameConfigTransactionLock::Acquire(fresh);
    const auto saved =
        fresh_lock.ok() ? hm::stitching::publish_game_config(fresh, "new_layout: true\n") : fresh_lock.status();
    ok &= expect(saved.ok(), "fresh state configuration must publish with its inventory");
  }
  bool recorded_config = false;
  const auto manifest = YAML::LoadFile((fresh / "_hockeymon" / "manifest.json").string());
  for (const auto& file : manifest["files"])
    recorded_config |= file["path"].as<std::string>() == "_hockeymon/config.yaml";
  ok &= expect(
      manifest["schema_version"].as<int>() == 1 && recorded_config &&
          YAML::LoadFile((fresh / "config.yaml").string())["old_layout"].as<bool>() &&
          !fs::exists(fresh / ".hstream-config.lock") && !fs::exists(fresh / ".hstream-rink.lock"),
      "saved state must be inventoried without changing former files or writing root locks");
  fs::remove_all(root);
  return ok ? 0 : 1;
}
