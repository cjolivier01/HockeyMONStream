// The sample features' seam, SampleFeatureHooks.h, held from deepstream_app.cpp's side.
//
// NVIDIA's side is not linked here, so nothing is registered when the test starts: that is a
// build without the features. Each place deepstream_app.cpp asks from is then run twice. With
// nothing registered the place does nothing, and a pipeline is made and destroyed as if the
// features did not exist. With hooks that write down their calls, each is asked once, at its
// place, with what it is handed, in the order the features' work had inside create_pipeline(),
// destroy_pipeline() and the bus callback, and a hook that fails ends what its place ends.
//
// The pipeline is a real one of the installed SDK's elements with no source and no sink: the
// source bin's mux, one of the sample's common elements, the analytics tee and the demuxer. It is
// made and never started.

#include "src/apps/hstream-cli/SampleFeatureHooks.h"

#include "hstream/src/libs/common/ForcePipelineEos.h"
#include "src/apps/hstream-cli/deepstream_app.h"

#include <gst/gst.h>

#include <cstdlib>
#include <iostream>
#include <memory>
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

std::string Join(const std::vector<std::string>& items) {
  std::string out;
  for (const std::string& item : items) {
    out += (out.empty() ? "" : " ") + item;
  }
  return out;
}

void CheckCalls(
    const std::vector<std::string>& calls,
    const std::vector<std::string>& expected,
    const std::string& what) {
  Check(calls == expected, what + ": expected [" + Join(expected) + "], got [" + Join(calls) + "]");
}

// What the recording hooks wrote down, and what each answers.
std::vector<std::string> calls;
AppCtx* expected_context = nullptr;
gboolean converter_answer = TRUE;
gboolean broker_answer = TRUE;
gboolean cloud_answer = TRUE;
gboolean message_answer = TRUE;
GstElement* converter_added = nullptr;
std::string message_seen;

// A number no code under test writes. The test puts it into two fields before a pipeline is made or
// destroyed: one of the pipeline's record, which reset_pipeline_generation_state() clears before
// it asks the features, and one of the context's tables, which it clears after.
constexpr gulong kNotYetCleared = 4242;

void Mark(AppCtx* appCtx) {
  appCtx->pipeline.primary_bbox_buffer_probe_id = kNotYetCleared;
  appCtx->perf_struct.fps_measure_probe_id = kNotYetCleared;
}

void Note(const std::string& name, AppCtx* appCtx, bool at_its_place) {
  calls.push_back(
      name + (appCtx == expected_context ? "" : ":another-context") + (at_its_place ? "" : ":out-of-place"));
}

void RecordReset(AppCtx* appCtx) {
  // The pipeline's record is cleared; the context's own tables are not yet.
  Note(
      "reset_generation",
      appCtx,
      appCtx->pipeline.pipeline == nullptr && appCtx->pipeline.primary_bbox_buffer_probe_id == 0 &&
          appCtx->perf_struct.fps_measure_probe_id == kNotYetCleared);
}

void RecordMultiUriSource(NvDsConfig* config, NvDsPipeline* pipeline) {
  // The source is made and not yet in the pipeline.
  GstElement* source = pipeline->multi_src_bin.bin;
  Note(
      "configure_multi_uri_source",
      expected_context,
      config == &expected_context->config && pipeline == &expected_context->pipeline && source &&
          pipeline->multi_src_bin.nvmultiurisrcbin && GST_OBJECT_PARENT(source) == nullptr);
}

gboolean RecordConverter(NvDsConfig* config, NvDsPipeline* pipeline, GstElement** src_elem) {
  // The last common element has the analytics probe; the tee does not exist yet.
  Note(
      "add_message_converter",
      expected_context,
      config == &expected_context->config && pipeline == &expected_context->pipeline && src_elem && *src_elem &&
          *src_elem == pipeline->common_elements.dsanalytics_bin.bin &&
          pipeline->common_elements.primary_bbox_buffer_probe_id != 0 && pipeline->common_elements.tee == nullptr);
  if (converter_answer && converter_added) {
    // What a converter does: it stands behind the last common element and becomes the last.
    gst_bin_add(GST_BIN(pipeline->pipeline), converter_added);
    if (!gst_element_link(*src_elem, converter_added)) {
      return FALSE;
    }
    *src_elem = converter_added;
  }
  return converter_answer;
}

gboolean RecordBrokerSink(AppCtx* appCtx) {
  // The common elements are made, the tee among them, and nothing is linked to the demuxer yet.
  GstPad* demuxer_sink = gst_element_get_static_pad(appCtx->pipeline.demuxer, "sink");
  const bool demuxer_unlinked = demuxer_sink && !gst_pad_is_linked(demuxer_sink);
  if (demuxer_sink) {
    gst_object_unref(demuxer_sink);
  }
  Note("add_and_link_broker_sink", appCtx, appCtx->pipeline.common_elements.tee != nullptr && demuxer_unlinked);
  return broker_answer;
}

gboolean RecordCloudStart(AppCtx* appCtx) {
  // Everything is linked, and the synchronous bus handler is not installed yet: the source bin
  // has a peer, and create_pipeline() has not returned.
  GstPad* source = gst_element_get_static_pad(appCtx->pipeline.multi_src_bin.bin, "src");
  const bool linked = source && gst_pad_is_linked(source);
  if (source) {
    gst_object_unref(source);
  }
  Note("start_cloud_messages", appCtx, linked && appCtx->pipeline_cleanup_complete == FALSE);
  return cloud_answer;
}

void RecordSmartRecord(AppCtx* appCtx) {
  // The graceful stop has run, the pipeline is still there, and the application's lock is held.
  GstState state = GST_STATE_VOID_PENDING;
  if (appCtx->pipeline.pipeline) {
    gst_element_get_state(appCtx->pipeline.pipeline, &state, nullptr, 0);
  }
  const bool locked = !g_mutex_trylock(&appCtx->app_lock);
  if (!locked) {
    g_mutex_unlock(&appCtx->app_lock);
  }
  Note("destroy_smart_record", appCtx, appCtx->pipeline.pipeline != nullptr && state == GST_STATE_NULL && locked);
}

void RecordCloudStop(AppCtx* appCtx) {
  // The pipeline is gone; the generation's state is not reset yet.
  Note(
      "stop_cloud_messages",
      appCtx,
      appCtx->pipeline.pipeline == nullptr && appCtx->pipeline.primary_bbox_buffer_probe_id == kNotYetCleared &&
          appCtx->pipeline_cleanup_complete == FALSE);
}

gboolean RecordMessage(AppCtx* appCtx, GstMessage* message) {
  const GstStructure* structure = gst_message_get_structure(message);
  message_seen = structure ? gst_structure_get_name(structure) : "";
  Note("element_message", appCtx, GST_MESSAGE_TYPE(message) == GST_MESSAGE_ELEMENT);
  return message_answer;
}

const SampleFeatureHooks kRecording = {
    RecordReset,
    RecordMultiUriSource,
    RecordConverter,
    RecordBrokerSink,
    RecordCloudStart,
    RecordSmartRecord,
    RecordCloudStop,
    RecordMessage,
};

void Clear() {
  calls.clear();
  converter_answer = broker_answer = cloud_answer = message_answer = TRUE;
  converter_added = nullptr;
  message_seen.clear();
}

// The eight functions deepstream_app.cpp calls, with nothing behind them.
void NothingRegistered() {
  Check(hm::application::RegisteredSampleFeatureHooks() == nullptr, "A build without NVIDIA's side registers nothing");
  const SampleFeatureHooks none = {};
  for (const SampleFeatureHooks* hooks : {static_cast<const SampleFeatureHooks*>(nullptr), &none}) {
    hm::application::RegisterSampleFeatureHooks(hooks);
    AppCtx* nowhere = nullptr;
    hm::application::ResetSampleFeatureGeneration(nowhere);
    hm::application::ConfigureMultiUriSource(nullptr, nullptr);
    hm::application::DestroySmartRecord(nowhere);
    hm::application::StopCloudMessages(nowhere);
    Check(hm::application::AddMessageConverter(nullptr, nullptr, nullptr), "No converter: the step went well");
    Check(hm::application::AddAndLinkBrokerSink(nowhere), "No broker's sink: the step went well");
    Check(hm::application::StartCloudMessages(nowhere), "No cloud messages: the step went well");
    Check(hm::application::SampleFeatureElementMessage(nowhere, nullptr), "No custom message: the watch stays");
  }
  hm::application::RegisterSampleFeatureHooks(nullptr);
}

// The analytics element reads its configuration when it is given the file's name: the least one.
const gchar* AnalyticsConfiguration() {
  static gchar* path = nullptr;
  if (!path) {
    const char* scratch = std::getenv("TEST_TMPDIR");
    path = g_build_filename(scratch ? scratch : g_get_tmp_dir(), "sample-feature-hooks-analytics.txt", nullptr);
    const char* text =
        "[property]\nenable=1\nconfig-width=1920\nconfig-height=1080\nosd-mode=0\ndisplay-font-size=12\n";
    Check(g_file_set_contents(path, text, -1, nullptr), "The analytics element's configuration is written");
  }
  return path;
}

// What create_pipeline() is given here: no source, no sink, and the sample's analytics element as
// the one common element, which is what makes create_common_elements() build its tee.
void Configure(AppCtx* app, bool multi_uri) {
  NvDsConfig& config = app->config;
  config.num_source_sub_bins = 0;
  config.num_sink_sub_bins = 0;
  config.tiled_display_config.enable = NV_DS_TILED_DISPLAY_DISABLE;
  config.dsanalytics_config.enable = TRUE;
  config.dsanalytics_config.config_file_path = const_cast<gchar*>(AnalyticsConfiguration());
  config.use_nvmultiurisrcbin = multi_uri;
  // With no source listed, nvmultiurisrcbin takes its values from the group for all sources.
  config.source_attr_all_parsed = multi_uri;
  config.http_ip = const_cast<gchar*>("localhost");
  // Port 0: the element starts no REST server. It is never started here in any case.
  config.http_port = const_cast<gchar*>("0");
}

std::unique_ptr<AppCtx> NewContext() {
  auto app = std::make_unique<AppCtx>();
  g_mutex_init(&app->app_lock);
  g_cond_init(&app->app_cond);
  g_mutex_init(&app->perf_struct.struct_lock);
  // Keep the bus for the test: nothing here runs a main loop.
  app->defer_bus_watch = TRUE;
  return app;
}

gboolean Create(AppCtx* app) {
  Mark(app);
  return create_pipeline(app, nullptr, nullptr, nullptr, nullptr, nullptr);
}

void Destroy(AppCtx* app) {
  // As a pipeline that is made again: nothing to drain.
  Mark(app);
  destroy_pipeline_for_recreate(app);
  Check(app->pipeline_cleanup_complete, "destroy_pipeline() completes the cleanup");
  Check(app->pipeline.pipeline == nullptr, "destroy_pipeline() leaves no pipeline");
}

bool Linked(GstElement* from, GstElement* to) {
  GstPad* pad = gst_element_get_static_pad(to, "sink");
  GstPad* peer = pad ? gst_pad_get_peer(pad) : nullptr;
  GstElement* owner = peer ? gst_pad_get_parent_element(peer) : nullptr;
  const bool linked = owner == from;
  if (owner) {
    gst_object_unref(owner);
  }
  if (peer) {
    gst_object_unref(peer);
  }
  if (pad) {
    gst_object_unref(pad);
  }
  return linked;
}

// A pipeline made and destroyed with nothing registered: no feature, and no trace of one.
void PipelineWithoutFeatures() {
  hm::application::RegisterSampleFeatureHooks(nullptr);
  for (const bool multi_uri : {false, true}) {
    auto app = NewContext();
    Configure(app.get(), multi_uri);
    Check(Create(app.get()), "A pipeline is made with no hook registered");
    const NvDsPipeline& pipeline = app->pipeline;
    Check(pipeline.common_elements.msg_conv == nullptr, "No converter of messages without its hook");
    Check(pipeline.common_elements.tee != nullptr, "The analytics tee is made");
    Check(
        Linked(pipeline.common_elements.dsanalytics_bin.bin, pipeline.common_elements.tee),
        "The tee stands directly behind the last common element");
    Check(Linked(pipeline.common_elements.tee, pipeline.demuxer), "The tee feeds the demuxer");
    Check((pipeline.multi_src_bin.nvmultiurisrcbin != nullptr) == multi_uri, "The source the configuration asks for");
    for (NvDsC2DContext* context : app->c2d_ctx) {
      Check(context == nullptr, "No cloud-to-device context without its hook");
    }
    Destroy(app.get());
  }
}

// The same pipeline with every hook writing its call down.
void PipelineWithRecordingHooks() {
  hm::application::RegisterSampleFeatureHooks(&kRecording);
  for (const bool multi_uri : {false, true}) {
    auto app = NewContext();
    expected_context = app.get();
    Configure(app.get(), multi_uri);
    Clear();
    converter_added = gst_element_factory_make("identity", "recorded_converter");
    Check(Create(app.get()), "A pipeline is made with the recording hooks");
    std::vector<std::string> expected = {"reset_generation"};
    if (multi_uri) {
      expected.push_back("configure_multi_uri_source");
    }
    expected.insert(expected.end(), {"add_message_converter", "add_and_link_broker_sink", "start_cloud_messages"});
    CheckCalls(calls, expected, multi_uri ? "create_pipeline() with nvmultiurisrcbin" : "create_pipeline()");
    const NvDsPipeline& pipeline = app->pipeline;
    Check(
        Linked(pipeline.common_elements.dsanalytics_bin.bin, converter_added),
        "What the converter's hook added stands behind the last common element");
    Check(Linked(converter_added, pipeline.common_elements.tee), "The tee stands behind what the hook added");
    Check(app->perf_struct.fps_measure_probe_id == 0, "The context's tables are cleared after the features were asked");

    Clear();
    Destroy(app.get());
    CheckCalls(calls, {"destroy_smart_record", "stop_cloud_messages", "reset_generation"}, "destroy_pipeline()");
  }

  // A hook that fails ends the creation where its place does, and what follows it is not asked.
  struct Failure {
    gboolean* answer;
    std::vector<std::string> expected;
  };
  const Failure failures[] = {
      {&converter_answer, {"reset_generation", "add_message_converter"}},
      {&broker_answer, {"reset_generation", "add_message_converter", "add_and_link_broker_sink"}},
      {&cloud_answer,
       {"reset_generation", "add_message_converter", "add_and_link_broker_sink", "start_cloud_messages"}},
  };
  for (const Failure& failure : failures) {
    auto app = NewContext();
    expected_context = app.get();
    Configure(app.get(), false);
    Clear();
    *failure.answer = FALSE;
    Check(!Create(app.get()), "A hook that fails ends create_pipeline(): " + failure.expected.back());
    CheckCalls(calls, failure.expected, "create_pipeline() ended by " + failure.expected.back());
    Clear();
    Destroy(app.get());
    CheckCalls(
        calls,
        {"destroy_smart_record", "stop_cloud_messages", "reset_generation"},
        "destroy_pipeline() after a creation that failed");
  }
  hm::application::RegisterSampleFeatureHooks(nullptr);
}

// destroy_pipeline() on a pipeline that runs, which the SDK's elements cannot do here without a
// GPU: two of GStreamer's own. The graceful stop has taken the pipeline to NULL when smart record's
// hook is asked, and the hook is asked before the pipeline is let go.
void TeardownOfARunningPipeline() {
  hm::application::RegisterSampleFeatureHooks(&kRecording);
  auto app = NewContext();
  expected_context = app.get();
  app->pipeline.pipeline = gst_pipeline_new("pipeline");
  GstElement* source = gst_element_factory_make("fakesrc", nullptr);
  GstElement* sink = gst_element_factory_make("fakesink", nullptr);
  Check(source && sink, "GStreamer's fakesrc and fakesink");
  gst_bin_add_many(GST_BIN(app->pipeline.pipeline), source, sink, nullptr);
  Check(gst_element_link(source, sink), "fakesrc links to fakesink");
  gst_element_set_state(app->pipeline.pipeline, GST_STATE_PLAYING);
  GstState state = GST_STATE_NULL;
  gst_element_get_state(app->pipeline.pipeline, &state, nullptr, 5 * GST_SECOND);
  Check(state == GST_STATE_PLAYING, "The stand-in pipeline plays");
  app->pipeline_cleanup_complete = FALSE;
  Clear();
  Destroy(app.get());
  CheckCalls(
      calls,
      {"destroy_smart_record", "stop_cloud_messages", "reset_generation"},
      "destroy_pipeline() of a pipeline that ran");
  hm::application::RegisterSampleFeatureHooks(nullptr);
}

// The bus callback's place: an element message that nobody before the features took.
gboolean TakeIt(AppCtx*, GstMessage*) {
  return TRUE;
}

void BusMessages() {
  auto app = NewContext();
  expected_context = app.get();
  app->pipeline.pipeline = gst_pipeline_new("pipeline");
  GstBus* bus = gst_pipeline_get_bus(GST_PIPELINE(app->pipeline.pipeline));
  GstObject* source = GST_OBJECT(app->pipeline.pipeline);
  auto post_element = [&](const char* name) {
    gst_bus_post(bus, gst_message_new_element(source, gst_structure_new_empty(name)));
  };

  // Nothing registered: the message is nobody's, and the watch stays.
  hm::application::RegisterSampleFeatureHooks(nullptr);
  Clear();
  post_element("sample-feature-hooks-test");
  Check(dispatch_pending_pipeline_bus_messages(app.get()), "An element message nobody takes leaves the watch");
  Check(!app->quit && app->return_value == 0, "An element message nobody takes changes nothing");

  hm::application::RegisterSampleFeatureHooks(&kRecording);
  Clear();
  post_element("sample-feature-hooks-test");
  Check(dispatch_pending_pipeline_bus_messages(app.get()), "A hook that says TRUE leaves the watch");
  CheckCalls(calls, {"element_message"}, "An element message");
  Check(message_seen == "sample-feature-hooks-test", "The hook is handed the message");

  // FALSE ends the watch, as bus_callback() returning FALSE does, and sets nothing by itself.
  Clear();
  message_answer = FALSE;
  post_element("sample-feature-hooks-test");
  Check(!dispatch_pending_pipeline_bus_messages(app.get()), "A hook that says FALSE ends the watch");
  CheckCalls(calls, {"element_message"}, "An element message whose hook says FALSE");
  Check(!app->quit && app->return_value == 0, "The hook's FALSE is the watch's end and nothing else");

  // The application's own handler comes first, and a message it takes is not the features'.
  Clear();
  app->element_message_cb = TakeIt;
  post_element("sample-feature-hooks-test");
  Check(dispatch_pending_pipeline_bus_messages(app.get()), "The application's handler took the message");
  CheckCalls(calls, {}, "An element message the application's handler took");
  app->element_message_cb = nullptr;

  // So does the forced end of the stream.
  Clear();
  gst_bus_post(bus, hm::gst_nvmessage_force_pipeline_eos(source, false));
  Check(dispatch_pending_pipeline_bus_messages(app.get()), "A forced end of stream that does not ask to quit");
  CheckCalls(calls, {}, "A forced end of the stream");

  // A message of another type never reaches the features.
  Clear();
  gst_bus_post(bus, gst_message_new_application(source, gst_structure_new_empty("sample-feature-hooks-test")));
  Check(dispatch_pending_pipeline_bus_messages(app.get()), "An application message");
  CheckCalls(calls, {}, "A message that is not an element's");

  gst_object_unref(bus);
  gst_object_unref(app->pipeline.pipeline);
  app->pipeline.pipeline = nullptr;
  hm::application::RegisterSampleFeatureHooks(nullptr);
}

} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  GST_DEBUG_CATEGORY_INIT(NVDS_APP, "NVDS_APP", 0, nullptr);
  // A failed expectation ends its case with its message; the cases after it still run, each from nothing
  // registered and nothing recorded.
  int failures = 0;
  const auto run = [&](const char* name, void (*body)()) {
    hm::application::RegisterSampleFeatureHooks(nullptr);
    Clear();
    try {
      body();
    } catch (const std::exception& error) {
      ++failures;
      std::cerr << "FAILED: " << name << ": " << error.what() << "\n";
    }
  };
  run("nothing registered", NothingRegistered);
  run("bus messages", BusMessages);
  run("teardown of a running pipeline", TeardownOfARunningPipeline);
  run("pipeline without features", PipelineWithoutFeatures);
  run("pipeline with recording hooks", PipelineWithRecordingHooks);
  return failures ? 1 : 0;
}
