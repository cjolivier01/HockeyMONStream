// A frame that carries a planned camera shows it in the follower's place. The native policy steps all the same:
// its play target, and the box it would have shown, are what they are without a plan. A run asked for the planned
// camera stops at a frame that has none, once the policy has had players to step with, and a policy of one box,
// whose play target the plan would replace, takes no plan.
#include "hstream/src/gst-plugins/gst-fieldmask/fieldmask_payload.h"
#include "hstream/src/gst-plugins/gst-playtracker/PlayTrackerCtx.h"
#include "hstream/src/libs/common/PlannedCameraMeta.h"
#include "hstream/src/libs/stitching/StitchedOutputGenerationPayload.h"

#include <unistd.h>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>

namespace {
struct Output {
  std::vector<hm::BBox> boxes;
  std::optional<hm::BBox> native;
  absl::Status error;
};
Output run(
    DsPlayTrackerCtx* context,
    int tick,
    const std::optional<hm::planned_camera::Box>& planned,
    bool players = true) {
  auto batch = std::unique_ptr<NvDsBatchMeta, decltype(&nvds_destroy_batch_meta)>(
      nvds_create_batch_meta(1), nvds_destroy_batch_meta);
  auto* metadata = nvds_acquire_frame_meta_from_pool(batch.get());
  nvds_add_frame_meta_to_batch(batch.get(), metadata);
  metadata->source_frame_width = metadata->pipeline_width = 7000;
  metadata->source_frame_height = metadata->pipeline_height = 3000;
  metadata->source_id = 0;
  metadata->frame_num = tick;
  metadata->buf_pts = uint64_t(tick) * 16666667;
  static const cv::Mat mask(3000, 7000, CV_8UC1, cv::Scalar(255));
  hm::fieldmask::FieldMaskPayload::create_and_add<hm::fieldmask::FieldMaskPayload>(
      metadata, cv::Point2f(3500, 1500), cv::Rect2i(0, 0, 7000, 3000), mask, "test-mask");
  if (!hm::stitching::add_stitched_output_generation_meta(metadata, "planned-camera-fixture"))
    throw std::runtime_error("generation metadata");
  if (planned && !hm::planned_camera::add_meta(batch.get(), metadata, *planned))
    throw std::runtime_error("planned camera metadata");
  for (int i = 0; players && i < 5; ++i) {
    auto* object = nvds_acquire_obj_meta_from_pool(batch.get());
    object->class_id = 0;
    object->object_id = i + 1;
    const float x = 2400 + tick * 7 + i * 90;
    object->tracker_bbox_info.org_bbox_coords = {x, 1250, 50, 200};
    object->rect_params.left = x;
    object->rect_params.top = 1250;
    object->rect_params.width = 50;
    object->rect_params.height = 200;
    nvds_add_obj_meta_to_frame(metadata, object, nullptr);
  }
  NvBufSurfaceParams surface{};
  surface.width = 7000;
  surface.height = 3000;
  GstDsPlayTrackerFrame frame;
  frame.frame_meta = metadata;
  frame.input_surf_params = &surface;
  if (!DsPlayTrackerProcessFrame(context, frame, nullptr)) {
    if (!frame.processing_error.ok())
      return {{}, {}, frame.processing_error};
    throw std::runtime_error("native frame processing");
  }
  return {frame.play_tracker_results.tracking_boxes, frame.native_program};
}
bool same(const hm::BBox& a, const hm::BBox& b) {
  return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}
} // namespace

int main() {
  char path[] = "/tmp/hstream-planned-live-XXXXXX";
  const int fd = mkstemp(path);
  if (fd < 0)
    return 1;
  close(fd);
  std::ofstream(path) << R"(play-tracker:
  camera-name: GoPro
  motion-reference-width: 7000
  motion-reference-height: 3000
  motion-reference-fps: 60
  no-wide-start: 0
  ignore-referees: false
  ignore-goalies: false
  ignore-largest-bbox: false
  max-speed-ratio-x: 1.0
  max-speed-ratio-y: 1.0
  max-accel-ratio-x: 1.0
  max-accel-ratio-y: 1.0
  follower-box-min-height-ratio: 0.3
  zoom-in-aggressiveness: 25
  live-boxes:
    - name: current_roi
    - name: current_roi_aspect
      dynamic-acceleration-scaling: 0
      sticky-translation: false
      sticky-sizing: false
)";
  DsPlayTrackerInitParams parameters;
  parameters.play_tracker_config_file = path;
  parameters.fps = 60;
  const auto make = [&] {
    return std::unique_ptr<DsPlayTrackerCtx, decltype(&DsPlayTrackerCtxDeinit)>(
        DsPlayTrackerCtxInit(&parameters), DsPlayTrackerCtxDeinit);
  };
  auto followed = make();
  parameters.look_ahead_camera = true;
  auto planned = make(), unplanned = make();
  if (!followed || !planned || !unplanned)
    return 1;
  try {
    for (int tick = 0; tick < 180; ++tick) {
      // A plan that glides, as a plan does: nothing the follower would do with these players.
      const hm::planned_camera::Box box{1000.0F + tick * 2.5F, 800.0F, 3200.0F, 1800.0F};
      const auto a = run(followed.get(), tick, std::nullopt), b = run(planned.get(), tick, box);
      if (!b.error.ok())
        throw std::runtime_error("A frame with its planned camera stopped the run: " + b.error.ToString());
      if (a.native)
        throw std::runtime_error("A run without a plan kept a native Program box");
      if (a.boxes.empty() || b.boxes.empty() || !same(a.boxes.front(), b.boxes.front()))
        throw std::runtime_error("The plan changed the play target");
      if (!b.native || !same(*b.native, a.boxes.back()))
        throw std::runtime_error("The follower's own box is not kept as the native Program box");
      const auto& shown = b.boxes.back();
      if (shown.left != box.left || shown.top != box.top || shown.right != box.left + box.width ||
          shown.bottom != box.top + box.height)
        throw std::runtime_error("The frame does not show its planned camera");
    }
    // Before the policy has had players it does not step, and a frame without a plan is no error: in a run from a
    // recording's start the recording has no play target for such a frame either.
    const auto waiting = run(unplanned.get(), 0, std::nullopt, false);
    if (!waiting.error.ok() || !waiting.boxes.empty())
      throw std::runtime_error("A frame before the policy's first players needs no plan");
    // A run that begins in the middle of a recording, where no player is in view, has a planned frame for those
    // frames. The policy has not stepped, so it shows none of them: the cropper keeps its centred frame, and the
    // planned camera is shown from the first frame with players, where the live camera would start.
    auto late = make();
    const hm::planned_camera::Box first_plan{1000.0F, 800.0F, 3200.0F, 1800.0F};
    for (int tick = 0; tick < 3; ++tick) {
      const auto before = run(late.get(), tick, first_plan, false);
      if (!before.error.ok() || !before.boxes.empty() || before.native)
        throw std::runtime_error("A planned frame before the policy's first players was shown");
    }
    const auto arrived = run(late.get(), 3, first_plan);
    if (!arrived.error.ok() || arrived.boxes.size() < 2 || arrived.boxes.back().left != first_plan.left ||
        arrived.boxes.back().right != first_plan.left + first_plan.width || !arrived.native)
      throw std::runtime_error("The first frame with players does not show its planned camera");
    const auto missing = run(unplanned.get(), 1, std::nullopt);
    if (missing.error.ok() || missing.error.message().find("no planned camera") == std::string::npos)
      throw std::runtime_error("A run asked for the planned camera showed the follower's instead");
    // Once it has had players the policy steps a frame without any, and such a frame needs its plan too.
    auto stepped = make();
    if (!run(stepped.get(), 0, hm::planned_camera::Box{1000.0F, 800.0F, 3200.0F, 1800.0F}).error.ok())
      throw std::runtime_error("A frame with its planned camera stopped the run");
    const auto emptied = run(stepped.get(), 1, std::nullopt, false);
    if (emptied.error.ok() || emptied.error.message().find("no planned camera") == std::string::npos)
      throw std::runtime_error("A frame without players, in a run asked for the planned camera, showed the follower");
    // The plan a frame carries is shown whether or not the run asked for one: the frame says what it is.
    const hm::planned_camera::Box box{500.0F, 600.0F, 1600.0F, 900.0F};
    const auto carried = run(followed.get(), 180, box);
    if (carried.boxes.empty() || carried.boxes.back().left != 500.0F || !carried.native)
      throw std::runtime_error("A frame's planned camera was not shown");
    // A policy of one box: that box is the play target the plan was made from, and no plan takes its place.
    char single_path[] = "/tmp/hstream-planned-live-XXXXXX";
    const int single_fd = mkstemp(single_path);
    if (single_fd < 0)
      throw std::runtime_error("a second policy file");
    close(single_fd);
    {
      std::ifstream both(path);
      std::string text((std::istreambuf_iterator<char>(both)), std::istreambuf_iterator<char>());
      const auto second = text.find("    - name: current_roi_aspect");
      if (second == std::string::npos)
        throw std::runtime_error("the policy's second box");
      std::ofstream(single_path) << text.substr(0, second);
    }
    DsPlayTrackerInitParams single = parameters;
    single.play_tracker_config_file = single_path;
    const std::unique_ptr<DsPlayTrackerCtx, decltype(&DsPlayTrackerCtxDeinit)> one(
        DsPlayTrackerCtxInit(&single), DsPlayTrackerCtxDeinit);
    // The policy file is read at the first frame.
    const auto refused = one ? run(one.get(), 0, box) : Output{};
    unlink(single_path);
    if (!one)
      throw std::runtime_error("a policy of one box");
    if (refused.error.ok() || refused.error.message().find("separate fast and follower") == std::string::npos)
      throw std::runtime_error("A policy of one box took a planned camera in its play target's place");
  } catch (const std::exception& error) {
    unlink(path);
    std::cerr << error.what() << '\n';
    return 1;
  }
  unlink(path);
  return 0;
}
