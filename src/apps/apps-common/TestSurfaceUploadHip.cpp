#include "hstream/src/apps/apps-common/TestSurfaceUpload.h"

#include <gst/base/gstbasetransform.h>
#include <gst/gst.h>
#include <gst/video/video.h>

#include "hstream/src/libs/gpu/Runtime.h"
#include "nvbufsurface.h"

// Test only. Raw RGBA in; a one-entry surface out, created for each buffer and
// destroyed with it, so nothing here depends on the buffer pool under test
// elsewhere.

namespace {
constexpr char kFactory[] = "hmtestsurfaceupload";
}

G_BEGIN_DECLS
#define HM_TYPE_TEST_SURFACE_UPLOAD (hm_test_surface_upload_get_type())
G_DECLARE_FINAL_TYPE(HmTestSurfaceUpload, hm_test_surface_upload, HM, TEST_SURFACE_UPLOAD, GstBaseTransform)
G_END_DECLS

struct _HmTestSurfaceUpload {
  GstBaseTransform parent;
  GstVideoInfo input;
  NvBufSurfaceColorFormat format;
};
G_DEFINE_TYPE(HmTestSurfaceUpload, hm_test_surface_upload, GST_TYPE_BASE_TRANSFORM)

static GstStaticPadTemplate sink_template =
    GST_STATIC_PAD_TEMPLATE("sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS("video/x-raw, format=RGBA"));
static GstStaticPadTemplate src_template = GST_STATIC_PAD_TEMPLATE(
    "src", GST_PAD_SRC, GST_PAD_ALWAYS, GST_STATIC_CAPS("video/x-raw(memory:NVMM), format={RGBA, NV12, P010_10LE}"));

static GstCaps* transform_caps(GstBaseTransform*, GstPadDirection direction, GstCaps* caps, GstCaps* filter) {
  GstCaps* result = gst_caps_new_empty();
  for (guint index = 0; index < gst_caps_get_size(caps); ++index) {
    GstStructure* structure = gst_structure_copy(gst_caps_get_structure(caps, index));
    gst_structure_remove_field(structure, "format");
    if (direction == GST_PAD_SINK) {
      GValue formats = G_VALUE_INIT;
      g_value_init(&formats, GST_TYPE_LIST);
      for (const char* name : {"RGBA", "NV12", "P010_10LE"}) {
        GValue value = G_VALUE_INIT;
        g_value_init(&value, G_TYPE_STRING);
        g_value_set_string(&value, name);
        gst_value_list_append_and_take_value(&formats, &value);
      }
      gst_structure_take_value(structure, "format", &formats);
      gst_caps_append_structure_full(result, structure, gst_caps_features_new("memory:NVMM", nullptr));
    } else {
      gst_structure_set(structure, "format", G_TYPE_STRING, "RGBA", nullptr);
      gst_caps_append_structure(result, structure);
    }
  }
  if (filter) {
    GstCaps* filtered = gst_caps_intersect_full(filter, result, GST_CAPS_INTERSECT_FIRST);
    gst_caps_unref(result);
    result = filtered;
  }
  return result;
}

static gboolean set_caps(GstBaseTransform* base, GstCaps* incaps, GstCaps* outcaps) {
  HmTestSurfaceUpload* self = HM_TEST_SURFACE_UPLOAD(base);
  if (!gst_video_info_from_caps(&self->input, incaps))
    return FALSE;
  const char* format = gst_structure_get_string(gst_caps_get_structure(outcaps, 0), "format");
  self->format = !g_strcmp0(format, "NV12")        ? NVBUF_COLOR_FORMAT_NV12
                 : !g_strcmp0(format, "P010_10LE") ? NVBUF_COLOR_FORMAT_NV12_10LE
                                                   : NVBUF_COLOR_FORMAT_RGBA;
  return TRUE;
}

static void destroy_surface(gpointer data) {
  NvBufSurfaceDestroy(static_cast<NvBufSurface*>(data));
}

static GstFlowReturn prepare_output_buffer(GstBaseTransform* base, GstBuffer* input, GstBuffer** output) {
  HmTestSurfaceUpload* self = HM_TEST_SURFACE_UPLOAD(base);
  NvBufSurfaceCreateParams params{};
  params.width = GST_VIDEO_INFO_WIDTH(&self->input);
  params.height = GST_VIDEO_INFO_HEIGHT(&self->input);
  params.colorFormat = self->format;
  params.layout = NVBUF_LAYOUT_PITCH;
  params.memType = NVBUF_MEM_CUDA_DEVICE;
  NvBufSurface* surface = nullptr;
  if (NvBufSurfaceCreate(&surface, 1, &params) != 0)
    return GST_FLOW_ERROR;
  surface->numFilled = 1;
  if (self->format == NVBUF_COLOR_FORMAT_RGBA) {
    GstVideoFrame frame;
    if (!gst_video_frame_map(&frame, &self->input, input, GST_MAP_READ)) {
      NvBufSurfaceDestroy(surface);
      return GST_FLOW_ERROR;
    }
    const NvBufSurfaceParams& entry = surface->surfaceList[0];
    const cudaError_t status = cudaMemcpy2D(
        entry.dataPtr,
        entry.pitch,
        GST_VIDEO_FRAME_PLANE_DATA(&frame, 0),
        GST_VIDEO_FRAME_PLANE_STRIDE(&frame, 0),
        static_cast<size_t>(params.width) * 4,
        params.height,
        cudaMemcpyHostToDevice);
    gst_video_frame_unmap(&frame);
    if (status != cudaSuccess) {
      NvBufSurfaceDestroy(surface);
      return GST_FLOW_ERROR;
    }
  }
  *output = gst_buffer_new_wrapped_full(
      static_cast<GstMemoryFlags>(0), surface, sizeof(NvBufSurface), 0, sizeof(NvBufSurface), surface, destroy_surface);
  gst_buffer_copy_into(
      *output,
      input,
      static_cast<GstBufferCopyFlags>(GST_BUFFER_COPY_FLAGS | GST_BUFFER_COPY_TIMESTAMPS),
      0,
      static_cast<gsize>(-1));
  return GST_FLOW_OK;
}

static GstFlowReturn transform(GstBaseTransform*, GstBuffer*, GstBuffer*) {
  return GST_FLOW_OK;
}

static void hm_test_surface_upload_class_init(HmTestSurfaceUploadClass* klass) {
  GstElementClass* element = GST_ELEMENT_CLASS(klass);
  gst_element_class_add_static_pad_template(element, &sink_template);
  gst_element_class_add_static_pad_template(element, &src_template);
  gst_element_class_set_static_metadata(
      element, "Test surface upload", "Filter/Video", "Raw RGBA to a surface, for tests", "HockeyMONStream");
  GstBaseTransformClass* base = GST_BASE_TRANSFORM_CLASS(klass);
  base->transform_caps = transform_caps;
  base->set_caps = set_caps;
  base->prepare_output_buffer = prepare_output_buffer;
  base->transform = transform;
  base->passthrough_on_same_caps = FALSE;
}

static void hm_test_surface_upload_init(HmTestSurfaceUpload*) {}

const char* test_surface_upload() {
  static gsize registered = 0;
  if (g_once_init_enter(&registered)) {
    gst_element_register(nullptr, kFactory, GST_RANK_NONE, HM_TYPE_TEST_SURFACE_UPLOAD);
    g_once_init_leave(&registered, 1);
  }
  return kFactory;
}
