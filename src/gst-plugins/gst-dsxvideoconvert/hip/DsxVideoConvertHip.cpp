#include "../gstdsxvideoconvert.h"

#include <algorithm>
#include <new>

#include "hstream/src/libs/common/GstVideoColorValidation.h"
#include "hstream/src/libs/common/PackedFrameColor.h"
#include "hstream/src/libs/dsbase/SdkEnumCode.h"

namespace {
bool fail(gchar** message, const char* detail) {
  *message = g_strdup(detail);
  return false;
}

// Only the descriptor is mapped. The pool and the mux retain the GPU planes
// for the lifetime of the corresponding buffer.
class Descriptor {
 public:
  Descriptor(GstBuffer* buffer, GstMapFlags flags) : buffer_(buffer) {
    if (gst_buffer_n_memory(buffer) == 1 && gst_buffer_get_size(buffer) == sizeof(NvBufSurface))
      mapped_ = gst_buffer_map(buffer_, &map_, flags);
  }
  Descriptor(const Descriptor&) = delete;
  Descriptor& operator=(const Descriptor&) = delete;
  ~Descriptor() {
    if (mapped_)
      gst_buffer_unmap(buffer_, &map_);
  }
  NvBufSurface* get() const {
    return mapped_ ? reinterpret_cast<NvBufSurface*>(map_.data) : nullptr;
  }

 private:
  GstBuffer* buffer_;
  GstMapInfo map_ = GST_MAP_INFO_INIT;
  bool mapped_ = false;
};

bool on_device(const NvBufSurface* surface, guint gpu_id) {
  return surface && surface->surfaceList && surface->gpuId == gpu_id &&
      hm::dsbase::SdkEnumCode(surface->memType) == NVBUF_MEM_CUDA_DEVICE;
}

bool matches(const NvBufSurfaceParams& entry, const GstVideoInfo& info) {
  const auto format = GST_VIDEO_INFO_FORMAT(&info) == GST_VIDEO_FORMAT_RGBA ? NVBUF_COLOR_FORMAT_RGBA
      : GST_VIDEO_INFO_FORMAT(&info) == GST_VIDEO_FORMAT_BGR10A2_LE         ? NVBUF_COLOR_FORMAT_BGRA_10_10_10_2_709
                                                                            : NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709;
  return entry.dataPtr && hm::dsbase::SdkEnumCode(entry.layout) == NVBUF_LAYOUT_PITCH &&
      hm::dsbase::SdkEnumCode(entry.colorFormat) == format && entry.width == static_cast<guint>(info.width) &&
      entry.height == static_cast<guint>(info.height) &&
      reinterpret_cast<uintptr_t>(entry.dataPtr) % alignof(uint32_t) == 0 && entry.pitch % sizeof(uint32_t) == 0 &&
      entry.pitch / sizeof(uint32_t) >= entry.width &&
      entry.dataSize >= static_cast<guint64>(entry.pitch) * (entry.height - 1) + entry.width * sizeof(uint32_t);
}

// What a conversion needs of its caps and of the element's settings, as the words that refuse it; null
// where it has them. `input` is the structure that names the packed picture's colorimetry.
//
// The stitcher's blue-first ten-bit panorama is the one picture that needs no colorimetry named. The
// stitcher's caps name none on this backend, because a batch's caps do not establish the cameras'
// transfer and primaries: each frame carries its colour, and the converter hands that on with the frame.
// The NVIDIA application's builder puts this converter behind the stitcher with the device and the
// memory type as its only settings, so there is nothing between the two that could name one. A
// colorimetry such caps do name is held to the rule like any other.
const gchar* conversion_refusal(const GstDsxVideoConvert* self, const GstStructure* input) {
  const gchar* format = gst_structure_get_string(input, "format");
  const bool panorama = format && g_str_equal(format, "BGR10A2_LE") && !gst_structure_has_field(input, "colorimetry");
  GstVideoColorimetry color{};
  const gchar* color_name = gst_structure_get_string(input, "colorimetry");
  if (!panorama &&
      (!color_name || !gst_video_colorimetry_from_string(&color, color_name) || !hm::valid_video_colorimetry(color) ||
       color.matrix != GST_VIDEO_COLOR_MATRIX_RGB || color.range != GST_VIDEO_COLOR_RANGE_0_255))
    return "HIP resampling requires explicit full-range RGB colorimetry";
  if (self->input_info.interlace_mode != GST_VIDEO_INTERLACE_MODE_PROGRESSIVE ||
      self->output_info.interlace_mode != GST_VIDEO_INTERLACE_MODE_PROGRESSIVE)
    return "HIP resampling requires progressive video";
  if (!self->output_buffers || self->block_linear_output ||
      (self->nvbuf_memory_type != NVBUF_MEM_DEFAULT && self->nvbuf_memory_type != NVBUF_MEM_CUDA_DEVICE))
    return "HIP resampling requires configured output-buffers and pitch-linear device memory";
  return nullptr;
}

} // namespace

// The element asks this only where it has something to do to the picture: caps that say one picture on
// both sides (PassThroughCaps.h), with no crop, no flip and pass-through not disabled, hand each buffer on
// as it is, and such a converter is asked for neither a named colorimetry nor a pool bound, because it
// reads no pixel and makes no pool.
bool dsx_hip_validate_caps(const GstDsxVideoConvert* self, const GstStructure* input, gchar** error_message) {
  const gchar* refusal = conversion_refusal(self, input);
  return !refusal || fail(error_message, refusal);
}

// Why the element may make no pool, as words; null where it may. Only a converter that makes pictures
// makes a pool, and it needs a bound for it. It also needs caps a conversion was validated for, and caps
// that were taken to pass through were not: the base class does not ask the element about unchanged caps
// again when a crop or a flip is set on a converter that passes through, so they are asked here. The
// decode mode's caps were validated when they were set, by their own rule.
const gchar* dsx_hip_pool_refusal(GstDsxVideoConvert* self, guint output_buffers) {
  if (!output_buffers)
    return "HIP output pool requires a configured output-buffers bound";
  g_mutex_lock(&self->lock);
  const gchar* refusal = self->input_caps && !dsx_is_dma_caps(self->input_caps)
      ? conversion_refusal(self, gst_caps_get_structure(self->input_caps, 0))
      : nullptr;
  g_mutex_unlock(&self->lock);
  return refusal;
}

DsxCropRect dsx_resolve_crop(const DsxCropRect& requested, const GstVideoInfo& info, bool allow_odd) {
  DsxCropRect rect{};
  rect.left = requested.enabled() ? std::min(requested.left, static_cast<guint>(info.width - 1)) : 0;
  rect.top = requested.enabled() ? std::min(requested.top, static_cast<guint>(info.height - 1)) : 0;
  rect.width = info.width - rect.left;
  rect.height = info.height - rect.top;
  if (requested.enabled()) {
    rect.width = std::min(rect.width, requested.width);
    rect.height = std::min(rect.height, requested.height);
  }
  if (!allow_odd) {
    rect.width &= ~1U;
    rect.height &= ~1U;
  }
  return rect;
}

DsxVideoConvertBackend::DsxVideoConvertBackend() = default;
DsxVideoConvertBackend::~DsxVideoConvertBackend() {
  stop();
}

bool DsxVideoConvertBackend::start(guint gpu_id, gchar** error_message) {
  if (started_ && gpu_id == gpu_id_)
    return true;
  stop();
  hipError_t error = hipSetDevice(gpu_id);
  if (error == hipSuccess)
    error = hipStreamCreateWithFlags(&stream_, hipStreamNonBlocking);
  if (error != hipSuccess)
    return fail(error_message, hipGetErrorString(error));
  gpu_id_ = gpu_id;
  started_ = true;
  return true;
}

void DsxVideoConvertBackend::stop() {
  if (started_) {
    (void)hipSetDevice(gpu_id_);
    (void)hipStreamDestroy(stream_);
  }
  stream_ = nullptr;
  started_ = false;
}

bool DsxVideoConvertBackend::configure(
    const GstVideoInfo& input,
    const GstVideoInfo& output,
    bool input_nvmm,
    bool output_nvmm,
    guint batch_size,
    const DsxBackendOptions& options,
    gchar** error_message) {
  decode_.reset();
  const auto packed = [](const GstVideoInfo& info) {
    return GST_VIDEO_INFO_FORMAT(&info) == GST_VIDEO_FORMAT_RGBA ||
        GST_VIDEO_INFO_FORMAT(&info) == GST_VIDEO_FORMAT_RGB10A2_LE;
  };
  // The stitcher's blue-first ten-bit panorama is an input alone, and its one
  // output is RGBA.
  const bool blue_first = GST_VIDEO_INFO_FORMAT(&input) == GST_VIDEO_FORMAT_BGR10A2_LE &&
      GST_VIDEO_INFO_FORMAT(&output) == GST_VIDEO_FORMAT_RGBA;
  if (!input_nvmm || !output_nvmm || (!packed(input) && !blue_first) || !packed(output))
    return fail(error_message, "HIP resampling requires packed RGBA or RGB10A2 device formats, or BGR10A2 into RGBA");
  if (options.flip_method > 7 || options.compute_hw > 1 || options.copy_hw > 1 || options.contiguous_buffers ||
      options.interpolation_method > NvBufSurfTransformInter_Default)
    return fail(error_message, "unsupported HIP resampling, flip, memory or compute options");
  if (options.interpolation_method == NvBufSurfTransformInter_Algo4)
    g_message("HIP dsxvideoconvert uses the default nearest filter for Algo4 (Nicest)");
  if (!start(options.gpu_id, error_message))
    return false;
  source_rects_.reset(new (std::nothrow) NvBufSurfTransformRect[batch_size]);
  destination_rects_.reset(new (std::nothrow) NvBufSurfTransformRect[batch_size]);
  if (!batch_size || !source_rects_ || !destination_rects_)
    return fail(error_message, "cannot allocate crop descriptors for the negotiated batch");
  options_ = options;
  input_info_ = input;
  output_info_ = output;
  batch_size_ = batch_size;
  return true;
}

void DsxVideoConvertBackend::configure_decode(const hm::gpu::VaDecodeConversion& decode) {
  decode_ = decode;
}

bool DsxVideoConvertBackend::transform(
    GstBuffer* input,
    GstBuffer* output,
    const DsxCropRect& source_crop,
    const DsxCropRect& destination_crop,
    gchar** error_message) {
  Descriptor output_map(output, GST_MAP_READWRITE);
  auto* out = output_map.get();
  if (decode_) {
    if (!out || source_crop.enabled() || destination_crop.enabled() || hipSetDevice(gpu_id_) != hipSuccess)
      return fail(error_message, "invalid VA decode crop, output or device");
    const auto status = decode_->Convert(input, *out, stream_);
    if (!status.ok())
      return fail(error_message, status.ToString().c_str());
    if (!hm::set_packed_frame_color(output, decode_->rgb_colorimetry()))
      return fail(error_message, "cannot attach negotiated colorimetry to the decoded frame");
    return true;
  }
  Descriptor input_map(input, GST_MAP_READ);
  auto* in = input_map.get();
  if (!on_device(in, gpu_id_) || !on_device(out, gpu_id_) || !in->numFilled || in->numFilled > in->batchSize ||
      in->numFilled > batch_size_ || in->numFilled > out->batchSize)
    return fail(error_message, "invalid HIP surface descriptor or filled count");
  const auto from = dsx_resolve_crop(source_crop, input_info_, options_.allow_odd_crop);
  const auto to = dsx_resolve_crop(destination_crop, output_info_, options_.allow_odd_crop);
  if (!from.width || !from.height || !to.width || !to.height)
    return fail(error_message, "crop rectangle resolves to zero area");
  for (guint i = 0; i < in->numFilled; ++i) {
    if (!matches(in->surfaceList[i], input_info_) || !matches(out->surfaceList[i], output_info_))
      return fail(error_message, "surface geometry or format differs from negotiated caps");
    source_rects_[i] = {from.top, from.left, from.width, from.height, {}};
    destination_rects_[i] = {to.top, to.left, to.width, to.height, {}};
  }

  if (hipSetDevice(gpu_id_) != hipSuccess)
    return fail(error_message, "cannot select the configured HIP device");
  NvBufSurfTransformConfigParams session{};
  session.compute_mode = NvBufSurfTransformCompute_GPU;
  session.gpu_id = gpu_id_;
  session.cuda_stream = stream_;
  if (NvBufSurfTransformSetSessionParams(&session) != NvBufSurfTransformError_Success)
    return fail(error_message, "cannot configure the HIP transform stream");
  if (to.width != static_cast<guint>(output_info_.width) || to.height != static_cast<guint>(output_info_.height)) {
    for (guint i = 0; i < in->numFilled; ++i) {
      const auto& entry = out->surfaceList[i];
      const auto error =
          hipMemset2DAsync(entry.dataPtr, entry.pitch, 0, entry.width * sizeof(uint32_t), entry.height, stream_);
      if (error != hipSuccess) {
        (void)hipStreamSynchronize(stream_);
        return fail(error_message, hipGetErrorString(error));
      }
    }
  }
  NvBufSurfTransformParams params{};
  params.transform_flag = NVBUFSURF_TRANSFORM_FILTER | NVBUFSURF_TRANSFORM_CROP_SRC | NVBUFSURF_TRANSFORM_CROP_DST;
  if (options_.flip_method) {
    constexpr NvBufSurfTransform_Flip flips[] = {
        NvBufSurfTransform_None, NvBufSurfTransform_Rotate90, NvBufSurfTransform_Rotate180, NvBufSurfTransform_Rotate270,
        NvBufSurfTransform_FlipX, NvBufSurfTransform_InvTranspose, NvBufSurfTransform_FlipY, NvBufSurfTransform_Transpose};
    params.transform_flag |= NVBUFSURF_TRANSFORM_FLIP;
    params.transform_flip = flips[options_.flip_method];
  }
  params.transform_filter = static_cast<NvBufSurfTransform_Inter>(options_.interpolation_method);
  params.src_rect = source_rects_.get();
  params.dst_rect = destination_rects_.get();
  const auto result = NvBufSurfTransform(in, out, &params);
  if (result != NvBufSurfTransformError_Success) {
    (void)hipStreamSynchronize(stream_);
    *error_message = g_strdup_printf("HIP surface transform failed (%d)", static_cast<int>(result));
    return false;
  }
  out->numFilled = in->numFilled;
  return true;
}
