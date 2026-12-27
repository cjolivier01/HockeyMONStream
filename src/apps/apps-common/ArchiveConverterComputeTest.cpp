#include "hstream/src/apps/apps-common/EncoderDimensions.h"

#include <iostream>
#include <string>

// Which hardware converts an archive's frames, how its encoder is handed them and what the converter is held
// to take, without nvvideoconvert and without a GPU: the tables for both platforms and the row this build
// takes of each; VIC's bounds on each side of each; and
// what install_encoder_dimension_limit() makes of a frame's CAPS in this build, for an 8-bit archive and for
// Main10: the property it sets on a converter, the size it gives the caps filter, the error it puts on the bus.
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

// What the installer made of one frame size.
struct AtTheCaps {
  bool installed{false};
  gint compute_hw{-1};
  std::string error; // The error on the bus, or nothing.
  gint width{0}; // The size the caps filter was given, or 0.
  gint height{0};
};

// A paused pipeline of the stand-in converter and a real caps filter, as the archive branch has them; the
// installer on them; then the CAPS of a frame of that size at the converter's sink pad.
AtTheCaps at_the_caps(guint width, guint height, const hm::EncoderDimensionLimits& limits, bool main10) {
  AtTheCaps result;
  GstElement* pipeline = gst_pipeline_new(nullptr);
  GstElement* converter = GST_ELEMENT(g_object_new(stand_in_converter_get_type(), nullptr));
  GstElement* caps_filter = gst_element_factory_make("capsfilter", nullptr);
  if (!caps_filter) {
    result.error = "no capsfilter element";
    gst_object_unref(converter);
    gst_object_unref(pipeline);
    return result;
  }
  gst_bin_add_many(GST_BIN(pipeline), converter, caps_filter, nullptr);
  GstCaps* format = gst_caps_from_string("video/x-raw,format=I420");
  g_object_set(caps_filter, "caps", format, nullptr);
  gst_caps_unref(format);
  result.installed = hm::install_encoder_dimension_limit(converter, caps_filter, limits, main10);
  g_object_get(converter, "compute-hw", &result.compute_hw, nullptr);
  gst_element_set_state(pipeline, GST_STATE_PAUSED);
  GstPad* sink = gst_element_get_static_pad(converter, "sink");
  gst_pad_send_event(sink, gst_event_new_stream_start("archive-converter-compute-test"));
  GstCaps* frame = gst_caps_new_simple(
      "video/x-raw",
      "format",
      G_TYPE_STRING,
      "RGBA",
      "width",
      G_TYPE_INT,
      static_cast<gint>(width),
      "height",
      G_TYPE_INT,
      static_cast<gint>(height),
      nullptr);
  gst_pad_send_event(sink, gst_event_new_caps(frame));
  gst_caps_unref(frame);
  gst_object_unref(sink);
  GstBus* bus = gst_element_get_bus(pipeline);
  if (GstMessage* message = gst_bus_pop_filtered(bus, GST_MESSAGE_ERROR)) {
    GError* error = nullptr;
    gst_message_parse_error(message, &error, nullptr);
    result.error = error && error->message ? error->message : "an error without words";
    g_clear_error(&error);
    gst_message_unref(message);
  }
  gst_object_unref(bus);
  GstCaps* given = nullptr;
  g_object_get(caps_filter, "caps", &given, nullptr);
  if (given) {
    const GstStructure* structure = gst_caps_get_structure(given, 0);
    gst_structure_get_int(structure, "width", &result.width);
    gst_structure_get_int(structure, "height", &result.height);
    gst_caps_unref(given);
  }
  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(pipeline);
  return result;
}

bool has(const std::string& text, const char* part) {
  return text.find(part) != std::string::npos;
}

} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  constexpr int kGpu = 1;
  constexpr int kVic = 2;
  // What this build's archives must be given, written out here and not taken from the header: the Jetson is
  // aarch64 without the ARM64/SBSA define.
#if defined(__aarch64__) && !defined(AARCH64_IS_SBSA)
  constexpr bool kJetson = true;
#else
  constexpr bool kJetson = false;
#endif
  constexpr int kThisBuild = kJetson ? kVic : kGpu;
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
  // How an archive's hardware encoder is handed the converter's frames, as nvv4l2h264enc's and
  // nvv4l2h265enc's output-io-mode: the Jetson's import them, every other build keeps mmap.
  constexpr int kMmap = 2;
  constexpr int kDmabufImport = 5;
  constexpr int kThisBuildIoMode = kJetson ? kDmabufImport : kMmap;
  if (hm::archive_encoder_io_mode(true) != kDmabufImport) {
    std::cerr << "The Jetson's archive encoders must import the converter's frames\n";
    ok = false;
  }
  if (hm::archive_encoder_io_mode(false) != kMmap) {
    std::cerr << "An archive encoder off the Jetson must keep mmap\n";
    ok = false;
  }
  if (hm::kArchiveEncoderIoMode != kThisBuildIoMode) {
    std::cerr << "This build's archive encoders take the other platform's io mode\n";
    ok = false;
  }

  // VIC's bounds, each line a conversion that was tried on the Jetson with VIC alone: made or refused.
  struct Bound {
    guint source_width, source_height, width, height;
    bool vic;
  };
  const Bound bounds[] = {
      {6400, 3200, 400, 200, true}, // exactly 16 to 1 on both axes
      {6400, 3200, 398, 200, false}, // past it in width
      {6400, 3200, 400, 198, false}, // past it in height
      {16000, 2048, 1000, 1024, true},
      {16002, 2048, 1000, 1024, false}, // as near past it as even sizes come
      {5792, 3258, 362, 204, true}, // the reference game's Program
      {5792, 3258, 362, 202, false},
      {5792, 3258, 320, 180, false},
      {12348, 3258, 772, 204, true}, // and its stitched canvas
      {12348, 3258, 770, 204, false},
      {16384, 16384, 8192, 8192, true}, // the source's size
      {16385, 2048, 8192, 1024, false},
      {2048, 16384, 1024, 8192, true},
      {2048, 16385, 1024, 8192, false},
      {5792, 3258, 3840, 2160, true}, // the 4K copy
      {5792, 3258, 5792, 3258, true},
      {512, 288, 16, 16, false},
  };
  for (const Bound& bound : bounds) {
    if (hm::vic_converts(bound.source_width, bound.source_height, bound.width, bound.height) != bound.vic) {
      std::cerr << bound.source_width << 'x' << bound.source_height << " to " << bound.width << 'x' << bound.height
                << ": VIC " << (bound.vic ? "made" : "refused") << " it, and vic_converts() says the other\n";
      ok = false;
    }
  }

#if defined(__aarch64__) && !defined(AARCH64_IS_SBSA)
  // The Jetson's build alone: the sentences of a refusal, and a derived copy before the graph, which is refused
  // only when both of its sizes are known and VIC would not make it.
  const auto refused = hm::derived_copy_refusal(5792, 3258, 320, 180);
  if (!refused || !has(*refused, "5792x3258 to 320x180") || !has(*refused, "more than 16 to 1")) {
    std::cerr << "A 320x180 ceiling: " << (refused ? *refused : std::string("not refused")) << '\n';
    ok = false;
  }
  const auto step_under = hm::derived_copy_refusal(5792, 3258, 362, 204);
  if (!step_under || !has(*step_under, "5792x3258 to 362x202")) {
    std::cerr << "A 362x204 ceiling: " << (step_under ? *step_under : std::string("not refused")) << '\n';
    ok = false;
  }
  const std::string too_large = hm::vic_refusal(16386, 2048, 8192, 1022);
  if (!has(too_large, "16386x2048 is larger than the 16384 on a side")) {
    std::cerr << "A source wider than VIC takes: " << too_large << '\n';
    ok = false;
  }
  if (hm::derived_copy_refusal(5792, 3258, 3840, 2160) || hm::derived_copy_refusal(5792, 3258, 364, 204) ||
      hm::derived_copy_refusal(6400, 3200, 400, 200) || hm::derived_copy_refusal(0, 0, 320, 180) ||
      hm::derived_copy_refusal(5792, 3258, 0, 0)) {
    std::cerr << "A derived copy was refused that VIC makes, or whose sizes are not known\n";
    ok = false;
  }
#endif

  // At the CAPS, in this build. The installer sets this build's converter for both depths; a frame is fitted
  // into the caps filter; and on the Jetson alone a conversion VIC does not take is an error on the bus that
  // names it, with nothing given to the caps filter.
  struct Case {
    const char* what;
    guint width, height;
    hm::EncoderDimensionLimits limits;
    bool vic; // Whether VIC takes it: the Jetson refuses the others.
    gint fitted_width, fitted_height; // What the caps filter is given where the frame is fitted.
    const char* named; // What the Jetson's error has to say.
  };
  const Case cases[] = {
      {"the 4K copy of the reference game's Program", 5792, 3258, {2, 2, 3840, 2160}, true, 3840, 2160, ""},
      {"exactly 16 to 1", 6400, 3200, {2, 2, 400, 200}, true, 400, 200, ""},
      {"past 16 to 1", 6400, 3200, {2, 2, 398, 198}, false, 396, 198, "6400x3200 to 396x198"},
      {"the smallest ceiling VIC makes of that Program", 5792, 3258, {2, 2, 364, 204}, true, 362, 204, ""},
      {"the ceiling one step under it", 5792, 3258, {2, 2, 362, 204}, false, 362, 202, "5792x3258 to 362x202"},
      {"a mobile ceiling of 320x180", 5792, 3258, {2, 2, 320, 180}, false, 320, 180, "5792x3258 to 320x180"},
      {"a source wider than 16384", 16386, 2048, {2, 2, 8192, 8192}, false, 8192, 1022, "16386x2048 is larger than"},
  };
  for (const Case& test : cases) {
    for (const bool main10 : {false, true}) {
      const AtTheCaps got = at_the_caps(test.width, test.height, test.limits, main10);
      const bool refused_here = kJetson && !test.vic;
      bool right = got.installed && got.compute_hw == kThisBuild;
      if (refused_here)
        right = right && has(got.error, "Archive cannot be converted") && has(got.error, test.named) &&
            got.width == 0 && got.height == 0;
      else
        right = right && got.error.empty() && got.width == test.fitted_width && got.height == test.fitted_height;
      if (!right) {
        std::cerr << test.what << (main10 ? ", Main10" : ", 8-bit") << ": installed " << got.installed
                  << ", compute-hw " << got.compute_hw << " (expected " << kThisBuild << "), caps filter " << got.width
                  << 'x' << got.height << ", error \"" << got.error << "\"; expected "
                  << (refused_here ? "an error that names it and no size" : "no error and the fitted size") << '\n';
        ok = false;
      }
    }
  }
  if (ok)
    std::cout << "Archive converter compute checks passed (this build: compute-hw " << kThisBuild
              << ", encoder output-io-mode " << kThisBuildIoMode << ", "
              << (kJetson ? "what VIC does not take is refused at the CAPS" : "no bound is checked") << ")\n";
  return ok ? 0 : 1;
}
