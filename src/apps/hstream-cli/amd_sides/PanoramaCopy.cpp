// The Program path's copy of a ten-bit panorama, on AMD (PanoramaCopy.h).
// docs/gpu-backend-one-application-plan.md, units 26 and 30b.
#include "src/apps/hstream-cli/amd_sides/PanoramaCopy.h"

#include <gst/gst.h>

#include <gstnvdsmeta.h>

namespace hm::application::amd {
namespace {
// The mark of a converter that is prepared.
constexpr char kPrepared[] = "hstream-panorama-copy-prepared";

// A frame that left the converter without a pipeline size takes its own: the copy is the whole panorama
// at its own size. One that has a size keeps it.
GstPadProbeReturn GiveFrameItsSize(GstPad*, GstPadProbeInfo* info, gpointer) {
  NvDsBatchMeta* batch = gst_buffer_get_nvds_batch_meta(GST_PAD_PROBE_INFO_BUFFER(info));
  for (NvDsMetaList* node = batch ? batch->frame_meta_list : nullptr; node; node = node->next) {
    auto* frame = static_cast<NvDsFrameMeta*>(node->data);
    if (!frame->pipeline_width && !frame->pipeline_height) {
      frame->pipeline_width = frame->source_frame_width;
      frame->pipeline_height = frame->source_frame_height;
    }
  }
  return GST_PAD_PROBE_OK;
}
} // namespace

absl::Status PreparePanoramaCopy(const HmStitcherBin& bin) {
  if (!bin.program_converter)
    return absl::OkStatus();
  GParamSpec* bound = g_object_class_find_property(G_OBJECT_GET_CLASS(bin.program_converter), "output-buffers");
  if (!G_IS_PARAM_SPEC_UINT(bound))
    return absl::FailedPreconditionError(
        "The converter of Program's copy of the panorama (hmstitcher_program_converter) takes no pool bound "
        "(output-buffers)");
  GstPad* leaves = bin.program_caps_filter ? gst_element_get_static_pad(bin.program_caps_filter, "src") : nullptr;
  if (!leaves)
    return absl::FailedPreconditionError(
        "Program's copy of the panorama has no caps filter to leave by (hmstitcher_program_caps)");
  // Once a converter: the mark stays with the element, and a bin that is asked again is left as it is.
  if (!g_object_get_data(G_OBJECT(bin.program_converter), kPrepared)) {
    g_object_set(bin.program_converter, "output-buffers", kPanoramaCopyPictures, nullptr);
    gst_pad_add_probe(leaves, GST_PAD_PROBE_TYPE_BUFFER, GiveFrameItsSize, nullptr, nullptr);
    g_object_set_data(G_OBJECT(bin.program_converter), kPrepared, GINT_TO_POINTER(1));
  }
  gst_object_unref(leaves);
  return absl::OkStatus();
}

} // namespace hm::application::amd
