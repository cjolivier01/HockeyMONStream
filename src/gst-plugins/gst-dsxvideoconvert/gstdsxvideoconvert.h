/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES.
 * All rights reserved. SPDX-License-Identifier: Apache-2.0
 */

#ifndef GST_DSX_VIDEO_CONVERT_H_
#define GST_DSX_VIDEO_CONVERT_H_

#include <gst/base/gstbasetransform.h>
#include <gst/gst.h>
#include <gst/video/video.h>

#include "dsxvideoconvert_backend.h"

G_BEGIN_DECLS

#define GST_TYPE_DSX_VIDEO_CONVERT (gst_dsx_video_convert_get_type())
G_DECLARE_FINAL_TYPE(GstDsxVideoConvert, gst_dsx_video_convert, GST, DSX_VIDEO_CONVERT, GstBaseTransform)
GST_PLUGIN_EXPORT GType gst_dsx_video_convert_get_type(void);

G_END_DECLS

struct _GstDsxVideoConvert {
  GstBaseTransform parent;

  GstVideoInfo input_info;
  GstVideoInfo output_info;
  GstCaps* input_caps;
  GstCaps* output_caps;
  gboolean input_nvmm;
  gboolean output_nvmm;
  guint batch_size;

  gboolean silent;
  guint gpu_id;
  guint output_buffers;
  gchar* source_crop_string;
  gchar* destination_crop_string;
  DsxCropRect source_crop;
  DsxCropRect destination_crop;
  gboolean block_linear_output;
  gboolean allow_odd_crop;
  guint nvbuf_memory_type;
  guint compute_hw;
  guint interpolation_method;
  guint copy_hw;
  gboolean contiguous_buffers;
  gboolean disable_passthrough;
  guint flip_method;

  DsxVideoConvertBackend* backend;
  GMutex lock;
};

#ifdef HSTREAM_USE_HIP
#include "hip/PassThroughCaps.h"
#include "hstream/src/libs/common/PackedFrameColor.h"
#define DSX_COLOR_META(meta) hm::is_packed_frame_color_meta(meta)
#define DSX_SINK_CAPS DSX_CAPS ";" DSX_BLUE_FIRST_CAPS ";" DSX_DECODE_CAPS
// The high-bit stitcher's panorama, blue in its low ten bits. It is an input
// alone, and becomes eight-bit RGBA.
#define DSX_BLUE_FIRST_CAPS                                                     \
  GST_VIDEO_CAPS_MAKE_WITH_FEATURES(GST_CAPS_FEATURE_MEMORY_NVMM, "BGR10A2_LE") \
  ", interlace-mode=(string)progressive"
#define DSX_DECODE_CAPS GST_VIDEO_CAPS_MAKE_WITH_FEATURES("memory:DMABuf", "DMA_DRM") \
    ", drm-format=(string){ NV12, P010 }, interlace-mode=(string)progressive, batch-size=(int)1, num-surfaces-per-frame=(int)1"
bool dsx_is_dma_caps(const GstCaps* caps);
GstCaps* dsx_hip_transform_caps(GstDsxVideoConvert* self, GstPadDirection direction, GstCaps* caps, GstCaps* filter,
                               void (*output_fields)(GstStructure*, const GstDsxVideoConvert*));
gboolean dsx_set_decode_caps(GstDsxVideoConvert* self, GstCaps* input, GstCaps* output);
bool dsx_hip_validate_caps(const GstDsxVideoConvert* self, const GstStructure* input, gchar** error_message);
const gchar* dsx_hip_pool_refusal(GstDsxVideoConvert* self, guint output_buffers);
#else
#define DSX_COLOR_META(meta) false
#define DSX_SINK_CAPS DSX_CAPS
#endif

#endif // GST_DSX_VIDEO_CONVERT_H_
