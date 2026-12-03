#include "hstream/src/gst-plugins/gst-hminfer/PanoramaInfer.h"

#include <gst/base/gstbasetransform.h>
#include <gstnvdsmeta.h>
#include <nvbufsurface.h>

#include <fstream>

#include "absl/cleanup/cleanup.h"
#include "hstream/src/libs/common/DetectionSnapshotMeta.h"
#include "hstream/src/libs/gpu/Runtime.h"

namespace {
// An ONNX Reshape from float[1,3,2,2] to float[1,2,6]. A zero RGBA
// input gives the real detector two predictions below its threshold.
constexpr char kModel[] =
    "\x08\x09\x3a\x7b\x0a\x1f\x0a\x05\x69\x6e\x70\x75\x74\x0a\x05\x73\x68\x61\x70\x65\x12\x06\x6f\x75"
    "\x74\x70\x75\x74\x22\x07\x52\x65\x73\x68\x61\x70\x65\x12\x07\x72\x65\x73\x68\x61\x70\x65\x2a\x10"
    "\x08\x03\x10\x07\x3a\x03\x01\x02\x06\x42\x05\x73\x68\x61\x70\x65\x5a\x1f\x0a\x05\x69\x6e\x70\x75"
    "\x74\x12\x16\x0a\x14\x08\x01\x12\x10\x0a\x02\x08\x01\x0a\x02\x08\x03\x0a\x02\x08\x02\x0a\x02\x08"
    "\x02\x62\x1c\x0a\x06\x6f\x75\x74\x70\x75\x74\x12\x12\x0a\x10\x08\x01\x12\x0c\x0a\x02\x08\x01\x0a"
    "\x02\x08\x02\x0a\x02\x08\x06\x42\x04\x0a\x00\x10\x11";

bool Negotiate(GstBaseTransform* element, const char* format, int width) {
  auto* caps = gst_caps_new_simple(
      "video/x-raw",
      "format",
      G_TYPE_STRING,
      format,
      "width",
      G_TYPE_INT,
      width,
      "height",
      G_TYPE_INT,
      2,
      "framerate",
      GST_TYPE_FRACTION,
      30,
      1,
      nullptr);
  gst_caps_set_features(caps, 0, gst_caps_features_new("memory:NVMM", nullptr));
  const bool accepted = GST_BASE_TRANSFORM_GET_CLASS(element)->set_caps(element, caps, caps);
  gst_caps_unref(caps);
  return accepted;
}

void Submit(
    GstBaseTransform* element,
    NvBufSurface* surface,
    int width,
    int pipeline_height,
    GstFlowReturn expected,
    bool inferred = false) {
  auto* buffer = gst_buffer_new_wrapped_full(
      GST_MEMORY_FLAG_READONLY, surface, sizeof(*surface), 0, sizeof(*surface), nullptr, nullptr);
  auto release = absl::MakeCleanup([&] { gst_buffer_unref(buffer); });
  auto* batch = nvds_create_batch_meta(1);
  auto* frame = nvds_acquire_frame_meta_from_pool(batch);
  frame->source_frame_width = frame->pipeline_width = width;
  frame->source_frame_height = 2;
  frame->pipeline_height = pipeline_height;
  nvds_add_frame_meta_to_batch(batch, frame);
  auto* meta =
      gst_buffer_add_nvds_meta(buffer, batch, nullptr, nvds_batch_meta_copy_func, nvds_batch_meta_release_func);
  g_assert_nonnull(meta);
  meta->meta_type = NVDS_BATCH_GST_META;
  g_assert_cmpint(GST_BASE_TRANSFORM_GET_CLASS(element)->transform_ip(element, buffer), ==, expected);
  g_assert_cmpint(frame->bInferDone, ==, inferred);
  g_assert_cmpint(hm::detection_snapshot::find_meta(batch, frame) != nullptr, ==, expected == GST_FLOW_OK);
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  g_assert_cmpint(argc, ==, 2);
  const auto root = std::filesystem::path(g_getenv("TEST_TMPDIR"));
  const auto model = root / "reshape.onnx";
  std::ofstream(model, std::ios::binary).write(kModel, sizeof(kModel) - 1);
  auto config = YAML::LoadFile(argv[1]);
  config.remove("pretrained-assets");
  auto props = config["property"];
  props.remove("labelfile-path");
  props["onnx-file"] = model.string();
  props["interval"] = 1;
  props["network-mode"] = 0;
  auto detector = hm::program::CreatePanoramaInfer(root / "test.yaml", config, 0, 4096, std::nullopt, std::nullopt, {});
  if (!detector.ok())
    g_error("%s", detector.status().ToString().c_str());
  auto* element = GST_BASE_TRANSFORM(*detector);
  auto release = absl::MakeCleanup([&] { gst_object_unref(element); });
  g_assert_true(GST_BASE_TRANSFORM_GET_CLASS(element)->start(element));

  NvBufSurfaceCreateParams params{};
  params.width = params.height = 2;
  params.colorFormat = NVBUF_COLOR_FORMAT_RGBA;
  params.memType = NVBUF_MEM_CUDA_DEVICE;
  params.layout = NVBUF_LAYOUT_PITCH;
  NvBufSurface* surface = nullptr;
  g_assert_cmpint(NvBufSurfaceCreate(&surface, 1, &params), ==, 0);
  auto destroy = absl::MakeCleanup([&] { NvBufSurfaceDestroy(surface); });
  surface->numFilled = 1;
  g_assert_cmpint(hipMemset(surface->surfaceList[0].dataPtr, 0, surface->surfaceList[0].dataSize), ==, hipSuccess);
  g_assert_cmpint(hipDeviceSynchronize(), ==, hipSuccess);

  g_assert_false(Negotiate(element, "NV12", 2));
  g_assert_true(Negotiate(element, "RGB10A2_LE", 2));
  Submit(element, surface, 2, 2, GST_FLOW_ERROR);
  g_assert_true(Negotiate(element, "BGR10A2_LE", 2));
  Submit(element, surface, 2, 2, GST_FLOW_ERROR);
  g_assert_true(Negotiate(element, "RGBA", 4));
  Submit(element, surface, 4, 2, GST_FLOW_ERROR);
  g_assert_true(Negotiate(element, "RGBA", 2));
  Submit(element, surface, 2, 2, GST_FLOW_OK, true);
  // Bad skipped frames still need a valid device, descriptor and frame geometry.
  auto& entry = surface->surfaceList[0];
  auto* aligned = entry.dataPtr;
  entry.dataPtr = static_cast<unsigned char*>(aligned) + 1;
  Submit(element, surface, 2, 2, GST_FLOW_ERROR);
  entry.dataPtr = aligned;
  ++surface->gpuId;
  Submit(element, surface, 2, 2, GST_FLOW_ERROR);
  --surface->gpuId;
  Submit(element, surface, 2, 1, GST_FLOW_ERROR);
  surface->numFilled = 0;
  Submit(element, surface, 2, 2, GST_FLOW_ERROR);
  surface->numFilled = 1;
  Submit(element, surface, 2, 2, GST_FLOW_OK);
  Submit(element, surface, 2, 2, GST_FLOW_OK, true);

  params.colorFormat = NVBUF_COLOR_FORMAT_BGRA_10_10_10_2_709;
  NvBufSurface* bgr = nullptr;
  g_assert_cmpint(NvBufSurfaceCreate(&bgr, 1, &params), ==, 0);
  auto destroy_bgr = absl::MakeCleanup([&] { NvBufSurfaceDestroy(bgr); });
  bgr->numFilled = 1;
  g_assert_cmpint(hipMemset(bgr->surfaceList[0].dataPtr, 0, bgr->surfaceList[0].dataSize), ==, hipSuccess);
  g_assert_cmpint(hipDeviceSynchronize(), ==, hipSuccess);
  g_assert_true(Negotiate(element, "RGB10A2_LE", 2));
  Submit(element, bgr, 2, 2, GST_FLOW_ERROR);
  g_assert_true(Negotiate(element, "BGR10A2_LE", 2));
  Submit(element, bgr, 2, 2, GST_FLOW_OK);
  Submit(element, bgr, 2, 2, GST_FLOW_OK, true);
}
