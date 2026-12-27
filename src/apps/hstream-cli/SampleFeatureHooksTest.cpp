// The sample features' seam, SampleFeatureHooks.h, held from deepstream_app.cpp's side.
//
// NVIDIA's side is not linked here, so nothing is registered when the test starts: that is a
// build without the features. Each place deepstream_app.cpp asks from is then run twice. With
// nothing registered the place does nothing, and a pipeline is made and destroyed as if the
// features did not exist. With hooks that write down their calls, each is asked once, at its
// place, with what it is handed, in the order the features' work had inside create_pipeline(),
// destroy_pipeline() and the bus callback, and a hook that fails ends what its place ends. A
// table with one member asks that member and no other. A hook of smart record that stalls is
// ended by the teardown's watchdog.
//
// The pipeline is a real one of the installed SDK's elements with no source and no sink: the
// source bin's mux, one of the sample's common elements, the analytics tee and the demuxer. It is
// made and never started. The teardown of a pipeline that ran is run on two of GStreamer's own
// elements, in a pipeline that counts how often it is asked for NULL.

#include "src/apps/hstream-cli/SampleFeatureHooks.h"

#include "hstream/src/libs/common/ForcePipelineEos.h"
#include "src/apps/hstream-cli/deepstream_app.h"

#include <gst/gst.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

GST_DEBUG_CATEGORY(NVDS_APP);

// A pipeline that counts the times it is asked for NULL. The graceful stop asks a pipeline that
// ran once; destroy_pipeline() asks once more, after smart record's hook.
struct CountingPipeline {
  GstPipeline parent;
};
struct CountingPipelineClass {
  GstPipelineClass parent;
};
G_DEFINE_TYPE(CountingPipeline, counting_pipeline, GST_TYPE_PIPELINE)

static int requests_for_null = 0;

static GstStateChangeReturn counting_pipeline_change_state(GstElement* element, GstStateChange transition) {
  if (GST_STATE_TRANSITION_NEXT(transition) == GST_STATE_NULL) {
    ++requests_for_null;
  }
  return GST_ELEMENT_CLASS(counting_pipeline_parent_class)->change_state(element, transition);
}
static void counting_pipeline_class_init(CountingPipelineClass* klass) {
  GST_ELEMENT_CLASS(klass)->change_state = counting_pipeline_change_state;
}
static void counting_pipeline_init(CountingPipeline*) {}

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

// What the test knows of the pipeline a hook is asked about, which the hook cannot see by
// itself: whether create_pipeline() was told to measure performance, and whether the pipeline is
// one that counts its requests for NULL.
bool expect_measured = false;
bool counting_requests = false;

// A number no code under test writes. The test puts it into two fields before a pipeline is made or
// destroyed: one of the pipeline's record, which reset_pipeline_generation_state() clears before
// it asks the features, and one of the context's tables, which it clears after.
constexpr gulong kNotYetCleared = 4242;

void Mark(AppCtx* appCtx) {
  appCtx->pipeline.primary_bbox_buffer_probe_id = kNotYetCleared;
  appCtx->perf_struct.fps_measure_probe_id = kNotYetCleared;
}

// A hook that is handed something else than the context under test, or its configuration and its
// pipeline, is written down as such, and nothing it was handed is read: what it was handed may be
// null.
bool Ours(const std::string& name, const AppCtx* appCtx) {
  if (expected_context && appCtx == expected_context) {
    return true;
  }
  calls.push_back(name + ":another-context");
  return false;
}

bool Ours(const std::string& name, const NvDsConfig* config, const NvDsPipeline* pipeline) {
  if (expected_context && config == &expected_context->config && pipeline == &expected_context->pipeline) {
    return true;
  }
  calls.push_back(name + ":another-context");
  return false;
}

// A hook asked at another moment than its place says what it found there.
void Note(const std::string& name, bool at_its_place, const std::string& found = "") {
  calls.push_back(name + (at_its_place ? "" : ":out-of-place" + (found.empty() ? "" : "(" + found + ")")));
}

// Whether create_pipeline()'s synchronous bus handler is on the pipeline's bus. The handler keeps
// a scoreboard selection that is posted, in the context, before the message is queued: a
// selection posted here is kept only where the handler is installed. The probe takes its message
// off the bus again, with what was queued before it, which nothing here reads.
bool SyncHandlerInstalled(AppCtx* appCtx) {
  constexpr const char* kSelection = "hstream-scoreboard-selected";
  GstElement* pipeline = appCtx->pipeline.pipeline;
  GstBus* bus = gst_pipeline_get_bus(GST_PIPELINE(pipeline));
  {
    std::lock_guard<std::mutex> lock(appCtx->scoreboard_selection_mu);
    appCtx->pending_scoreboard_selection.reset();
  }
  gst_bus_post(bus, gst_message_new_element(GST_OBJECT(pipeline), gst_structure_new_empty(kSelection)));
  bool kept = false;
  {
    std::lock_guard<std::mutex> lock(appCtx->scoreboard_selection_mu);
    kept = appCtx->pending_scoreboard_selection != nullptr;
    appCtx->pending_scoreboard_selection.reset();
  }
  while (GstMessage* queued = gst_bus_pop(bus)) {
    const GstStructure* structure = gst_message_get_structure(queued);
    const bool probe = structure && gst_structure_has_name(structure, kSelection);
    gst_message_unref(queued);
    if (probe) {
      break;
    }
  }
  gst_object_unref(bus);
  return kept;
}

void RecordReset(AppCtx* appCtx) {
  if (!Ours("reset_generation", appCtx)) {
    return;
  }
  // The pipeline's record is cleared; the context's own tables are not yet.
  Note(
      "reset_generation",
      appCtx->pipeline.pipeline == nullptr && appCtx->pipeline.primary_bbox_buffer_probe_id == 0 &&
          appCtx->perf_struct.fps_measure_probe_id == kNotYetCleared);
}

void RecordMultiUriSource(NvDsConfig* config, NvDsPipeline* pipeline) {
  if (!Ours("configure_multi_uri_source", config, pipeline)) {
    return;
  }
  // The source is made and not yet in the pipeline, and the configuration counts one source: the
  // one it lists, or the one the group for all sources stands for.
  GstElement* source = pipeline->multi_src_bin.bin;
  Note(
      "configure_multi_uri_source",
      source && pipeline->multi_src_bin.nvmultiurisrcbin && GST_OBJECT_PARENT(source) == nullptr &&
          config->num_source_sub_bins == 1,
      "sources counted: " + std::to_string(config->num_source_sub_bins));
}

gboolean RecordConverter(NvDsConfig* config, NvDsPipeline* pipeline, GstElement** src_elem) {
  if (!Ours("add_message_converter", config, pipeline)) {
    return converter_answer;
  }
  // The last common element has the analytics probe; the tee does not exist yet.
  Note(
      "add_message_converter",
      src_elem && *src_elem && *src_elem == pipeline->common_elements.dsanalytics_bin.bin &&
          pipeline->common_elements.primary_bbox_buffer_probe_id != 0 && pipeline->common_elements.tee == nullptr);
  if (converter_answer && converter_added && src_elem && *src_elem) {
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
  if (!Ours("add_and_link_broker_sink", appCtx)) {
    return broker_answer;
  }
  // The common elements are made, the tee among them, and nothing is linked to the demuxer yet.
  GstPad* demuxer_sink = gst_element_get_static_pad(appCtx->pipeline.demuxer, "sink");
  const bool demuxer_unlinked = demuxer_sink && !gst_pad_is_linked(demuxer_sink);
  if (demuxer_sink) {
    gst_object_unref(demuxer_sink);
  }
  Note("add_and_link_broker_sink", appCtx->pipeline.common_elements.tee != nullptr && demuxer_unlinked);
  return broker_answer;
}

gboolean RecordCloudStart(AppCtx* appCtx) {
  if (!Ours("start_cloud_messages", appCtx)) {
    return cloud_answer;
  }
  // Everything is linked: the source bin has a peer. Performance measurement is enabled where the
  // configuration asks for it: the context is the measurement's, with the callback and the probe.
  // The pipeline's synchronous bus handler is not installed yet, and create_pipeline() has not
  // returned.
  GstPad* source = gst_element_get_static_pad(appCtx->pipeline.multi_src_bin.bin, "src");
  const bool linked = source && gst_pad_is_linked(source);
  if (source) {
    gst_object_unref(source);
  }
  const NvDsAppPerfStructInt& perf = appCtx->perf_struct;
  const bool measured = perf.context == appCtx && perf.callback != nullptr && perf.fps_measure_probe_id != 0 &&
      perf.fps_measure_probe_id != kNotYetCleared;
  const bool unmeasured = perf.context == nullptr && perf.callback == nullptr && perf.fps_measure_probe_id == 0;
  const bool handler = SyncHandlerInstalled(appCtx);
  std::string found = linked ? "linked" : "not linked";
  if (measured) {
    found += ", measured";
  } else {
    found += unmeasured ? ", not measured" : ", measurement half set";
  }
  found += handler ? ", bus handler installed" : ", no bus handler";
  Note(
      "start_cloud_messages",
      linked && (expect_measured ? measured : unmeasured) && !handler && appCtx->pipeline_cleanup_complete == FALSE,
      found);
  return cloud_answer;
}

void RecordSmartRecord(AppCtx* appCtx) {
  if (!Ours("destroy_smart_record", appCtx)) {
    return;
  }
  // The graceful stop has run, the pipeline is still there and in NULL, and the application's lock
  // is held. A pipeline that counts was asked for NULL once, by the graceful stop:
  // destroy_pipeline()'s own request comes after the hook.
  GstState state = GST_STATE_VOID_PENDING;
  if (appCtx->pipeline.pipeline) {
    gst_element_get_state(appCtx->pipeline.pipeline, &state, nullptr, 0);
  }
  const bool locked = !g_mutex_trylock(&appCtx->app_lock);
  if (!locked) {
    g_mutex_unlock(&appCtx->app_lock);
  }
  Note(
      "destroy_smart_record",
      appCtx->pipeline.pipeline != nullptr && state == GST_STATE_NULL && locked &&
          (!counting_requests || requests_for_null == 1),
      std::string(locked ? "locked" : "not locked") + ", asked for NULL " + std::to_string(requests_for_null) +
          " times");
}

void RecordCloudStop(AppCtx* appCtx) {
  if (!Ours("stop_cloud_messages", appCtx)) {
    return;
  }
  // The pipeline is gone; the generation's state is not reset yet.
  Note(
      "stop_cloud_messages",
      appCtx->pipeline.pipeline == nullptr && appCtx->pipeline.primary_bbox_buffer_probe_id == kNotYetCleared &&
          appCtx->pipeline_cleanup_complete == FALSE);
}

gboolean RecordMessage(AppCtx* appCtx, GstMessage* message) {
  if (!Ours("element_message", appCtx)) {
    return message_answer;
  }
  const GstStructure* structure = message ? gst_message_get_structure(message) : nullptr;
  message_seen = structure ? gst_structure_get_name(structure) : "";
  Note("element_message", message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_ELEMENT);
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
  expect_measured = false;
  counting_requests = false;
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

// Hooks that write their name down and read nothing they are handed. The four that answer say
// FALSE, which is not what a place says when nothing is registered.
void NameReset(AppCtx*) {
  calls.push_back("reset_generation");
}
void NameMultiUriSource(NvDsConfig*, NvDsPipeline*) {
  calls.push_back("configure_multi_uri_source");
}
gboolean NameConverter(NvDsConfig*, NvDsPipeline*, GstElement**) {
  calls.push_back("add_message_converter");
  return FALSE;
}
gboolean NameBrokerSink(AppCtx*) {
  calls.push_back("add_and_link_broker_sink");
  return FALSE;
}
gboolean NameCloudStart(AppCtx*) {
  calls.push_back("start_cloud_messages");
  return FALSE;
}
void NameSmartRecord(AppCtx*) {
  calls.push_back("destroy_smart_record");
}
void NameCloudStop(AppCtx*) {
  calls.push_back("stop_cloud_messages");
}
gboolean NameMessage(AppCtx*, GstMessage*) {
  calls.push_back("element_message");
  return FALSE;
}

// A member that is null is a hook that is not registered, member by member: a table with one
// member asks that member at its place, and the other seven places do nothing and say that the
// step went well.
void OneMemberTables() {
  constexpr int kMembers = 8;
  const char* const names[kMembers] = {
      "reset_generation",
      "configure_multi_uri_source",
      "add_message_converter",
      "add_and_link_broker_sink",
      "start_cloud_messages",
      "destroy_smart_record",
      "stop_cloud_messages",
      "element_message",
  };
  // Whether the member's place hands an answer on.
  const bool answers[kMembers] = {false, false, true, true, true, false, false, true};
  SampleFeatureHooks tables[kMembers] = {};
  tables[0].reset_generation = NameReset;
  tables[1].configure_multi_uri_source = NameMultiUriSource;
  tables[2].add_message_converter = NameConverter;
  tables[3].add_and_link_broker_sink = NameBrokerSink;
  tables[4].start_cloud_messages = NameCloudStart;
  tables[5].destroy_smart_record = NameSmartRecord;
  tables[6].stop_cloud_messages = NameCloudStop;
  tables[7].element_message = NameMessage;
  // The place of a member, asked with nothing; what it says, where it says something.
  const auto ask = [](int place) -> gboolean {
    switch (place) {
      case 0:
        hm::application::ResetSampleFeatureGeneration(nullptr);
        return TRUE;
      case 1:
        hm::application::ConfigureMultiUriSource(nullptr, nullptr);
        return TRUE;
      case 2:
        return hm::application::AddMessageConverter(nullptr, nullptr, nullptr);
      case 3:
        return hm::application::AddAndLinkBrokerSink(nullptr);
      case 4:
        return hm::application::StartCloudMessages(nullptr);
      case 5:
        hm::application::DestroySmartRecord(nullptr);
        return TRUE;
      case 6:
        hm::application::StopCloudMessages(nullptr);
        return TRUE;
      default:
        return hm::application::SampleFeatureElementMessage(nullptr, nullptr);
    }
  };
  // First each member's own place and no other: a place that looked at another member's presence
  // would not ask its own.
  for (int member = 0; member < kMembers; ++member) {
    const std::string table = std::string("A table with ") + names[member] + " alone";
    hm::application::RegisterSampleFeatureHooks(&tables[member]);
    Clear();
    const gboolean answer = ask(member);
    CheckCalls(calls, {names[member]}, table + ", its own place asked");
    Check(answer == (answers[member] ? FALSE : TRUE), table + ": the place says what the hook answered");
  }
  // Then every place with each table.
  for (int member = 0; member < kMembers; ++member) {
    const std::string table = std::string("A table with ") + names[member] + " alone";
    hm::application::RegisterSampleFeatureHooks(&tables[member]);
    Clear();
    for (int place = 0; place < kMembers; ++place) {
      const gboolean answer = ask(place);
      if (place != member) {
        Check(answer == TRUE, table + ": the place of " + names[place] + " says that the step went well");
      }
    }
    CheckCalls(calls, {names[member]}, table + ", every place asked");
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

// The source create_pipeline() is asked for: the application's own source bin with no source, or
// nvmultiurisrcbin, which takes its values from the one group for all sources where the
// configuration lists none, and from the listed source's group where it lists one.
enum class Source { kOwn, kMultiUriForAll, kMultiUriListed };

struct Variant {
  Source source;
  bool measured;
  const char* name;
};

const Variant kVariants[] = {
    {Source::kOwn, false, "the application's source bin"},
    {Source::kMultiUriForAll, false, "nvmultiurisrcbin, one group for all sources"},
    {Source::kMultiUriListed, true, "nvmultiurisrcbin, a listed source, performance measured"},
    {Source::kOwn, true, "the application's source bin, performance measured"},
};

// What create_pipeline() is given here: no sink, and the sample's analytics element as the one
// common element, which is what makes create_common_elements() build its tee.
void Configure(AppCtx* app, const Variant& variant) {
  NvDsConfig& config = app->config;
  config.num_source_sub_bins = 0;
  config.num_sink_sub_bins = 0;
  config.tiled_display_config.enable = NV_DS_TILED_DISPLAY_DISABLE;
  config.dsanalytics_config.enable = TRUE;
  config.dsanalytics_config.config_file_path = const_cast<gchar*>(AnalyticsConfiguration());
  config.enable_perf_measurement = variant.measured;
  config.use_nvmultiurisrcbin = variant.source != Source::kOwn;
  config.source_attr_all_parsed = variant.source == Source::kMultiUriForAll;
  if (variant.source == Source::kMultiUriListed) {
    config.num_source_sub_bins = 1;
    config.multi_source_config[0].enable = TRUE;
  }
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

// The callback create_pipeline() hands the measurement. Nothing starts the measurement's timer
// here, so it is never called.
void MeasuredNothing(gpointer, NvDsAppPerfStruct*) {}

gboolean Create(AppCtx* app) {
  Mark(app);
  return create_pipeline(app, nullptr, nullptr, MeasuredNothing, nullptr, nullptr);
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
  for (const Variant& variant : kVariants) {
    const std::string name = variant.name;
    auto app = NewContext();
    Configure(app.get(), variant);
    Check(Create(app.get()), "A pipeline is made with no hook registered: " + name);
    const NvDsPipeline& pipeline = app->pipeline;
    Check(pipeline.common_elements.msg_conv == nullptr, "No converter of messages without its hook");
    Check(pipeline.common_elements.tee != nullptr, "The analytics tee is made");
    Check(
        Linked(pipeline.common_elements.dsanalytics_bin.bin, pipeline.common_elements.tee),
        "The tee stands directly behind the last common element");
    Check(Linked(pipeline.common_elements.tee, pipeline.demuxer), "The tee feeds the demuxer");
    Check(
        (pipeline.multi_src_bin.nvmultiurisrcbin != nullptr) == (variant.source != Source::kOwn),
        "The source the configuration asks for: " + name);
    Check(SyncHandlerInstalled(app.get()), "create_pipeline() installs the synchronous bus handler: " + name);
    for (NvDsC2DContext* context : app->c2d_ctx) {
      Check(context == nullptr, "No cloud-to-device context without its hook");
    }
    Destroy(app.get());
  }
}

// The same pipeline with every hook writing its call down.
void PipelineWithRecordingHooks() {
  hm::application::RegisterSampleFeatureHooks(&kRecording);
  for (const Variant& variant : kVariants) {
    const std::string name = variant.name;
    auto app = NewContext();
    expected_context = app.get();
    Configure(app.get(), variant);
    Clear();
    expect_measured = variant.measured;
    converter_added = gst_element_factory_make("identity", "recorded_converter");
    Check(Create(app.get()), "A pipeline is made with the recording hooks: " + name);
    std::vector<std::string> expected = {"reset_generation"};
    if (variant.source != Source::kOwn) {
      expected.push_back("configure_multi_uri_source");
    }
    expected.insert(expected.end(), {"add_message_converter", "add_and_link_broker_sink", "start_cloud_messages"});
    CheckCalls(calls, expected, "create_pipeline(), " + name);
    const NvDsPipeline& pipeline = app->pipeline;
    Check(
        Linked(pipeline.common_elements.dsanalytics_bin.bin, converter_added),
        "What the converter's hook added stands behind the last common element");
    Check(Linked(converter_added, pipeline.common_elements.tee), "The tee stands behind what the hook added");
    const gulong probe = app->perf_struct.fps_measure_probe_id;
    Check(
        variant.measured ? probe != 0 && probe != kNotYetCleared : probe == 0,
        "The context's tables are cleared after the features were asked, and the measurement's probe is the only "
        "one set after that: " +
            name);
    Check(
        SyncHandlerInstalled(app.get()),
        "create_pipeline() installs the synchronous bus handler after the features' last hook: " + name);

    Clear();
    Destroy(app.get());
    CheckCalls(
        calls, {"destroy_smart_record", "stop_cloud_messages", "reset_generation"}, "destroy_pipeline(), " + name);
  }

  // A hook that fails ends the creation where its place does, and what follows it is not asked:
  // not the hooks after it, and not the synchronous bus handler, which create_pipeline() installs
  // last.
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
    Configure(app.get(), kVariants[0]);
    Clear();
    *failure.answer = FALSE;
    Check(!Create(app.get()), "A hook that fails ends create_pipeline(): " + failure.expected.back());
    CheckCalls(calls, failure.expected, "create_pipeline() ended by " + failure.expected.back());
    Check(
        !SyncHandlerInstalled(app.get()),
        "A creation ended by " + failure.expected.back() + " leaves the bus without a synchronous handler");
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
// GPU: two of GStreamer's own, in a pipeline that counts. The graceful stop has asked the pipeline
// for NULL once when smart record's hook is asked, and destroy_pipeline() asks once more after
// it, before the pipeline is let go.
void TeardownOfARunningPipeline() {
  hm::application::RegisterSampleFeatureHooks(&kRecording);
  auto app = NewContext();
  expected_context = app.get();
  app->pipeline.pipeline = GST_ELEMENT(g_object_new(counting_pipeline_get_type(), "name", "pipeline", nullptr));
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
  counting_requests = true;
  requests_for_null = 0;
  Destroy(app.get());
  CheckCalls(
      calls,
      {"destroy_smart_record", "stop_cloud_messages", "reset_generation"},
      "destroy_pipeline() of a pipeline that ran");
  Check(
      requests_for_null == 2,
      "destroy_pipeline() asks the pipeline for NULL once more after smart record's hook: it was asked " +
          std::to_string(requests_for_null) + " times in all");
  hm::application::RegisterSampleFeatureHooks(nullptr);
}

// The teardown's watchdog is over smart record's hook: a hook that stalls is ended with the
// watchdog's status and its words. In a child, because the watchdog ends the process it is in;
// the child is made before any case has started a thread.
constexpr int kWatchdogStatus = 70;

void StallInSmartRecord(AppCtx*) {
  g_usleep(4 * G_USEC_PER_SEC);
}

void SmartRecordUnderTheWatchdog() {
  int words_pipe[2];
  Check(pipe(words_pipe) == 0, "A pipe for the child's words");
  const pid_t child = fork();
  Check(child >= 0, "A child process");
  if (child == 0) {
    close(words_pipe[0]);
    dup2(words_pipe[1], STDERR_FILENO);
    close(words_pipe[1]);
    g_setenv("HM_SHUTDOWN_WATCHDOG_SECONDS", "1", TRUE);
    static SampleFeatureHooks stalling = {};
    stalling.destroy_smart_record = StallInSmartRecord;
    hm::application::RegisterSampleFeatureHooks(&stalling);
    auto app = NewContext();
    app->pipeline.pipeline = gst_pipeline_new("pipeline");
    app->pipeline_cleanup_complete = FALSE;
    destroy_pipeline_for_recreate(app.get());
    // The hook came back and the teardown went on: no watchdog was over it.
    _exit(0);
  }
  close(words_pipe[1]);
  std::string words;
  bool ended = false;
  const gint64 deadline = g_get_monotonic_time() + 30 * G_USEC_PER_SEC;
  for (;;) {
    const gint64 left = deadline - g_get_monotonic_time();
    pollfd waiting = {words_pipe[0], POLLIN, 0};
    if (left <= 0 || poll(&waiting, 1, static_cast<int>(left / 1000)) <= 0) {
      break;
    }
    char buffer[1024];
    const ssize_t count = read(words_pipe[0], buffer, sizeof(buffer));
    if (count <= 0) {
      ended = count == 0;
      break;
    }
    words.append(buffer, static_cast<size_t>(count));
  }
  close(words_pipe[0]);
  if (!ended) {
    kill(child, SIGKILL);
  }
  int status = 0;
  waitpid(child, &status, 0);
  Check(ended, "The child with a stalling hook ends within 30 s; it said: " + words);
  const std::string how = WIFEXITED(status) ? "status " + std::to_string(WEXITSTATUS(status))
                                            : "signal " + std::to_string(WIFSIGNALED(status) ? WTERMSIG(status) : 0);
  Check(
      WIFEXITED(status) && WEXITSTATUS(status) == kWatchdogStatus,
      "A hook of smart record that stalls is ended by a watchdog, with status 70: the child ended with " + how +
          " and said: " + words);
  Check(
      words.find("Pipeline teardown GST_STATE_NULL transition did not finish") != std::string::npos,
      "It is the teardown's watchdog that ends it: the child said: " + words);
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
    expected_context = nullptr;
    Clear();
    try {
      body();
    } catch (const std::exception& error) {
      ++failures;
      std::cerr << "FAILED: " << name << ": " << error.what() << "\n";
    }
  };
  // First, the case that makes a child: before the cases that start pipelines, and so threads. The process is
  // not single-threaded even then: a thread that is made while the program's libraries load lives to its end.
  // The child is a fork of a process with those two threads and goes on into GLib and GStreamer, which holds
  // while that thread holds no lock at the fork.
  run("smart record under the watchdog", SmartRecordUnderTheWatchdog);
  run("nothing registered", NothingRegistered);
  run("one-member tables", OneMemberTables);
  run("bus messages", BusMessages);
  run("teardown of a running pipeline", TeardownOfARunningPipeline);
  run("pipeline without features", PipelineWithoutFeatures);
  run("pipeline with recording hooks", PipelineWithRecordingHooks);
  return failures ? 1 : 0;
}
