// What an AMD device's encoders take (EncoderLimits.h).
// docs/gpu-backend-one-application-plan.md, unit 26.
#include "src/apps/hstream-cli/amd_sides/EncoderLimits.h"

#include <memory>

#include "hstream/src/libs/gpu/vaapi/VaElement.h"

namespace hm::application::amd {
namespace {
using Element = std::unique_ptr<GstElement, decltype(&gst_object_unref)>;
using Pad = std::unique_ptr<GstPad, decltype(&gst_object_unref)>;
using Caps = std::unique_ptr<GstCaps, decltype(&gst_caps_unref)>;

// A size's bounds from a caps field: a range of step 1, or one number.
bool Bounds(const GstStructure* structure, const char* field, guint* low, guint* high) {
  // A field that is not there is no value, which holds neither kind.
  const GValue* value = gst_structure_get_value(structure, field);
  int minimum = 0, maximum = 0;
  if (GST_VALUE_HOLDS_INT_RANGE(value) && gst_value_get_int_range_step(value) == 1) {
    minimum = gst_value_get_int_range_min(value);
    maximum = gst_value_get_int_range_max(value);
  } else if (G_VALUE_HOLDS_INT(value)) {
    minimum = maximum = g_value_get_int(value);
  }
  // Neither kind leaves no size. A range's end is above its start: GStreamer makes no other.
  if (minimum < 1)
    return false;
  *low = static_cast<guint>(minimum);
  *high = static_cast<guint>(maximum);
  return true;
}
} // namespace

std::string FactoryOf(GstElement* element) {
  GstElementFactory* factory = element ? gst_element_get_factory(element) : nullptr;
  const gchar* name = factory ? gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(factory)) : nullptr;
  return name ? name : "";
}

std::string VaEncoderFactory(bool hevc, const std::filesystem::path& render_node) {
  const Element encoder(gpu::MakeVaElement(hevc ? "h265enc" : "h264enc", render_node), gst_object_unref);
  return FactoryOf(encoder.get());
}

std::optional<hm::EncoderDimensionLimits> EncoderSizes(GstElement* encoder, bool ten_bit) {
  const Pad pad(encoder ? gst_element_get_static_pad(encoder, "sink") : nullptr, gst_object_unref);
  if (!pad)
    return std::nullopt;
  // The pictures an output hands its encoder: a DMA buffer of the linear format.
  const Caps filter(
      gst_caps_new_simple(
          "video/x-raw",
          "format",
          G_TYPE_STRING,
          "DMA_DRM",
          "drm-format",
          G_TYPE_STRING,
          ten_bit ? "P010" : "NV12",
          nullptr),
      gst_caps_unref);
  gst_caps_set_features(filter.get(), 0, gst_caps_features_new("memory:DMABuf", nullptr));
  const Caps taken(gst_pad_query_caps(pad.get(), filter.get()), gst_caps_unref);
  // Of the structures that state a size, the one whose largest picture has the most pixels; of equals, the first.
  std::optional<hm::EncoderDimensionLimits> largest;
  guint64 most = 0;
  for (guint at = 0; at < gst_caps_get_size(taken.get()); ++at) {
    hm::EncoderDimensionLimits sizes;
    const GstStructure* structure = gst_caps_get_structure(taken.get(), at);
    if (!Bounds(structure, "width", &sizes.min_width, &sizes.max_width) ||
        !Bounds(structure, "height", &sizes.min_height, &sizes.max_height))
      continue;
    const guint64 pixels = guint64{sizes.max_width} * sizes.max_height;
    if (pixels > most) {
      largest = sizes;
      most = pixels;
    }
  }
  return largest;
}

unsigned EncoderMaximumBitrateKbps(GstElement* encoder) {
  GParamSpec* property = encoder ? g_object_class_find_property(G_OBJECT_GET_CLASS(encoder), "bitrate") : nullptr;
  return G_IS_PARAM_SPEC_UINT(property) ? G_PARAM_SPEC_UINT(property)->maximum : 0;
}

std::optional<ArchiveEncoder> ArchiveEncoderOf(GstElement* encoder, bool hevc) {
  const auto sizes = EncoderSizes(encoder, hevc);
  if (!sizes)
    return std::nullopt;
  return ArchiveEncoder{*sizes, EncoderMaximumBitrateKbps(encoder)};
}

ArchiveEncoders DeviceArchiveEncoders(const std::filesystem::path& render_node) {
  ArchiveEncoders encoders;
  const Element hevc(gpu::MakeVaElement("h265enc", render_node), gst_object_unref);
  encoders.hevc = ArchiveEncoderOf(hevc.get(), true);
  const Element h264(gpu::MakeVaElement("h264enc", render_node), gst_object_unref);
  encoders.h264 = ArchiveEncoderOf(h264.get(), false);
  return encoders;
}

} // namespace hm::application::amd
