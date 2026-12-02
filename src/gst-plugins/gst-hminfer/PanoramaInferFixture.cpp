// Offline detector qualification. Each pinned PNG is uploaded once per frame.
// The downstream check reads only the descriptor and detector metadata.
#include "hstream/src/gst-plugins/gst-hminfer/PanoramaInfer.h"

#include <gst/app/gstappsink.h>
#include <gst/app/gstappsrc.h>
#include <gstnvdsmeta.h>
#include <nvbufsurface.h>
#include <opencv2/imgproc.hpp>
#include "hstream/src/libs/detection/DetectorFixtureImage.h"
#include "hstream/src/libs/detection/DetectorFixtureReport.h"
#include "hstream/src/libs/program/ProgramDetectorSettings.h"

#include <algorithm>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <utility>

#include "absl/cleanup/cleanup.h"
#include "hstream/src/libs/common/DetectionSnapshotMeta.h"
#include "hstream/src/libs/dsbase/PoolCounters.h"
#include "hstream/src/libs/gpu/Runtime.h"

namespace {
void Check(bool value, const std::string& reason) {
  if (!value)
    throw std::runtime_error(reason);
}

int Run(char** args, unsigned restart) {
  const std::filesystem::path directory(args[2]);
  std::vector<std::filesystem::path> frames;
  for (const auto& entry : std::filesystem::directory_iterator(directory))
    if (entry.path().extension() == ".png")
      frames.push_back(entry.path());
  std::sort(frames.begin(), frames.end());
  Check(!frames.empty(), "No pinned PNG inputs");
  Check(!restart || restart < frames.size(), "Restart must leave at least one new frame");
  const auto config = YAML::LoadFile(args[1]);
  const unsigned interval = config["property"]["interval"].as<unsigned>();
  const int primary = config["property"]["gie-unique-id"].as<int>();
  const int tile = std::stoi(args[4]);
  Check(tile == 0 || tile == 1, "Expected tiling to be zero or one");
  std::optional<hm::detection::TileInferenceSettings> tiling;
  if (tile)
    tiling = {std::stod(args[5]), std::stof(args[6])};
  std::unique_ptr<GstBuffer, decltype(&gst_buffer_unref)> shared_input(nullptr, gst_buffer_unref);
  auto* pipeline = gst_pipeline_new(nullptr);
  auto stop = absl::MakeCleanup([&] {
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(pipeline);
  });
  auto inference = hm::program::CreatePanoramaInfer(args[1], config, 0, std::stoull(args[7]), std::nullopt, tiling, {});
  Check(inference.ok(), inference.status().ToString());
  // Keep a second reference at the element's input, as an archive tee can.
  // The metadata-only transform must return precisely this buffer.
  auto* input_pad = gst_element_get_static_pad(*inference, "sink");
  gst_pad_add_probe(
      input_pad,
      GST_PAD_PROBE_TYPE_BUFFER,
      [](GstPad*, GstPadProbeInfo* info, gpointer data) {
        auto& saved = *static_cast<decltype(shared_input)*>(data);
        g_assert_null(saved.get());
        saved.reset(gst_buffer_ref(GST_PAD_PROBE_INFO_BUFFER(info)));
        return GST_PAD_PROBE_OK;
      },
      &shared_input,
      nullptr);
  gst_object_unref(input_pad);
  auto* factory = gst_element_get_factory(*inference);
  g_assert_cmpstr(gst_plugin_feature_get_plugin_name(GST_PLUGIN_FEATURE(factory)), ==, "hstreaminfer");
  auto* source = gst_element_factory_make("appsrc", nullptr);
  auto* sink = gst_element_factory_make("appsink", nullptr);
  g_assert_nonnull(source);
  g_assert_nonnull(sink);
  gst_bin_add_many(GST_BIN(pipeline), source, *inference, sink, nullptr);
  g_object_set(source, "format", GST_FORMAT_TIME, nullptr);
  g_object_set(sink, "async", FALSE, "sync", FALSE, "enable-last-sample", FALSE, nullptr);
  Check(gst_element_link_many(source, *inference, sink, nullptr), "Cannot link panorama detector fixture");
  std::ofstream report;
  report.exceptions(std::ios::failbit | std::ios::badbit);
  report.open(args[3]);
  report << std::setprecision(std::numeric_limits<float>::max_digits10);
  const auto config_dir = std::filesystem::canonical(args[1]).parent_path();
  const auto property = config["property"];
  const auto asset = [&](const char* key) {
    return hm::program::ResolveDetectorAssetPath(property[key].as<std::string>(), config_dir);
  };
  hm::detection::WriteDetectorFixtureRun(
      report,
      "migraphx",
      config,
      asset("onnx-file"),
      property["labelfile-path"] && !property["labelfile-path"].IsNull() ? asset("labelfile-path")
                                                                         : std::filesystem::path{},
      interval,
      bool(tiling),
      tiling ? tiling->overlap : 0,
      tiling ? tiling->merge_iou : 0);
  const auto copies = hm_dsbase_descriptor_copies();
  for (size_t index = 0; index < frames.size(); ++index) {
    if (restart && index == restart) {
      auto* pad = gst_element_get_static_pad(*inference, "sink");
      const auto seq = gst_util_seqnum_next();
      for (auto* event : {gst_event_new_flush_start(), gst_event_new_flush_stop(TRUE)}) {
        gst_event_set_seqnum(event, seq);
        g_assert_true(gst_pad_send_event(pad, event));
      }
      GstSegment segment;
      gst_segment_init(&segment, GST_FORMAT_TIME);
      g_assert_true(gst_pad_send_event(pad, gst_event_new_segment(&segment)));
      gst_object_unref(pad);
    }
    const auto sequence = restart && index >= restart ? index - restart : index;
    std::string digest;
    auto bgr = hm::detection::ReadDetectorFixtureImage(frames[index], digest);
    Check(!bgr.empty(), "Cannot decode " + frames[index].string());
    cv::Mat rgba;
    cv::cvtColor(bgr, rgba, cv::COLOR_BGR2RGBA);
    auto* caps = gst_caps_new_simple(
        "video/x-raw",
        "format",
        G_TYPE_STRING,
        "RGBA",
        "width",
        G_TYPE_INT,
        rgba.cols,
        "height",
        G_TYPE_INT,
        rgba.rows,
        "framerate",
        GST_TYPE_FRACTION,
        30,
        1,
        nullptr);
    gst_caps_set_features(caps, 0, gst_caps_features_new("memory:NVMM", nullptr));
    gst_app_src_set_caps(GST_APP_SRC(source), caps);
    gst_caps_unref(caps);
    if (!index)
      Check(gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE, "Detector startup failed");
    NvBufSurfaceCreateParams params{};
    params.width = rgba.cols;
    params.height = rgba.rows;
    params.colorFormat = NVBUF_COLOR_FORMAT_RGBA;
    params.layout = NVBUF_LAYOUT_PITCH;
    params.memType = NVBUF_MEM_CUDA_DEVICE;
    NvBufSurface* surface = nullptr;
    Check(NvBufSurfaceCreate(&surface, 1, &params) == 0, "Cannot allocate panorama fixture surface");
    surface->numFilled = 1;
    auto* buffer = gst_buffer_new_wrapped_full(
        GST_MEMORY_FLAG_READONLY, surface, sizeof(*surface), 0, sizeof(*surface), surface, [](gpointer p) {
          NvBufSurfaceDestroy(static_cast<NvBufSurface*>(p));
        });
    auto release_buffer = absl::MakeCleanup([&] {
      if (buffer)
        gst_buffer_unref(buffer);
    });
    const auto& pixels = surface->surfaceList[0];
    Check(
        hipMemcpy2D(
            pixels.dataPtr,
            pixels.pitch,
            rgba.data,
            rgba.step,
            size_t(rgba.cols) * 4,
            rgba.rows,
            hipMemcpyHostToDevice) == hipSuccess,
        "Fixture upload failed");
    GST_BUFFER_PTS(buffer) = gst_util_uint64_scale(sequence, GST_SECOND, 30);
    auto* metadata = nvds_create_batch_meta(1);
    auto* frame = nvds_acquire_frame_meta_from_pool(metadata);
    frame->pipeline_width = frame->source_frame_width = rgba.cols;
    frame->pipeline_height = frame->source_frame_height = rgba.rows;
    frame->frame_num = sequence;
    frame->buf_pts = GST_BUFFER_PTS(buffer);
    nvds_add_frame_meta_to_batch(metadata, frame);
    auto* attached =
        gst_buffer_add_nvds_meta(buffer, metadata, nullptr, nvds_batch_meta_copy_func, nvds_batch_meta_release_func);
    g_assert_nonnull(attached);
    attached->meta_type = NVDS_BATCH_GST_META;
    Check(
        gst_app_src_push_buffer(GST_APP_SRC(source), std::exchange(buffer, nullptr)) == GST_FLOW_OK,
        "Detector stopped");
    auto* sample = gst_app_sink_try_pull_sample(GST_APP_SINK(sink), 60 * GST_SECOND);
    Check(sample != nullptr, "Timed out waiting for detector sample");
    auto release = absl::MakeCleanup([&] { gst_sample_unref(sample); });
    auto* out = gst_sample_get_buffer(sample);
    g_assert_true(out == shared_input.get());
    shared_input.reset();
    const auto* batch = gst_buffer_get_nvds_batch_meta(out);
    g_assert_nonnull(batch);
    g_assert_cmpuint(batch->num_frames_in_batch, ==, 1);
    const auto* result = static_cast<const NvDsFrameMeta*>(batch->frame_meta_list->data);
    g_assert_cmpint(result->frame_num, ==, sequence);
    g_assert_cmpint(result->bInferDone, ==, (sequence % (uint64_t(interval) + 1)) == 0);
    const auto* snapshot = hm::detection_snapshot::find_meta(batch, result);
    g_assert_nonnull(snapshot);
    g_assert_cmpuint(snapshot->detections.size(), ==, result->num_obj_meta);
    if (!result->bInferDone)
      g_assert_cmpuint(result->num_obj_meta, ==, 0);
    report << "frame\t" << index << '\t' << result->num_obj_meta << '\t' << digest << '\n';
    for (auto* node = result->obj_meta_list; node; node = node->next) {
      const auto* obj = static_cast<const NvDsObjectMeta*>(node->data);
      const auto& r = obj->rect_params;
      g_assert_cmpint(obj->unique_component_id, ==, primary);
      g_assert_cmpuint(obj->object_id, ==, UNTRACKED_OBJECT_ID);
      report << "box\t" << index << '\t' << obj->class_id << '\t' << obj->confidence << '\t' << r.left << '\t' << r.top
             << '\t' << r.left + r.width << '\t' << r.top + r.height << '\n';
    }
  }
  g_assert_cmpuint(hm_dsbase_descriptor_copies(), ==, copies);
  report.close();
  return 0;
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  if (argc != 8 && argc != 9) {
    std::cerr
        << "Usage: panorama_infer_fixture INFER_YAML PNG_DIR BOXES_TSV TILED OVERLAP MERGE_IOU IO_BYTES [RESTART_AFTER]\n";
    return 2;
  }
  try {
    return Run(argv, argc == 9 ? std::stoul(argv[8]) : 0);
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
