#include "hstream/src/apps/apps-common/EncoderDimensions.h"

#include <iostream>

// Which hardware converts an archive's frames, held without nvvideoconvert and without a GPU: the table for both
// platforms, the row this build takes, and what install_encoder_dimension_limit() sets on a converter in this
// build, for an 8-bit archive and for Main10.
namespace {

// Stands in for nvvideoconvert: an element with its "compute-hw" property and a sink pad.
struct StandInConverter {
  GstElement parent;
  gint compute_hw;
};
struct StandInConverterClass {
  GstElementClass parent_class;
};

G_DEFINE_TYPE(StandInConverter, stand_in_converter, GST_TYPE_ELEMENT)

void set_property(GObject* object, guint, const GValue* value, GParamSpec*) {
  reinterpret_cast<StandInConverter*>(object)->compute_hw = g_value_get_int(value);
}

void get_property(GObject* object, guint, GValue* value, GParamSpec*) {
  g_value_set_int(value, reinterpret_cast<StandInConverter*>(object)->compute_hw);
}

void stand_in_converter_class_init(StandInConverterClass* klass) {
  GObjectClass* object_class = G_OBJECT_CLASS(klass);
  object_class->set_property = set_property;
  object_class->get_property = get_property;
  g_object_class_install_property(
      object_class, 1, g_param_spec_int("compute-hw", "compute-hw", "compute-hw", -1, 2, -1, G_PARAM_READWRITE));
}

void stand_in_converter_init(StandInConverter* self) {
  self->compute_hw = -1;
  gst_element_add_pad(GST_ELEMENT(self), gst_pad_new("sink", GST_PAD_SINK));
}

GstElement* stand_in() {
  return GST_ELEMENT(gst_object_ref_sink(g_object_new(stand_in_converter_get_type(), nullptr)));
}

} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  constexpr int kGpu = 1;
  constexpr int kVic = 2;
  // What this build's archives must be given, written out here and not taken from the header: the Jetson is
  // aarch64 without the ARM64/SBSA define.
#if defined(__aarch64__) && !defined(AARCH64_IS_SBSA)
  constexpr int kThisBuild = kVic;
#else
  constexpr int kThisBuild = kGpu;
#endif
  bool ok = true;
  if (hm::archive_converter_compute_hw(true) != kVic) {
    std::cerr << "The Jetson's archive converter must be VIC\n";
    ok = false;
  }
  if (hm::archive_converter_compute_hw(false) != kGpu) {
    std::cerr << "An archive converter off the Jetson must be the GPU\n";
    ok = false;
  }
  if (hm::archive_converter_compute_hw(hm::kArchiveConverterOnJetson) != kThisBuild) {
    std::cerr << "This build takes the other platform's row\n";
    ok = false;
  }
  const hm::EncoderDimensionLimits limits{2, 2, 3840, 2160};
  for (const bool main10 : {false, true}) {
    GstElement* converter = stand_in();
    GstElement* caps_filter = stand_in();
    gint compute_hw = -1;
    if (!hm::install_encoder_dimension_limit(converter, caps_filter, limits, main10)) {
      std::cerr << "Could not install the encoder limit on the stand-in converter\n";
      ok = false;
    }
    g_object_get(converter, "compute-hw", &compute_hw, nullptr);
    if (compute_hw != kThisBuild) {
      std::cerr << (main10 ? "Main10" : "8-bit") << " archive converter: compute-hw " << compute_hw << ", expected "
                << kThisBuild << '\n';
      ok = false;
    }
    gst_object_unref(converter);
    gst_object_unref(caps_filter);
  }
  if (ok)
    std::cout << "Archive converter compute checks passed (this build: compute-hw " << kThisBuild << ")\n";
  return ok ? 0 : 1;
}
