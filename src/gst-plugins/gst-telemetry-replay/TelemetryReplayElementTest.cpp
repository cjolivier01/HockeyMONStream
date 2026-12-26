#include "hstream/src/gst-plugins/gst-telemetry-replay/TelemetryReplayElement.h"

#include <gst/base/gstbasetransform.h>
#include <gstnvdsmeta.h>
#include <opencv2/imgcodecs.hpp>

#include "hstream/src/gst-plugins/gst-fieldmask/fieldmask_payload.h"
#include "hstream/src/libs/common/DetectionSnapshotMeta.h"
#include "hstream/src/libs/common/PlannedCameraMeta.h"
#include "hstream/src/libs/recording/TelemetryReplayFixture.h"
#include "hstream/src/libs/stitching/StitchedOutputGenerationPayload.h"

using namespace hm::recording;
using namespace hm::recording::testing;

namespace {
GstBuffer* Frame(uint64_t pts, const cv::Mat& mask, const std::string& generation = "original") {
  auto* batch = nvds_create_batch_meta(1);
  auto* frame = nvds_acquire_frame_meta_from_pool(batch);
  nvds_add_frame_meta_to_batch(batch, frame);
  frame->source_frame_width = 160;
  frame->source_frame_height = 90;
  frame->buf_pts = pts;
  Check(hm::stitching::add_stitched_output_generation_meta(frame, generation), "generation metadata");
  hm::fieldmask::FieldMaskPayload::create_and_add<hm::fieldmask::FieldMaskPayload>(
      frame, cv::Point2f(80, 45), cv::Rect(0, 0, 160, 90), mask, "revision");
  auto* buffer = gst_buffer_new();
  GST_BUFFER_PTS(buffer) = pts;
  auto* meta =
      gst_buffer_add_nvds_meta(buffer, batch, nullptr, nvds_batch_meta_copy_func, nvds_batch_meta_release_func);
  meta->meta_type = NVDS_BATCH_GST_META;
  return buffer;
}
GstFlowReturn Process(GstElement* element, GstBuffer* buffer) {
  return GST_BASE_TRANSFORM_GET_CLASS(element)->transform_ip(GST_BASE_TRANSFORM(element), buffer);
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  try {
    char name[] = "/tmp/hstream-replay-element-XXXXXX";
    Check(mkdtemp(name), "temporary directory");
    const std::filesystem::path root(name);
    const auto config = Configuration();
    Fixture(root / "recording.db", config);
    cv::Mat mask(90, 160, CV_8UC1, cv::Scalar(255));
    std::vector<unsigned char> png;
    Check(cv::imencode(".png", mask, png), "mask encoding");
    auto* hash = g_compute_checksum_for_data(G_CHECKSUM_SHA256, png.data(), png.size());
    {
      Database db((root / "recording.db").string(), true);
      Statement update(db.get(), "UPDATE geometries SET mask_sha256=?");
      update.Bind(1, std::string(hash));
      update.Execute();
    }
    g_free(hash);
    CameraFixture(root / "recording.db");
    auto reader =
        Take(TelemetryReplay::Open({Take(ReadReplaySelection(config)), root, "game", config, 1000000000, 1400000000}));
    auto* detection =
        Take(hm::gst::CreateTelemetryReplayElement(reader, hm::gst::TelemetryReplayStage::kDetection, 1, "detections"));
    auto* tracking =
        Take(hm::gst::CreateTelemetryReplayElement(reader, hm::gst::TelemetryReplayStage::kTracking, 1, "tracks"));
    auto* caps = gst_caps_from_string("video/x-raw(memory:NVMM),format=RGBA,width=80,height=46,framerate=10/1");
    for (auto* element : {detection, tracking})
      Check(GST_BASE_TRANSFORM_GET_CLASS(element)->set_caps(GST_BASE_TRANSFORM(element), caps, caps), "caps");
    gst_caps_unref(caps);
    for (int index = 0; index < 4; ++index) {
      auto* buffer = Frame(index * 100000000, mask);
      Check(gst_buffer_n_memory(buffer) == 0, "test uses metadata without video storage");
      Check(Process(detection, buffer) == GST_FLOW_OK, "historical detection stage");
      auto* batch = gst_buffer_get_nvds_batch_meta(buffer);
      auto* frame = static_cast<NvDsFrameMeta*>(batch->frame_meta_list->data);
      Check(bool(frame->bInferDone) == (index % 2 == 0), "detector skip phase");
      const auto* snapshot = hm::detection_snapshot::find_meta(batch, frame);
      Check(snapshot && snapshot->detections.size() == (index % 2 ? 0 : 1), "raw snapshot survives filtering");
      // Emulate the current rink filter discarding every detection. The track
      // replacement still restores the historical trajectory, including IDs.
      while (frame->obj_meta_list)
        nvds_remove_obj_meta_from_frame(frame, static_cast<NvDsObjectMeta*>(frame->obj_meta_list->data));
      Check(Process(tracking, buffer) == GST_FLOW_OK && frame->num_obj_meta == 1, "historical tracking stage");
      const auto* object = static_cast<NvDsObjectMeta*>(frame->obj_meta_list->data);
      Check(object->object_id == UINT64_MAX - 1 && object->rect_params.left == 5.5f, "uint64 ID and canvas scaling");
      Check(!hm::planned_camera::find_meta(frame), "a recording whose camera was not planned marks no frame");
      gst_buffer_unref(buffer);
    }
    // A recording whose camera was planned: the tracking stage gives each frame its Program frame, in the
    // recording's own pixels, and gives none to a frame the plan has none for. The detection stage gives none.
    Check(reader->PlanCamera(CameraSettings()));
    for (int index = 0; index < 4; ++index) {
      auto* buffer = Frame(index * 100000000, mask);
      Check(Process(detection, buffer) == GST_FLOW_OK, "historical detection stage of a planned recording");
      auto* frame = static_cast<NvDsFrameMeta*>(gst_buffer_get_nvds_batch_meta(buffer)->frame_meta_list->data);
      Check(!hm::planned_camera::find_meta(frame), "the detection stage attaches no camera");
      Check(Process(tracking, buffer) == GST_FLOW_OK, "historical tracking stage of a planned recording");
      const auto expected = Take(reader->Read(index * 100000000)).camera;
      const auto* planned = hm::planned_camera::find_meta(frame);
      Check(expected.has_value() == (index >= 2) && bool(planned) == expected.has_value(), "frames with a plan");
      if (planned)
        Check(
            planned->left == expected->left && planned->top == expected->top && planned->width == expected->width &&
                planned->height == expected->height && planned->width > 0,
            "the frame carries the plan's box unscaled");
      gst_buffer_unref(buffer);
    }
    auto* end = Frame(400000000, mask);
    auto* bus = gst_bus_new();
    gst_element_set_bus(detection, bus);
    Check(
        Process(detection, end) == GST_BASE_TRANSFORM_FLOW_DROPPED, "selected end stops before a missing observation");
    auto* message = gst_bus_pop_filtered(bus, GST_MESSAGE_APPLICATION);
    Check(
        message && gst_structure_has_name(gst_message_get_structure(message), "hstream-telemetry-range-complete"),
        "selected end requests supervised pipeline drain");
    gst_message_unref(message);
    Check(
        Process(detection, end) == GST_BASE_TRANSFORM_FLOW_DROPPED && !gst_bus_have_pending(bus),
        "queued buffers cannot repeat the completion notification");
    gst_element_set_bus(detection, nullptr);
    gst_object_unref(bus);
    gst_buffer_unref(end);
    auto* wrong_geometry = Frame(0, mask, "changed");
    Check(Process(detection, wrong_geometry) == GST_FLOW_ERROR, "changed producer geometry fails");
    gst_buffer_unref(wrong_geometry);
    auto* wrong_mask = Frame(0, cv::Mat::zeros(90, 160, CV_8UC1));
    Check(Process(detection, wrong_mask) == GST_FLOW_OK, "raw detections allow a new mask");
    Check(Process(tracking, wrong_mask) == GST_FLOW_ERROR, "tracks require original mask");
    gst_buffer_unref(wrong_mask);
    gst_object_unref(detection);
    gst_object_unref(tracking);
    reader.reset();
    std::filesystem::remove_all(root);
    std::cout << "Telemetry replacement element checks passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
