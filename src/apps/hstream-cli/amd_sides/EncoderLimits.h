#pragma once

#include <gst/gst.h>

#include <filesystem>
#include <optional>
#include <string>

#include "hstream/src/apps/apps-common/EncoderDimensionFit.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveSettings.h"

// What an AMD device's encoders take. GStreamer's VA plugin has one factory of each encoder for each
// device it finds: `vah264enc` and `vah265enc` on the first, `varenderD129h264enc` and so on after it. The
// application asks its backend for the H.264 archive encoder's factory by name, makes one, asks the sizes
// it takes and lets it go (hm::factories::H264ArchiveEncoder, hm::query_encoder_dimensions): here are the
// name and the sizes for AMD, and what the archives' settings need of both encoders of the launch's
// device (ArchiveSettings.h).
// docs/gpu-backend-one-application-plan.md, unit 26.
namespace hm::application::amd {

// The name of the factory that made `element`. Empty for no element and for one no factory made.
std::string FactoryOf(GstElement* element);

// The factory of the VA encoder of one codec on a device's render node, by the node's canonical path.
// Empty where the installed VA plugin has no such encoder on that node. It makes an element of each VA
// encoder factory of the codec to read which node the factory is bound to.
std::string VaEncoderFactory(bool hevc, const std::filesystem::path& render_node);

// The sizes an encoder takes for pictures in DMA buffers of one linear format, NV12 (eight bits) or P010
// (ten), read from its sink pad's caps: of the structures that hold that format, the one with the largest
// picture, by its `width` and `height`, each a range of step 1 or one number. Nothing where the encoder
// has no sink pad or names no size for the format.
std::optional<hm::EncoderDimensionLimits> EncoderSizes(GstElement* encoder, bool ten_bit);

// The encoder's highest bitrate in its own unit, kilobits a second: the top of the range of its unsigned
// property `bitrate`. 0 where it has no such property.
unsigned EncoderMaximumBitrateKbps(GstElement* encoder);

// What the archives need of one encoder element: its sizes for its archive's pictures (ten bits for HEVC,
// which is written as Main 10, eight for H.264) and its highest bitrate. Nothing where it states no sizes.
std::optional<ArchiveEncoder> ArchiveEncoderOf(GstElement* encoder, bool hevc);

// Both encoders of the device at `render_node`. One the device has not, or that states no sizes, is
// nothing.
ArchiveEncoders DeviceArchiveEncoders(const std::filesystem::path& render_node);

} // namespace hm::application::amd
