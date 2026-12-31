// What an AMD side reads of an encoder element (EncoderLimits.h): the factory that made it, the sizes its
// sink pad's caps name for one format, the top of its bitrate's range, and the two together as the
// archives' settings take them. The elements are stand-ins with caps and properties of the test's own. No
// VA element is made here, because making one opens its device: the device's own encoders are asked by
// the sinks' hardware test.
// docs/gpu-backend-one-application-plan.md, unit 26.
#include <gst/gst.h>

#include <iostream>
#include <string>

#include "hstream/src/apps/apps-common/EncoderDimensions.h"
#include "src/apps/hstream-cli/amd_sides/EncoderLimits.h"

namespace {
using hm::application::amd::ArchiveEncoderOf;
using hm::application::amd::EncoderMaximumBitrateKbps;
using hm::application::amd::EncoderSizes;
using hm::application::amd::FactoryOf;

int failures = 0;
int checks = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAILED: " << what << std::endl;
  }
}

// An element that stands for a VA encoder: a sink pad whose caps name sizes for NV12 and P010 in DMA
// buffers, and an unsigned `bitrate` whose range ends at 2,048,000. No factory makes it.
struct StandInEncoder {
  GstElement parent;
  guint bitrate;
};
struct StandInEncoderClass {
  GstElementClass parent;
};
G_DEFINE_TYPE(StandInEncoder, stand_in_encoder, GST_TYPE_ELEMENT)

void stand_in_encoder_set(GObject* object, guint, const GValue* value, GParamSpec*) {
  reinterpret_cast<StandInEncoder*>(object)->bitrate = g_value_get_uint(value);
}
void stand_in_encoder_get(GObject* object, guint, GValue* value, GParamSpec*) {
  g_value_set_uint(value, reinterpret_cast<StandInEncoder*>(object)->bitrate);
}
GstStaticPadTemplate stand_in_encoder_sink = GST_STATIC_PAD_TEMPLATE(
    "sink",
    GST_PAD_SINK,
    GST_PAD_ALWAYS,
    GST_STATIC_CAPS(
        "video/x-raw(memory:DMABuf), format=(string)DMA_DRM, drm-format=(string){ NV12, P010 }, "
        "width=(int)[ 16, 8192 ], height=(int)[ 16, 4352 ]"));
void stand_in_encoder_class_init(StandInEncoderClass* klass) {
  GObjectClass* object = G_OBJECT_CLASS(klass);
  object->set_property = stand_in_encoder_set;
  object->get_property = stand_in_encoder_get;
  g_object_class_install_property(
      object,
      1,
      g_param_spec_uint(
          "bitrate",
          "bitrate",
          "kilobits a second",
          1,
          2048000,
          4000,
          static_cast<GParamFlags>(G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));
  gst_element_class_add_static_pad_template(GST_ELEMENT_CLASS(klass), &stand_in_encoder_sink);
}
void stand_in_encoder_init(StandInEncoder* encoder) {
  gst_element_add_pad(GST_ELEMENT(encoder), gst_pad_new_from_static_template(&stand_in_encoder_sink, "sink"));
}

// An element whose `bitrate` is a signed number, as a software encoder's is: not the property that is read.
struct SignedEncoder {
  GstElement parent;
  gint bitrate;
};
struct SignedEncoderClass {
  GstElementClass parent;
};
G_DEFINE_TYPE(SignedEncoder, signed_encoder, GST_TYPE_ELEMENT)

void signed_encoder_set(GObject* object, guint, const GValue* value, GParamSpec*) {
  reinterpret_cast<SignedEncoder*>(object)->bitrate = g_value_get_int(value);
}
void signed_encoder_get(GObject* object, guint, GValue* value, GParamSpec*) {
  g_value_set_int(value, reinterpret_cast<SignedEncoder*>(object)->bitrate);
}
void signed_encoder_class_init(SignedEncoderClass* klass) {
  GObjectClass* object = G_OBJECT_CLASS(klass);
  object->set_property = signed_encoder_set;
  object->get_property = signed_encoder_get;
  g_object_class_install_property(
      object,
      1,
      g_param_spec_int(
          "bitrate",
          "bitrate",
          "bits a second",
          0,
          G_MAXINT,
          4000000,
          static_cast<GParamFlags>(G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));
}
void signed_encoder_init(SignedEncoder*) {}

GstElement* New(GType type) {
  return GST_ELEMENT(gst_object_ref_sink(g_object_new(type, nullptr)));
}

// An element whose sink pad answers with `caps`: a filter set to them.
GstElement* WithCaps(const char* caps) {
  GstElement* filter = GST_ELEMENT(gst_object_ref_sink(gst_element_factory_make("capsfilter", nullptr)));
  GstCaps* parsed = gst_caps_from_string(caps);
  g_object_set(filter, "caps", parsed, nullptr);
  gst_caps_unref(parsed);
  return filter;
}

std::string Text(const std::optional<hm::EncoderDimensionLimits>& sizes) {
  if (!sizes)
    return "no sizes";
  return std::to_string(sizes->min_width) + "x" + std::to_string(sizes->min_height) + " to " +
      std::to_string(sizes->max_width) + "x" + std::to_string(sizes->max_height) + ", macroblocks " +
      std::to_string(sizes->max_macroblocks);
}

bool Is(const std::optional<hm::EncoderDimensionLimits>& sizes, guint low_w, guint low_h, guint high_w, guint high_h) {
  return sizes && sizes->min_width == low_w && sizes->min_height == low_h && sizes->max_width == high_w &&
      sizes->max_height == high_h && sizes->max_macroblocks == 0;
}

// The sizes `caps` give for eight bits and for ten.
void ExpectSizes(const char* caps, const char* eight, const char* ten, const std::string& what) {
  GstElement* element = WithCaps(caps);
  const auto nv12 = EncoderSizes(element, false);
  const auto p010 = EncoderSizes(element, true);
  Expect(Text(nv12) == eight, what + ", eight bits: " + Text(nv12));
  Expect(Text(p010) == ten, what + ", ten bits: " + Text(p010));
  // The seam's function, which the configurator asks by the codec: H.264 is written at eight bits and HEVC
  // at ten, whatever device's number comes with the question.
  const auto h264 = hm::query_encoder_dimensions(element, false, 0);
  const auto hevc = hm::query_encoder_dimensions(element, true, 7);
  Expect(Text(h264) == eight, what + ", the seam's answer for H.264: " + Text(h264));
  Expect(Text(hevc) == ten, what + ", the seam's answer for HEVC: " + Text(hevc));
  gst_object_unref(element);
}

void TestTheFactory() {
  GstElement* filter = WithCaps("video/x-raw");
  Expect(FactoryOf(filter) == "capsfilter", "the factory that made an element: " + FactoryOf(filter));
  gst_object_unref(filter);
  GstElement* queue = GST_ELEMENT(gst_object_ref_sink(gst_element_factory_make("queue", nullptr)));
  Expect(FactoryOf(queue) == "queue", "another factory's name: " + FactoryOf(queue));
  gst_object_unref(queue);
  Expect(FactoryOf(nullptr).empty(), "no element has no factory");
  GstElement* made = New(stand_in_encoder_get_type());
  Expect(FactoryOf(made).empty(), "an element no factory made has none");
  gst_object_unref(made);
}

void TestTheSizes() {
  const char* none = "no sizes";
  // One structure for both formats.
  ExpectSizes(
      "video/x-raw(memory:DMABuf), format=(string)DMA_DRM, drm-format=(string){ NV12, P010 }, "
      "width=(int)[ 16, 4096 ], height=(int)[ 16, 2304 ]",
      "16x16 to 4096x2304, macroblocks 0",
      "16x16 to 4096x2304, macroblocks 0",
      "one structure of both formats");
  // A format the encoder does not name has no sizes.
  ExpectSizes(
      "video/x-raw(memory:DMABuf), format=(string)DMA_DRM, drm-format=(string)NV12, "
      "width=(int)[ 16, 4096 ], height=(int)[ 16, 2304 ]",
      "16x16 to 4096x2304, macroblocks 0",
      none,
      "an encoder of eight bits alone");
  // Only DMA buffers of the linear format count: the encoder's own memory and plain memory do not, nor a
  // DMA buffer of another layout.
  ExpectSizes(
      "video/x-raw(memory:VAMemory), format=(string){ NV12, P010_10LE }, width=(int)[ 16, 8192 ], "
      "height=(int)[ 16, 4352 ]; "
      "video/x-raw(memory:DMABuf), format=(string)DMA_DRM, drm-format=(string)NV12, width=(int)[ 32, 4096 ], "
      "height=(int)[ 32, 2304 ]; "
      "video/x-raw, format=(string){ NV12, P010_10LE }, width=(int)[ 16, 8192 ], height=(int)[ 16, 4352 ]",
      "32x32 to 4096x2304, macroblocks 0",
      none,
      "the DMA structure among three");
  ExpectSizes(
      "video/x-raw(memory:DMABuf), format=(string)DMA_DRM, drm-format=(string)\"NV12:0x0100000000000002\", "
      "width=(int)[ 16, 4096 ], height=(int)[ 16, 2304 ]",
      none,
      none,
      "a DMA buffer that is not linear");
  ExpectSizes(
      "video/x-raw, format=(string)NV12, width=(int)[ 16, 4096 ], height=(int)[ 16, 2304 ]",
      none,
      none,
      "plain memory alone");
  // A DMA buffer is asked for by its format's name as well as by its layout: one that is a DMA buffer by
  // its memory alone, and names another format and no layout, does not count.
  ExpectSizes(
      "video/x-raw(memory:DMABuf), format=(string)NV12, width=(int)[ 16, 4096 ], height=(int)[ 16, 2304 ]",
      none,
      none,
      "DMA memory of a format that names no layout");
  // Of several structures of the format, the one that takes the largest picture.
  ExpectSizes(
      "video/x-raw(memory:DMABuf), format=(string)DMA_DRM, drm-format=(string)P010, width=(int)[ 16, 1920 ], "
      "height=(int)[ 16, 1088 ]; "
      "video/x-raw(memory:DMABuf), format=(string)DMA_DRM, drm-format=(string)P010, width=(int)[ 64, 8192 ], "
      "height=(int)[ 64, 4352 ]; "
      "video/x-raw(memory:DMABuf), format=(string)DMA_DRM, drm-format=(string)P010, width=(int)[ 16, 4096 ], "
      "height=(int)[ 16, 4096 ]",
      none,
      "64x64 to 8192x4352, macroblocks 0",
      "the largest of three structures");
  // Of two that take pictures of one area, the first.
  ExpectSizes(
      "video/x-raw(memory:DMABuf), format=(string)DMA_DRM, drm-format=(string)NV12, width=(int)[ 16, 4096 ], "
      "height=(int)[ 16, 2048 ]; "
      "video/x-raw(memory:DMABuf), format=(string)DMA_DRM, drm-format=(string)NV12, width=(int)[ 16, 2048 ], "
      "height=(int)[ 16, 4096 ]",
      "16x16 to 4096x2048, macroblocks 0",
      none,
      "the first of two of one area");
  // One size is its own bounds.
  ExpectSizes(
      "video/x-raw(memory:DMABuf), format=(string)DMA_DRM, drm-format=(string)NV12, width=(int)1920, "
      "height=(int)1080",
      "1920x1080 to 1920x1080, macroblocks 0",
      none,
      "one size");
  ExpectSizes(
      "video/x-raw(memory:DMABuf), format=(string)DMA_DRM, drm-format=(string)NV12, width=(int)[ 16, 4096 ], "
      "height=(int)1080",
      "16x1080 to 4096x1080, macroblocks 0",
      none,
      "a range one way and one number the other");
  // What is not read as a size: a range in steps, a list, a field that is not there, a bound below one.
  ExpectSizes(
      "video/x-raw(memory:DMABuf), format=(string)DMA_DRM, drm-format=(string)NV12, width=(int)[ 16, 4096, 2 ], "
      "height=(int)[ 16, 2304 ]",
      none,
      none,
      "a width in steps of two");
  ExpectSizes(
      "video/x-raw(memory:DMABuf), format=(string)DMA_DRM, drm-format=(string)NV12, width=(int)[ 16, 4096 ], "
      "height=(int){ 1080, 2160 }",
      none,
      none,
      "a list of heights");
  ExpectSizes(
      "video/x-raw(memory:DMABuf), format=(string)DMA_DRM, drm-format=(string)NV12, width=(int)[ 16, 4096 ]",
      none,
      none,
      "no height");
  ExpectSizes(
      "video/x-raw(memory:DMABuf), format=(string)DMA_DRM, drm-format=(string)NV12, height=(int)[ 16, 2304 ]",
      none,
      none,
      "no width");
  ExpectSizes(
      "video/x-raw(memory:DMABuf), format=(string)DMA_DRM, drm-format=(string)NV12, width=(int)[ 0, 4096 ], "
      "height=(int)[ 16, 2304 ]",
      none,
      none,
      "a width from nothing");
  // A structure that is not read does not hide one that is. (GStreamer keeps the second only where the
  // first does not hold it: the first's sizes are the smaller here.)
  ExpectSizes(
      "video/x-raw(memory:DMABuf), format=(string)DMA_DRM, drm-format=(string)NV12, width=(int)[ 16, 2048, 2 ], "
      "height=(int)[ 16, 1024 ]; "
      "video/x-raw(memory:DMABuf), format=(string)DMA_DRM, drm-format=(string)NV12, width=(int)[ 16, 4096 ], "
      "height=(int)[ 16, 2304 ]",
      "16x16 to 4096x2304, macroblocks 0",
      none,
      "a structure in steps beside one that is read");
  // The stand-in's own pad, whose caps are its template's.
  GstElement* encoder = New(stand_in_encoder_get_type());
  Expect(
      Is(EncoderSizes(encoder, false), 16, 16, 8192, 4352),
      "the stand-in, eight bits: " + Text(EncoderSizes(encoder, false)));
  Expect(
      Is(EncoderSizes(encoder, true), 16, 16, 8192, 4352),
      "the stand-in, ten bits: " + Text(EncoderSizes(encoder, true)));
  gst_object_unref(encoder);
  // No element, and one that has no sink pad.
  Expect(!EncoderSizes(nullptr, false) && !EncoderSizes(nullptr, true), "no element has no sizes");
  GstElement* source = GST_ELEMENT(gst_object_ref_sink(gst_element_factory_make("fakesrc", nullptr)));
  Expect(!EncoderSizes(source, false), "an element without a sink pad has no sizes");
  gst_object_unref(source);
}

void TestTheBitrate() {
  GstElement* encoder = New(stand_in_encoder_get_type());
  Expect(EncoderMaximumBitrateKbps(encoder) == 2048000, "the top of the range of an unsigned bitrate");
  // The range's top, not the property's value.
  g_object_set(encoder, "bitrate", 9000u, nullptr);
  Expect(EncoderMaximumBitrateKbps(encoder) == 2048000, "the value set does not move the range");
  gst_object_unref(encoder);
  GstElement* other = New(signed_encoder_get_type());
  Expect(EncoderMaximumBitrateKbps(other) == 0, "a signed bitrate is not the property");
  gst_object_unref(other);
  GstElement* filter = WithCaps("video/x-raw");
  Expect(EncoderMaximumBitrateKbps(filter) == 0, "an element without a bitrate states none");
  gst_object_unref(filter);
  Expect(EncoderMaximumBitrateKbps(nullptr) == 0, "no element states none");
}

void TestForTheArchives() {
  GstElement* encoder = New(stand_in_encoder_get_type());
  for (const bool hevc : {true, false}) {
    const auto archive = ArchiveEncoderOf(encoder, hevc);
    Expect(
        archive && Is(archive->sizes, 16, 16, 8192, 4352) && archive->maximum_bitrate_kbps == 2048000,
        std::string("the stand-in as an archive's ") + (hevc ? "HEVC" : "H.264") + " encoder");
  }
  gst_object_unref(encoder);
  // An HEVC archive is ten bits and an H.264 one eight: an encoder of eight bits alone is no HEVC encoder.
  GstElement* eight = WithCaps(
      "video/x-raw(memory:DMABuf), format=(string)DMA_DRM, drm-format=(string)NV12, width=(int)[ 16, 4096 ], "
      "height=(int)[ 16, 2304 ]");
  Expect(!ArchiveEncoderOf(eight, true), "an encoder of eight bits alone is none for an HEVC archive");
  const auto h264 = ArchiveEncoderOf(eight, false);
  Expect(
      h264 && Is(h264->sizes, 16, 16, 4096, 2304) && h264->maximum_bitrate_kbps == 0,
      "an encoder of eight bits for an H.264 archive, with no bitrate stated");
  gst_object_unref(eight);
  Expect(!ArchiveEncoderOf(nullptr, true) && !ArchiveEncoderOf(nullptr, false), "no element is no encoder");
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  // A GLib critical is a fault of what is tested, said here or by GStreamer on its behalf: it ends the
  // test at once, with its words.
  g_log_set_always_fatal(static_cast<GLogLevelFlags>(G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL));
  TestTheFactory();
  TestTheSizes();
  TestTheBitrate();
  TestForTheArchives();
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
