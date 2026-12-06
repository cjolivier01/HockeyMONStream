#include <gst/app/gstappsink.h>
#include <gst/app/gstappsrc.h>
#include <gst/video/video.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "gstnvdsmeta.h"
#include "hstream/src/libs/common/DecodedFrameSequenceMeta.h"
#include "hstream/src/libs/gpu/PackedInterpolationReference.h"
#include "hstream/src/libs/gpu/Runtime.h"
#include "nvbufsurface.h"
#include "nvbufsurftransform.h"

namespace {
constexpr unsigned kWidth = 128;
constexpr unsigned kHeight = 96;
constexpr unsigned kOutWidth = 64;
constexpr unsigned kOutHeight = 48;
constexpr unsigned kBatch = 2;

GstCaps* caps(bool ten_bit, guint width, guint height, const char* color) {
  auto* result = gst_caps_new_simple(
      "video/x-raw",
      "format",
      G_TYPE_STRING,
      ten_bit ? "RGB10A2_LE" : "RGBA",
      "width",
      G_TYPE_INT,
      static_cast<int>(width),
      "height",
      G_TYPE_INT,
      static_cast<int>(height),
      "framerate",
      GST_TYPE_FRACTION,
      30,
      1,
      "batch-size",
      G_TYPE_INT,
      static_cast<int>(kBatch),
      nullptr);
  gst_caps_set_features(result, 0, gst_caps_features_new("memory:NVMM", nullptr));
  if (color)
    gst_structure_set(gst_caps_get_structure(result, 0), "colorimetry", G_TYPE_STRING, color, nullptr);
  return result;
}

uint32_t pixel(bool ten_bit, guint slot, bool right, bool bottom = false) {
  const uint32_t code = 17 + slot * 60 + right * 37 + bottom * 13;
  const uint32_t alpha = (slot + right + 2 * bottom) & 3;
  return ten_bit ? (alpha << 30) | ((code + 159) << 20) | ((code + 61) << 10) | (code + 517)
                 : ((252U + alpha) << 24) | ((code + 123) << 16) | ((code + 25) << 8) | code;
}

GstBuffer* input(bool ten_bit, guint filled, bool quadrants) {
  NvBufSurfaceCreateParams params{};
  params.width = kWidth;
  params.height = kHeight;
  params.layout = NVBUF_LAYOUT_PITCH;
  params.colorFormat = ten_bit ? NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709 : NVBUF_COLOR_FORMAT_RGBA;
  params.memType = NVBUF_MEM_CUDA_DEVICE;
  NvBufSurface* surface = nullptr;
  g_assert_cmpint(NvBufSurfaceCreate(&surface, kBatch, &params), ==, 0);
  surface->numFilled = filled;
  std::vector<uint32_t> pixels(kWidth * kHeight);
  for (guint i = 0; i < filled; ++i) {
    for (guint y = 0; y < kHeight; ++y)
      for (guint x = 0; x < kWidth; ++x)
        pixels[y * kWidth + x] = pixel(ten_bit, i, x >= kWidth / 2, quadrants && y >= kHeight / 2);
    const auto& entry = surface->surfaceList[i];
    g_assert_cmpint(
        cudaMemcpy2D(
            entry.dataPtr, entry.pitch, pixels.data(), kWidth * 4, kWidth * 4, kHeight, cudaMemcpyHostToDevice),
        ==,
        cudaSuccess);
  }
  GstBuffer* buffer = gst_buffer_new_wrapped_full(
      GST_MEMORY_FLAG_READONLY, surface, sizeof(*surface), 0, sizeof(*surface), surface, [](gpointer ptr) {
        NvBufSurfaceDestroy(static_cast<NvBufSurface*>(ptr));
      });
  GST_BUFFER_PTS(buffer) = 7 * GST_SECOND;
  g_assert_true(hm::add_decoded_frame_sequence_meta(buffer, 3, 17));
  NvDsBatchMeta* batch = nvds_create_batch_meta(kBatch);
  g_assert_nonnull(batch);
  NvDsMeta* meta =
      gst_buffer_add_nvds_meta(buffer, batch, nullptr, nvds_batch_meta_copy_func, nvds_batch_meta_release_func);
  g_assert_nonnull(meta);
  meta->meta_type = NVDS_BATCH_GST_META;
  batch->base_meta.batch_meta = batch;
  batch->max_frames_in_batch = kBatch;
  batch->base_meta.copy_func = nvds_batch_meta_copy_func;
  batch->base_meta.release_func = nvds_batch_meta_release_func;
  for (guint i = 0; i < filled; ++i) {
    NvDsFrameMeta* frame = nvds_acquire_frame_meta_from_pool(batch);
    frame->batch_id = i;
    frame->source_id = i + 3;
    nvds_add_frame_meta_to_batch(batch, frame);
    NvDsObjectMeta* obj = nvds_acquire_obj_meta_from_pool(batch);
    obj->rect_params.left = 32;
    obj->rect_params.top = 40;
    obj->rect_params.width = 16;
    obj->rect_params.height = 12;
    nvds_add_obj_meta_to_frame(frame, obj, nullptr);
  }
  GstBuffer* parent = gst_buffer_new();
  g_assert_nonnull(gst_buffer_add_parent_buffer_meta(buffer, parent));
  gst_buffer_unref(parent);
  return buffer;
}

uint32_t change_depth(uint32_t word, bool ten_bit) {
  const unsigned bits = ten_bit ? 10 : 8, to_bits = ten_bit ? 8 : 10;
  uint32_t result = ((word >> (3 * bits)) & 3) << (3 * to_bits);
  for (unsigned c = 0; c < 3; ++c) {
    const unsigned value = (word >> (c * bits)) & ((1u << bits) - 1);
    result |= (ten_bit ? value / 4 : value * 4) << (c * to_bits);
  }
  return result;
}

void check_output(
    GstSample* sample,
    bool ten_bit,
    guint filled,
    int method,
    const char* color,
    guint flip,
    bool repack) {
  const auto* negotiated = gst_caps_get_structure(gst_sample_get_caps(sample), 0);
  g_assert_cmpstr(gst_structure_get_string(negotiated, "colorimetry"), ==, color);
  const bool ten_out = ten_bit != repack;
  g_assert_cmpstr(gst_structure_get_string(negotiated, "format"), ==, ten_out ? "RGB10A2_LE" : "RGBA");
  GstBuffer* buffer = gst_sample_get_buffer(sample);
  g_assert_null(gst_buffer_get_parent_buffer_meta(buffer));
  auto sequence = hm::decoded_frame_sequence(buffer);
  g_assert_true(sequence.has_value());
  g_assert_cmpuint(sequence->source_id, ==, 3);
  g_assert_cmpuint(sequence->sequence, ==, 17);
  g_assert_cmpuint(GST_BUFFER_PTS(buffer), ==, 7 * GST_SECOND);
  auto* batch = gst_buffer_get_nvds_batch_meta(buffer);
  g_assert_nonnull(batch);
  g_assert_cmpuint(batch->num_frames_in_batch, ==, filled);
  for (NvDsMetaList* node = batch->frame_meta_list; node; node = node->next) {
    const auto* frame = static_cast<const NvDsFrameMeta*>(node->data);
    g_assert_cmpuint(frame->batch_id + 3, ==, frame->source_id);
    g_assert_nonnull(frame->obj_meta_list);
    const auto* obj = static_cast<const NvDsObjectMeta*>(frame->obj_meta_list->data);
    if (flip) {
      // Full-frame source box (32,40)-(48,52) after each GStreamer orientation.
      static constexpr guint boxes[][4] = {
          {32, 40, 16, 12}, {40, 80, 12, 16}, {80, 44, 16, 12}, {44, 32, 12, 16},
          {80, 40, 16, 12}, {44, 80, 12, 16}, {32, 44, 16, 12}, {40, 32, 12, 16}};
      const bool swapped = flip % 2;
      const float sx = static_cast<float>(kOutWidth) / (swapped ? kHeight : kWidth);
      const float sy = static_cast<float>(kOutHeight) / (swapped ? kWidth : kHeight);
      g_assert_cmpfloat_with_epsilon(obj->rect_params.left, boxes[flip][0] * sx, 0.001);
      g_assert_cmpfloat_with_epsilon(obj->rect_params.top, boxes[flip][1] * sy, 0.001);
      g_assert_cmpfloat_with_epsilon(obj->rect_params.width, boxes[flip][2] * sx, 0.001);
      g_assert_cmpfloat_with_epsilon(obj->rect_params.height, boxes[flip][3] * sy, 0.001);
    } else {
      g_assert_cmpfloat(obj->rect_params.left, ==, 16);
      g_assert_cmpfloat(obj->rect_params.top, ==, 20);
      g_assert_cmpfloat(obj->rect_params.width, ==, 8);
      g_assert_cmpfloat(obj->rect_params.height, ==, 6);
    }
  }
  GstMapInfo map = GST_MAP_INFO_INIT;
  g_assert_true(gst_buffer_map(buffer, &map, GST_MAP_READ));
  g_assert_cmpuint(map.size, ==, sizeof(NvBufSurface));
  const auto* surface = reinterpret_cast<const NvBufSurface*>(map.data);
  g_assert_cmpuint(surface->batchSize, ==, kBatch);
  g_assert_cmpuint(surface->numFilled, ==, filled);
  for (guint i = 0; i < filled; ++i) {
    const auto& entry = surface->surfaceList[i];
    g_assert_cmpuint(entry.width, ==, kOutWidth);
    g_assert_cmpuint(entry.height, ==, kOutHeight);
    g_assert_cmpuint(entry.colorFormat, ==, ten_out ? NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709 : NVBUF_COLOR_FORMAT_RGBA);
    std::vector<uint32_t> pixels(kOutWidth * kOutHeight);
    g_assert_cmpint(
        cudaMemcpy2D(
            pixels.data(),
            kOutWidth * 4,
            entry.dataPtr,
            entry.pitch,
            kOutWidth * 4,
            kOutHeight,
            cudaMemcpyDeviceToHost),
        ==,
        cudaSuccess);
    for (guint y = 0; y < kOutHeight; ++y)
      for (guint x = 0; x < kOutWidth; ++x) {
        // Source quadrant visible in each output quadrant (TL, TR, BL, BR).
        static constexpr unsigned quadrants[][4] = {
            {0, 1, 2, 3}, {1, 3, 0, 2}, {3, 2, 1, 0}, {2, 0, 3, 1},
            {1, 0, 3, 2}, {3, 1, 2, 0}, {2, 3, 0, 1}, {0, 2, 1, 3}};
        const unsigned quadrant = quadrants[flip][(y >= kOutHeight / 2) * 2 + (x >= kOutWidth / 2)];
        const bool inside = y >= 8 && y < 40 && x >= 8 && x < 56;
        auto expected = flip ? pixel(ten_bit, i, quadrant & 1, quadrant & 2)
                             : inside ? pixel(ten_bit, i, x >= 32) : 0;
#if !defined(HSTREAM_USE_HIP)
        // The SDK GPU bilinear sampler hits the half-pixel at this boundary
        // and averages storage bytes, even for packed RGB10A2. The HIP kernel
        // uses packed channel values and half-pixel centers.
        if (!flip && method == 1 && x == 32 && inside) {
          const uint32_t left = pixel(ten_bit, i, false);
          const uint32_t right = pixel(ten_bit, i, true);
          expected = (left & right) + (((left ^ right) & 0xfefefefeU) >> 1);
        }
#endif
        if (inside && !flip && (method == NvBufSurfTransformInter_Algo1 || method == NvBufSurfTransformInter_Algo3)) {
          const auto left = pixel(ten_bit, i, false), right = pixel(ten_bit, i, true);
          // The 96-wide crop changes colors at source pixel 48.
          double right_weight = 0;
          for (int source = 48; source < 96; ++source)
            right_weight +=
                hm::gpu::testing::InterpolationWeight(method == NvBufSurfTransformInter_Algo3, source, 96, x - 8, 48);
          const unsigned bits = ten_bit ? 10 : 8;
          for (unsigned c = 0; c < 4; ++c) {
            const unsigned mask = ten_bit && c == 3 ? 3 : (1u << bits) - 1;
            const auto a = (left >> (c * bits)) & mask, b = (right >> (c * bits)) & mask;
            const long ref = std::lround(std::clamp(a * (1 - right_weight) + b * right_weight, 0., double(mask)));
            const long got = (pixels[y * kOutWidth + x] >> (c * bits)) & mask;
            g_assert_cmpint(std::abs(got - ref), <=, 1);
          }
          continue;
        }
        if (repack)
          expected = change_depth(expected, ten_bit);
        if (pixels[y * kOutWidth + x] != expected)
          g_error(
              "format=%s method=%d slot=%u (%u,%u) expected 0x%08x, got 0x%08x",
              ten_bit ? "RGB10A2" : "RGBA",
              method,
              i,
              x,
              y,
              expected,
              pixels[y * kOutWidth + x]);
      }
  }
  gst_buffer_unmap(buffer, &map);
}

enum class DepthRequest { kNative, kChange, kEither };

void run(
    bool ten_bit,
    guint filled,
    int method,
    const char* color,
    guint bound,
    bool succeeds,
    const char* interlace = "progressive",
    guint flip = 0,
    DepthRequest depth = DepthRequest::kNative) {
  GstElement* pipe = gst_pipeline_new(nullptr);
  GstElement* source = gst_element_factory_make("appsrc", nullptr);
  GstElement* conv = gst_element_factory_make("dsxvideoconvert", nullptr);
  GstElement* sink = gst_element_factory_make("appsink", nullptr);
  g_assert_nonnull(conv);
  const bool repack = depth == DepthRequest::kChange;
  GstCaps* in = caps(ten_bit, kWidth, kHeight, color);
  GstCaps* out = caps(ten_bit != repack, kOutWidth, kOutHeight, color);
  if (depth == DepthRequest::kEither)
    gst_structure_remove_field(gst_caps_get_structure(out, 0), "format");
  gst_caps_set_simple(in, "interlace-mode", G_TYPE_STRING, interlace, nullptr);
  g_object_set(source, "caps", in, "format", GST_FORMAT_TIME, nullptr);
  g_object_set(
      conv,
      "flip-method",
      flip,
      "nvbuf-memory-type",
      NVBUF_MEM_CUDA_DEVICE,
      "compute-hw",
      1,
      "interpolation-method",
      method,
      nullptr);
  if (!flip)
    g_object_set(conv, "src-crop", "16:16:96:64", "dest-crop", "8:8:48:32", nullptr);
  if (bound)
    g_object_set(conv, "output-buffers", bound, nullptr);
  g_object_set(sink, "caps", out, "sync", FALSE, "enable-last-sample", FALSE, "wait-on-eos", FALSE, nullptr);
  gst_caps_unref(in);
  gst_caps_unref(out);
  gst_bin_add_many(GST_BIN(pipe), source, conv, sink, nullptr);
  g_assert_true(gst_element_link_many(source, conv, sink, nullptr));
  g_assert_cmpint(gst_element_set_state(pipe, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  g_assert_cmpint(gst_app_src_push_buffer(GST_APP_SRC(source), input(ten_bit, filled, flip != 0)), ==, GST_FLOW_OK);
  gst_app_src_end_of_stream(GST_APP_SRC(source));
  GstSample* sample = gst_app_sink_try_pull_sample(GST_APP_SINK(sink), 5 * GST_SECOND);
  if (succeeds) {
    g_assert_nonnull(sample);
    check_output(sample, ten_bit, filled, method, color, flip, repack);
    gst_sample_unref(sample);
  } else {
    g_assert_null(sample);
    GstBus* bus = gst_element_get_bus(pipe);
    GstMessage* message = gst_bus_timed_pop_filtered(bus, GST_SECOND, GST_MESSAGE_ERROR);
    g_assert_nonnull(message);
    gst_message_unref(message);
    gst_object_unref(bus);
  }
  gst_element_set_state(pipe, GST_STATE_NULL);
  gst_object_unref(pipe);
}

// The high-bit stitcher's panorama holds blue in its low ten bits. The Program
// path works in eight-bit RGBA, so the converter takes that format as an input
// and gives RGBA: each colour without its two low bits, the first and third in
// each other's place, and the two alpha bits as they were. `requested` is the
// format the other end asks for, or null when it leaves the choice open.
void blue_first(const char* requested, bool succeeds) {
  GstElement* pipe = gst_pipeline_new(nullptr);
  GstElement* source = gst_element_factory_make("appsrc", nullptr);
  // The stitcher states its format when the converter is linked to it, which
  // an appsrc does not: a caps filter stands for that here.
  GstElement* stated = gst_element_factory_make("capsfilter", nullptr);
  GstElement* conv = gst_element_factory_make("dsxvideoconvert", nullptr);
  GstElement* sink = gst_element_factory_make("appsink", nullptr);
  g_assert_nonnull(conv);
  GstCaps* in = caps(true, kWidth, kHeight, "sRGB");
  gst_caps_set_simple(
      in, "format", G_TYPE_STRING, "BGR10A2_LE", "interlace-mode", G_TYPE_STRING, "progressive", nullptr);
  GstCaps* out = caps(false, kWidth, kHeight, "sRGB");
  if (requested)
    gst_caps_set_simple(out, "format", G_TYPE_STRING, requested, nullptr);
  else
    gst_structure_remove_field(gst_caps_get_structure(out, 0), "format");
  g_object_set(source, "caps", in, "format", GST_FORMAT_TIME, nullptr);
  g_object_set(stated, "caps", in, nullptr);
  g_object_set(conv, "nvbuf-memory-type", NVBUF_MEM_CUDA_DEVICE, "compute-hw", 1, "output-buffers", 2u, nullptr);
  g_object_set(sink, "caps", out, "sync", FALSE, "enable-last-sample", FALSE, "wait-on-eos", FALSE, nullptr);
  gst_caps_unref(in);
  gst_caps_unref(out);
  gst_bin_add_many(GST_BIN(pipe), source, stated, conv, sink, nullptr);
  // The converter is linked to the stated format before anything is linked
  // after it, as it is in a graph built from the stitcher down.
  g_assert_true(gst_element_link_many(source, stated, conv, nullptr));
  if (!succeeds) {
    // A pair the element does not convert is refused when it is linked, not
    // when the first picture arrives.
    g_assert_false(gst_element_link(conv, sink));
    gst_object_unref(pipe);
    return;
  }
  g_assert_true(gst_element_link(conv, sink));
  g_assert_cmpint(gst_element_set_state(pipe, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);

  NvBufSurfaceCreateParams params{};
  params.width = kWidth;
  params.height = kHeight;
  params.layout = NVBUF_LAYOUT_PITCH;
  params.colorFormat = NVBUF_COLOR_FORMAT_BGRA_10_10_10_2_709;
  params.memType = NVBUF_MEM_CUDA_DEVICE;
  NvBufSurface* surface = nullptr;
  g_assert_cmpint(NvBufSurfaceCreate(&surface, kBatch, &params), ==, 0);
  surface->numFilled = kBatch;
  // Every ten-bit code in each colour, with the three colours out of step, so
  // that a channel left in the wrong place shows. The alpha changes once a
  // ramp, out of step with the low bits each colour drops.
  std::vector<uint32_t> words(kWidth * kHeight);
  const auto word = [](guint slot, guint index) {
    const uint32_t blue = (index + 5 * slot) & 1023, green = (index + 193) & 1023, red = (index + 386) & 1023;
    return blue | (green << 10) | (red << 20) | (((index / 1024 + slot) & 3) << 30);
  };
  for (guint i = 0; i < kBatch; ++i) {
    for (guint index = 0; index < words.size(); ++index)
      words[index] = word(i, index);
    const auto& entry = surface->surfaceList[i];
    g_assert_cmpint(
        cudaMemcpy2D(entry.dataPtr, entry.pitch, words.data(), kWidth * 4, kWidth * 4, kHeight, cudaMemcpyHostToDevice),
        ==,
        cudaSuccess);
  }
  GstBuffer* buffer = gst_buffer_new_wrapped_full(
      GST_MEMORY_FLAG_READONLY, surface, sizeof(*surface), 0, sizeof(*surface), surface, [](gpointer ptr) {
        NvBufSurfaceDestroy(static_cast<NvBufSurface*>(ptr));
      });
  GST_BUFFER_PTS(buffer) = 7 * GST_SECOND;
  g_assert_cmpint(gst_app_src_push_buffer(GST_APP_SRC(source), buffer), ==, GST_FLOW_OK);
  gst_app_src_end_of_stream(GST_APP_SRC(source));
  GstSample* sample = gst_app_sink_try_pull_sample(GST_APP_SINK(sink), 5 * GST_SECOND);
  g_assert_nonnull(sample);
  const auto* negotiated = gst_caps_get_structure(gst_sample_get_caps(sample), 0);
  g_assert_cmpstr(gst_structure_get_string(negotiated, "format"), ==, "RGBA");
  GstMapInfo map = GST_MAP_INFO_INIT;
  g_assert_true(gst_buffer_map(gst_sample_get_buffer(sample), &map, GST_MAP_READ));
  g_assert_cmpuint(map.size, ==, sizeof(NvBufSurface));
  const auto* converted = reinterpret_cast<const NvBufSurface*>(map.data);
  g_assert_cmpuint(converted->numFilled, ==, kBatch);
  for (guint i = 0; i < kBatch; ++i) {
    const auto& entry = converted->surfaceList[i];
    g_assert_cmpuint(entry.width, ==, kWidth);
    g_assert_cmpuint(entry.height, ==, kHeight);
    g_assert_cmpuint(entry.colorFormat, ==, NVBUF_COLOR_FORMAT_RGBA);
    std::vector<uint32_t> pixels(kWidth * kHeight);
    g_assert_cmpint(
        cudaMemcpy2D(
            pixels.data(), kWidth * 4, entry.dataPtr, entry.pitch, kWidth * 4, kHeight, cudaMemcpyDeviceToHost),
        ==,
        cudaSuccess);
    for (guint index = 0; index < pixels.size(); ++index) {
      const uint32_t from = word(i, index);
      const uint32_t expected =
          ((from >> 22) & 255) | (((from >> 12) & 255) << 8) | (((from >> 2) & 255) << 16) | ((from >> 30) << 24);
      if (pixels[index] != expected)
        g_error(
            "blue-first slot %u word %u: 0x%08x became 0x%08x, expected 0x%08x",
            i,
            index,
            from,
            pixels[index],
            expected);
    }
  }
  gst_buffer_unmap(gst_sample_get_buffer(sample), &map);
  gst_sample_unref(sample);
  gst_element_set_state(pipe, GST_STATE_NULL);
  gst_object_unref(pipe);
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  g_assert_cmpint(argc, ==, 2);
  GError* error = nullptr;
  GstPlugin* plugin = gst_plugin_load_file(argv[1], &error);
  g_assert_no_error(error);
  g_assert_nonnull(plugin);
  for (bool ten_bit : {false, true}) {
    run(ten_bit, 2, 0, "sRGB", 2, true);
    run(ten_bit, 1, 1, "sRGB", 2, true);
    run(ten_bit, 1, 6, "sRGB", 2, true);
#ifdef HSTREAM_USE_HIP
    run(ten_bit, 1, NvBufSurfTransformInter_Algo4, "sRGB", 2, true);
#else
    // The SDK filters RGB10A2 storage bytes; the shared RGB8 case has the
    // same channel representation used by both backends.
    if (!ten_bit)
#endif
    {
      run(ten_bit, 1, NvBufSurfTransformInter_Algo1, "sRGB", 2, true);
      run(ten_bit, 2, NvBufSurfTransformInter_Algo3, "sRGB", 2, true);
    }
    run(ten_bit, 1, 0, "sRGB", 2, true, "progressive", 0, DepthRequest::kEither);
    run(ten_bit, 2, NvBufSurfTransformInter_Nearest, "sRGB", 2, true, "progressive", 0, DepthRequest::kChange);
    run(ten_bit, 1, NvBufSurfTransformInter_Bilinear, "sRGB", 2, true, "progressive", 0, DepthRequest::kChange);
    run(ten_bit, 2, NvBufSurfTransformInter_Nearest, "sRGB", 2, true, "progressive", 3, DepthRequest::kChange);
#ifdef HSTREAM_USE_HIP
    run(ten_bit, 2, NvBufSurfTransformInter_Algo2, "sRGB", 2, true, "progressive", 3, DepthRequest::kChange);
#endif
    for (guint flip = 1; flip <= 7; ++flip) {
      run(ten_bit, 1, NvBufSurfTransformInter_Nearest, "sRGB", 2, true, "progressive", flip);
#ifdef HSTREAM_USE_HIP
      run(ten_bit, 2, NvBufSurfTransformInter_Algo2, "sRGB", 2, true, "progressive", flip);
#endif
    }
  }
  // Asked for RGBA, the converter gives it from the blue-first panorama.
  blue_first("RGBA", true);
#ifdef HSTREAM_USE_HIP
  // RGBA is the HIP converter's one output for that input: what it chooses
  // when left to, and all it can give.
  blue_first(nullptr, true);
  blue_first("RGB10A2_LE", false);
  run(false, 1, 0, nullptr, 2, false);
  run(false, 1, 1, "sRGB", 2, false, "interleaved");
  run(false, 1, 0, "1:1:99:1", 2, false);
  run(false, 1, 0, "-44:1:5:1", 2, false);
  run(false, 1, 0, "1:99:5:1", 2, false);
  run(true, 1, 0, "1:1:13:99", 2, false);
  run(false, 1, 0, "sRGB", 0, false);
  run(true, 1, 0, "1:1:13:7", 2, true); // Caps retain BT.2020 primaries across this packed resample.
#endif
  gst_object_unref(plugin);
}
