// The stitcher's own preview sink, through the bin builder that asks for it.
//
// create_hmstitcher_bin gives a stitcher that shows its output itself a preview branch at its output tee:
// `ui_preview` without `preview_tap_only`. The branch is the backend's (deepstream_dsfieldmask.h); this
// program is linked with NVIDIA's, deepstream_hmstitcher_preview.cpp. Held here: when the builder asks for the
// branch and when it does not; the six elements, their names, what is set on them and how they hang at the
// tee; the bin's six records; and the builder's words and its failure where the branch cannot be made.
//
// Nothing is started. The stitcher's plugin is the build's own and the converter's is the SDK's. It needs no
// GPU and passes the same without one. GStreamer's plugin scanner and this process ask for the NVIDIA device's
// files with those plugins loaded, and on a host with a device they open them: a trace of the test shows it.
#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"

#include <gst/gst.h>
#include <nvbufsurface.h>

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>

GST_DEBUG_CATEGORY(NVDS_APP);

namespace {

int failures = 0;

void expect(bool condition, const std::string& message) {
  if (condition)
    return;
  ++failures;
  std::cerr << "FAILED: " << message << '\n';
}

// GLib's warnings and critical messages, counted: a bin that is built right gives none. A property's name
// that an element does not have gives one and leaves the pairs after it in the same call unset.
std::atomic<int> glib_messages{0};
std::string last_glib_message;
GLogWriterOutput count_messages(GLogLevelFlags level, const GLogField* fields, gsize count, gpointer) {
  if ((level & (G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL)) != 0) {
    ++glib_messages;
    for (gsize i = 0; i < count; ++i) {
      if (std::string(fields[i].key) == "MESSAGE" && fields[i].value) {
        const char* text = static_cast<const char*>(fields[i].value);
        last_glib_message = fields[i].length < 0 ? std::string(text) : std::string(text, fields[i].length);
      }
    }
  }
  return g_log_writer_default(level, fields, count, nullptr);
}

std::string printed;
void keep_print(const gchar* text) {
  printed += text;
}
std::string take() {
  std::string text;
  text.swap(printed);
  return text;
}

std::string factory_of(GstElement* element) {
  GstElementFactory* factory = element ? gst_element_get_factory(element) : nullptr;
  return factory ? gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(factory)) : "";
}

GstElement* child(GstElement* parent, const char* name) {
  GstElement* found = gst_bin_get_by_name(GST_BIN(parent), name);
  if (found)
    gst_object_unref(found);
  return found;
}

// The element behind `element`'s source pad `pad`, borrowed.
GstElement* behind(GstElement* element, const char* pad = "src") {
  GstPad* out = gst_element_get_static_pad(element, pad);
  GstPad* peer = out ? gst_pad_get_peer(out) : nullptr;
  GstElement* owner = nullptr;
  if (peer) {
    GstObject* parent = GST_OBJECT_PARENT(peer);
    owner = GST_IS_ELEMENT(parent) ? GST_ELEMENT(parent) : nullptr;
    gst_object_unref(peer);
  }
  if (out)
    gst_object_unref(out);
  return owner;
}

std::string text_property(GstElement* element, const char* name) {
  gchar* value = nullptr;
  g_object_get(element, name, &value, nullptr);
  const std::string text = value ? value : "";
  g_free(value);
  return text;
}
guint number_property(GstElement* element, const char* name) {
  guint value = 0;
  g_object_get(element, name, &value, nullptr);
  return value;
}
gint signed_property(GstElement* element, const char* name) {
  gint value = 0;
  g_object_get(element, name, &value, nullptr);
  return value;
}
bool flag_property(GstElement* element, const char* name) {
  gboolean value = FALSE;
  g_object_get(element, name, &value, nullptr);
  return value != FALSE;
}
guint64 wide_property(GstElement* element, const char* name) {
  guint64 value = 0;
  g_object_get(element, name, &value, nullptr);
  return value;
}
std::string caps_property(GstElement* element) {
  GstCaps* caps = nullptr;
  g_object_get(element, "caps", &caps, nullptr);
  gchar* text = caps ? gst_caps_to_string(caps) : nullptr;
  const std::string result = text ? text : "";
  g_free(text);
  if (caps)
    gst_caps_unref(caps);
  return result;
}

// The stitcher's bin for a launch with these two flags, on device 2.
struct Built {
  std::unique_ptr<HmStitcherConfig> config = std::make_unique<HmStitcherConfig>();
  HmStitcherBin bin;
  bool made{false};

  Built(bool ui_preview, bool preview_tap_only) {
    config->gpu_id = 2;
    config->ui_preview = ui_preview;
    config->preview_tap_only = preview_tap_only;
    made = create_hmstitcher_bin(config.get(), &bin, /*lossless_nvstreammux=*/TRUE, /*native_source_conversion=*/TRUE);
  }
  ~Built() {
    if (bin.bin)
      gst_object_unref(bin.bin);
  }
};

bool no_preview(const HmStitcherBin& bin) {
  return !bin.preview_queue && !bin.preview_ingress_isolation && !bin.preview_isolation && !bin.preview_converter &&
      !bin.preview_caps_filter && !bin.preview_sink;
}

} // namespace

int main(int argc, char** argv) {
  g_log_set_writer_func(count_messages, nullptr, nullptr);
  gst_init(&argc, &argv);
  if (argc != 3) {
    std::cerr << "Expected the built videoprep plugin's path and the configuration's root\n";
    return 1;
  }
  GError* error = nullptr;
  GstPlugin* plugin = gst_plugin_load_file(argv[1], &error);
  if (!plugin) {
    std::cerr << "Could not load videoprep: " << (error ? error->message : "unknown error") << '\n';
    g_clear_error(&error);
    return 1;
  }
  gst_object_unref(plugin);
  gst_registry_scan_path(gst_registry_get(), "/opt/nvidia/deepstream/deepstream/lib/gst-plugins");
  const std::string config_root = std::filesystem::absolute(std::filesystem::path(argv[2]).parent_path()).string();
  g_setenv("HM_CONFIG_ROOT", config_root.c_str(), TRUE);
  g_unsetenv("DISPLAY");
  g_set_print_handler(keep_print);

  {
    // The stitcher shows its output itself.
    const int messages_before = glib_messages.load();
    Built built(/*ui_preview=*/true, /*preview_tap_only=*/false);
    const std::string said = take();
    expect(built.made, "the bin with a preview sink of its own is made: " + said);
    expect(
        glib_messages.load() == messages_before,
        "the bin is made without a warning or a critical message of GLib's: " + last_glib_message);
    if (built.made) {
      const HmStitcherBin& bin = built.bin;
      expect(said.empty(), "and says nothing: " + said);
      const struct {
        GstElement* element;
        const char* name;
        const char* factory;
      } branch[] = {
          {bin.preview_ingress_isolation, "hmstitcher_preview_ingress_isolation", "hmpreviewisolation"},
          {bin.preview_queue, "hmstitcher_preview_queue", "queue"},
          {bin.preview_isolation, "hmstitcher_preview_isolation", "hmpreviewisolation"},
          {bin.preview_converter, "hmstitcher_preview_converter", "nvvideoconvert"},
          {bin.preview_caps_filter, "hmstitcher_preview_caps", "capsfilter"},
          {bin.preview_sink, "hmstitcher_preview_sink", "hmgpupreviewsink"},
      };
      GstElement* previous = nullptr;
      for (const auto& part : branch) {
        expect(part.element != nullptr, std::string("the bin records ") + part.name);
        if (!part.element)
          continue;
        expect(
            child(bin.bin, part.name) == part.element, std::string(part.name) + " stands in the bin under that name");
        expect(
            factory_of(part.element) == part.factory,
            std::string(part.name) + " is a " + part.factory + ": " + factory_of(part.element));
        if (previous)
          expect(behind(previous) == part.element, std::string(part.name) + " follows the element before it");
        previous = part.element;
      }
      expect(bin.output_tee && factory_of(bin.output_tee) == "tee", "the stitcher's output goes through a tee");
      if (bin.output_tee && bin.preview_ingress_isolation && bin.preview_sink) {
        // The tee's first pad is the bin's own output; the preview hangs at the second.
        expect(
            behind(bin.output_tee, "src_1") == bin.preview_ingress_isolation,
            "the preview's ingress gate hangs at the tee's second pad");
        expect(g_list_length(bin.output_tee->srcpads) == 2, "the tee has the bin's output and the preview");
        for (GstElement* gate : {bin.preview_ingress_isolation, bin.preview_isolation}) {
          expect(text_property(gate, "channel") == "stitched", "a gate is the Stitched channel's");
          expect(!flag_property(gate, "active"), "a gate starts closed");
        }
        expect(text_property(bin.preview_sink, "channel") == "stitched", "the sink is the Stitched channel's");
        expect(number_property(bin.preview_sink, "gpu-id") == 2, "the sink is on the stitcher's device");
        expect(
            !flag_property(bin.preview_sink, "sync") && !flag_property(bin.preview_sink, "async") &&
                !flag_property(bin.preview_sink, "qos") && !flag_property(bin.preview_sink, "enable-last-sample"),
            "the sink keeps no time, does not preroll, drops nothing for lateness and retains no picture");
        expect(signed_property(bin.preview_queue, "leaky") == 2, "the queue drops the older picture");
        expect(number_property(bin.preview_queue, "max-size-buffers") == 1, "the queue holds one picture");
        expect(
            number_property(bin.preview_queue, "max-size-bytes") == 0 &&
                wide_property(bin.preview_queue, "max-size-time") == 0,
            "the queue is bounded by pictures alone");
        expect(
            caps_property(bin.preview_caps_filter) == "video/x-raw(memory:NVMM), format=(string)RGBA",
            "the preview's bounds are configured, which first asks for RGBA in the device's memory: " +
                caps_property(bin.preview_caps_filter));
        expect(number_property(bin.preview_converter, "gpu-id") == 2, "the converter is on the stitcher's device");
        expect(
            signed_property(bin.preview_converter, "nvbuf-memory-type") == NVBUF_MEM_CUDA_DEVICE,
            "the converter's pictures are in the device's memory: " +
                std::to_string(signed_property(bin.preview_converter, "nvbuf-memory-type")));
        expect(
            number_property(bin.preview_converter, "output-buffers") == 1,
            "the converter keeps one picture: " +
                std::to_string(number_property(bin.preview_converter, "output-buffers")));
#if defined(__aarch64__) && !defined(AARCH64_IS_SBSA)
        expect(
            signed_property(bin.preview_converter, "compute-hw") == 1,
            "on the Jetson the converter computes on the GPU: " +
                std::to_string(signed_property(bin.preview_converter, "compute-hw")));
#endif
      }
    }
  }
  {
    // A launch whose preview is attached to the tee later: the tee, and no sink of the stitcher's own.
    Built built(/*ui_preview=*/true, /*preview_tap_only=*/true);
    const std::string said = take();
    expect(built.made, "the bin with the tee alone is made: " + said);
    expect(built.bin.output_tee != nullptr, "it has the output tee");
    expect(no_preview(built.bin), "it has no preview sink of its own");
    if (built.bin.bin)
      expect(!child(built.bin.bin, "hmstitcher_preview_sink"), "no preview element stands in it");
  }
  {
    Built built(/*ui_preview=*/false, /*preview_tap_only=*/false);
    take();
    expect(
        built.made && !built.bin.output_tee && no_preview(built.bin),
        "a stitcher that shows nothing has neither the tee nor a preview");
  }
  {
    // The configuration that bounds the preview cannot be read: the branch is not made, the builder says so
    // under its own name, and fails.
    g_setenv("HM_CONFIG_ROOT", "/nonexistent/hstream-config", TRUE);
    Built built(/*ui_preview=*/true, /*preview_tap_only=*/false);
    g_setenv("HM_CONFIG_ROOT", config_root.c_str(), TRUE);
    const std::string said = take();
    expect(!built.made, "without the preview's bounds the bin is not made");
    const size_t first = said.find("** ERROR: <create_hmstitcher_bin:");
    const size_t reason = said.find(">: Could not configure native stitching preview dimensions\n");
    const size_t last = said.rfind("** ERROR: <create_hmstitcher_bin:");
    const size_t failed = said.rfind(">: create_hmstitcher_bin failed\n");
    expect(
        first != std::string::npos && reason != std::string::npos && first < reason && reason < last && last < failed &&
            failed + 32 == said.size(),
        "the reason and then the builder's failure are said, both under the builder's name: " + said);
  }

  g_set_print_handler(nullptr);
  if (failures) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  std::cout << "the stitcher's own preview sink: ok\n";
  return 0;
}
