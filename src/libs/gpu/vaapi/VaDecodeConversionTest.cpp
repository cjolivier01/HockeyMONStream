#include "hstream/src/libs/gpu/Runtime.h"

#include "hstream/src/libs/gpu/vaapi/VaDecodeConversion.h"
#include "hstream/src/libs/gpu/vaapi/VaImportTestModes.h"
#include "hstream/src/libs/gpu/vaapi/VaOutputPool.h"

#include <gst/video/gstvideoaffinetransformationmeta.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <vector>

namespace {
using hm::gpu::VaDecodeConversion;
using hm::gpu::VaHipFrame;
constexpr int kWidth = 66, kHeight = 16;

void Check(bool pass, const std::string& message) {
  if (!pass)
    throw std::runtime_error(message);
}

void Hip(hipError_t error) {
  Check(error == hipSuccess, hipGetErrorString(error));
}

struct Stream {
  hipStream_t value{};
  Stream() {
    Hip(hipStreamCreateWithFlags(&value, hipStreamNonBlocking));
  }
  ~Stream() {
    (void)hipStreamDestroy(value);
  }
};

// At x=1, the blue chroma is a quarter of the way to the second pair
// for centered samples and halfway there for horizontally cosited samples.
template <typename Sample>
void Fill(GstBuffer* input, hipStream_t stream) {
  constexpr bool ten = sizeof(Sample) == 2;
  const auto code = [](int v) -> Sample { return ten ? v << 6 : v; };
  const int midpoint = ten ? 512 : 128;
  std::vector<Sample> y(kWidth * kHeight, code(ten ? 421 : 105));
  std::vector<Sample> uv(kWidth * kHeight / 2, code(midpoint));
  for (int row = 0; row < kHeight / 2; ++row) {
    uv[row * kWidth] = code(midpoint - (ten ? 80 : 20));
    uv[row * kWidth + 2] = code(midpoint + (ten ? 80 : 20));
  }
  auto frame = VaHipFrame::Import(input, stream, VaHipFrame::Access::kWrite);
  Check(frame.ok(), frame.status().ToString());
  for (int i = 0; i < 2; ++i) {
    const auto& plane = (*frame)->plane(i);
    Hip(hipMemcpy2DAsync(
        plane.data,
        plane.pitch,
        i ? uv.data() : y.data(),
        kWidth * sizeof(Sample),
        kWidth * sizeof(Sample),
        plane.height,
        hipMemcpyHostToDevice,
        stream));
  }
  Check((*frame)->Complete().ok(), "complete writes to the VA input");
}

void CheckCaps(GstCaps* caps) {
  for (const char* field : {"colorimetry", "chroma-site"}) {
    auto* changed = gst_caps_copy(caps);
    gst_structure_remove_field(gst_caps_get_structure(changed, 0), field);
    Check(!VaDecodeConversion::FromCaps(changed).ok(), std::string("reject inferred ") + field);
    gst_caps_unref(changed);
  }
  auto* changed = gst_caps_copy(caps);
  gst_caps_set_simple(changed, "hstream-display-transposed", G_TYPE_STRING, "true", nullptr);
  Check(!VaDecodeConversion::FromCaps(changed).ok(), "reject non-boolean display axes");
  gst_structure_remove_field(gst_caps_get_structure(changed, 0), "hstream-display-transposed");
  for (const char* color : {"2:3:99:99", "2:3:-44:4", "2:3:5:99", "99:3:5:4", "2:-44:5:4"}) {
    gst_caps_set_simple(changed, "colorimetry", G_TYPE_STRING, color, nullptr);
    Check(!VaDecodeConversion::FromCaps(changed).ok(), std::string("reject invalid colorimetry ") + color);
  }
  for (const char* color : {"bt2100-pq", "bt2100-hlg"}) {
    gst_caps_set_simple(changed, "colorimetry", G_TYPE_STRING, color, nullptr);
    const auto hdr = VaDecodeConversion::FromCaps(changed);
    const auto transfer =
        g_str_equal(color, "bt2100-pq") ? GST_VIDEO_TRANSFER_SMPTE2084 : GST_VIDEO_TRANSFER_ARIB_STD_B67;
    Check(
        hdr.ok() && hdr->rgb_colorimetry().transfer == transfer &&
            hdr->rgb_colorimetry().primaries == GST_VIDEO_COLOR_PRIMARIES_BT2020,
        "retain negotiated HDR color");
  }
  gst_caps_set_simple(changed, "chroma-site", G_TYPE_STRING, "dv", nullptr);
  Check(!VaDecodeConversion::FromCaps(changed).ok(), "reject alternating DV chroma");
  gst_caps_set_simple(
      changed, "chroma-site", G_TYPE_STRING, "mpeg2", "drm-format", G_TYPE_STRING, "NV12:0x0100000000000001", nullptr);
  Check(!VaDecodeConversion::FromCaps(changed).ok(), "reject nonlinear surface");
  gst_caps_unref(changed);
}

void CheckInvalidMatrices(
    GstBuffer* input,
    const VaDecodeConversion& conversion,
    NvBufSurface& output,
    hipStream_t stream) {
  const auto rejected = [&] {
    const auto status = conversion.Convert(input, output, stream);
    Check(absl::IsInvalidArgument(status) && !output.numFilled, "reject unsupported camera matrix");
  };
  auto* meta = gst_buffer_add_video_affine_transformation_meta(input);
  Check(meta != nullptr, "add test camera transform");
  meta->matrix[0] = .5f;
  rejected();
  meta->matrix[0] = 1.f;
  meta->matrix[12] = std::numeric_limits<float>::quiet_NaN();
  rejected();
  meta->matrix[12] = 1.f;
  rejected();
  meta->matrix[12] = 0.f;
  auto* duplicate = gst_buffer_add_video_affine_transformation_meta(input);
  Check(duplicate != nullptr, "add a second camera transform");
  rejected();
  Check(gst_buffer_remove_meta(input, &duplicate->meta), "remove duplicate camera transform");
  meta->matrix[0] = meta->matrix[5] = 0.f;
  meta->matrix[1] = meta->matrix[4] = -1.f;
  rejected(); // Valid transpose, while the caps announce ordinary display axes.
  Check(gst_buffer_remove_meta(input, &meta->meta), "remove test camera transform");
}

void Test(bool ten_in) {
  Stream stream;
  GstVideoInfo info{};
  Check(
      gst_video_info_set_format(&info, ten_in ? GST_VIDEO_FORMAT_P010_10LE : GST_VIDEO_FORMAT_NV12, kWidth, kHeight),
      "create video info");
  info.fps_n = 30;
  info.fps_d = 1;
  info.chroma_site = ten_in ? GST_VIDEO_CHROMA_SITE_MPEG2 : GST_VIDEO_CHROMA_SITE_JPEG;
  Check(gst_video_colorimetry_from_string(&info.colorimetry, ten_in ? "bt2020" : "bt601"), "colorimetry");
  if (ten_in)
    info.colorimetry.range = GST_VIDEO_COLOR_RANGE_0_255;
  auto pool = hm::gpu::VaOutputPool::Create(0, info, 1);
  Check(pool.ok(), pool.status().ToString());
  auto* caps = (*pool)->caps();
  CheckCaps(caps);
  auto conversion = VaDecodeConversion::FromCaps(caps);
  Check(conversion.ok(), conversion.status().ToString());
  const auto rgb = conversion->rgb_colorimetry();
  Check(
      rgb.matrix == GST_VIDEO_COLOR_MATRIX_RGB && rgb.range == GST_VIDEO_COLOR_RANGE_0_255 &&
          rgb.transfer == info.colorimetry.transfer && rgb.primaries == info.colorimetry.primaries,
      "packed caps must retain primaries and transfer");

  auto* other_caps = gst_caps_copy(caps);
  gst_caps_set_simple(other_caps, "drm-format", G_TYPE_STRING, ten_in ? "NV12" : "P010", nullptr);
  auto other_format = VaDecodeConversion::FromCaps(other_caps);
  gst_caps_unref(other_caps);
  Check(other_format.ok(), other_format.status().ToString());
  auto acquired = (*pool)->Acquire();
  Check(acquired.ok(), acquired.status().ToString());
  std::unique_ptr<GstBuffer, decltype(&gst_buffer_unref)> input(*acquired, gst_buffer_unref);
  if (ten_in)
    Fill<uint16_t>(input.get(), stream.value);
  else
    Fill<uint8_t>(input.get(), stream.value);

  for (const bool ten_out : {false, true}) {
    NvBufSurfaceCreateParams params{};
    params.width = kWidth;
    params.height = kHeight;
    params.layout = NVBUF_LAYOUT_PITCH;
    params.memType = NVBUF_MEM_CUDA_DEVICE;
    params.colorFormat = ten_out ? NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709 : NVBUF_COLOR_FORMAT_RGBA;
    NvBufSurface* allocated = nullptr;
    Check(!NvBufSurfaceCreate(&allocated, 1, &params), "allocate HIP surface");
    std::unique_ptr<NvBufSurface, decltype(&NvBufSurfaceDestroy)> out(allocated, NvBufSurfaceDestroy);
    const auto& entry = out->surfaceList[0];
    Check(entry.pitch > kWidth * 4, "exercise output row padding");
    Hip(hipMemsetAsync(entry.dataPtr, 0xa5, entry.dataSize, stream.value));
    const auto converted = conversion->Convert(input.get(), *out, stream.value);
    Check(converted.ok() && out->numFilled == 1, converted.ToString());
    Hip(hipStreamQuery(stream.value));

    const int max = ten_out ? 1023 : 255;
    const double luma = ten_in ? 421. / 1023 : (105. - 16) / 219;
    const double kb = ten_in ? .0593 : .114, kr = ten_in ? .2627 : .299;
    const double blue_chroma = ten_in ? 0 : -10. / 224;
    const double expected[] = {
        luma, luma - 2 * kb * (1 - kb) * blue_chroma / (1 - kb - kr), luma + 2 * (1 - kb) * blue_chroma};
    std::vector<uint8_t> data(entry.dataSize);
    Hip(hipMemcpy(data.data(), entry.dataPtr, entry.dataSize, hipMemcpyDeviceToHost));
    for (int row = 0; row < kHeight; ++row) {
      const uint8_t* start = data.data() + row * entry.pitch;
      uint32_t pixel;
      std::memcpy(&pixel, start + 4, 4);
      for (int channel = 0; channel < 3; ++channel) {
        const int code = ten_out ? (pixel >> (channel * 10)) & 1023 : start[4 + channel];
        Check(std::abs(code - std::lround(expected[channel] * max)) <= 1, "wrong converted RGB code");
      }
      Check(ten_out ? pixel >> 30 == 3 : start[7] == 255, "opaque alpha");
      Check(
          std::all_of(start + kWidth * 4, start + entry.pitch, [](uint8_t byte) { return byte == 0xa5; }),
          "row padding overwritten");
    }
    Check(
        !other_format->Convert(input.get(), *out, stream.value).ok() && !out->numFilled,
        "reject VA layout different from negotiated DRM format");
    CheckInvalidMatrices(input.get(), *conversion, *out, stream.value);
    --out->surfaceList[0].planeParams.pitch[0];
    Check(
        !conversion->Convert(input.get(), *out, stream.value).ok() && !out->numFilled,
        "reject mismatched destination pitch");
  }
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  try {
    return hm::gpu::va_import_testing::UnderEachMode([] {
      Test(false);
      Test(true);
      return 0;
    });
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
