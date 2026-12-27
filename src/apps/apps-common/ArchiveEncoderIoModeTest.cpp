// What the sink bin asks of a file archive's hardware encoder, held on a stand-in, with no encoder and no
// pipeline started: the output-io-mode it gives the encoder is this platform's, the import (5) on the Jetson
// and mmap (2) on x86-64 and ARM64/SBSA, where a sink's configuration names no mode and where it names mmap,
// and a configuration that names the import gets it on every platform. archive_converter_compute_test holds
// the table and this build's constant; this holds that the factory's file branch gives that constant to the
// encoder it builds. What the mode does to a picture needs the Jetson's encoder: program_4k_archive_gpu_test
// and program_h264_archive_gpu_test run it.
//
// One stand-in takes the SDK's factory names the file branch asks for, the converter's and the two hardware
// encoders'. It carries the properties the branch sets, keeps the io mode it is given and passes nothing on.
// The branch built here is the Program master's. The derived copies and the stitched archive ask the
// encoder's device for its sizes before they are built, which needs the hardware; their io mode is set by the
// same statement.
#include "hstream/src/apps/apps-common/deepstream_config.h"
#include "hstream/src/apps/apps-common/deepstream_sinks.h"

#include <gst/gst.h>

#include <iostream>
#include <string>

GST_DEBUG_CATEGORY(NVDS_APP);

namespace {
// The io mode of this build's platform, written out here and not taken from the factory's table.
#if defined(__aarch64__) && !defined(AARCH64_IS_SBSA)
constexpr int kPlatformIoMode = 5;
#else
constexpr int kPlatformIoMode = 2;
#endif
constexpr int kMmap = 2;
constexpr int kDmabufImport = 5;
// What the stand-in answers before anything sets its io mode.
constexpr int kNotGiven = -1;

GstStaticPadTemplate sink_template = GST_STATIC_PAD_TEMPLATE("sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);
GstStaticPadTemplate source_template = GST_STATIC_PAD_TEMPLATE("src", GST_PAD_SRC, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);

struct StandIn {
  GstElement element;
  gint io_mode;
};
struct StandInClass {
  GstElementClass element;
};
G_DEFINE_TYPE(StandIn, stand_in, GST_TYPE_ELEMENT)

constexpr guint kIoModeProperty = 1;

void set_property(GObject* object, guint id, const GValue* value, GParamSpec*) {
  if (id == kIoModeProperty)
    reinterpret_cast<StandIn*>(object)->io_mode = g_value_get_int(value);
}
void get_property(GObject* object, guint id, GValue* value, GParamSpec*) {
  if (id == kIoModeProperty)
    g_value_set_int(value, reinterpret_cast<StandIn*>(object)->io_mode);
}
void stand_in_class_init(StandInClass* klass) {
  auto* object = G_OBJECT_CLASS(klass);
  object->set_property = set_property;
  object->get_property = get_property;
  g_object_class_install_property(
      object,
      kIoModeProperty,
      g_param_spec_int("output-io-mode", "output-io-mode", "", kNotGiven, G_MAXINT, kNotGiven, G_PARAM_READWRITE));
  // What else the file branch sets on its converter and on a hardware encoder: taken and dropped.
  guint id = kIoModeProperty;
  for (const char* name : {"compute-hw", "copy-hw", "gpu-id", "profile", "iframeinterval", "bitrate"})
    g_object_class_install_property(
        object, ++id, g_param_spec_uint(name, name, "", 0, G_MAXUINT, 0, G_PARAM_READWRITE));
  auto* element = GST_ELEMENT_CLASS(klass);
  gst_element_class_add_static_pad_template(element, &sink_template);
  gst_element_class_add_static_pad_template(element, &source_template);
  gst_element_class_set_static_metadata(element, "stand-in", "Generic", "No data", "HStream");
}
void stand_in_init(StandIn* self) {
  self->io_mode = kNotGiven;
  gst_element_add_pad(GST_ELEMENT(self), gst_pad_new_from_static_template(&sink_template, "sink"));
  gst_element_add_pad(GST_ELEMENT(self), gst_pad_new_from_static_template(&source_template, "src"));
}

// The io mode the factory's file branch gives the encoder of a Program master whose sink names NAMED (0: no
// mode), or kNotGiven and a sentence.
int io_mode_given(NvDsEncoderType codec, int named, const std::string& label) {
  gchar* path = g_build_filename(g_get_tmp_dir(), "hstream-archive-encoder-io-mode-test.mkv", nullptr);
  NvDsSinkSubBinConfig config{};
  config.enable = TRUE;
  config.type = NV_DS_SINK_ENCODE_FILE;
  config.encoder_config.codec = codec;
  config.encoder_config.container = NV_DS_CONTAINER_MKV;
  config.encoder_config.bitrate = 4000000;
  // The file sink opens its file when it starts, and nothing here is started: nothing is written.
  config.encoder_config.output_file_path = path;
  config.encoder_config.output_io_mode = static_cast<NvDsEncOutputIOMode>(named);
  NvDsSinkBin sinks{};
  gint mode = kNotGiven;
  if (!create_sink_bin(1, &config, &sinks, 0)) {
    std::cerr << label << ": the sink bin was not built on the stand-in\n";
  } else {
    GstElement* encoder = sinks.sub_bins[0].encoder;
    if (!encoder || G_OBJECT_TYPE(encoder) != stand_in_get_type() ||
        config.encoder_config.enc_type != NV_DS_ENCODER_TYPE_HW)
      std::cerr << label << ": its encoder is not the hardware encoder's stand-in\n";
    else
      g_object_get(G_OBJECT(encoder), "output-io-mode", &mode, NULL);
  }
  if (sinks.bin)
    gst_object_unref(sinks.bin);
  g_free(path);
  return mode;
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  GST_DEBUG_CATEGORY_INIT(NVDS_APP, "NVDS_APP", 0, nullptr);
  // A registration under a name the registry already has replaces that feature, so the stand-in is what the
  // factory gets on a host with the SDK too.
  for (const char* name : {NVDS_ELEM_VIDEO_CONV, NVDS_ELEM_ENC_H264_HW, NVDS_ELEM_ENC_H265_HW}) {
    if (!gst_element_register(nullptr, name, GST_RANK_NONE, stand_in_get_type())) {
      std::cerr << "Could not register the stand-in as " << name << '\n';
      return 1;
    }
  }
  struct Case {
    NvDsEncoderType codec;
    int named;
    int expected;
    const char* what;
  };
  const Case cases[] = {
      {NV_DS_ENCODER_H265, 0, kPlatformIoMode, "An HEVC archive whose sink names no io mode"},
      {NV_DS_ENCODER_H264, 0, kPlatformIoMode, "An H.264 archive whose sink names no io mode"},
      {NV_DS_ENCODER_H265, kMmap, kPlatformIoMode, "An HEVC archive whose sink names mmap"},
      {NV_DS_ENCODER_H264, kMmap, kPlatformIoMode, "An H.264 archive whose sink names mmap"},
      {NV_DS_ENCODER_H265, kDmabufImport, kDmabufImport, "An HEVC archive whose sink names the import"},
      {NV_DS_ENCODER_H264, kDmabufImport, kDmabufImport, "An H.264 archive whose sink names the import"},
  };
  bool ok = true;
  for (const Case& one : cases) {
    const int given = io_mode_given(one.codec, one.named, one.what);
    if (given != one.expected) {
      std::cerr << one.what << ": its encoder was given output-io-mode " << given << ", expected " << one.expected
                << '\n';
      ok = false;
    }
  }
  if (ok)
    std::cout << "Archive encoder io mode checks passed (this build's file encoders are given output-io-mode "
              << kPlatformIoMode << ")\n";
  return ok ? 0 : 1;
}
