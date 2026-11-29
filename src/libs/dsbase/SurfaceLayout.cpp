#include "hstream/src/libs/dsbase/SurfaceLayout.h"

namespace hm::dsbase {
namespace {
// DeepStream 9.2 pads the rows of a surface's first plane to this many bytes
// on x86, and derives the chroma planes' pitch from the result.
constexpr uint32_t kRowAlignment = 512;

uint64_t Row(uint64_t bytes) {
  return (bytes + kRowAlignment - 1) / kRowAlignment * kRowAlignment;
}

enum class Family { kNone, kPacked4, kPacked3, kGray, kSemiPlanar8, kSemiPlanar16, kPlanar8 };

Family FamilyOf(NvBufSurfaceColorFormat format) {
  switch (format) {
    case NVBUF_COLOR_FORMAT_RGBA:
    case NVBUF_COLOR_FORMAT_BGRA:
    case NVBUF_COLOR_FORMAT_ARGB:
    case NVBUF_COLOR_FORMAT_ABGR:
    case NVBUF_COLOR_FORMAT_RGBx:
    case NVBUF_COLOR_FORMAT_BGRx:
    case NVBUF_COLOR_FORMAT_xRGB:
    case NVBUF_COLOR_FORMAT_xBGR:
    case NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709:
    case NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_2020:
    case NVBUF_COLOR_FORMAT_BGRA_10_10_10_2_709:
    case NVBUF_COLOR_FORMAT_BGRA_10_10_10_2_2020:
      return Family::kPacked4;
    case NVBUF_COLOR_FORMAT_RGB:
    case NVBUF_COLOR_FORMAT_BGR:
      return Family::kPacked3;
    case NVBUF_COLOR_FORMAT_GRAY8:
    case NVBUF_COLOR_FORMAT_GRAY8_ER:
      return Family::kGray;
    case NVBUF_COLOR_FORMAT_NV12:
    case NVBUF_COLOR_FORMAT_NV12_ER:
    case NVBUF_COLOR_FORMAT_NV12_709:
    case NVBUF_COLOR_FORMAT_NV12_709_ER:
    case NVBUF_COLOR_FORMAT_NV12_2020:
      return Family::kSemiPlanar8;
    case NVBUF_COLOR_FORMAT_NV12_10LE:
    case NVBUF_COLOR_FORMAT_NV12_10LE_ER:
    case NVBUF_COLOR_FORMAT_NV12_10LE_709:
    case NVBUF_COLOR_FORMAT_NV12_10LE_709_ER:
    case NVBUF_COLOR_FORMAT_NV12_10LE_2020:
      return Family::kSemiPlanar16;
    case NVBUF_COLOR_FORMAT_YUV420:
    case NVBUF_COLOR_FORMAT_YUV420_ER:
    case NVBUF_COLOR_FORMAT_YUV420_709:
    case NVBUF_COLOR_FORMAT_YUV420_709_ER:
    case NVBUF_COLOR_FORMAT_YUV420_2020:
      return Family::kPlanar8;
    default:
      return Family::kNone;
  }
}
} // namespace

bool LayoutOf(NvBufSurfaceColorFormat format, uint32_t width, uint32_t height, SurfaceLayout* layout) {
  if (!layout || width == 0 || height == 0)
    return false;
  *layout = {};
  uint64_t total = 0;
  // The descriptor's pitch, offsets and sizes are 32-bit. Everything is
  // worked out in 64 bits and checked before it is narrowed: a padded row
  // that wrapped would describe a billion pixels in a few hundred bytes.
  bool fits = true;
  // `pitch` zero: the first plane, whose rows are padded. Otherwise the pitch
  // a chroma plane takes from the first one.
  const auto add = [&](uint32_t plane_width, uint32_t plane_height, uint32_t bytes_per_pixel, uint64_t pitch = 0) {
    uint64_t row = pitch ? pitch : Row(static_cast<uint64_t>(plane_width) * bytes_per_pixel);
    if (row > UINT32_MAX) {
      fits = false;
      row = 0;
    }
    const uint64_t bytes = row * plane_height;
    fits = fits && bytes <= UINT32_MAX && total + bytes <= UINT32_MAX;
    PlaneLayout& plane = layout->plane[layout->planes++];
    plane.width = plane_width;
    plane.height = plane_height;
    plane.bytes_per_pixel = bytes_per_pixel;
    plane.pitch = static_cast<uint32_t>(row);
    plane.offset = static_cast<uint32_t>(total);
    plane.size = static_cast<uint32_t>(bytes);
    total += bytes;
  };
  const uint32_t half_width = (width + 1) / 2;
  const uint32_t half_height = (height + 1) / 2;
  switch (FamilyOf(format)) {
    case Family::kPacked4:
      add(width, height, 4);
      break;
    case Family::kPacked3:
      add(width, height, 3);
      break;
    case Family::kGray:
      add(width, height, 1);
      break;
    // Interleaved chroma has as many bytes in a row as luma has.
    case Family::kSemiPlanar8:
      add(width, height, 1);
      add(half_width, half_height, 2, layout->plane[0].pitch);
      break;
    case Family::kSemiPlanar16:
      add(width, height, 2);
      add(half_width, half_height, 4, layout->plane[0].pitch);
      break;
    // Each chroma plane has half of luma's.
    case Family::kPlanar8:
      add(width, height, 1);
      add(half_width, half_height, 1, layout->plane[0].pitch / 2);
      add(half_width, half_height, 1, layout->plane[0].pitch / 2);
      break;
    case Family::kNone:
      return false;
  }
  if (!fits)
    return false;
  layout->size = static_cast<uint32_t>(total);
  return true;
}

bool FormatOfCaps(const GstVideoInfo& info, NvBufSurfaceColorFormat* format) {
  if (!format)
    return false;
  const bool bt709 = info.colorimetry.matrix == GST_VIDEO_COLOR_MATRIX_BT709;
  const bool bt2020 = info.colorimetry.matrix == GST_VIDEO_COLOR_MATRIX_BT2020;
  const bool full = info.colorimetry.range == GST_VIDEO_COLOR_RANGE_0_255;
  switch (GST_VIDEO_INFO_FORMAT(&info)) {
    case GST_VIDEO_FORMAT_RGBA:
      *format = NVBUF_COLOR_FORMAT_RGBA;
      return true;
    case GST_VIDEO_FORMAT_BGRA:
      *format = NVBUF_COLOR_FORMAT_BGRA;
      return true;
    case GST_VIDEO_FORMAT_RGBx:
      *format = NVBUF_COLOR_FORMAT_RGBx;
      return true;
    case GST_VIDEO_FORMAT_BGRx:
      *format = NVBUF_COLOR_FORMAT_BGRx;
      return true;
    case GST_VIDEO_FORMAT_RGB:
      *format = NVBUF_COLOR_FORMAT_RGB;
      return true;
    case GST_VIDEO_FORMAT_BGR:
      *format = NVBUF_COLOR_FORMAT_BGR;
      return true;
    case GST_VIDEO_FORMAT_GRAY8:
      *format = NVBUF_COLOR_FORMAT_GRAY8_ER;
      return true;
    // The SDK's pool gives packed 10-bit RGB the 709 name whatever the caps'
    // colorimetry says.
    case GST_VIDEO_FORMAT_RGB10A2_LE:
      *format = NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709;
      return true;
    case GST_VIDEO_FORMAT_BGR10A2_LE:
      *format = NVBUF_COLOR_FORMAT_BGRA_10_10_10_2_709;
      return true;
    // 8-bit YUV tells 709 from everything else, and full range from limited.
    case GST_VIDEO_FORMAT_NV12:
      *format = bt709 ? (full ? NVBUF_COLOR_FORMAT_NV12_709_ER : NVBUF_COLOR_FORMAT_NV12_709)
                      : (full ? NVBUF_COLOR_FORMAT_NV12_ER : NVBUF_COLOR_FORMAT_NV12);
      return true;
    case GST_VIDEO_FORMAT_I420:
      *format = bt709 ? (full ? NVBUF_COLOR_FORMAT_YUV420_709_ER : NVBUF_COLOR_FORMAT_YUV420_709)
                      : (full ? NVBUF_COLOR_FORMAT_YUV420_ER : NVBUF_COLOR_FORMAT_YUV420);
      return true;
    // 10-bit YUV tells 709 and 2020 apart and ignores range.
    case GST_VIDEO_FORMAT_P010_10LE:
      *format = bt709 ? NVBUF_COLOR_FORMAT_NV12_10LE_709
                      : bt2020 ? NVBUF_COLOR_FORMAT_NV12_10LE_2020 : NVBUF_COLOR_FORMAT_NV12_10LE;
      return true;
    default:
      return false;
  }
}

} // namespace hm::dsbase
