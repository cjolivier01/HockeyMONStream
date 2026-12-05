// NvBufSurfTransform and its session parameters on HIP.
//
// NVIDIA publishes their declarations in nvbufsurftransform.h and not the
// library. This is the part first-party code uses: one four-byte-per-pixel
// surface scaled into another, with optional RGBA8 ↔ RGB10A2 repacking or
// blue-first ten-bit into RGBA8, source and destination rectangles and
// orthogonal orientations, using nearest, bilinear, area, cubic or Lanczos
// sampling. Anything else returns Unsupported, so a caller that needs more
// fails loudly instead of getting something else.
//
// The work has completed when NvBufSurfTransform returns. Session parameters
// belong to the calling thread; NvBufSurfTransformGetSessionParams is here so
// that the behaviour suite can show that on both backends, and no product
// code calls it.

#include <type_traits>

#include "hstream/src/libs/dsbase/SdkEnumCode.h"

#include "hstream/src/libs/dsbase/SurfaceTransform.h"
#include "hstream/src/libs/gpu/Runtime.h"
#include "nvbufsurface.h"
#include "nvbufsurftransform.h"

namespace {
// The SDK keeps session parameters per calling thread.
thread_local NvBufSurfTransformConfigParams session{NvBufSurfTransformCompute_Default, 0, nullptr, {}};

using hm::dsbase::SdkEnumCode;
using ColorCode = std::underlying_type_t<NvBufSurfaceColorFormat>;

enum class Depth { kNone, kEight, kTen };

Depth DepthOf(ColorCode format) {
  switch (format) {
    case NVBUF_COLOR_FORMAT_RGBA:
    case NVBUF_COLOR_FORMAT_BGRA:
    case NVBUF_COLOR_FORMAT_ARGB:
    case NVBUF_COLOR_FORMAT_ABGR:
    case NVBUF_COLOR_FORMAT_RGBx:
    case NVBUF_COLOR_FORMAT_BGRx:
    case NVBUF_COLOR_FORMAT_xRGB:
    case NVBUF_COLOR_FORMAT_xBGR:
      return Depth::kEight;
    case NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709:
    case NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_2020:
    case NVBUF_COLOR_FORMAT_BGRA_10_10_10_2_709:
    case NVBUF_COLOR_FORMAT_BGRA_10_10_10_2_2020:
      return Depth::kTen;
    default:
      return Depth::kNone;
  }
}

bool PackedRgba10(ColorCode format) {
  return format == NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709 || format == NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_2020;
}

bool ChangesRgbaDepth(ColorCode input, ColorCode output) {
  return (input == NVBUF_COLOR_FORMAT_RGBA && PackedRgba10(output)) ||
      (PackedRgba10(input) && output == NVBUF_COLOR_FORMAT_RGBA);
}

// The high-bit stitcher's panorama, blue in the low ten bits, on its way to
// the eight-bit RGBA the Program path works in.
bool BlueFirstToRgba(ColorCode input, ColorCode output) {
  return (input == NVBUF_COLOR_FORMAT_BGRA_10_10_10_2_709 || input == NVBUF_COLOR_FORMAT_BGRA_10_10_10_2_2020) &&
      output == NVBUF_COLOR_FORMAT_RGBA;
}

bool Inside(const hm::dsbase::TransformRect& rect, const NvBufSurfaceParams& surface) {
  return rect.width > 0 && rect.height > 0 && rect.left <= surface.width && rect.top <= surface.height &&
      rect.width <= surface.width - rect.left && rect.height <= surface.height - rect.top;
}
// The descriptor can borrow storage from another allocator. The packed
// kernels read and write aligned words and need the final visible row to fit.
bool PackedRowsFit(const NvBufSurfaceParams& surface) {
  if (!surface.dataPtr || reinterpret_cast<uintptr_t>(surface.dataPtr) % alignof(uint32_t) ||
      surface.pitch % sizeof(uint32_t) || !surface.width || !surface.height ||
      surface.width > surface.pitch / sizeof(uint32_t))
    return false;
  const uint64_t last_row = static_cast<uint64_t>(surface.height - 1) * surface.pitch;
  return last_row + static_cast<uint64_t>(surface.width) * sizeof(uint32_t) <= surface.dataSize;
}
// A rotated output may overwrite a source pixel another thread (or a later
// batch entry) has yet to read. Compare the storage described by each entry.
// Subtraction also handles an address near the end of uintptr_t without wrap.
bool Overlaps(const NvBufSurfaceParams& a, const NvBufSurfaceParams& b) {
  const auto first = reinterpret_cast<uintptr_t>(a.dataPtr);
  const auto second = reinterpret_cast<uintptr_t>(b.dataPtr);
  return a.dataSize && b.dataSize && (first <= second ? second - first < a.dataSize : first - second < b.dataSize);
}
} // namespace

extern "C" NvBufSurfTransform_Error NvBufSurfTransformSetSessionParams(NvBufSurfTransformConfigParams* config_params) {
  if (!config_params)
    return NvBufSurfTransformError_Invalid_Params;
  if (SdkEnumCode(config_params->compute_mode) != NvBufSurfTransformCompute_Default &&
      SdkEnumCode(config_params->compute_mode) != NvBufSurfTransformCompute_GPU)
    return NvBufSurfTransformError_Unsupported;
  // The SDK refuses a GPU that does not exist here, and so does this.
  int devices = 0;
  if (config_params->gpu_id < 0 || cudaGetDeviceCount(&devices) != cudaSuccess || config_params->gpu_id >= devices)
    return NvBufSurfTransformError_Invalid_Params;
  session = *config_params;
  return NvBufSurfTransformError_Success;
}

extern "C" NvBufSurfTransform_Error NvBufSurfTransformGetSessionParams(NvBufSurfTransformConfigParams* config_params) {
  if (!config_params)
    return NvBufSurfTransformError_Invalid_Params;
  *config_params = session;
  return NvBufSurfTransformError_Success;
}

extern "C" NvBufSurfTransform_Error NvBufSurfTransform(
    NvBufSurface* src, NvBufSurface* dst, NvBufSurfTransformParams* transform_params) {
  if (!src || !dst || !transform_params || !src->surfaceList || !dst->surfaceList)
    return NvBufSurfTransformError_Invalid_Params;
  if (src->numFilled > src->batchSize || src->numFilled > dst->batchSize)
    return NvBufSurfTransformError_Invalid_Params;
  // The work runs on the session's GPU, so both surfaces must be on it.
  if (session.gpu_id < 0 || src->gpuId != static_cast<uint32_t>(session.gpu_id) ||
      dst->gpuId != static_cast<uint32_t>(session.gpu_id))
    return NvBufSurfTransformError_Invalid_Params;
  const uint32_t flags = transform_params->transform_flag;
  // A flag this does not implement is refused, not ignored: a caller that
  // asked for normalisation must not get plain resampling and a success. An
  // odd crop needs no permission here, since nothing is subsampled.
  constexpr uint32_t kImplemented = NVBUFSURF_TRANSFORM_CROP_SRC | NVBUFSURF_TRANSFORM_CROP_DST |
      NVBUFSURF_TRANSFORM_FILTER | NVBUFSURF_TRANSFORM_FLIP | NVBUFSURF_TRANSFORM_ALLOW_ODD_CROP;
  if (flags & ~kImplemented)
    return NvBufSurfTransformError_Unsupported;
  hm::dsbase::TransformOrientation orientation{};
  if (flags & NVBUFSURF_TRANSFORM_FLIP) {
    // External C callers can supply any bit pattern in this enum field.
    switch (SdkEnumCode(transform_params->transform_flip)) {
      case NvBufSurfTransform_None:
        break;
      case NvBufSurfTransform_Rotate90:
        orientation = {true, true, false};
        break;
      case NvBufSurfTransform_Rotate180:
        orientation = {false, true, true};
        break;
      case NvBufSurfTransform_Rotate270:
        orientation = {true, false, true};
        break;
      case NvBufSurfTransform_FlipX:
        orientation.reverse_x = true;
        break;
      case NvBufSurfTransform_FlipY:
        orientation.reverse_y = true;
        break;
      case NvBufSurfTransform_Transpose:
        orientation.transpose = true;
        break;
      case NvBufSurfTransform_InvTranspose:
        orientation = {true, true, true};
        break;
      default:
        return NvBufSurfTransformError_Unsupported;
    }
  }
  bool needs_disjoint_storage = orientation.transpose || orientation.reverse_x || orientation.reverse_y;
  for (uint32_t i = 0; !needs_disjoint_storage && i < src->numFilled; ++i)
    needs_disjoint_storage =
        SdkEnumCode(src->surfaceList[i].colorFormat) != SdkEnumCode(dst->surfaceList[i].colorFormat);
  if (needs_disjoint_storage) {
    for (uint32_t out = 0; out < src->numFilled; ++out) {
      for (uint32_t in = 0; in < src->numFilled; ++in) {
        if (Overlaps(src->surfaceList[in], dst->surfaceList[out]))
          return NvBufSurfTransformError_Invalid_Params;
      }
    }
  }
  hm::dsbase::TransformFilter filter = hm::dsbase::TransformFilter::kNearest;
  if (flags & NVBUFSURF_TRANSFORM_FILTER) {
    switch (SdkEnumCode(transform_params->transform_filter)) {
      case NvBufSurfTransformInter_Nearest:
      // On a GPU the SDK's default is nearest.
      case NvBufSurfTransformInter_Default:
      case NvBufSurfTransformInter_Algo4:
        break;
      case NvBufSurfTransformInter_Bilinear:
        filter = hm::dsbase::TransformFilter::kBilinear;
        break;
      case NvBufSurfTransformInter_Algo1:
        filter = hm::dsbase::TransformFilter::kCubic;
        break;
      case NvBufSurfTransformInter_Algo3:
        filter = hm::dsbase::TransformFilter::kLanczos;
        break;
      case NvBufSurfTransformInter_Algo2:
        filter = hm::dsbase::TransformFilter::kArea;
        break;
      default:
        return NvBufSurfTransformError_Unsupported;
    }
  }
  if (((flags & NVBUFSURF_TRANSFORM_CROP_SRC) && !transform_params->src_rect) ||
      ((flags & NVBUFSURF_TRANSFORM_CROP_DST) && !transform_params->dst_rect))
    return NvBufSurfTransformError_Invalid_Params;

  int previous = 0;
  const bool restore = cudaGetDevice(&previous) == cudaSuccess;
  if (cudaSetDevice(session.gpu_id) != cudaSuccess)
    return NvBufSurfTransformError_Execution_Error;
  NvBufSurfTransform_Error result = NvBufSurfTransformError_Success;
  for (uint32_t index = 0; index < src->numFilled && result == NvBufSurfTransformError_Success; ++index) {
    const NvBufSurfaceParams& in = src->surfaceList[index];
    const NvBufSurfaceParams& out = dst->surfaceList[index];
    const ColorCode input_format = SdkEnumCode(in.colorFormat), output_format = SdkEnumCode(out.colorFormat);
    const Depth depth = DepthOf(input_format);
    const bool blue_first = BlueFirstToRgba(input_format, output_format);
    if (depth == Depth::kNone ||
        (input_format != output_format && !ChangesRgbaDepth(input_format, output_format) && !blue_first)) {
      result = NvBufSurfTransformError_Unsupported;
      break;
    }
    hm::dsbase::TransformRect from{0, 0, in.width, in.height};
    hm::dsbase::TransformRect to{0, 0, out.width, out.height};
    if (flags & NVBUFSURF_TRANSFORM_CROP_SRC) {
      const NvBufSurfTransformRect& rect = transform_params->src_rect[index];
      from = {rect.left, rect.top, rect.width, rect.height};
    }
    if (flags & NVBUFSURF_TRANSFORM_CROP_DST) {
      const NvBufSurfTransformRect& rect = transform_params->dst_rect[index];
      to = {rect.left, rect.top, rect.width, rect.height};
    }
    if (!Inside(from, in) || !Inside(to, out)) {
      result = NvBufSurfTransformError_ROI_Error;
      break;
    }
    if (!PackedRowsFit(in) || !PackedRowsFit(out)) {
      result = NvBufSurfTransformError_Invalid_Params;
      break;
    }
    if (hm::dsbase::ResamplePacked4(
            {in.dataPtr, in.pitch, in.width, in.height},
            from,
            {out.dataPtr, out.pitch, out.width, out.height},
            to,
            filter,
            orientation,
            depth == Depth::kTen,
            DepthOf(output_format) == Depth::kTen,
            blue_first,
            session.cuda_stream) != cudaSuccess)
      result = NvBufSurfTransformError_Execution_Error;
  }
  // Complete before returning, whatever was queued, so that no caller holds a
  // surface with work still running on it.
  if (cudaStreamSynchronize(session.cuda_stream) != cudaSuccess && result == NvBufSurfTransformError_Success)
    result = NvBufSurfTransformError_Execution_Error;
  if (restore)
    (void)cudaSetDevice(previous);
  return result;
}
