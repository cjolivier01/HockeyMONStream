// The HIP converter with nothing to do to the picture: caps that are the same on both of its sides, no
// crop, no flip and pass-through not disabled. It then hands each buffer on as it is. Such a converter
// reads no pixel and makes no pool, so it is asked for neither a named colorimetry nor a pool bound: the
// application's Program cropper bin has one between its play tracker and its cropper, with the device
// and the memory type as its only settings and caps that name no colorimetry.
//
// What it holds:
// - equal caps pass through with no colorimetry named and no bound set: the caps are taken, the buffer
//   that comes out is the buffer that went in, no allocation query leaves the converter and it has no
//   pool; with a colorimetry, and with a colorimetry and a bound, the same;
// - everything else is validated as before. Equal caps with pass-through disabled, with a crop or with a
//   flip, caps the element behind answers with another size, and caps that lack the fields the
//   converter writes into its own output are conversions: without a named colorimetry each is refused,
//   and one with a colorimetry and no bound is refused for the bound;
// - a conversion with both makes a picture of its own, from a pool it asked about;
// - a converter that passes through and is then given a crop is validated at its next buffer, where the
//   base class asks it for a pool and not for its caps again: without a bound it is refused for the
//   bound, with one for the colorimetry, and with both it converts;
// - the stitcher's blue-first ten-bit panorama is the one conversion whose caps need name no colorimetry,
//   because the stitcher's caps name none: with a bound it becomes RGBA of its own size, in a buffer of
//   the converter's pool; without a bound it is refused for the bound; and caps of it that do name a
//   colorimetry are held to the rule, so one that is not full-range RGB is refused;
// - a converter for a device that is not there does not start.
#include <gst/base/gstbasetransform.h>
#include <gst/gst.h>
#include <nvbufsurface.h>

#include <iostream>
#include <mutex>
#include <string>
#include <vector>

namespace {
constexpr int kWidth = 64, kHeight = 48;
constexpr char kColour[] = "HIP resampling requires explicit full-range RGB colorimetry";
constexpr char kBound[] = "HIP resampling requires configured output-buffers and pitch-linear device memory";
constexpr char kPool[] = "HIP output pool requires a configured output-buffers bound";

int checked = 0;
int failures = 0;

void Expect(bool condition, const std::string& what) {
  ++checked;
  if (!condition) {
    ++failures;
    std::cout << "FAILED: " << what << std::endl;
  }
}

// What GStreamer logs as an error: the converter says why it refuses caps there and nowhere else.
std::mutex logged_mutex;
std::vector<std::string> logged;

void OnLog(
    GstDebugCategory*,
    GstDebugLevel level,
    const gchar*,
    const gchar*,
    gint,
    GObject*,
    GstDebugMessage* message,
    gpointer) {
  if (level != GST_LEVEL_ERROR)
    return;
  std::lock_guard lock(logged_mutex);
  logged.emplace_back(gst_debug_message_get(message));
}

// The errors logged since the last call, as one text.
std::string TakeLogged() {
  std::lock_guard lock(logged_mutex);
  std::string all;
  for (const auto& line : logged)
    all += line + "\n";
  logged.clear();
  return all;
}

bool Has(const std::string& text, const char* words) {
  return text.find(words) != std::string::npos;
}

// The caps of a packed picture in device memory. `own_fields` adds the three fields the converter
// writes into its own output caps, with the values it writes for the test's settings: the stage before a
// converter fixes its caps with them where the converter is the element behind it.
GstCaps* Picture(int width, int height, const char* colorimetry, bool own_fields = true, const char* format = "RGBA") {
  GstCaps* caps = gst_caps_new_simple(
      "video/x-raw",
      "format",
      G_TYPE_STRING,
      format,
      "width",
      G_TYPE_INT,
      width,
      "height",
      G_TYPE_INT,
      height,
      "framerate",
      GST_TYPE_FRACTION,
      30,
      1,
      "pixel-aspect-ratio",
      GST_TYPE_FRACTION,
      1,
      1,
      "interlace-mode",
      G_TYPE_STRING,
      "progressive",
      "batch-size",
      G_TYPE_UINT,
      1u,
      nullptr);
  gst_caps_set_features(caps, 0, gst_caps_features_new("memory:NVMM", nullptr));
  GstStructure* fields = gst_caps_get_structure(caps, 0);
  if (colorimetry)
    gst_structure_set(fields, "colorimetry", G_TYPE_STRING, colorimetry, nullptr);
  if (own_fields)
    gst_structure_set(
        fields,
        "block-linear",
        G_TYPE_BOOLEAN,
        FALSE,
        "nvbuf-memory-type",
        G_TYPE_STRING,
        "nvbuf-mem-cuda-device",
        "gpu-id",
        G_TYPE_INT,
        0,
        nullptr);
  return caps;
}

// A buffer over a packed picture in the device's memory.
GstBuffer* Frame(NvBufSurfaceColorFormat format = NVBUF_COLOR_FORMAT_RGBA) {
  NvBufSurfaceCreateParams params{};
  params.gpuId = 0;
  params.width = kWidth;
  params.height = kHeight;
  params.colorFormat = format;
  params.memType = NVBUF_MEM_CUDA_DEVICE;
  params.layout = NVBUF_LAYOUT_PITCH;
  NvBufSurface* surface = nullptr;
  g_assert_cmpint(NvBufSurfaceCreate(&surface, 1, &params), ==, 0);
  surface->numFilled = 1;
  GstBuffer* buffer = gst_buffer_new_wrapped_full(
      GST_MEMORY_FLAG_READONLY, surface, sizeof(*surface), 0, sizeof(*surface), surface, [](gpointer data) {
        NvBufSurfaceDestroy(static_cast<NvBufSurface*>(data));
      });
  GST_BUFFER_PTS(buffer) = 0;
  return buffer;
}

// A converter between the test's two pads.
struct Stand {
  GstElement* converter = gst_element_factory_make("dsxvideoconvert", nullptr);
  GstPad* feeder = gst_pad_new("src", GST_PAD_SRC);
  GstPad* receiver = gst_pad_new("sink", GST_PAD_SINK);
  // What the pad behind the converter answers a caps query with; anything where it is null.
  GstCaps* takes = nullptr;
  // The allocation queries that reached the pad behind the converter, and the buffers.
  int allocations = 0;
  std::vector<GstBuffer*> received;

  Stand() {
    g_assert_nonnull(converter);
    gst_object_ref_sink(converter);
    gst_pad_set_element_private(receiver, this);
    gst_pad_set_chain_function(receiver, Keep);
    gst_pad_set_query_function(receiver, Answer);
    GstPad* in = gst_element_get_static_pad(converter, "sink");
    GstPad* out = gst_element_get_static_pad(converter, "src");
    g_assert_true(gst_pad_set_active(receiver, TRUE) && gst_pad_set_active(feeder, TRUE));
    g_assert_cmpint(gst_pad_link(feeder, in), ==, GST_PAD_LINK_OK);
    g_assert_cmpint(gst_pad_link(out, receiver), ==, GST_PAD_LINK_OK);
    gst_object_unref(in);
    gst_object_unref(out);
  }
  Stand(const Stand&) = delete;
  Stand& operator=(const Stand&) = delete;
  ~Stand() {
    gst_element_set_state(converter, GST_STATE_NULL);
    for (GstBuffer* buffer : received)
      gst_buffer_unref(buffer);
    for (GstPad* pad : {feeder, receiver}) {
      gst_pad_set_active(pad, FALSE);
      gst_object_unref(pad);
    }
    gst_clear_caps(&takes);
    gst_object_unref(converter);
  }

  bool Start() {
    return gst_element_set_state(converter, GST_STATE_PLAYING) == GST_STATE_CHANGE_SUCCESS;
  }
  // Opens the stream with `caps`, which it takes. Whether the converter took them: a pad keeps caps its
  // element refused for the next buffer and says nothing, so the converter's own pad is asked.
  bool Open(GstCaps* caps) {
    GstSegment segment;
    gst_segment_init(&segment, GST_FORMAT_TIME);
    gst_pad_push_event(feeder, gst_event_new_stream_start("pass-through-test"));
    gst_pad_push_event(feeder, gst_event_new_caps(caps));
    gst_pad_push_event(feeder, gst_event_new_segment(&segment));
    gst_caps_unref(caps);
    GstPad* in = gst_element_get_static_pad(converter, "sink");
    const bool taken = gst_pad_has_current_caps(in);
    gst_object_unref(in);
    return taken;
  }
  bool PassesThrough() const {
    return gst_base_transform_is_passthrough(GST_BASE_TRANSFORM(converter));
  }
  bool HasPool() const {
    GstBufferPool* pool = gst_base_transform_get_buffer_pool(GST_BASE_TRANSFORM(converter));
    if (pool)
      gst_object_unref(pool);
    return pool != nullptr;
  }

 private:
  static GstFlowReturn Keep(GstPad* pad, GstObject*, GstBuffer* buffer) {
    static_cast<Stand*>(gst_pad_get_element_private(pad))->received.push_back(buffer);
    return GST_FLOW_OK;
  }
  static gboolean Answer(GstPad* pad, GstObject* parent, GstQuery* query) {
    auto* self = static_cast<Stand*>(gst_pad_get_element_private(pad));
    switch (GST_QUERY_TYPE(query)) {
      case GST_QUERY_CAPS: {
        GstCaps* filter = nullptr;
        gst_query_parse_caps(query, &filter);
        GstCaps* caps = self->takes ? gst_caps_ref(self->takes) : gst_caps_new_any();
        if (filter) {
          GstCaps* both = gst_caps_intersect_full(filter, caps, GST_CAPS_INTERSECT_FIRST);
          gst_caps_unref(caps);
          caps = both;
        }
        gst_query_set_caps_result(query, caps);
        gst_caps_unref(caps);
        return TRUE;
      }
      case GST_QUERY_ACCEPT_CAPS:
        gst_query_set_accept_caps_result(query, TRUE);
        return TRUE;
      case GST_QUERY_ALLOCATION:
        // Not answered: a converter that makes pictures then makes its pool by itself.
        ++self->allocations;
        return FALSE;
      default:
        return gst_pad_query_default(pad, parent, query);
    }
  }
};

// Equal caps with nothing to do: the picture passes through.
void PassesThrough(const char* told, const char* colorimetry, guint bound) {
  const std::string say = std::string(told) + ": ";
  Stand stand;
  if (bound)
    g_object_set(stand.converter, "output-buffers", bound, nullptr);
  Expect(stand.Start(), say + "the converter starts");
  TakeLogged();
  Expect(stand.Open(Picture(kWidth, kHeight, colorimetry)), say + "the caps are taken");
  const std::string errors = TakeLogged();
  Expect(errors.empty(), say + "nothing is logged as an error: " + errors);
  Expect(stand.PassesThrough(), say + "the converter passes through");
  GstBuffer* frame = Frame();
  gst_buffer_ref(frame);
  const GstFlowReturn flow = gst_pad_push(stand.feeder, frame);
  Expect(flow == GST_FLOW_OK, say + "a buffer passes: " + gst_flow_get_name(flow));
  Expect(
      stand.received.size() == 1 && stand.received.front() == frame,
      say + "the buffer that comes out is the buffer that went in");
  gst_buffer_unref(frame);
  Expect(stand.allocations == 0, say + "no allocation query leaves the converter");
  Expect(!stand.HasPool(), say + "and it has no pool");
  Expect(TakeLogged().empty(), say + "nothing is logged while the buffer passes");
}

// What a refused converter is given besides its caps.
struct Refused {
  const char* told;
  const char* colorimetry;
  guint bound;
  // The size the element behind the converter takes; the input's where zero.
  int width, height;
  bool own_fields;
  const char* property;
  const char* value;
  const char* words;
};

void Refuses(const Refused& how) {
  const std::string say = std::string(how.told) + ": ";
  Stand stand;
  if (how.bound)
    g_object_set(stand.converter, "output-buffers", how.bound, nullptr);
  if (how.property)
    gst_util_set_object_arg(G_OBJECT(stand.converter), how.property, how.value);
  if (how.width)
    stand.takes = Picture(how.width, how.height, nullptr, false);
  Expect(stand.Start(), say + "the converter starts");
  TakeLogged();
  const bool taken = stand.Open(Picture(kWidth, kHeight, how.colorimetry, how.own_fields));
  const std::string errors = TakeLogged();
  Expect(!taken, say + "the caps are refused");
  Expect(Has(errors, how.words), say + "in the converter's words for it: " + errors);
  const GstFlowReturn flow = gst_pad_push(stand.feeder, Frame());
  Expect(
      flow == GST_FLOW_NOT_NEGOTIATED && stand.received.empty(),
      say + "and no buffer passes: " + gst_flow_get_name(flow));
  TakeLogged();
}

// A conversion with a colorimetry and a bound: a picture of the converter's own.
void Converts() {
  const std::string say = "a conversion to another size, with a colorimetry and a bound: ";
  Stand stand;
  g_object_set(stand.converter, "output-buffers", 2u, nullptr);
  stand.takes = Picture(kWidth / 2, kHeight / 2, nullptr, false);
  Expect(stand.Start(), say + "the converter starts");
  TakeLogged();
  Expect(stand.Open(Picture(kWidth, kHeight, "sRGB")), say + "the caps are taken");
  Expect(!stand.PassesThrough(), say + "the converter does not pass through");
  GstBuffer* frame = Frame();
  gst_buffer_ref(frame);
  const GstFlowReturn flow = gst_pad_push(stand.feeder, frame);
  const std::string errors = TakeLogged();
  Expect(flow == GST_FLOW_OK && errors.empty(), say + "a buffer is converted: " + gst_flow_get_name(flow) + errors);
  Expect(stand.received.size() == 1 && stand.received.front() != frame, say + "what comes out is another buffer");
  gst_buffer_unref(frame);
  if (stand.received.size() == 1) {
    GstMapInfo map = GST_MAP_INFO_INIT;
    const bool mapped = gst_buffer_map(stand.received.front(), &map, GST_MAP_READ);
    const auto* surface =
        mapped && map.size == sizeof(NvBufSurface) ? reinterpret_cast<const NvBufSurface*>(map.data) : nullptr;
    Expect(
        surface && surface->numFilled == 1 && surface->surfaceList[0].width == guint(kWidth / 2) &&
            surface->surfaceList[0].height == guint(kHeight / 2),
        say + "of the size the element behind takes");
    if (mapped)
      gst_buffer_unmap(stand.received.front(), &map);
  }
  Expect(stand.allocations > 0, say + "the converter asked the element behind about allocation");
  Expect(stand.HasPool(), say + "and has a pool");
}

// A converter that passes through is validated once it is given something to do. The base class does not
// ask it for unchanged caps again; it asks it for a pool.
void IsGivenACrop(const char* told, const char* colorimetry, guint bound, const char* words) {
  const std::string say = std::string(told) + ": ";
  Stand stand;
  if (bound)
    g_object_set(stand.converter, "output-buffers", bound, nullptr);
  Expect(
      stand.Start() && stand.Open(Picture(kWidth, kHeight, colorimetry)) && stand.PassesThrough(), say + "it passes");
  Expect(gst_pad_push(stand.feeder, Frame()) == GST_FLOW_OK && stand.received.size() == 1, say + "a buffer passes");
  TakeLogged();
  g_object_set(stand.converter, "src-crop", "0:0:32:24", nullptr);
  GstBuffer* frame = Frame();
  gst_buffer_ref(frame);
  const GstFlowReturn flow = gst_pad_push(stand.feeder, frame);
  const std::string errors = TakeLogged();
  if (words) {
    Expect(
        flow == GST_FLOW_NOT_NEGOTIATED && stand.received.size() == 1,
        say + "its next buffer does not pass: " + gst_flow_get_name(flow));
    Expect(Has(errors, words), say + "in the converter's words for what it lacks: " + errors);
  } else {
    Expect(flow == GST_FLOW_OK && errors.empty(), say + "its next buffer is converted: " + gst_flow_get_name(flow));
    Expect(
        stand.received.size() == 2 && stand.received.back() != frame && !stand.PassesThrough() && stand.HasPool(),
        say + "into a buffer of the converter's own pool");
  }
  gst_buffer_unref(frame);
}

// The stitcher's ten-bit panorama, blue first, into the RGBA the element behind takes. `words` is what
// the converter refuses it with, or null where it converts.
void TakesThePanorama(const char* told, const char* colorimetry, guint bound, const char* words) {
  const std::string say = std::string(told) + ": ";
  Stand stand;
  if (bound)
    g_object_set(stand.converter, "output-buffers", bound, nullptr);
  // The element behind names the format and no size, as the application's caps filter does.
  stand.takes = gst_caps_new_simple("video/x-raw", "format", G_TYPE_STRING, "RGBA", nullptr);
  gst_caps_set_features(stand.takes, 0, gst_caps_features_new("memory:NVMM", nullptr));
  Expect(stand.Start(), say + "the converter starts");
  TakeLogged();
  const bool taken = stand.Open(Picture(kWidth, kHeight, colorimetry, true, "BGR10A2_LE"));
  GstBuffer* frame = Frame(NVBUF_COLOR_FORMAT_BGRA_10_10_10_2_709);
  gst_buffer_ref(frame);
  const GstFlowReturn flow = gst_pad_push(stand.feeder, frame);
  const std::string errors = TakeLogged();
  if (words) {
    Expect(!taken, say + "the caps are refused");
    Expect(Has(errors, words), say + "in the converter's words for it: " + errors);
    Expect(
        flow == GST_FLOW_NOT_NEGOTIATED && stand.received.empty(),
        say + "and no buffer passes: " + gst_flow_get_name(flow));
  } else {
    Expect(taken && !stand.PassesThrough(), say + "the caps are taken for a conversion");
    Expect(flow == GST_FLOW_OK && errors.empty(), say + "a buffer is converted: " + gst_flow_get_name(flow) + errors);
    Expect(stand.received.size() == 1 && stand.received.front() != frame, say + "what comes out is another buffer");
    if (stand.received.size() == 1) {
      GstMapInfo map = GST_MAP_INFO_INIT;
      const bool mapped = gst_buffer_map(stand.received.front(), &map, GST_MAP_READ);
      const auto* surface =
          mapped && map.size == sizeof(NvBufSurface) ? reinterpret_cast<const NvBufSurface*>(map.data) : nullptr;
      Expect(
          surface && surface->numFilled == 1 && surface->surfaceList[0].width == guint(kWidth) &&
              surface->surfaceList[0].height == guint(kHeight) &&
              surface->surfaceList[0].colorFormat == NVBUF_COLOR_FORMAT_RGBA,
          say + "RGBA of the panorama's own size");
      if (mapped)
        gst_buffer_unmap(stand.received.front(), &map);
    }
    Expect(stand.HasPool(), say + "from the converter's pool");
    // What the converter says of its output names the colorimetry that was named to it, and none where
    // none was: it invents no colour for a panorama whose frames carry their own.
    GstPad* out = gst_element_get_static_pad(stand.converter, "src");
    GstCaps* said = gst_pad_get_current_caps(out);
    const gchar* named = said ? gst_structure_get_string(gst_caps_get_structure(said, 0), "colorimetry") : nullptr;
    Expect(
        said && (colorimetry ? named && g_str_equal(named, colorimetry) : !named),
        say + "its output's caps name the colorimetry it was given, or none: " + (named ? named : "none"));
    gst_clear_caps(&said);
    gst_object_unref(out);
  }
  gst_buffer_unref(frame);
  TakeLogged();
}

void DoesNotStart() {
  Stand stand;
  g_object_set(stand.converter, "gpu-id", 97u, nullptr);
  Expect(!stand.Start(), "a converter for a device that is not there does not start");
  TakeLogged();
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  if (argc != 2) {
    std::cout << "usage: " << argv[0] << " libgstdsxvideoconvert.so" << std::endl;
    return 2;
  }
  GError* error = nullptr;
  GstPlugin* plugin = gst_plugin_load_file(argv[1], &error);
  if (!plugin) {
    std::cout << "FAILED: " << (error ? error->message : "the plugin does not load") << std::endl;
    return 1;
  }
  gst_debug_set_default_threshold(GST_LEVEL_ERROR);
  gst_debug_add_log_function(OnLog, nullptr, nullptr);

  PassesThrough("equal caps, no colorimetry, no bound", nullptr, 0);
  PassesThrough("equal caps with a colorimetry, no bound", "sRGB", 0);
  PassesThrough("equal caps with a colorimetry and a bound", "sRGB", 2);

  const Refused refused[] = {
      {"equal caps, pass-through disabled", nullptr, 2, 0, 0, true, "disable-passthrough", "true", kColour},
      {"equal caps with a crop of the source", nullptr, 2, 0, 0, true, "src-crop", "0:0:32:24", kColour},
      {"equal caps with a crop of the destination", nullptr, 2, 0, 0, true, "dest-crop", "0:0:32:24", kColour},
      {"equal caps with a flip", nullptr, 2, 0, 0, true, "flip-method", "2", kColour},
      {"another size behind, no colorimetry", nullptr, 2, kWidth / 2, kHeight / 2, true, nullptr, nullptr, kColour},
      {"another size behind, a colorimetry, no bound",
       "sRGB",
       0,
       kWidth / 2,
       kHeight / 2,
       true,
       nullptr,
       nullptr,
       kBound},
      {"caps without the converter's own fields", nullptr, 2, 0, 0, false, nullptr, nullptr, kColour},
      {"equal caps, pass-through disabled, a colorimetry, no bound",
       "sRGB",
       0,
       0,
       0,
       true,
       "disable-passthrough",
       "true",
       kBound},
  };
  for (const Refused& how : refused)
    Refuses(how);
  Converts();
  IsGivenACrop("a passing converter with no colorimetry and no bound, given a crop", nullptr, 0, kPool);
  IsGivenACrop("a passing converter with no colorimetry and a bound, given a crop", nullptr, 2, kColour);
  IsGivenACrop("a passing converter with a colorimetry and no bound, given a crop", "sRGB", 0, kPool);
  IsGivenACrop("a passing converter with a colorimetry and a bound, given a crop", "sRGB", 2, nullptr);
  TakesThePanorama("the ten-bit panorama, no colorimetry, a bound", nullptr, 1, nullptr);
  TakesThePanorama("the ten-bit panorama with a colorimetry and a bound", "sRGB", 1, nullptr);
  TakesThePanorama("the ten-bit panorama, no colorimetry, no bound", nullptr, 0, kBound);
  TakesThePanorama("the ten-bit panorama with a limited-range colorimetry", "bt709", 1, kColour);
  DoesNotStart();

  gst_object_unref(plugin);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
