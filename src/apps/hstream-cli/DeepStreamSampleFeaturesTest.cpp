// NVIDIA's side of the sample features' seam, DeepStreamSampleFeatures.cpp, linked with
// deepstream_app.cpp as the NVIDIA application links it: that the side registers itself, and what
// each of its eight hooks does on each branch. The hooks are reached as the application reaches
// them, through the registered table, and the custom messages through the bus's dispatch.
//
// The SDK's own pieces are real and never started: its custom messages, its nvmsgconv and
// nvmultiurisrcbin elements. The broker is the stand-in adaptor this test is given, which reaches
// nothing and writes down what it was asked. The test needs no GPU.
//
// What the code under test frees is seen through its own calls of g_free(): this program's link
// hands those of the sources it compiles to __wrap_g_free() below (the build file's --wrap), and
// GLib's own and every library's go where they always went.

#include "src/apps/hstream-cli/SampleFeatureHooks.h"

#include "src/apps/hstream-cli/deepstream_app.h"

#include <gst/gst.h>

#include <gst-nvdscommonconfig.h>
#include <gst-nvdscustommessage.h>

#include <dirent.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

GST_DEBUG_CATEGORY(NVDS_APP);

namespace {

using hm::application::SampleFeatureHooks;

void Check(bool value, const std::string& what) {
  if (!value) {
    throw std::runtime_error(what);
  }
}

// What the application printed with g_print, which is where the sample's message macros write.
std::string printed;
void Capture(const gchar* text) {
  printed += text;
}

bool Printed(const std::string& text) {
  return printed.find(text) != std::string::npos;
}

// What GObject complained of, a property an element does not have, and what the application's own
// sources complained of, a call that was handed nothing.
std::string complaints;
void Complain(const gchar*, GLogLevelFlags, const gchar* message, gpointer) {
  complaints += message;
  complaints += "\n";
}

// What the sources this program compiles handed to g_free() while the test watched.
std::vector<gconstpointer> freed;
bool watching = false;

bool Freed(gconstpointer memory) {
  return std::find(freed.begin(), freed.end(), memory) != freed.end();
}

// Where GStreamer writes the graphs the application dumps, and how many of them have a name that
// ends so.
std::string dumps;
guint Dumps(const std::string& ending) {
  guint count = 0;
  if (GDir* directory = g_dir_open(dumps.c_str(), 0, nullptr)) {
    while (const gchar* entry = g_dir_read_name(directory)) {
      count += g_str_has_suffix(entry, ending.c_str()) ? 1 : 0;
    }
    g_dir_close(directory);
  }
  return count;
}

// Whether the performance display's lock is free. A message that left it taken would stop the next.
bool Unlocked(AppCtx* app) {
  if (!g_mutex_trylock(&app->perf_struct.struct_lock)) {
    return false;
  }
  g_mutex_unlock(&app->perf_struct.struct_lock);
  return true;
}

// One of the SDK's custom messages as its constructor made it, less one field. The SDK's parsers
// leave what a message does not say as it was.
GstMessage* WithoutField(GstObject* source, GstMessage* made, const char* field) {
  GstStructure* bare = gst_structure_copy(gst_message_get_structure(made));
  gst_message_unref(made);
  const bool there = gst_structure_has_field(bare, field);
  gst_structure_remove_field(bare, field);
  GstMessage* message = gst_message_new_element(source, bare);
  if (!there) {
    gst_message_unref(message);
    throw std::runtime_error(std::string("The SDK's message has the field this test takes out: ") + field);
  }
  return message;
}

std::string Text(const gchar* value) {
  return value ? value : "(null)";
}

std::string StringProperty(GstElement* element, const char* name) {
  gchar* value = nullptr;
  g_object_get(element, name, &value, nullptr);
  const std::string text = Text(value);
  g_free(value);
  return text;
}

guint UintProperty(GstElement* element, const char* name) {
  guint value = 0;
  g_object_get(element, name, &value, nullptr);
  return value;
}

gboolean BooleanProperty(GstElement* element, const char* name) {
  gboolean value = FALSE;
  g_object_get(element, name, &value, nullptr);
  return value;
}

std::unique_ptr<AppCtx> NewContext() {
  auto app = std::make_unique<AppCtx>();
  g_mutex_init(&app->app_lock);
  g_cond_init(&app->app_cond);
  g_mutex_init(&app->perf_struct.struct_lock);
  return app;
}

const SampleFeatureHooks* Hooks() {
  const SampleFeatureHooks* hooks = hm::application::RegisteredSampleFeatureHooks();
  Check(hooks != nullptr, "NVIDIA's side registers its hooks before main()");
  return hooks;
}

// The side registered itself, with every hook, before main() ran; a later registration takes the
// place of an earlier one.
void Registration() {
  const SampleFeatureHooks* hooks = Hooks();
  Check(
      hooks->reset_generation && hooks->configure_multi_uri_source && hooks->add_message_converter &&
          hooks->add_and_link_broker_sink && hooks->start_cloud_messages && hooks->destroy_smart_record &&
          hooks->stop_cloud_messages && hooks->element_message,
      "NVIDIA's side registers all eight hooks");
  const SampleFeatureHooks none = {};
  hm::application::RegisterSampleFeatureHooks(&none);
  Check(hm::application::RegisteredSampleFeatureHooks() == &none, "A second registration replaces the first");
  hm::application::RegisterSampleFeatureHooks(hooks);
  Check(hm::application::RegisteredSampleFeatureHooks() == hooks, "The first table registered again");
}

// The SDK's custom messages, posted on a pipeline's bus and dispatched as the application
// dispatches them.
void CustomMessages() {
  auto app = NewContext();
  app->pipeline.pipeline = gst_pipeline_new("pipeline");
  app->sensorInfoHash = g_hash_table_new(nullptr, nullptr);
  app->perf_struct.FPSInfoHash = g_hash_table_new_full(g_direct_hash, g_direct_equal, nullptr, nullptr);
  GstBus* bus = gst_pipeline_get_bus(GST_PIPELINE(app->pipeline.pipeline));
  GstObject* source = GST_OBJECT(app->pipeline.pipeline);
  NvDsConfig& config = app->config;
  const guint added_before = Dumps("-ds-app-added.dot");
  const guint removed_before = Dumps("-ds-app-removed.dot");

  // A stream added: counted, kept in the two tables, and its kind read from its address.
  const struct {
    guint id;
    const char* uri;
    NvDsSourceType type;
  } added[] = {
      {1, "rtsp://camera.example/one", NV_DS_SOURCE_RTSP},
      {2, "ipc:///tmp/two", NV_DS_SOURCE_IPC},
      {3, "file:///videos/three.mp4", NV_DS_SOURCE_URI},
  };
  guint count = 0;
  for (const auto& stream : added) {
    const std::string sensor = "sensor-" + std::to_string(stream.id);
    const std::string name = "name-" + std::to_string(stream.id);
    NvDsSensorInfo info = {};
    info.source_id = stream.id;
    info.uri = stream.uri;
    info.sensor_id = sensor.c_str();
    info.sensor_name = name.c_str();
    printed.clear();
    GstMessage* message = gst_nvmessage_new_stream_add(source, &info);
    gst_bus_post(bus, gst_message_ref(message));
    Check(dispatch_pending_pipeline_bus_messages(app.get()), "A stream added leaves the bus watch");
    Check(Unlocked(app.get()), "A stream added leaves the performance display's lock free");
    Check(config.num_source_sub_bins == ++count, "A stream added is counted");
    Check(
        Dumps("-ds-app-added.dot") == added_before + count,
        "The graph is dumped for each stream added, under the sample's name");
    Check(
        Printed("new stream added [" + std::to_string(stream.id) + ":" + sensor + ":" + name + "]\n\n\n\n"),
        "A stream added is announced: " + printed);
    Check(Text(config.multi_source_config[stream.id].uri) == stream.uri, "The added stream's address is kept");
    Check(config.multi_source_config[stream.id].type == stream.type, std::string("The kind of ") + stream.uri);
    const auto* kept =
        static_cast<NvDsSensorInfo*>(g_hash_table_lookup(app->sensorInfoHash, GUINT_TO_POINTER(stream.id)));
    Check(
        kept && kept->source_id == stream.id && Text(kept->sensor_id) == sensor && Text(kept->sensor_name) == name &&
            Text(kept->uri) == stream.uri && kept->sensor_id != info.sensor_id,
        "The added stream's record is copied into the context's table");
    const auto* rate =
        static_cast<NvDsFPSSensorInfo*>(g_hash_table_lookup(app->perf_struct.FPSInfoHash, GUINT_TO_POINTER(stream.id)));
    Check(
        rate && rate->source_id == stream.id && Text(rate->sensor_id) == sensor && Text(rate->sensor_name) == name &&
            Text(rate->uri) == stream.uri,
        "The added stream's record is copied into the performance display's table");
    // The records' strings are their own: the ones the SDK's parser hands out go with the message.
    NvDsSensorInfo handed = {};
    gst_nvmessage_parse_stream_add(message, &handed);
    Check(
        kept->sensor_id != handed.sensor_id && kept->sensor_name != handed.sensor_name && kept->uri != handed.uri,
        "The record of the context's table holds none of the message's strings");
    Check(
        rate->sensor_id != handed.sensor_id && rate->sensor_name != handed.sensor_name && rate->uri != handed.uri,
        "The record of the performance display's table holds none of the message's strings");
    gst_message_unref(message);
  }

  // A stream added by a message that names no source: it is source 0.
  {
    NvDsSensorInfo info = {};
    info.source_id = 7;
    info.uri = "file:///videos/zero.mp4";
    info.sensor_id = "sensor-0";
    info.sensor_name = "name-0";
    printed.clear();
    gst_bus_post(bus, WithoutField(source, gst_nvmessage_new_stream_add(source, &info), "source-id"));
    Check(dispatch_pending_pipeline_bus_messages(app.get()), "A stream added without an id leaves the bus watch");
    Check(config.num_source_sub_bins == ++count, "A stream added without an id is counted");
    Check(Printed("new stream added [0:sensor-0:name-0]\n\n\n\n"), "It is announced as source 0: " + printed);
    Check(
        Text(config.multi_source_config[0].uri) == "file:///videos/zero.mp4" &&
            config.multi_source_config[0].type == NV_DS_SOURCE_URI,
        "Its address and kind are source 0's");
    const auto* kept = static_cast<NvDsSensorInfo*>(g_hash_table_lookup(app->sensorInfoHash, GUINT_TO_POINTER(0)));
    Check(kept && kept->source_id == 0 && Text(kept->sensor_id) == "sensor-0", "Its record is source 0's");
    const auto* rate =
        static_cast<NvDsFPSSensorInfo*>(g_hash_table_lookup(app->perf_struct.FPSInfoHash, GUINT_TO_POINTER(0)));
    Check(rate && rate->source_id == 0 && Text(rate->sensor_id) == "sensor-0", "Its performance record is source 0's");
    Check(
        g_hash_table_size(app->sensorInfoHash) == 4 && g_hash_table_size(app->perf_struct.FPSInfoHash) == 4,
        "The streams added before keep their records");
  }

  // A stream removed: counted down and taken out of both tables. The other streams stay.
  {
    NvDsSensorInfo info = {};
    info.source_id = 2;
    info.uri = "ipc:///tmp/two";
    info.sensor_id = "sensor-2";
    info.sensor_name = "name-2";
    // What the stream's two records own. The address of the context's record is not among it: the
    // sample frees that record without it.
    const auto* kept = static_cast<NvDsSensorInfo*>(g_hash_table_lookup(app->sensorInfoHash, GUINT_TO_POINTER(2)));
    const auto* rate =
        static_cast<NvDsFPSSensorInfo*>(g_hash_table_lookup(app->perf_struct.FPSInfoHash, GUINT_TO_POINTER(2)));
    Check(kept && rate, "The stream to remove has its two records");
    const std::vector<gconstpointer> owned = {
        kept, kept->sensor_id, kept->sensor_name, rate, rate->sensor_id, rate->sensor_name, rate->uri};
    printed.clear();
    gst_bus_post(bus, gst_nvmessage_new_stream_remove(source, &info));
    freed.clear();
    watching = true;
    const gboolean stays = dispatch_pending_pipeline_bus_messages(app.get());
    watching = false;
    Check(stays, "A stream removed leaves the bus watch");
    Check(Unlocked(app.get()), "A stream removed leaves the performance display's lock free");
    for (gconstpointer memory : owned) {
      Check(Freed(memory), "A removed stream's two records are freed, each with its strings");
    }
    Check(config.num_source_sub_bins == 3, "A stream removed is counted");
    Check(Printed("new stream removed [2:sensor-2]\n\n\n\n"), "A stream removed is announced: " + printed);
    Check(
        Dumps("-ds-app-removed.dot") == removed_before + 1,
        "The graph is dumped for a stream removed, under the sample's name");
    Check(!g_hash_table_lookup(app->sensorInfoHash, GUINT_TO_POINTER(2)), "The removed stream's record is gone");
    Check(
        !g_hash_table_lookup(app->perf_struct.FPSInfoHash, GUINT_TO_POINTER(2)),
        "The removed stream's performance record is gone");
    Check(
        g_hash_table_size(app->sensorInfoHash) == 3 && g_hash_table_size(app->perf_struct.FPSInfoHash) == 3,
        "The other streams' records stay");
    // A stream that was never added: counted down all the same, and nothing else happens.
    info.source_id = 9;
    gst_bus_post(bus, gst_nvmessage_new_stream_remove(source, &info));
    Check(dispatch_pending_pipeline_bus_messages(app.get()), "An unknown stream removed leaves the bus watch");
    Check(
        config.num_source_sub_bins == 2 && g_hash_table_size(app->sensorInfoHash) == 3 &&
            g_hash_table_size(app->perf_struct.FPSInfoHash) == 3,
        "An unknown stream removed");
    // A removal that names no source is source 0's.
    gst_bus_post(bus, WithoutField(source, gst_nvmessage_new_stream_remove(source, &info), "source-id"));
    Check(dispatch_pending_pipeline_bus_messages(app.get()), "A stream removed without an id leaves the bus watch");
    Check(
        !g_hash_table_lookup(app->sensorInfoHash, GUINT_TO_POINTER(0)) &&
            !g_hash_table_lookup(app->perf_struct.FPSInfoHash, GUINT_TO_POINTER(0)),
        "A removal without an id takes source 0's records");
    Check(
        g_hash_table_lookup(app->sensorInfoHash, GUINT_TO_POINTER(1)) &&
            g_hash_table_lookup(app->perf_struct.FPSInfoHash, GUINT_TO_POINTER(1)) &&
            g_hash_table_size(app->sensorInfoHash) == 2 && g_hash_table_size(app->perf_struct.FPSInfoHash) == 2,
        "A removal without an id leaves the other streams' records");
    Check(config.num_source_sub_bins == 1, "A removal without an id is counted");
  }

  // A reconnect given up, of an RTSP source: noted for that source. The stream has not ended, so
  // the watch stays. The configuration's first source is one of the three that try.
  config.multi_source_config[0].type = NV_DS_SOURCE_RTSP;
  config.multi_source_config[1].type = NV_DS_SOURCE_RTSP;
  config.multi_source_config[4].type = NV_DS_SOURCE_RTSP;
  {
    NvDsRtspAttemptsInfo info = {};
    info.source_id = 1;
    info.attempt_exceeded = FALSE;
    printed.clear();
    gst_bus_post(bus, gst_nvmessage_reconnect_attempt_exceeded(source, &info));
    Check(dispatch_pending_pipeline_bus_messages(app.get()), "A reconnect that is not given up");
    Check(!config.multi_source_config[1].rtsp_reconnect_attempt_exceeded && printed.empty(), "Nothing is noted for it");

    // A message that does not say whether the source gave up: it did not.
    info.attempt_exceeded = TRUE;
    gst_bus_post(
        bus, WithoutField(source, gst_nvmessage_reconnect_attempt_exceeded(source, &info), "attempt_exceeded"));
    Check(dispatch_pending_pipeline_bus_messages(app.get()), "A reconnect's message without its answer");
    Check(
        !config.multi_source_config[1].rtsp_reconnect_attempt_exceeded && printed.empty(),
        "Nothing is noted for a message without its answer: " + printed);

    gst_bus_post(bus, gst_nvmessage_reconnect_attempt_exceeded(source, &info));
    Check(dispatch_pending_pipeline_bus_messages(app.get()), "A reconnect given up before the stream ended");
    Check(config.multi_source_config[1].rtsp_reconnect_attempt_exceeded == TRUE, "The source is marked");
    Check(
        Printed("** INFO: <bus_callback:") && Printed(">: rtsp reconnect attempt exceeded for source_id : 1\n"),
        "The reconnect given up is announced under bus_callback's name: " + printed);
    Check(!app->quit, "The run goes on");

    // The stream has ended, and another RTSP source still tries: the run goes on.
    app->eos_received = TRUE;
    printed.clear();
    gst_bus_post(bus, gst_nvmessage_reconnect_attempt_exceeded(source, &info));
    Check(dispatch_pending_pipeline_bus_messages(app.get()), "A source still tries after the stream ended");
    Check(!app->quit && !Printed("Exiting"), "The run goes on while a source still tries");

    // The second gives up, and the configuration's first source still tries: the run goes on.
    info.source_id = 4;
    printed.clear();
    gst_bus_post(bus, gst_nvmessage_reconnect_attempt_exceeded(source, &info));
    Check(dispatch_pending_pipeline_bus_messages(app.get()), "The first source still tries after the stream ended");
    Check(!app->quit && !Printed("Exiting"), "The run goes on while the configuration's first source still tries");

    // The last one gives up: the run ends, and the bus watch with it.
    info.source_id = 0;
    printed.clear();
    gst_bus_post(bus, gst_nvmessage_reconnect_attempt_exceeded(source, &info));
    Check(!dispatch_pending_pipeline_bus_messages(app.get()), "Every source gave up after the stream ended");
    Check(app->quit == TRUE, "The run is told to end");
    Check(Printed("** INFO: <bus_callback:") && Printed(">: Exiting ...\n"), "The end is announced: " + printed);
    // The dispatch above also stops for the run's flag. Asked by itself, the hook says FALSE there: the
    // bus watch ends.
    app->quit = FALSE;
    GstMessage* again = gst_nvmessage_reconnect_attempt_exceeded(source, &info);
    const gboolean stays = Hooks()->element_message(app.get(), again);
    gst_message_unref(again);
    Check(stays == FALSE && app->quit == TRUE, "The hook ends the bus watch when every source gave up");
    app->quit = FALSE;
    app->eos_received = FALSE;

    // Every source has given up and the stream has not ended: the run goes on.
    printed.clear();
    gst_bus_post(bus, gst_nvmessage_reconnect_attempt_exceeded(source, &info));
    Check(dispatch_pending_pipeline_bus_messages(app.get()), "Every source gave up before the stream ended");
    Check(!app->quit && !Printed("Exiting"), "The run goes on until the stream ends");
  }

  // A message that is none of the three: the watch stays and nothing changes.
  printed.clear();
  gst_bus_post(bus, gst_message_new_element(source, gst_structure_new_empty("something-else")));
  Check(dispatch_pending_pipeline_bus_messages(app.get()), "Another element's message leaves the bus watch");
  Check(config.num_source_sub_bins == 1 && printed.empty() && !app->quit, "Another element's message changes nothing");

  g_hash_table_destroy(app->sensorInfoHash);
  g_hash_table_destroy(app->perf_struct.FPSInfoHash);
  gst_object_unref(bus);
  gst_object_unref(app->pipeline.pipeline);
}

// The converter of messages behind the last common element.
void MessageConverter() {
  const SampleFeatureHooks* hooks = Hooks();
  for (const bool with_library : {false, true}) {
    auto app = NewContext();
    NvDsPipeline& pipeline = app->pipeline;
    pipeline.pipeline = gst_pipeline_new("pipeline");
    GstElement* last = gst_element_factory_make("identity", "last_common_element");
    gst_bin_add(GST_BIN(pipeline.pipeline), last);
    GstElement* src_elem = last;

    // Switched off: nothing is made and the last element stays the last.
    Check(hooks->add_message_converter(&app->config, &pipeline, &src_elem), "No converter asked for");
    Check(pipeline.common_elements.msg_conv == nullptr && src_elem == last, "No converter is made");

    NvDsSinkMsgConvBrokerConfig& converter = app->config.msg_conv_config;
    converter.enable = TRUE;
    converter.config_file_path = const_cast<gchar*>("/features/msgconv_config.txt");
    converter.conv_msg2p_lib = with_library ? const_cast<gchar*>("/features/libmsg2p.so") : nullptr;
    converter.conv_payload_type = 1;
    converter.conv_comp_id = 7;
    converter.debug_payload_dir = const_cast<gchar*>("/features/payloads");
    converter.multiple_payloads = TRUE;
    converter.conv_msg2p_new_api = TRUE;
    converter.conv_frame_interval = 17;
    Check(hooks->add_message_converter(&app->config, &pipeline, &src_elem), "The converter is added");
    GstElement* made = pipeline.common_elements.msg_conv;
    Check(made != nullptr && src_elem == made, "The converter becomes the last common element");
    Check(Text(GST_OBJECT_NAME(made)) == "common_msg_conv", "The converter's name");
    Check(Text(GST_OBJECT_NAME(gst_element_get_factory(made))) == "nvmsgconv", "The converter is the SDK's nvmsgconv");
    Check(GST_OBJECT_PARENT(made) == GST_OBJECT(pipeline.pipeline), "The converter is in the pipeline");
    GstPad* sink = gst_element_get_static_pad(made, "sink");
    GstPad* peer = gst_pad_get_peer(sink);
    Check(peer && GST_OBJECT_PARENT(peer) == GST_OBJECT(last), "The last common element feeds the converter");
    gst_object_unref(peer);
    gst_object_unref(sink);
    Check(StringProperty(made, "config") == "/features/msgconv_config.txt", "config");
    Check(StringProperty(made, "msg2p-lib") == (with_library ? "/features/libmsg2p.so" : "null"), "msg2p-lib");
    Check(UintProperty(made, "payload-type") == 1, "payload-type");
    Check(UintProperty(made, "comp-id") == 7, "comp-id");
    Check(StringProperty(made, "debug-payload-dir") == "/features/payloads", "debug-payload-dir");
    Check(BooleanProperty(made, "multiple-payloads") == TRUE, "multiple-payloads");
    Check(BooleanProperty(made, "msg2p-newapi") == TRUE, "msg2p-newapi");
    Check(UintProperty(made, "frame-interval") == 17, "frame-interval");
    gst_object_unref(pipeline.pipeline);
  }

  // The last common element cannot be linked: the failure is create_common_elements()'s, in its
  // words, and the pipeline's creation ends.
  auto app = NewContext();
  NvDsPipeline& pipeline = app->pipeline;
  pipeline.pipeline = gst_pipeline_new("pipeline");
  GstElement* last = gst_element_factory_make("identity", "last_common_element");
  GstElement* taken = gst_element_factory_make("fakesink", "already_linked");
  gst_bin_add_many(GST_BIN(pipeline.pipeline), last, taken, nullptr);
  Check(gst_element_link(last, taken), "The stand-in links");
  GstElement* src_elem = last;
  app->config.msg_conv_config.enable = TRUE;
  app->config.msg_conv_config.conv_frame_interval = 30;
  printed.clear();
  Check(!hooks->add_message_converter(&app->config, &pipeline, &src_elem), "A converter that cannot be linked");
  Check(
      Printed("** ERROR: <create_common_elements:") && Printed(">: Failed to link:\n 'last_common_element' (") &&
          Printed(")\n and\n 'common_msg_conv' ("),
      "The link's failure is announced under create_common_elements's name: " + printed);
  Check(src_elem == last, "The last common element stays the last");
  gst_object_unref(pipeline.pipeline);

  // The SDK's converter cannot be made, as in an installation without its plugin: the failure is
  // create_common_elements()'s, in its words, and nothing is added. The element is taken out of
  // GStreamer's registry for the one call.
  {
    GstRegistry* registry = gst_registry_get();
    GstPluginFeature* converter = gst_registry_lookup_feature(registry, "nvmsgconv");
    Check(converter != nullptr, "The SDK's nvmsgconv is registered");
    auto bare = NewContext();
    bare->pipeline.pipeline = gst_pipeline_new("pipeline");
    GstElement* only = gst_element_factory_make("identity", "last_common_element");
    gst_bin_add(GST_BIN(bare->pipeline.pipeline), only);
    GstElement* end = only;
    bare->config.msg_conv_config.enable = TRUE;
    printed.clear();
    gst_registry_remove_feature(registry, converter);
    const gboolean added = hooks->add_message_converter(&bare->config, &bare->pipeline, &end);
    gst_registry_add_feature(registry, converter);
    gst_object_unref(converter);
    Check(!added, "A converter that cannot be made");
    Check(
        Printed("** ERROR: <create_common_elements:") && Printed(">: Failed to create element 'common_msg_conv'\n"),
        "The converter's failure is announced under create_common_elements's name: " + printed);
    Check(bare->pipeline.common_elements.msg_conv == nullptr && end == only, "No converter is added");
    gst_object_unref(bare->pipeline.pipeline);
  }
}

// A sink's bin as NVIDIA's sink bin leaves it for the broker: a bin with a sink pad.
GstElement* SinkBin(const char* name, bool with_pad) {
  GstElement* bin = gst_bin_new(name);
  GstElement* sink = gst_element_factory_make("fakesink", nullptr);
  gst_bin_add(GST_BIN(bin), sink);
  if (with_pad) {
    GstPad* pad = gst_element_get_static_pad(sink, "sink");
    gst_element_add_pad(bin, gst_ghost_pad_new("sink", pad));
    gst_object_unref(pad);
  }
  return bin;
}

guint LinkedSourcePads(GstElement* element) {
  guint linked = 0;
  for (GList* item = element->srcpads; item; item = item->next) {
    linked += gst_pad_is_linked(GST_PAD(item->data)) ? 1 : 0;
  }
  return linked;
}

// The broker's sink, fed from the analytics tee.
void BrokerSink() {
  const SampleFeatureHooks* hooks = Hooks();
  auto make = [](bool with_tee) {
    auto app = NewContext();
    app->pipeline.pipeline = gst_pipeline_new("pipeline");
    if (with_tee) {
      app->pipeline.common_elements.tee = gst_element_factory_make("tee", "common_analytics_tee");
      gst_bin_add(GST_BIN(app->pipeline.pipeline), app->pipeline.common_elements.tee);
    }
    app->config.num_sink_sub_bins = 3;
    app->config.sink_bin_sub_bin_config[0].type = NV_DS_SINK_FAKE;
    app->config.sink_bin_sub_bin_config[1].type = NV_DS_SINK_FAKE;
    app->config.sink_bin_sub_bin_config[2].type = NV_DS_SINK_FAKE;
    return app;
  };

  // No sink of the broker's kind: nothing to do, with a tee or without.
  for (const bool with_tee : {false, true}) {
    auto app = make(with_tee);
    printed.clear();
    Check(hooks->add_and_link_broker_sink(app.get()), "No broker sink configured");
    Check(printed.empty(), "Nothing is said where no broker sink is configured");
    gst_object_unref(app->pipeline.pipeline);
  }

  // Two of them: each is added to the pipeline and takes a pad of the tee. A sink of another kind
  // is left alone, and so is one beyond the configured count.
  {
    auto app = make(true);
    NvDsSinkBin& sinks = app->pipeline.instance_bins[0].sink_bin;
    app->config.sink_bin_sub_bin_config[0].type = NV_DS_SINK_MSG_CONV_BROKER;
    app->config.sink_bin_sub_bin_config[2].type = NV_DS_SINK_MSG_CONV_BROKER;
    app->config.sink_bin_sub_bin_config[3].type = NV_DS_SINK_MSG_CONV_BROKER;
    sinks.sub_bins[0].bin = SinkBin("broker_sink_0", true);
    sinks.sub_bins[1].bin = SinkBin("other_sink_1", true);
    sinks.sub_bins[2].bin = SinkBin("broker_sink_2", true);
    Check(hooks->add_and_link_broker_sink(app.get()), "Two broker sinks");
    Check(
        GST_OBJECT_PARENT(sinks.sub_bins[0].bin) == GST_OBJECT(app->pipeline.pipeline), "The first is in the pipeline");
    Check(
        GST_OBJECT_PARENT(sinks.sub_bins[2].bin) == GST_OBJECT(app->pipeline.pipeline),
        "The second is in the pipeline");
    Check(GST_OBJECT_PARENT(sinks.sub_bins[1].bin) == nullptr, "A sink of another kind is left alone");
    Check(LinkedSourcePads(app->pipeline.common_elements.tee) == 2, "Each broker sink takes a pad of the tee");
    gst_object_unref(sinks.sub_bins[1].bin);
    gst_object_unref(app->pipeline.pipeline);
  }

  // A broker sink and no tee: the configuration has no common element. Said in the function's own
  // words, twice over, as the sample says it.
  {
    auto app = make(false);
    app->config.sink_bin_sub_bin_config[1].type = NV_DS_SINK_MSG_CONV_BROKER;
    app->pipeline.instance_bins[0].sink_bin.sub_bins[1].bin = SinkBin("broker_sink_1", true);
    printed.clear();
    Check(!hooks->add_and_link_broker_sink(app.get()), "A broker sink without the analytics tee");
    Check(
        Printed("** ERROR: <add_and_link_broker_sink:") &&
            Printed(">: add_and_link_broker_sink failed; broker added without analytics; check config file\n"),
        "The missing tee is announced: " + printed);
    Check(
        GST_OBJECT_PARENT(app->pipeline.instance_bins[0].sink_bin.sub_bins[1].bin) == nullptr,
        "The sink is not added without the tee");
    gst_object_unref(app->pipeline.instance_bins[0].sink_bin.sub_bins[1].bin);
    gst_object_unref(app->pipeline.pipeline);
  }

  // A sink that is in another bin already cannot be added, and one without a pad cannot be linked.
  {
    auto app = make(true);
    app->config.sink_bin_sub_bin_config[1].type = NV_DS_SINK_MSG_CONV_BROKER;
    GstElement* elsewhere = gst_bin_new("elsewhere");
    GstElement* sink = SinkBin("broker_sink_1", true);
    gst_bin_add(GST_BIN(elsewhere), sink);
    app->pipeline.instance_bins[0].sink_bin.sub_bins[1].bin = sink;
    Check(!hooks->add_and_link_broker_sink(app.get()), "A broker sink that cannot be added");
    Check(LinkedSourcePads(app->pipeline.common_elements.tee) == 0, "It takes no pad of the tee");
    gst_object_unref(elsewhere);

    app->pipeline.instance_bins[0].sink_bin.sub_bins[1].bin = SinkBin("broker_sink_without_pad", false);
    Check(!hooks->add_and_link_broker_sink(app.get()), "A broker sink that cannot be linked");
    gst_object_unref(app->pipeline.pipeline);
  }

  // A sink that is in the pipeline already cannot be added again, and is not linked to the tee.
  {
    auto app = make(true);
    app->config.sink_bin_sub_bin_config[1].type = NV_DS_SINK_MSG_CONV_BROKER;
    GstElement* sink = SinkBin("broker_sink_1", true);
    gst_bin_add(GST_BIN(app->pipeline.pipeline), sink);
    app->pipeline.instance_bins[0].sink_bin.sub_bins[1].bin = sink;
    Check(!hooks->add_and_link_broker_sink(app.get()), "A broker sink that is in the pipeline already");
    Check(LinkedSourcePads(app->pipeline.common_elements.tee) == 0, "It is not linked to the tee");
    gst_object_unref(app->pipeline.pipeline);
  }
}

// nvmultiurisrcbin's values, read back from the SDK's element.
void MultiUriSource() {
  const SampleFeatureHooks* hooks = Hooks();
  for (const bool with_lists : {false, true}) {
    auto app = NewContext();
    NvDsConfig& config = app->config;
    NvDsPipeline& pipeline = app->pipeline;
    GstElement* source = gst_element_factory_make("nvmultiurisrcbin", "src_nvmultiurisrcbin");
    Check(source != nullptr, "The SDK's nvmultiurisrcbin");
    gst_object_ref_sink(source);
    pipeline.multi_src_bin.nvmultiurisrcbin = source;
    gchar* uris[] = {const_cast<gchar*>("file:///videos/a.mp4"), const_cast<gchar*>("file:///videos/b.mp4"), nullptr};
    gchar* ids[] = {const_cast<gchar*>("id-a"), const_cast<gchar*>("id-b"), nullptr};
    gchar* names[] = {const_cast<gchar*>("name-a"), const_cast<gchar*>("name-b"), nullptr};
    if (with_lists) {
      config.uri_list = uris;
      config.sensor_id_list = ids;
      config.sensor_name_list = names;
    }
    config.max_batch_size = 6;
    config.http_ip = const_cast<gchar*>("127.0.0.9");
    config.http_port = const_cast<gchar*>("0");
    config.extract_sei_type5_data = TRUE;
    config.low_latency_mode = TRUE;
    config.sei_uuid = const_cast<gchar*>("feature-uuid");
    // What the element had of the three lists before: a configuration without a list leaves each.
    g_object_set(
        source,
        "uri-list",
        "file:///videos/before.mp4",
        "sensor-id-list",
        "id-before",
        "sensor-name-list",
        "name-before",
        nullptr);
    complaints.clear();
    freed.clear();
    watching = true;
    hooks->configure_multi_uri_source(&config, &pipeline);
    watching = false;
    Check(
        freed.size() == (with_lists ? 3u : 0u), "Each list that was joined for the element is freed, and nothing else");
    // The mux's batch size, which the element of some builds of the SDK has as a property and that of
    // others refuses by name: given in both.
    if (g_object_class_find_property(G_OBJECT_GET_CLASS(source), "batch-size")) {
      Check(UintProperty(source, "batch-size") == 6, "batch-size");
    } else {
      Check(
          complaints.find("has no property named 'batch-size'") != std::string::npos,
          "batch-size is given: " + complaints);
    }
    if (with_lists) {
      Check(StringProperty(source, "uri-list") == "file:///videos/a.mp4,file:///videos/b.mp4", "uri-list");
      Check(StringProperty(source, "sensor-id-list") == "id-a,id-b", "sensor-id-list");
      Check(StringProperty(source, "sensor-name-list") == "name-a,name-b", "sensor-name-list");
    } else {
      Check(
          StringProperty(source, "uri-list") == "file:///videos/before.mp4",
          "No list of sources: uri-list is left as it was");
      Check(
          StringProperty(source, "sensor-id-list") == "id-before", "No list of ids: sensor-id-list is left as it was");
      Check(
          StringProperty(source, "sensor-name-list") == "name-before",
          "No list of names: sensor-name-list is left as it was");
    }
    Check(StringProperty(source, "ip-address") == "127.0.0.9", "ip-address");
    Check(StringProperty(source, "port") == "0", "port");
    Check(BooleanProperty(source, "extract-sei-type5-data-dec") == TRUE, "extract-sei-type5-data-dec");
    Check(BooleanProperty(source, "low-latency-mode") == TRUE, "low-latency-mode");
    Check(StringProperty(source, "sei-uuid") == "feature-uuid", "sei-uuid");
    gst_object_unref(source);
  }
}

std::vector<std::string> AdaptorLog(const std::string& path) {
  std::vector<std::string> lines;
  std::ifstream file(path);
  for (std::string line; std::getline(file, line);) {
    lines.push_back(line);
  }
  return lines;
}

std::string Joined(const std::vector<std::string>& lines) {
  std::string out;
  for (const std::string& line : lines) {
    out += line + " | ";
  }
  return out;
}

// The SDK's broker library joins a connection's worker thread with a lock held that the worker takes once
// as it starts (nvmsgbroker.cpp: nv_msgbroker_disconnect and do_work_func): a disconnect that comes before
// the worker has taken it never returns. The application stops consumers a pipeline started long before;
// this test stops them at once, and one run in fifteen stood there. So before it stops a consumer it waits
// until every other thread of the process sleeps, which a worker does once it is past that lock.
void WaitUntilOtherThreadsSleep() {
  const long self = syscall(SYS_gettid);
  int asleep = 0;
  for (int tries = 0; tries < 2500 && asleep < 3; ++tries) {
    bool all = true;
    if (DIR* tasks = opendir("/proc/self/task")) {
      while (const dirent* entry = readdir(tasks)) {
        const long thread = std::atol(entry->d_name);
        if (thread <= 0 || thread == self) {
          continue;
        }
        std::ifstream file(std::string("/proc/self/task/") + entry->d_name + "/stat");
        const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        // "PID (name) STATE ...": the state follows the name's closing bracket.
        const size_t close = text.rfind(')');
        if (close != std::string::npos && close + 2 < text.size() && text[close + 2] != 'S') {
          all = false;
        }
      }
      closedir(tasks);
    }
    asleep = all ? asleep + 1 : 0;
    g_usleep(2000);
  }
  Check(asleep >= 3, "The broker's worker threads come to rest before they are stopped");
}

// Cloud-to-device messages, with the stand-in adaptor as the broker's library.
void CloudMessages(const std::string& adaptor, const std::string& log) {
  const SampleFeatureHooks* hooks = Hooks();
  g_setenv("HSTREAM_TEST_ADAPTOR_LOG", log.c_str(), TRUE);
  std::remove(log.c_str());
  auto consumer = [&](NvDsMsgConsumerConfig* config, const char* broker, std::vector<const char*> topics) {
    config->enable = TRUE;
    config->proto_lib = const_cast<gchar*>(adaptor.c_str());
    config->conn_str = const_cast<gchar*>(broker);
    config->topicList = g_ptr_array_new();
    for (const char* topic : topics) {
      g_ptr_array_add(config->topicList, const_cast<gchar*>(topic));
    }
  };

  // No consumer: nothing is started and nothing is asked of a broker.
  {
    auto app = NewContext();
    Check(hooks->start_cloud_messages(app.get()), "No consumer configured");
    for (NvDsC2DContext* context : app->c2d_ctx) {
      Check(context == nullptr, "No context without a consumer");
    }
    Check(AdaptorLog(log).empty(), "No broker is asked without a consumer");
  }

  // Two consumers: each is connected and subscribed, in the configuration's order, and kept in the
  // context. Stopping disconnects each and forgets it.
  {
    auto app = NewContext();
    app->config.num_message_consumers = 2;
    consumer(&app->config.message_consumer_config[0], "broker-one;1883", {"topic-a", "topic-b"});
    consumer(&app->config.message_consumer_config[1], "broker-two;1883", {"topic-c"});
    Check(hooks->start_cloud_messages(app.get()), "Two consumers are started");
    Check(app->c2d_ctx[0] && app->c2d_ctx[1] && !app->c2d_ctx[2], "Each consumer's context is kept, and no more");
    Check(Text(app->c2d_ctx[0]->connStr) == "broker-one;1883", "The first context is the first consumer's");
    Check(app->c2d_ctx[0]->uData == &app->pipeline.multi_src_bin, "A message is handed the source bin");
    const std::vector<std::string> started = {
        "connect broker-one;1883 configuration=none",
        "subscribe broker-one;1883: topic-a topic-b",
        "connect broker-two;1883 configuration=none",
        "subscribe broker-two;1883: topic-c",
    };
    Check(AdaptorLog(log) == started, "What the broker was asked: " + Joined(AdaptorLog(log)));

    WaitUntilOtherThreadsSleep();
    complaints.clear();
    hooks->stop_cloud_messages(app.get());
    Check(complaints.empty(), "Only a consumer that was started is handed to the stop: " + complaints);
    for (NvDsC2DContext* context : app->c2d_ctx) {
      Check(context == nullptr, "A stopped consumer's context is forgotten");
    }
    std::vector<std::string> stopped = started;
    stopped.push_back("disconnect broker-one;1883");
    stopped.push_back("disconnect broker-two;1883");
    Check(AdaptorLog(log) == stopped, "Each consumer is disconnected: " + Joined(AdaptorLog(log)));
    // Stopping again finds nothing to stop.
    hooks->stop_cloud_messages(app.get());
    Check(AdaptorLog(log) == stopped, "Nothing is stopped twice");
  }

  // The second consumer's broker is not there: the first stays started, the failure is
  // create_pipeline()'s, in its words, and the third is not tried. What was started is stopped by
  // destroy_pipeline()'s hook.
  {
    std::remove(log.c_str());
    auto app = NewContext();
    app->config.num_message_consumers = 3;
    consumer(&app->config.message_consumer_config[0], "broker-one;1883", {"topic-a"});
    consumer(&app->config.message_consumer_config[1], "absent;1883", {"topic-b"});
    consumer(&app->config.message_consumer_config[2], "broker-three;1883", {"topic-c"});
    printed.clear();
    Check(!hooks->start_cloud_messages(app.get()), "A consumer whose broker is not there");
    Check(
        Printed("** ERROR: <create_pipeline:") && Printed(">: Failed to create message consumer\n"),
        "The failure is announced under create_pipeline's name: " + printed);
    Check(app->c2d_ctx[0] && !app->c2d_ctx[1] && !app->c2d_ctx[2], "The first consumer stays started");
    const std::vector<std::string> expected = {
        "connect broker-one;1883 configuration=none",
        "subscribe broker-one;1883: topic-a",
        "connect absent;1883 configuration=none",
    };
    Check(AdaptorLog(log) == expected, "The third consumer is not tried: " + Joined(AdaptorLog(log)));
    WaitUntilOtherThreadsSleep();
    hooks->stop_cloud_messages(app.get());
    Check(!app->c2d_ctx[0], "What was started is stopped");
    const std::vector<std::string> after = AdaptorLog(log);
    Check(
        !after.empty() && after.back() == "disconnect broker-one;1883",
        "The first consumer is disconnected: " + Joined(after));
  }

  // A consumer with no address is refused before any broker is asked.
  {
    std::remove(log.c_str());
    auto app = NewContext();
    app->config.num_message_consumers = 1;
    consumer(&app->config.message_consumer_config[0], nullptr, {"topic-a"});
    printed.clear();
    Check(!hooks->start_cloud_messages(app.get()), "A consumer without an address");
    Check(Printed(">: Failed to create message consumer\n"), "Its failure is announced");
    Check(AdaptorLog(log).empty() && !app->c2d_ctx[0], "No broker is asked");
  }

  // A generation's reset forgets every context without stopping it: they were stopped before.
  {
    std::remove(log.c_str());
    auto app = NewContext();
    NvDsC2DContext stale = {};
    app->c2d_ctx[0] = &stale;
    app->c2d_ctx[MAX_MESSAGE_CONSUMERS - 1] = &stale;
    hooks->reset_generation(app.get());
    for (NvDsC2DContext* context : app->c2d_ctx) {
      Check(context == nullptr, "A reset forgets every context");
    }
    Check(AdaptorLog(log).empty(), "A reset stops nothing");
  }
}

// Smart record's contexts go with the pipeline. NVIDIA's source bin does it, and leaves the bin
// with no source counted.
void SmartRecord() {
  const SampleFeatureHooks* hooks = Hooks();
  auto app = NewContext();
  app->pipeline.multi_src_bin.num_bins = 3;
  hooks->destroy_smart_record(app.get());
  Check(app->pipeline.multi_src_bin.num_bins == 0, "The source bin's function ran on the context's source bin");
}

} // namespace

extern "C" {
void __real_g_free(gpointer memory);
void __wrap_g_free(gpointer memory) {
  if (watching && memory) {
    freed.push_back(memory);
  }
  __real_g_free(memory);
}
}

int main(int argc, char** argv) {
  const char* scratch = std::getenv("TEST_TMPDIR");
  const std::string directory = scratch ? scratch : g_get_tmp_dir();
  // GStreamer reads where to dump graphs when it starts.
  dumps = directory + "/sample-features-dumps";
  g_mkdir_with_parents(dumps.c_str(), 0700);
  g_setenv("GST_DEBUG_DUMP_DOT_DIR", dumps.c_str(), TRUE);
  gst_init(&argc, &argv);
  GST_DEBUG_CATEGORY_INIT(NVDS_APP, "NVDS_APP", 0, nullptr);
  if (argc < 2) {
    std::cerr << "usage: deepstream_sample_features_test ADAPTOR\n";
    return 2;
  }
  const std::string log = directory + "/sample-features-adaptor.log";
  // The library is named to the SDK by its path, as a configuration names one.
  gchar* adaptor = g_canonicalize_filename(argv[1], nullptr);
  g_set_print_handler(Capture);
  g_log_set_handler("GLib-GObject", G_LOG_LEVEL_CRITICAL, Complain, nullptr);
  g_log_set_handler(nullptr, G_LOG_LEVEL_CRITICAL, Complain, nullptr);
  // A failed expectation ends its case with its message; the cases after it still run, each with the table
  // NVIDIA's side registered.
  const SampleFeatureHooks* registered = hm::application::RegisteredSampleFeatureHooks();
  int failures = 0;
  const auto run = [&](const char* name, const std::function<void()>& body) {
    hm::application::RegisterSampleFeatureHooks(registered);
    try {
      body();
    } catch (const std::exception& error) {
      ++failures;
      std::cerr << "FAILED: " << name << ": " << error.what() << "\n";
    }
  };
  run("registration", Registration);
  run("custom messages", CustomMessages);
  run("message converter", MessageConverter);
  run("broker sink", BrokerSink);
  run("nvmultiurisrcbin", MultiUriSource);
  run("cloud messages", [&] { CloudMessages(adaptor, log); });
  run("smart record", SmartRecord);
  g_free(adaptor);
  return failures ? 1 : 0;
}
