#include "hstream/src/gst-plugins/gst-videoprep/algorithm-base/preputils.h"
#include "hstream/src/libs/gpu/Runtime.h"

#include <array>
#include <cstring>
#include <limits>

#ifndef HSTREAM_USE_HIP
#include <nppcore.h>
#endif

namespace {
void CheckFrameAlignment() {
  auto* batch = nvds_create_batch_meta(3);
  g_assert_nonnull(batch);
  for (unsigned i = 0; i < 3; ++i) {
    auto* frame = nvds_acquire_frame_meta_from_pool(batch);
    nvds_add_frame_meta_to_batch(batch, frame);
    auto* object = nvds_acquire_obj_meta_from_pool(batch);
    object->class_id = i == 1 ? 3 : 10 + i;
    object->rect_params = {};
    object->rect_params.left = 7 + i;
    object->rect_params.top = 3;
    object->rect_params.width = 20;
    object->rect_params.height = 9;
    nvds_add_obj_meta_to_frame(frame, object, nullptr);
  }
  const auto boxes = hm::get_object_boxes_by_frame(batch, 10, 12);
  g_assert_cmpuint(boxes.size(), ==, 3);
  g_assert_true(boxes[0].has_value());
  g_assert_false(boxes[1].has_value());
  g_assert_true(boxes[2].has_value());
  g_assert_cmpfloat(boxes[0]->left, ==, 7);
  g_assert_cmpfloat(boxes[2]->right, ==, 29);
  g_assert_cmpfloat(boxes[2]->bottom, ==, 12);
  nvds_destroy_batch_meta(batch);
}

void CheckCropResize() {
  constexpr unsigned pitch = 12 * 4, height = 6;
  std::array<uint8_t, pitch * height> input{}, output;
  for (unsigned y = 0; y < height; ++y)
    for (unsigned x = 0; x < 8; ++x)
      for (unsigned c = 0; c < 4; ++c)
        input[y * pitch + x * 4 + c] = 4 * x + 8 * y + c;
  NvBufSurfaceParams src{};
  src.colorFormat = NVBUF_COLOR_FORMAT_RGBA;
  src.layout = NVBUF_LAYOUT_PITCH;
  src.width = 8;
  src.height = height;
  src.pitch = pitch;
  src.dataSize = input.size();
  auto dst = src;
  dst.width = 10;
  int device = -1;
  cudaStream_t stream = nullptr;
  g_assert_cmpint(cudaGetDevice(&device), ==, cudaSuccess);
  g_assert_cmpint(cudaStreamCreate(&stream), ==, cudaSuccess);
  g_assert_cmpint(hm::gpu::AllocateDeviceReady(&src.dataPtr, input.size()), ==, cudaSuccess);
  g_assert_cmpint(hm::gpu::AllocateDeviceReady(&dst.dataPtr, output.size()), ==, cudaSuccess);
  g_assert_cmpint(cudaMemcpy(src.dataPtr, input.data(), input.size(), cudaMemcpyHostToDevice), ==, cudaSuccess);
  g_assert_cmpint(cudaMemset(dst.dataPtr, 0xfe, output.size()), ==, cudaSuccess);
  const auto context = hm::MakeCropResizeContext(stream, device);
  const hm::BBox source(2, 0, 6, 4), destination(3, 1, 5, 3);
  g_assert_true(hm::cropAndResizeNvBufSurface(&src, source, &dst, destination, context).ok());
  g_assert_cmpint(cudaStreamSynchronize(stream), ==, cudaSuccess);
  g_assert_cmpint(cudaMemcpy(output.data(), dst.dataPtr, output.size(), cudaMemcpyDeviceToHost), ==, cudaSuccess);
  // NPP 13.1 takes sample (2, 0) at the start of this 2:1
  // reduction. NPP 13.2 and the HIP kernel take (2.5, 0.5).
#ifdef HSTREAM_USE_HIP
  const unsigned first = 14;
#else
  const auto* version = nppGetLibVersion();
  const unsigned first = version->major > 13 || (version->major == 13 && version->minor >= 2) ? 14 : 8;
#endif
  for (unsigned y = 0; y < height; ++y)
    for (unsigned x = 0; x < pitch / 4; ++x)
      for (unsigned c = 0; c < 4; ++c) {
        const uint8_t expected = x >= 3 && x < 5 && y >= 1 && y < 3 ? first + 8 * (x - 3) + 16 * (y - 1) + c : 0xfe;
        g_assert_cmpuint(output[y * pitch + x * 4 + c], ==, expected);
      }
#ifdef HSTREAM_USE_HIP
  auto invalid_box = source;
  invalid_box.right = std::numeric_limits<float>::infinity();
  g_assert_false(hm::cropAndResizeNvBufSurface(&src, invalid_box, &dst, destination, context).ok());
  auto overlap = src;
  overlap.dataPtr = static_cast<uint8_t*>(src.dataPtr) + 4;
  overlap.dataSize -= 4;
  g_assert_false(hm::cropAndResizeNvBufSurface(&src, source, &overlap, destination, context).ok());
  dst.dataSize = 4;
  g_assert_false(hm::cropAndResizeNvBufSurface(&src, source, &dst, destination, context).ok());
  dst.dataSize = output.size();
  std::memset(&src.colorFormat, 0xff, sizeof(src.colorFormat));
  g_assert_false(hm::cropAndResizeNvBufSurface(&src, source, &dst, destination, context).ok());
#endif
  g_assert_cmpint(hm::gpu::FreeDeviceReady(dst.dataPtr), ==, cudaSuccess);
  g_assert_cmpint(hm::gpu::FreeDeviceReady(src.dataPtr), ==, cudaSuccess);
  g_assert_cmpint(cudaStreamDestroy(stream), ==, cudaSuccess);
}
} // namespace

int main() {
  CheckFrameAlignment();
  CheckCropResize();
}
