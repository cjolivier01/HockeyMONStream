#include "hstream/src/apps/apps-common/deepstream_sinks.h"
#include "hstream/src/libs/program/SinkSchema.h"

namespace hm::sink_schema {
static_assert(kFake == NV_DS_SINK_FAKE);
#ifdef IS_TEGRA
static_assert(kRender == NV_DS_SINK_RENDER_3D);
#else
static_assert(kRender == NV_DS_SINK_RENDER_EGL);
#endif
static_assert(kEncodeFile == NV_DS_SINK_ENCODE_FILE);
static_assert(kUdp == NV_DS_SINK_UDPSINK);
static_assert(kRenderDrm == NV_DS_SINK_RENDER_DRM);
static_assert(kMessageBroker == NV_DS_SINK_MSG_CONV_BROKER);
static_assert(kWebRtc == NV_DS_SINK_WEBRTC);
static_assert(kEncodeStitchedFile == NV_DS_SINK_ENCODE_STITCHED_FILE);
static_assert(kEncodeProgram4KFile == NV_DS_SINK_ENCODE_PROGRAM_4K_FILE);
static_assert(kEncodeProgramMobileFile == NV_DS_SINK_ENCODE_PROGRAM_MOBILE_FILE);

static_assert(kContainerMp4 == NV_DS_CONTAINER_MP4);
static_assert(kContainerMkv == NV_DS_CONTAINER_MKV);

static_assert(kCodecH264 == NV_DS_ENCODER_H264);
static_assert(kCodecH265 == NV_DS_ENCODER_H265);
static_assert(kCodecMpeg4 == NV_DS_ENCODER_MPEG4);

static_assert(kHardwareEncoder == NV_DS_ENCODER_TYPE_HW);
static_assert(kSoftwareEncoder == NV_DS_ENCODER_TYPE_SW);
} // namespace hm::sink_schema
