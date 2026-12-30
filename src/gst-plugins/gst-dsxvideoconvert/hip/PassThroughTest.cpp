// The HIP converter with nothing to do to the picture: caps that say one picture on both of its sides, no
// crop, no flip and pass-through not disabled. It then hands each buffer on as it is. Such a converter
// reads no pixel and makes no pool, so it is asked for neither a named colorimetry nor a pool bound: the
// application's Program cropper bin has one between its play tracker and its cropper, with the device
// and the memory type as its only settings and caps that name no colorimetry.
//
// The converter writes four fields of its own into its output caps: `interlace-mode`, `block-linear`, the
// memory type and the device. Caps that leave out the first two say the same picture as caps that name
// them `progressive` and `false` (PassThroughCaps.h): the play tracker says such caps once the stitcher
// before it has sized its canvas and said its caps again.
//
// What it holds:
// - equal caps pass through with no colorimetry named and no bound set: the caps are taken, the buffer
//   that comes out is the buffer that went in, no allocation query leaves the converter and it has no
//   pool; with a colorimetry, and with a colorimetry and a bound, the same;
// - caps without `interlace-mode`, without `block-linear` and without both pass through likewise, and
//   the converter's output caps name both;
// - a converter that passes equal caps through and is then handed the same picture's caps without the
//   two fields takes them and goes on passing every buffer through, with nothing logged, no allocation
//   query and no pool; handed caps the element behind takes in another size instead, it refuses them and
//   the next buffer;
// - everything else is validated as before. Equal caps, and caps without the two fields, with
//   pass-through disabled, with a crop or with a flip, caps the element behind answers with another
//   size, caps that name no memory type or no device, and caps without the two fields where a
//   block-linear output is asked for are conversions: without a named colorimetry each is refused, and
//   one with a colorimetry and no bound, or with a block-linear output, is refused for the bound;
// - a conversion with both makes a picture of its own, from a pool it asked about, and refuses a
//   surface whose descriptor names another device;
// - a converter that passes through and is then given a crop or a flip is validated at its next buffer,
//   where the base class asks it for a pool and not for its caps again: without a bound it is refused
//   for the bound, with one for the colorimetry, and with both it converts; the same where the caps it
//   passed through left the two fields out;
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

// The four fields the converter writes into its own output caps, as caps before it may name them.
enum : unsigned { kInterlace = 1, kLinear = 2, kMemory = 4, kDevice = 8 };
// Every one of them: the stage before a converter fixes its caps with them where it has the converter's
// answer in hand.
constexpr unsigned kEvery = kInterlace | kLinear | kMemory | kDevice;
// The memory type and the device alone: what a stage names that fixes its caps by itself.
constexpr unsigned kWhere = kMemory | kDevice;

// The caps of a packed picture in device memory. `fields` says which of the converter's own fields they
// name, with the values the converter writes for the test's settings.
GstCaps* Picture(
    int width,
    int height,
    const char* colorimetry,
    unsigned fields = kEvery,
    const char* format = "RGBA") {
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
      "batch-size",
      G_TYPE_UINT,
      1u,
      nullptr);
  gst_caps_set_features(caps, 0, gst_caps_features_new("memory:NVMM", nullptr));
  GstStructure* named = gst_caps_get_structure(caps, 0);
  if (colorimetry)
    gst_structure_set(named, "colorimetry", G_TYPE_STRING, colorimetry, nullptr);
  if (fields & kInterlace)
    gst_structure_set(named, "interlace-mode", G_TYPE_STRING, "progressive", nullptr);
  if (fields & kLinear)
    gst_structure_set(named, "block-linear", G_TYPE_BOOLEAN, FALSE, nullptr);
  if (fields & kMemory)
    gst_structure_set(named, "nvbuf-memory-type", G_TYPE_STRING, "nvbuf-mem-cuda-device", nullptr);
  if (fields & kDevice)
    gst_structure_set(named, "gpu-id", G_TYPE_INT, 0, nullptr);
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

// The same picture under a descriptor that names another device than the converter's. The picture stays
// where it is: only what the descriptor says of it differs.
GstBuffer* FrameSaidToBeElsewhere() {
  GstBuffer* real = Frame();
  GstMapInfo map = GST_MAP_INFO_INIT;
  g_assert_true(gst_buffer_map(real, &map, GST_MAP_READ));
  auto* said = static_cast<NvBufSurface*>(g_memdup2(map.data, sizeof(NvBufSurface)));
  gst_buffer_unmap(real, &map);
  said->gpuId = 1;
  GstBuffer* buffer =
      gst_buffer_new_wrapped_full(GST_MEMORY_FLAG_READONLY, said, sizeof(*said), 0, sizeof(*said), said, g_free);
  // The picture lives as long as the descriptor that names it.
  gst_mini_object_set_qdata(
      GST_MINI_OBJECT(buffer), g_quark_from_static_string("pass-through-test-picture"), real, [](gpointer data) {
        gst_buffer_unref(static_cast<GstBuffer*>(data));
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
  // Hands the open stream other caps, which it takes, as a stage that fixes its caps again does. Whether
  // the converter took them: its pad then holds them.
  bool Again(GstCaps* caps) {
    gst_pad_push_event(feeder, gst_event_new_caps(caps));
    GstCaps* held = Caps("sink");
    const bool taken = held && gst_caps_is_equal(held, caps);
    gst_clear_caps(&held);
    gst_caps_unref(caps);
    return taken;
  }
  // The caps one of the converter's pads holds; null where it holds none.
  GstCaps* Caps(const char* pad_name) const {
    GstPad* pad = gst_element_get_static_pad(converter, pad_name);
    GstCaps* caps = gst_pad_get_current_caps(pad);
    gst_object_unref(pad);
    return caps;
  }
  // Whether the converter's output caps name `interlace-mode` and `block-linear`, as it always writes them.
  bool OutputNamesBoth() const {
    GstCaps* caps = Caps("src");
    const GstStructure* named = caps ? gst_caps_get_structure(caps, 0) : nullptr;
    const bool both =
        named && gst_structure_has_field(named, "interlace-mode") && gst_structure_has_field(named, "block-linear");
    gst_clear_caps(&caps);
    return both;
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

// Caps of one picture with nothing to do: the picture passes through.
void PassesThrough(const char* told, const char* colorimetry, guint bound, unsigned fields = kEvery) {
  const std::string say = std::string(told) + ": ";
  Stand stand;
  if (bound)
    g_object_set(stand.converter, "output-buffers", bound, nullptr);
  Expect(stand.Start(), say + "the converter starts");
  TakeLogged();
  Expect(stand.Open(Picture(kWidth, kHeight, colorimetry, fields)), say + "the caps are taken");
  const std::string errors = TakeLogged();
  Expect(errors.empty(), say + "nothing is logged as an error: " + errors);
  Expect(stand.PassesThrough(), say + "the converter passes through");
  Expect(stand.OutputNamesBoth(), say + "its output caps name interlace-mode and block-linear");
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
  // Which of the converter's own fields the caps name.
  unsigned fields;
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
    stand.takes = Picture(how.width, how.height, nullptr, kInterlace);
  Expect(stand.Start(), say + "the converter starts");
  TakeLogged();
  const bool taken = stand.Open(Picture(kWidth, kHeight, how.colorimetry, how.fields));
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
  stand.takes = Picture(kWidth / 2, kHeight / 2, nullptr, kInterlace);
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
  // A converter that makes a picture reads the surface it is handed, and one whose descriptor names
  // another device is none of its own.
  TakeLogged();
  const GstFlowReturn elsewhere = gst_pad_push(stand.feeder, FrameSaidToBeElsewhere());
  Expect(
      elsewhere == GST_FLOW_ERROR && stand.received.size() == 1,
      say + "a surface whose descriptor names another device is refused: " + gst_flow_get_name(elsewhere));
  TakeLogged();
}

// A converter that passes a picture through and is handed caps again, as a stage before it that has
// sized its picture says them again: first with every field of the converter's own, then `then`.
// `behind` is the size the element behind takes from then on, or zero for the picture's own.
void IsHandedCapsAgain(const char* told, unsigned then, int behind_width, int behind_height) {
  const std::string say = std::string(told) + ": ";
  Stand stand;
  Expect(stand.Start() && stand.Open(Picture(kWidth, kHeight, nullptr)) && stand.PassesThrough(), say + "it passes");
  GstBuffer* first = Frame();
  gst_buffer_ref(first);
  Expect(
      gst_pad_push(stand.feeder, first) == GST_FLOW_OK && stand.received.size() == 1 && stand.received.front() == first,
      say + "a buffer passes as it is");
  gst_buffer_unref(first);
  TakeLogged();
  if (behind_width)
    stand.takes = Picture(behind_width, behind_height, nullptr, kInterlace);
  const bool taken = stand.Again(Picture(kWidth, kHeight, nullptr, then));
  const std::string errors = TakeLogged();
  GstBuffer* next = Frame();
  gst_buffer_ref(next);
  const GstFlowReturn flow = gst_pad_push(stand.feeder, next);
  if (behind_width) {
    Expect(!taken, say + "the caps are refused");
    Expect(Has(errors, kColour), say + "in the converter's words for a conversion without a colorimetry: " + errors);
    Expect(
        flow == GST_FLOW_NOT_NEGOTIATED && stand.received.size() == 1,
        say + "and the next buffer does not pass: " + gst_flow_get_name(flow));
  } else {
    Expect(taken, say + "the caps are taken");
    Expect(errors.empty(), say + "nothing is logged as an error: " + errors);
    Expect(stand.PassesThrough(), say + "the converter goes on passing through");
    Expect(stand.OutputNamesBoth(), say + "its output caps name interlace-mode and block-linear as before");
    Expect(
        flow == GST_FLOW_OK && stand.received.size() == 2 && stand.received.back() == next,
        say + "the next buffer comes out as it went in: " + gst_flow_get_name(flow));
    Expect(stand.allocations == 0, say + "no allocation query leaves the converter");
    Expect(!stand.HasPool(), say + "and it has no pool");
    Expect(TakeLogged().empty(), say + "nothing is logged while the buffer passes");
  }
  gst_buffer_unref(next);
  TakeLogged();
}

// A converter that passes through is validated once it is given something to do: a crop, or `property`
// set to `value`. The base class does not ask it for unchanged caps again; it asks it for a pool.
// `fields` says which of the converter's own fields the caps it passed through name.
void IsGivenACrop(
    const char* told,
    const char* colorimetry,
    guint bound,
    const char* words,
    unsigned fields = kEvery,
    const char* property = "src-crop",
    const char* value = "0:0:32:24") {
  const std::string say = std::string(told) + ": ";
  Stand stand;
  if (bound)
    g_object_set(stand.converter, "output-buffers", bound, nullptr);
  Expect(
      stand.Start() && stand.Open(Picture(kWidth, kHeight, colorimetry, fields)) && stand.PassesThrough(),
      say + "it passes");
  Expect(gst_pad_push(stand.feeder, Frame()) == GST_FLOW_OK && stand.received.size() == 1, say + "a buffer passes");
  TakeLogged();
  gst_util_set_object_arg(G_OBJECT(stand.converter), property, value);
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
  const bool taken = stand.Open(Picture(kWidth, kHeight, colorimetry, kEvery, "BGR10A2_LE"));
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
  PassesThrough("caps without interlace-mode and block-linear, no colorimetry, no bound", nullptr, 0, kWhere);
  PassesThrough("caps without interlace-mode, no colorimetry, no bound", nullptr, 0, kWhere | kLinear);
  PassesThrough("caps without block-linear, no colorimetry, no bound", nullptr, 0, kWhere | kInterlace);
  PassesThrough("caps without interlace-mode and block-linear, a colorimetry and a bound", "sRGB", 2, kWhere);
  IsHandedCapsAgain("a passing converter handed the same picture's caps without the two fields", kWhere, 0, 0);
  IsHandedCapsAgain(
      "a passing converter handed the same picture's caps without interlace-mode", kWhere | kLinear, 0, 0);
  IsHandedCapsAgain(
      "a passing converter handed the same picture's caps without block-linear", kWhere | kInterlace, 0, 0);
  IsHandedCapsAgain("a passing converter handed its caps again as they were", kEvery, 0, 0);
  IsHandedCapsAgain(
      "a passing converter handed caps the element behind takes in another size", kWhere, kWidth / 2, kHeight / 2);

  const Refused refused[] = {
      {"equal caps, pass-through disabled", nullptr, 2, 0, 0, kEvery, "disable-passthrough", "true", kColour},
      {"equal caps with a crop of the source", nullptr, 2, 0, 0, kEvery, "src-crop", "0:0:32:24", kColour},
      {"equal caps with a crop of the destination", nullptr, 2, 0, 0, kEvery, "dest-crop", "0:0:32:24", kColour},
      {"equal caps with a flip", nullptr, 2, 0, 0, kEvery, "flip-method", "2", kColour},
      {"another size behind, no colorimetry", nullptr, 2, kWidth / 2, kHeight / 2, kEvery, nullptr, nullptr, kColour},
      {"another size behind, a colorimetry, no bound",
       "sRGB",
       0,
       kWidth / 2,
       kHeight / 2,
       kEvery,
       nullptr,
       nullptr,
       kBound},
      {"caps that name no block-linear, memory type or device",
       nullptr,
       2,
       0,
       0,
       kInterlace,
       nullptr,
       nullptr,
       kColour},
      {"caps that name no memory type", nullptr, 2, 0, 0, kEvery & ~kMemory, nullptr, nullptr, kColour},
      {"caps that name no device", nullptr, 2, 0, 0, kEvery & ~kDevice, nullptr, nullptr, kColour},
      {"equal caps, pass-through disabled, a colorimetry, no bound",
       "sRGB",
       0,
       0,
       0,
       kEvery,
       "disable-passthrough",
       "true",
       kBound},
      {"caps without the two fields, pass-through disabled",
       nullptr,
       2,
       0,
       0,
       kWhere,
       "disable-passthrough",
       "true",
       kColour},
      {"caps without the two fields with a crop of the source",
       nullptr,
       2,
       0,
       0,
       kWhere,
       "src-crop",
       "0:0:32:24",
       kColour},
      {"caps without the two fields with a crop of the destination",
       nullptr,
       2,
       0,
       0,
       kWhere,
       "dest-crop",
       "0:0:32:24",
       kColour},
      {"caps without the two fields with a flip", nullptr, 2, 0, 0, kWhere, "flip-method", "2", kColour},
      {"caps without the two fields, another size behind",
       nullptr,
       2,
       kWidth / 2,
       kHeight / 2,
       kWhere,
       nullptr,
       nullptr,
       kColour},
      {"caps without the two fields, a crop, a colorimetry, no bound",
       "sRGB",
       0,
       0,
       0,
       kWhere,
       "src-crop",
       "0:0:32:24",
       kBound},
      {"caps without the two fields where a block-linear output is asked, no colorimetry",
       nullptr,
       2,
       0,
       0,
       kWhere,
       "bl-output",
       "true",
       kColour},
      {"caps without the two fields where a block-linear output is asked, a colorimetry and a bound",
       "sRGB",
       2,
       0,
       0,
       kWhere,
       "bl-output",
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
  IsGivenACrop(
      "a converter passing caps without the two fields, no colorimetry, no bound, given a crop",
      nullptr,
      0,
      kPool,
      kWhere);
  IsGivenACrop(
      "a converter passing caps without the two fields, no colorimetry, a bound, given a crop",
      nullptr,
      2,
      kColour,
      kWhere);
  IsGivenACrop(
      "a converter passing caps without the two fields, a colorimetry and a bound, given a crop",
      "sRGB",
      2,
      nullptr,
      kWhere);
  IsGivenACrop(
      "a passing converter with no colorimetry and a bound, given a flip",
      nullptr,
      2,
      kColour,
      kEvery,
      "flip-method",
      "2");
  IsGivenACrop(
      "a converter passing caps without the two fields, no colorimetry, a bound, given a flip",
      nullptr,
      2,
      kColour,
      kWhere,
      "flip-method",
      "2");
  TakesThePanorama("the ten-bit panorama, no colorimetry, a bound", nullptr, 1, nullptr);
  TakesThePanorama("the ten-bit panorama with a colorimetry and a bound", "sRGB", 1, nullptr);
  TakesThePanorama("the ten-bit panorama, no colorimetry, no bound", nullptr, 0, kBound);
  TakesThePanorama("the ten-bit panorama with a limited-range colorimetry", "bt709", 1, kColour);
  DoesNotStart();

  gst_object_unref(plugin);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
