#include "NativePreviewResolution.h"

#include <memory>
#include <stdexcept>

namespace hm::preview {
namespace {
struct Resolution {
  GstElement* filter;
  DesktopResolution limits;
  unsigned pool_frames;
  std::pair<unsigned, unsigned> current_size{};
  bool transpose{false};
  ~Resolution() {
    gst_object_unref(filter);
  }
};
GstPadProbeReturn SourceCaps(GstPad* pad, GstPadProbeInfo* info, gpointer data) noexcept {
  auto& state = *static_cast<Resolution*>(data);
  auto* event = GST_PAD_PROBE_INFO_EVENT(info);
  if (GST_EVENT_TYPE(event) != GST_EVENT_CAPS)
    return GST_PAD_PROBE_OK;
  try {
    GstCaps* input{};
    gst_event_parse_caps(event, &input);
    const auto* structure = input && gst_caps_get_size(input) == 1 ? gst_caps_get_structure(input, 0) : nullptr;
    int width{}, height{};
    if (!structure || !gst_structure_get_int(structure, "width", &width) ||
        !gst_structure_get_int(structure, "height", &height) || width < 2 || height < 2)
      throw std::runtime_error("Desktop preview requires fixed source dimensions");
    const auto size = NativePreviewSize(
        state.limits, state.transpose ? height : width, state.transpose ? width : height, state.pool_frames);
    if (!size.ok())
      throw std::runtime_error(size.status().ToString());
    // GPU Super cannot handle identity/upscale, and the converter applies
    // rotation during its resize. Bilinear preserves original pixels at 1:1.
    const int interpolation = state.limits.interpolation == 3 &&
            (state.transpose || size->first >= unsigned(width) || size->second >= unsigned(height))
        ? 1
        : state.limits.interpolation;
    auto* converter = gst_pad_get_parent_element(pad);
    g_object_set(converter, "interpolation-method", interpolation, nullptr);
    gst_object_unref(converter);
    // Setting caps sends RECONFIGURE upstream and may repeat this CAPS event.
    // Reapplying the same constraint would keep negotiation restarting forever.
    if (*size == state.current_size)
      return GST_PAD_PROBE_OK;
    state.current_size = *size;
    auto* caps = gst_caps_new_simple(
        "video/x-raw",
        "format",
        G_TYPE_STRING,
        "RGBA",
        "width",
        G_TYPE_INT,
        int(size->first),
        "height",
        G_TYPE_INT,
        int(size->second),
        nullptr);
    gst_caps_set_features(caps, 0, gst_caps_features_new("memory:NVMM", nullptr));
    g_object_set(state.filter, "caps", caps, nullptr);
    gst_caps_unref(caps);
    g_printerr(
        "HSTREAM_PREVIEW_RESOLUTION name=%s source=%dx%d texture=%ux%u budget-bytes=%llu\n",
        GST_ELEMENT_NAME(state.filter),
        width,
        height,
        size->first,
        size->second,
        static_cast<unsigned long long>(state.limits.max_gpu_bytes));
    return GST_PAD_PROBE_OK;
  } catch (const std::exception& error) {
    GST_ELEMENT_ERROR(state.filter, CORE, NEGOTIATION, ("%s", error.what()), (nullptr));
  } catch (...) {
    GST_ELEMENT_ERROR(state.filter, CORE, NEGOTIATION, ("Could not resolve desktop preview dimensions"), (nullptr));
  }
  return GST_PAD_PROBE_DROP;
}
} // namespace

bool ConfigureNativePreviewResolution(
    GstElement* converter,
    GstElement* capsfilter,
    const DesktopResolution& limits,
    unsigned pool_frames) {
  if (!converter || !capsfilter || !NativePreviewSize(limits, 2, 2, pool_frames).ok())
    return false;
  auto* pad = gst_element_get_static_pad(converter, "sink");
  if (!pad)
    return false;
  auto state =
      std::unique_ptr<Resolution>(new Resolution{GST_ELEMENT(gst_object_ref(capsfilter)), limits, pool_frames});
  int flip = 0;
  g_object_get(converter, "flip-method", &flip, nullptr);
  state->transpose = (flip & 1) != 0;
  // Set a format-only constraint before the first upstream CAPS event arrives.
  auto* caps = gst_caps_from_string("video/x-raw(memory:NVMM),format=RGBA");
  g_object_set(capsfilter, "caps", caps, nullptr);
  gst_caps_unref(caps);
  g_object_set(
      converter,
      "interpolation-method",
      limits.interpolation == 3 ? 1 : limits.interpolation,
      "output-buffers",
      pool_frames,
      nullptr);
  const auto probe =
      gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM, SourceCaps, state.get(), [](gpointer data) {
        delete static_cast<Resolution*>(data);
      });
  gst_object_unref(pad);
  if (!probe)
    return false;
  state.release();
  return true;
}
} // namespace hm::preview
