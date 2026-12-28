#include "hstream/src/libs/stitching/CalibrationReferenceFrames.h"

#include <opencv2/imgcodecs.hpp>
#include <unistd.h>
#include <cmath>
#include <iostream>
#include "hstream/src/libs/common/Process.h"
#include "hstream/src/libs/stitching/CalibrationMatches.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/PlayerFrameSelection.h"
#include "yaml-cpp/yaml.h"

int main() {
  using namespace hm::stitching;
  bool ok = true;
  const auto expect = [&](bool value, const char* message) {
    if (!value) {
      std::cerr << message << '\n';
      ok = false;
    }
  };
  const std::array<CameraRecordingWindow, 2> cameras{
      {{{{"left-a", 5, 2}, {"left-b", 0, 3}}, 25, 5}, {{{"right-a", 8, 1}, {"right-b", 0, 4}}, 25, 5}}};
  auto plan = PlanCalibrationReferenceFrames(cameras, -1000000000LL, 5, 0);
  expect(plan.ok(), "Plan wrapped calibration samples");
  if (!plan.ok())
    return 1;
  expect(
      plan->at(0)[0].video == "left-b" && plan->at(0)[0].seconds == 2 && plan->at(0)[1].video == "right-b" &&
          plan->at(0)[1].seconds == 3,
      "Reference must be one second before common end");
  expect(
      plan->at(1)[0].video == "left-a" && plan->at(1)[0].seconds == 5 && plan->at(1)[1].video == "right-a" &&
          plan->at(1)[1].seconds == 8,
      "Additional pairs must wrap to synchronized starts");
  expect(!PlanCalibrationReferenceFrames(cameras, -6000000000LL, 1, 0).ok(), "Reject reference before recording start");
  auto resumed = PlanCalibrationReferenceFrames(cameras, -1000000000LL, 3, 2000000000ULL);
  expect(resumed.ok(), "Plan end-relative samples around Playback start");
  if (resumed.ok()) {
    const double left[] = {2, 0, 1}, right[] = {3, 1, 2};
    for (size_t i = 0; i < 3; ++i)
      expect(
          resumed->at(i)[0].video == "left-b" && resumed->at(i)[0].seconds == left[i] &&
              resumed->at(i)[1].video == "right-b" && resumed->at(i)[1].seconds == right[i],
          "Continuation must use Playback start with independent camera chapters, not zero");
  }
  auto early = PlanCalibrationReferenceFrames(cameras, -4000000000LL, 4, 2000000000ULL);
  expect(
      early.ok() && early->at(0)[0].seconds == 6 && early->at(3)[0].seconds == 2,
      "A reference before Playback start samples the remaining tail without revisiting frames");
  expect(
      !PlanCalibrationReferenceFrames(cameras, -1000000000LL, 3, 5000000000ULL).ok(),
      "Reject Playback start at the recording end");
  const auto ffmpeg = hm::findExecutable("ffmpeg", {"PATH"});
  if (!ffmpeg)
    return 1;
  const auto game = std::filesystem::temp_directory_path() / ("calibration-reference-" + std::to_string(getpid()));
  std::filesystem::create_directories(game);
  const auto video = game / "camera.mp4";
  const int generated = hm::run_command(
      {*ffmpeg,
       "-v",
       "error",
       "-f",
       "lavfi",
       "-i",
       "testsrc2=size=64x48:rate=25:duration=4",
       "-c:v",
       "libx264",
       "-g",
       "25",
       "-pix_fmt",
       "yuv420p",
       video.string()},
      "",
      {},
      {});
  if (generated != 0)
    return 1;
  auto config = YAML::Load(
      "game: {videos: {left: [camera.mp4], right: [camera.mp4]}, stitching: {frame_offsets: {left: 0, right: 25}}}\nstitching: {stitch_frame_time: '-00:00:01'}");
  auto inherited = YAML::Clone(config);
  inherited["stitching"].remove("stitch_frame_time");
  auto state = inherited["hstream_ui"]["stitching_calibration"];
  state["invalidation_id"] = "active";
  state["backend_generation"]["invalidation_id"] = "active";
  state["backend_generation"]["stitch_frame_time"] = "-00:00:01";
  const auto inherited_inputs = EndRelativeCalibrationInputs(game, inherited, 3, {});
  auto inputs = EndRelativeCalibrationInputs(game, config, 3, {});
  expect(
      inherited_inputs.ok() && inputs.ok() &&
          inherited_inputs->at(0).left_source.seconds == inputs->at(0).left_source.seconds,
      "Compact worker state must honor the generation's inherited end-relative reference");
  // The web service's YAML writer leaves a claim's plain -00:00:01.500 as the number -1.5.
  state["backend_generation"]["stitch_frame_time"] = YAML::Load("-1.5");
  auto fractional = YAML::Clone(config);
  fractional["stitching"]["stitch_frame_time"] = "-00:00:01.500";
  const auto rewritten_inputs = EndRelativeCalibrationInputs(game, inherited, 3, {});
  const auto fractional_inputs = EndRelativeCalibrationInputs(game, fractional, 3, {});
  expect(
      rewritten_inputs.ok() && fractional_inputs.ok() && inputs.ok() &&
          rewritten_inputs->at(0).left_source.seconds == fractional_inputs->at(0).left_source.seconds &&
          rewritten_inputs->at(0).left_source.seconds != inputs->at(0).left_source.seconds,
      "A claim's reference that the web service's writer left as a number must select that reference's frames");
  state["backend_generation"]["stitch_frame_time"] = "-00:00:01";
  state["backend_generation"]["invalidation_id"] = "old";
  expect(
      !EndRelativeCalibrationInputs(game, inherited, 3, {}).ok(),
      "Cannot extract against a stale generation's reference");
  expect(inputs.ok(), "Prepare lazy extraction with independent effective offsets");
  if (!inputs.ok()) {
    std::cerr << inputs.status() << '\n';
    return 1;
  }
  const double expected[3][2]{{2, 3}, {0, 1}, {1, 2}};
  for (size_t i = 0; i < inputs->size(); ++i) {
    for (size_t camera = 0; camera < 2; ++camera) {
      const auto image = game / (std::to_string(i) + "-" + std::to_string(camera) + ".png");
      const auto status = (camera == 0 ? inputs->at(i).left : inputs->at(i).right)(image);
      expect(status.ok(), "Decode selected still with a keyframe seek");
      if (!status.ok())
        std::cerr << status << '\n';
      expect(
          std::abs(inputs->at(i).source(camera).seconds - expected[i][camera]) < 0.001,
          "Saved source provenance must be the actual decoded physical timestamp");
      expect(!cv::imread(image.string(), cv::IMREAD_UNCHANGED).empty(), "Extracted PNG must be readable");
    }
  }
  auto resumed_inputs = EndRelativeCalibrationInputs(game, config, 2, {}, 1000000000ULL);
  expect(
      resumed_inputs.ok() && resumed_inputs->at(1).left(game / "resumed-left.png").ok() &&
          resumed_inputs->at(1).right(game / "resumed-right.png").ok() &&
          resumed_inputs->at(1).source(0).seconds == 1 && resumed_inputs->at(1).source(1).seconds == 2,
      "Lazy extraction must decode Playback start after the end-relative anchor");
  auto frozen = YAML::Clone(config);
  frozen["hstream_ui"]["playback_start_time"] = "00:00:01";
  const auto frozen_inputs = EndRelativeCalibrationInputs(game, frozen, 2, {});
  expect(
      frozen_inputs.ok() && frozen_inputs->at(1).source(0).seconds == 1,
      "Offline extraction resolves the frozen UI start when no runtime start is supplied");
  config["stitching"]["stitch_frame_time"] = "-00:00:00.001";
  auto last = EndRelativeCalibrationInputs(game, config, 1, {});
  expect(
      last.ok() && last->front().left(game / "last.png").ok() &&
          std::abs(last->front().source(0).seconds - 2.96) < 0.001,
      "A reference inside the final frame duration must retain that last frame");
  auto cancelled = EndRelativeCalibrationInputs(game, config, 1, [] { return true; });
  const auto output = game / "cancelled.png";
  expect(
      cancelled.ok() && absl::IsCancelled(cancelled->front().left(output)) && !std::filesystem::exists(output),
      "Cancellation must prevent extraction and publication");
  config["stitching"]["stitch_frame_time"] = "-00:00:01";
  const auto right_video = game / "right-camera.mp4";
  std::filesystem::copy_file(video, right_video);
  config["game"]["videos"]["right"][0] = "right-camera.mp4";
  auto oriented = YAML::Clone(config);
  // The left input was selected starting with the second chronological chapter.
  std::filesystem::copy_file(video, game / "left-second.mp4");
  oriented["game"]["videos"]["left"].push_back("left-second.mp4");
  StitchInputCameras prescriptions{{"left-second.mp4", {108, 70, {}}}, {"right-camera.mp4", {108, 70, {}}}};
  prescriptions.at("left-second.mp4").flip = {false, true};
  prescriptions.at("right-camera.mp4").flip = {true, true};
  oriented["stitching"]["input_cameras"] = WriteStitchInputCameras(prescriptions);
  auto flipped_inputs = EndRelativeCalibrationInputs(game, oriented, 3, {});
  expect(flipped_inputs.ok(), "Plan oriented stills on the same source timeline");
  if (!flipped_inputs.ok())
    return 1;
  for (size_t side = 0; side < 2; ++side) {
    const auto path = game / ("oriented-" + std::to_string(side) + ".png");
    const auto& pair = flipped_inputs->front();
    expect((side ? pair.right : pair.left)(path).ok(), "Write oriented calibration still");
    auto original = cv::imread((game / ("0-" + std::to_string(side) + ".png")).string(), cv::IMREAD_UNCHANGED);
    cv::Mat expected_pixels;
    cv::flip(original, expected_pixels, side ? -1 : 0);
    const auto actual = cv::imread(path.string(), cv::IMREAD_UNCHANGED);
    expect(
        !actual.empty() && cv::norm(expected_pixels, actual, cv::NORM_INF) == 0,
        "Offline calibration must see the reflected pixels before feature extraction");
  }
  const auto rotated = game / "rotated.mp4";
  expect(
      hm::run_command(
          {*ffmpeg,
           "-v",
           "error",
           "-display_rotation",
           "180",
           "-i",
           video.string(),
           "-c",
           "copy",
           "-tag:v",
           "avc3",
           rotated.string()},
          "",
          {},
          {}) == 0,
      "Create a rotated H.264 source with an in-band parameter set sample entry");
  auto tagged = YAML::Clone(config);
  tagged["game"]["videos"]["left"][0] = "rotated.mp4";
  StitchInputCameras tagged_cameras{{"rotated.mp4", {108, 70, {}}}};
  for (bool horizontal : {false, true}) {
    for (bool vertical : {false, true}) {
      tagged_cameras.at("rotated.mp4").flip = {horizontal, vertical};
      tagged["stitching"]["input_cameras"] = WriteStitchInputCameras(tagged_cameras);
      auto pairs = EndRelativeCalibrationInputs(game, tagged, 1, {});
      const auto output = game / ("rotated-" + std::to_string(horizontal) + std::to_string(vertical) + ".png");
      if (!pairs.ok() || !pairs->front().left(output).ok())
        return 1;
      auto expected = cv::imread((game / "0-0.png").string(), cv::IMREAD_UNCHANGED);
      if (!horizontal || !vertical)
        cv::flip(expected, expected, horizontal ? 0 : vertical ? 1 : -1);
      const auto actual = cv::imread(output.string(), cv::IMREAD_UNCHANGED);
      expect(
          !actual.empty() && cv::norm(expected, actual, cv::NORM_INF) == 0,
          "Calibration PNG must apply its display rotation before the manual corrections");
    }
  }
  {
    auto interrupted = YAML::Clone(tagged);
    interrupted["stitching"]["calibration_frame_selection"]["context"]["decode_anchor_ns"] = "0";
    expect(
        !HuginProject::CheckSavedRecordingGeometry(game, interrupted).ok(),
        "An interrupted calibration cannot reuse old selected inputs for tagged cameras");
    interrupted["stitching"]["calibration_frame_selection"]["context"]["camera_display_orientation"] = "recorded";
    expect(
        HuginProject::CheckSavedRecordingGeometry(game, interrupted).ok(),
        "Fresh selected inputs are valid before the first canvas exists");
    const auto oriented_context = CalibrationMatchSourceContext(interrupted, game);
    std::filesystem::copy_file(video, rotated, std::filesystem::copy_options::overwrite_existing);
    const auto raw_context = CalibrationMatchSourceContext(interrupted, game);
    expect(
        oriented_context.ok() && raw_context.ok() && *oriented_context != *raw_context,
        "Retained manual match coordinates must bind the recording display convention");
  }
  PlayerFrameSelectionSettings selected_settings;
  selected_settings.frame_count = 2;
  PlayerFrameSelectionContext context{
      {"source_context", *player_frame_source_context(config, 2000000000ULL)},
      {"baseline_generation", "baseline"},
      {"output_generation", "output"},
      {"detector_identity", "detector"},
      {"rink_mask_sha256", "mask"},
      {"rink_mask_revision", "revision"},
      {"fieldmask_settings", "settings"},
      {"output_rotation_degrees", "0"},
      {"decode_anchor_ns", "2000000000"},
      {"scan_clock", "wrapped-elapsed-v1"},
      {"scan_reference_ns", "-1000000000"},
      {"scan_recording_duration_ns", "3000000000"},
      {"scan_playback_start_ns", "520000000"}};
  std::vector<PlayerFrameObservation> observations(2);
  for (size_t index = 0; index < observations.size(); ++index) {
    auto& sample = observations[index];
    const uint64_t pts = index ? 520000000ULL : 2000000000ULL;
    sample.pair.cameras = {{{video.string(), pts, 0, index}, {right_video.string(), pts + 1000000000ULL, 1, index}}};
    sample.pair.timeline_pts_ns = index ? 1000000000ULL : 0;
    sample.eligible_people = 1;
    sample.quality = 1;
    sample.coverage = {static_cast<uint16_t>(index)};
    sample.size_band_counts = {1, 0, 0};
  }
  auto selected = SelectPlayerFrames(
      selected_settings, observations, {*BindPlayerFrameSource(video), *BindPlayerFrameSource(right_video)}, context);
  expect(selected.ok() && selected->plan.has_value(), "Select physical pairs on both sides of the wrap");
  if (!selected.ok() || !selected->plan)
    return 1;
  config["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(*selected->plan);
  oriented = YAML::Clone(config);
  prescriptions["camera.mp4"] = prescriptions.at("left-second.mp4");
  prescriptions.erase("left-second.mp4");
  oriented["stitching"]["input_cameras"] = WriteStitchInputCameras(prescriptions);
  expect(!EndRelativeCalibrationInputs(game, oriented, 2, {}).ok(), "Old selected stills cannot cross a camera flip");
  auto exact = EndRelativeCalibrationInputs(game, config, 2, {});
  expect(
      exact.ok() && exact->at(0).left(game / "selected-tail.png").ok() &&
          exact->at(1).left(game / "selected-wrap.png").ok() && std::abs(exact->at(1).source(0).seconds - .52) < 1e-9,
      "Wrapped selection must extract its exact chosen PTS, not ordinary circular samples");
  {
    // Configurator omits a reference equal to the baseline from the private
    // config. A successful forward scan still uses wrapped-elapsed identities.
    auto compact = YAML::Clone(config);
    compact["stitching"].remove("stitch_frame_time");
    auto compact_plan = *selected->plan;
    compact_plan.context["decode_anchor_ns"] = "0";
    compact_plan.context["scan_reference_ns"] = "0";
    compact_plan.context["scan_playback_start_ns"] = "0";
    compact_plan.context["source_context"] = *player_frame_source_context(compact, 0);
    for (size_t index = 0; index < compact_plan.selected.size(); ++index) {
      auto& pair = compact_plan.selected[index].pair;
      pair.timeline_pts_ns = index * kPlayerFrameSecond;
      pair.cameras[0].source_pts_ns = index * kPlayerFrameSecond;
      pair.cameras[1].source_pts_ns = (index + 1) * kPlayerFrameSecond;
    }
    compact_plan.fingerprint = *PlayerFrameSelectionFingerprint(compact_plan);
    compact["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(compact_plan);
    const auto retained = EndRelativeCalibrationInputs(game, compact, 2, {});
    expect(retained.ok(), "Selected input planning accepts an omitted default reference time");
    if (retained.ok())
      for (size_t index = 0; index < retained->size(); ++index) {
        const auto prefix = "compact-" + std::to_string(index);
        const auto left = retained->at(index).left(game / (prefix + "-left.png"));
        const auto right = retained->at(index).right(game / (prefix + "-right.png"));
        expect(
            left.ok() && right.ok() && retained->at(index).source(0).seconds == double(index) &&
                retained->at(index).source(1).seconds == double(index + 1),
            "Compact selection materializes the exact saved physical pairs from both cameras");
      }
    expect(!compact["stitching"]["stitch_frame_time"], "Materialization must not mutate frozen source config");
    compact["game"]["stitching"]["frame_offsets"]["right"] = 0;
    expect(
        !EndRelativeCalibrationInputs(game, compact, 2, {}).ok(),
        "Omitted default reference does not permit changed synchronization");
  }
  selected->plan->selected.front().pair.cameras[0].source_pts_ns += 1000000;
  selected->plan->fingerprint = *PlayerFrameSelectionFingerprint(*selected->plan);
  config["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(*selected->plan);
  auto wrong = EndRelativeCalibrationInputs(game, config, 2, {});
  expect(
      wrong.ok() && !wrong->front().left(game / "wrong-selected.png").ok(),
      "An unavailable exact selected PTS must not silently choose the next frame");
  config["stitching"].remove("calibration_frame_selection");
  const auto shifted = game / "shifted.mp4";
  expect(
      hm::run_command(
          {*ffmpeg,
           "-v",
           "error",
           "-f",
           "lavfi",
           "-i",
           "testsrc2=size=64x48:rate=25:duration=4",
           "-f",
           "lavfi",
           "-i",
           "anullsrc=r=48000:cl=mono:d=6",
           "-vf",
           "setpts=PTS+2/TB",
           "-fps_mode",
           "passthrough",
           "-c:v",
           "libx264",
           "-g",
           "25",
           "-c:a",
           "aac",
           shifted.string()},
          "",
          {},
          {}) == 0,
      "Generate video whose PTS origin differs from the audio/container origin");
  config["game"]["videos"]["left"][0] = "shifted.mp4";
  config["game"]["videos"]["right"][0] = "shifted.mp4";
  config["game"]["stitching"]["frame_offsets"]["right"] = 0;
  config["stitching"]["stitch_frame_time"] = "-00:00:01";
  auto shifted_inputs = EndRelativeCalibrationInputs(game, config, 1, {});
  expect(shifted_inputs.ok(), "Plan an end-relative frame on the video clock");
  if (shifted_inputs.ok()) {
    const auto status = shifted_inputs->front().left(game / "shifted.png");
    if (!status.ok())
      std::cerr << status << '\n';
    expect(
        status.ok() && std::abs(shifted_inputs->front().source(0).seconds - 5) < 0.001,
        "A one-second end-relative reference must select physical PTS5 from video starting at PTS2");
  }
  std::filesystem::remove_all(game);
  return ok ? 0 : 1;
}
