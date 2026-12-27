// NVIDIA's side of a seek (deepstream_seek.cpp): the nine functions by which the application's seek
// replaces its sources, and which sinks a seek may run under.
//
// The functions are asked over source bins the test builds by hand out of GStreamer's own elements: a
// bin that feeds pictures, bins that also feed a source's sound through the two ghost pads the source
// bin makes for it, and pads that stand for what the sources feed and keep every event they are sent.
// The two that make sources and configure them run over the bin deepstream_source_bin.cpp makes for
// a playlist of two chapters. Nothing is decoded: no source is ever started past READY, and the one that
// goes there is a stand-in. CUDA starts in this process all the same and opens a GPU's files where they are.
#include "src/apps/apps-common/ApplicationSources.h"

#include "hstream/src/apps/apps-common/deepstream_sinks.h"
#include "hstream/src/apps/apps-common/deepstream_sources.h"
#include "hstream/src/apps/apps-common/deepstream_streammux.h"

#include <unistd.h>

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

// The library's builders log under the application's category, which a program that links them defines.
GST_DEBUG_CATEGORY(NVDS_APP);

namespace {

int failures = 0;

void Check(bool held, const std::string& what) {
  if (!held) {
    ++failures;
    std::cerr << "FAILED: " << what << '\n';
  }
}

std::string printed;
std::string complained;
void Print(const gchar* text) {
  printed += text;
}
void Complain(const gchar* text) {
  complained += text;
}

int References(gpointer object) {
  return GST_OBJECT_REFCOUNT_VALUE(object);
}

// The warnings and criticals GLib's log is given: a step that hands GStreamer a pad it does not have
// is told so there and goes on. A case that asks for no refusal expects none.
int logged = 0;
GLogWriterOutput CountLogged(GLogLevelFlags level, const GLogField* fields, gsize count, gpointer) {
  if (level & (G_LOG_LEVEL_ERROR | G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_WARNING)) {
    // A step that is told off without end has to end the test, not fill a log until a time limit.
    if (++logged > 200) {
      std::cerr << "FAILED: GStreamer told a step off more than 200 times\n";
      std::_Exit(1);
    }
  }
  return g_log_writer_default(level, fields, count, nullptr);
}

// A pad of an element by its name, with the reference the caller gives back.
GstPad* Pad(GstElement* element, const std::string& name) {
  return gst_element_get_static_pad(element, name.c_str());
}

// What a ghost pad stands for, with the reference the caller gives back.
GstPad* Target(GstPad* ghost) {
  return gst_ghost_pad_get_target(GST_GHOST_PAD(ghost));
}

// What the sources feed: a sink pad of no element. It keeps what it is sent, in order, and can turn
// the end of a flush down.
struct Peer {
  GstPad* pad = nullptr;
  std::vector<std::string> events;
  bool refuses_flush_stop = false;
  // Asked when a flush starts: whether the sources' own waits were already ended.
  const NvDsSrcParentBin* watched = nullptr;
  // Asked when a flush ends: whether this other peer was linked by then.
  const Peer* other = nullptr;
};

gboolean PeerEvent(GstPad* pad, GstObject*, GstEvent* event) {
  auto* peer = static_cast<Peer*>(g_object_get_data(G_OBJECT(pad), "peer"));
  gboolean taken = TRUE;
  switch (GST_EVENT_TYPE(event)) {
    case GST_EVENT_FLUSH_START:
      peer->events.push_back(
          std::string("flush-start") + (peer->watched && peer->watched->uri_playlist_delivery_aborted ? " late" : ""));
      break;
    case GST_EVENT_FLUSH_STOP: {
      gboolean reset = FALSE;
      gst_event_parse_flush_stop(event, &reset);
      gboolean preserve = FALSE;
      const GstStructure* fields = gst_event_get_structure(event);
      const bool named = fields && gst_structure_get_boolean(fields, "hstream-preserve-playtracker", &preserve);
      peer->events.push_back(
          std::string("flush-stop") + (reset ? " reset" : "") + (named && preserve ? " preserve" : "") +
          (peer->other ? (gst_pad_is_linked(peer->other->pad) ? " other-linked" : " other-unlinked") : ""));
      taken = !peer->refuses_flush_stop;
      break;
    }
    default:
      peer->events.push_back(GST_EVENT_TYPE_NAME(event));
  }
  gst_event_unref(event);
  return taken;
}

std::unique_ptr<Peer> MakePeer(const char* name) {
  auto peer = std::make_unique<Peer>();
  peer->pad = GST_PAD(gst_object_ref_sink(gst_pad_new(name, GST_PAD_SINK)));
  g_object_set_data(G_OBJECT(peer->pad), "peer", peer.get());
  gst_pad_set_event_function(peer->pad, PeerEvent);
  gst_pad_set_active(peer->pad, TRUE);
  return peer;
}

void Drop(std::unique_ptr<Peer>& peer) {
  gst_pad_set_active(peer->pad, FALSE);
  gst_object_unref(peer->pad);
  peer.reset();
}

GstElement* Make(const char* factory, const char* name = nullptr) {
  GstElement* element = gst_element_factory_make(factory, name);
  if (!element) {
    std::cerr << "FAILED: cannot make a " << factory << '\n';
    std::exit(1);
  }
  return element;
}

// An element that will not go to NULL while told so.
bool refuses_null = false;
struct KeepsRunning {
  GstElement parent;
};
struct KeepsRunningClass {
  GstElementClass parent;
};
G_DEFINE_TYPE(KeepsRunning, keeps_running, GST_TYPE_ELEMENT)
GstStateChangeReturn keeps_running_change_state(GstElement* element, GstStateChange transition) {
  if (refuses_null && GST_STATE_TRANSITION_NEXT(transition) == GST_STATE_NULL)
    return GST_STATE_CHANGE_FAILURE;
  return GST_ELEMENT_CLASS(keeps_running_parent_class)->change_state(element, transition);
}
void keeps_running_class_init(KeepsRunningClass* type) {
  GST_ELEMENT_CLASS(type)->change_state = keeps_running_change_state;
}
void keeps_running_init(KeepsRunning*) {}

// A source bin as the steps need one: the bin, something inside that makes pictures, and the pad
// that carries them.
struct Sources {
  std::unique_ptr<NvDsSrcParentBin> record = std::make_unique<NvDsSrcParentBin>();
  NvDsSrcParentBin* operator->() {
    return record.get();
  }
  NvDsSrcParentBin* get() {
    return record.get();
  }
};

Sources Pictures() {
  Sources sources;
  sources->bin = gst_bin_new("multi_src_bin");
  GstElement* pictures = Make("fakesrc");
  gst_bin_add(GST_BIN(sources->bin), pictures);
  GstPad* inner = gst_element_get_static_pad(pictures, "src");
  gst_element_add_pad(sources->bin, gst_ghost_pad_new("src", inner));
  gst_object_unref(inner);
  return sources;
}

// A source of the bin that can carry sound: its own bin and the tee its sound leaves through.
void AddSource(Sources& sources, guint index) {
  const std::string name = "src_sub_bin" + std::to_string(index);
  NvDsSrcBin& source = sources->sub_bins[index];
  source.bin = gst_bin_new(name.c_str());
  source.uri_audio_tee = Make("tee", "uri_audio_tee");
  gst_bin_add(GST_BIN(source.bin), source.uri_audio_tee);
  gst_bin_add(GST_BIN(sources->bin), source.bin);
  if (sources->num_bins <= index)
    sources->num_bins = index + 1;
}

// The pad a source's sound leaves the sources by, made as the source bin makes it: a pad of the
// tee, a ghost of it on the source and a ghost of that on the bin.
std::string AddSound(Sources& sources, guint index) {
  NvDsSrcBin& source = sources->sub_bins[index];
  GstPad* tee = gst_element_request_pad_simple(source.uri_audio_tee, "src_%u");
  const std::string inner = "uri_audio_src_" + std::to_string(source.uri_audio_link_count++);
  GstPad* lifted = gst_ghost_pad_new(inner.c_str(), tee);
  gst_object_unref(tee);
  gst_element_add_pad(source.bin, lifted);
  const std::string outer = "hmaudio_uri_" + std::string(GST_ELEMENT_NAME(source.bin)) + "_0";
  gst_element_add_pad(sources->bin, gst_ghost_pad_new(outer.c_str(), lifted));
  return outer;
}

bool Feed(Sources& sources, const std::string& pad_name, Peer& peer) {
  GstPad* pad = gst_element_get_static_pad(sources->bin, pad_name.c_str());
  const bool linked = pad && gst_pad_link(pad, peer.pad) == GST_PAD_LINK_OK;
  if (pad)
    gst_object_unref(pad);
  return linked;
}

struct Asked {
  std::vector<std::string> pads;
  std::string skipped;
  int with_other_data = 0;
};

gboolean Skips(GstPad* pad, gpointer data) {
  auto* asked = static_cast<Asked*>(data);
  asked->pads.emplace_back(GST_PAD_NAME(pad));
  return asked->skipped == GST_PAD_NAME(pad);
}

gboolean SkipsNothing(GstPad*, gpointer) {
  return FALSE;
}

std::string Links(const hm::sources::SeekRecord& record) {
  std::string all;
  for (const auto& link : record.links)
    all += (all.empty() ? "" : " ") + link.name + ":" + std::to_string(link.audio_source);
  return all.empty() ? "none" : all;
}

void Begin() {
  using hm::sources::SeekBegin;
  using hm::sources::SeekRecord;
  // Pictures alone.
  {
    Sources sources = Pictures();
    auto peer = MakePeer("pictures");
    Check(Feed(sources, "src", *peer), "the stand-in's pictures were not linked");
    const int before = References(peer->pad);
    {
      SeekRecord record;
      Asked asked;
      Check(SeekBegin(sources.get(), Skips, &asked, &record), "sources that feed their pictures were refused");
      Check(Links(record) == "src:-1", "pictures alone were recorded as " + Links(record));
      Check(record.links.size() == 1 && record.links[0].peer == peer->pad, "the record does not hold the pad fed");
      Check(References(peer->pad) == before + 1, "the record holds no reference of its own to the pad fed");
      Check(asked.pads == std::vector<std::string>{"src"}, "the test of a pad was not asked once for the one pad");
    }
    Check(References(peer->pad) == before, "the record did not release the pad it held");
    gst_object_unref(sources->bin);
    Drop(peer);
  }
  // Pictures and the first source's sound, and a pad that feeds nothing.
  {
    Sources sources = Pictures();
    AddSource(sources, 0);
    const std::string sound = AddSound(sources, 0);
    GstElement* unused = Make("fakesrc");
    gst_bin_add(GST_BIN(sources->bin), unused);
    GstPad* idle = gst_element_get_static_pad(unused, "src");
    gst_element_add_pad(sources->bin, gst_ghost_pad_new("idle", idle));
    gst_object_unref(idle);
    auto pictures = MakePeer("pictures");
    auto heard = MakePeer("sound");
    Check(Feed(sources, "src", *pictures) && Feed(sources, sound, *heard), "the stand-in was not linked");
    // The pads the walk passes: the two the sources feed by, the source's own for its sound, the tee's
    // behind it, the one behind the pictures, and the one that feeds nothing.
    GstPad* outer = Pad(sources->bin, sound);
    GstPad* lifted = Pad(sources->sub_bins[0].bin, "uri_audio_src_0");
    GstPad* tee = Target(lifted);
    GstPad* shown = Pad(sources->bin, "src");
    GstPad* behind = Target(shown);
    GstPad* fed_nothing = Pad(sources->bin, "idle");
    GstPad* const walked[] = {outer, lifted, tee, shown, behind, fed_nothing};
    std::vector<int> before;
    for (GstPad* pad : walked)
      before.push_back(References(pad));
    const int bin_before = References(sources->bin);
    {
      SeekRecord record;
      Asked asked;
      Check(SeekBegin(sources.get(), Skips, &asked, &record), "sources that feed pictures and sound were refused");
      Check(
          Links(record) == "src:-1 " + sound + ":0",
          "pictures and the first source's sound were recorded as " + Links(record));
      Check(asked.pads.size() == 3, "the test of a pad was not asked once for each of the three pads");
    }
    for (size_t i = 0; i < before.size(); ++i)
      Check(
          References(walked[i]) == before[i],
          "the walk kept a reference to a pad of the sources: " + std::to_string(i));
    Check(References(sources->bin) == bin_before, "the walk kept a reference to the sources");
    for (GstPad* pad : walked)
      gst_object_unref(pad);
    gst_object_unref(sources->bin);
    Drop(pictures);
    Drop(heard);
  }
  // The second source's sound is the second source's, and a source beyond the count is none.
  {
    Sources sources = Pictures();
    AddSource(sources, 0);
    AddSource(sources, 1);
    const std::string sound = AddSound(sources, 1);
    auto pictures = MakePeer("pictures");
    auto heard = MakePeer("sound");
    Check(Feed(sources, "src", *pictures) && Feed(sources, sound, *heard), "the stand-in was not linked");
    {
      SeekRecord record;
      Check(SeekBegin(sources.get(), SkipsNothing, nullptr, &record), "the second source's sound was refused");
      Check(Links(record) == "src:-1 " + sound + ":1", "the second source's sound was recorded as " + Links(record));
    }
    sources->num_bins = 1;
    {
      SeekRecord record;
      Check(
          !SeekBegin(sources.get(), SkipsNothing, nullptr, &record),
          "the sound of a source beyond the sources' count was taken for a source's");
      Check(Links(record) == "src:-1 " + sound + ":-1", "what a refused seek found was recorded as " + Links(record));
    }
    gst_object_unref(sources->bin);
    Drop(pictures);
    Drop(heard);
  }
  // A pad the application answers for is left out, linked or not; without the answer it refuses the seek.
  {
    Sources sources = Pictures();
    GstElement* more = Make("fakesrc");
    gst_bin_add(GST_BIN(sources->bin), more);
    GstPad* inner = gst_element_get_static_pad(more, "src");
    gst_element_add_pad(sources->bin, gst_ghost_pad_new("bridge", inner));
    gst_object_unref(inner);
    auto pictures = MakePeer("pictures");
    auto bridged = MakePeer("bridged");
    Check(Feed(sources, "src", *pictures) && Feed(sources, "bridge", *bridged), "the stand-in was not linked");
    const int before = References(bridged->pad);
    {
      SeekRecord record;
      Asked asked;
      asked.skipped = "bridge";
      Check(SeekBegin(sources.get(), Skips, &asked, &record), "a pad the application answered for refused the seek");
      Check(Links(record) == "src:-1", "with a pad left out the record is " + Links(record));
      Check(References(bridged->pad) == before, "a pad that was left out is held");
      Check(asked.pads == (std::vector<std::string>{"src", "bridge"}), "the test was not asked for each pad in turn");
    }
    {
      SeekRecord record;
      Check(
          !SeekBegin(sources.get(), SkipsNothing, nullptr, &record),
          "a pad that is neither the pictures' nor a source's sound did not refuse the seek");
      Check(Links(record) == "src:-1 bridge:-1", "what a refused seek found was recorded as " + Links(record));
      Check(References(bridged->pad) == before + 1, "a refused seek's record does not hold what it found");
    }
    Check(References(bridged->pad) == before, "a refused seek's record did not release what it held");
    gst_object_unref(sources->bin);
    Drop(pictures);
    Drop(bridged);
  }
  // Sources that feed nothing.
  {
    Sources sources = Pictures();
    SeekRecord record;
    Check(!SeekBegin(sources.get(), SkipsNothing, nullptr, &record), "sources that feed nothing began a seek");
    Check(record.links.empty(), "sources that feed nothing left a record");
    gst_object_unref(sources->bin);
  }
  // A pad that has lost what it stood for carries nobody's sound.
  {
    Sources sources = Pictures();
    AddSource(sources, 0);
    const std::string sound = AddSound(sources, 0);
    auto heard = MakePeer("sound");
    Check(Feed(sources, sound, *heard), "the stand-in was not linked");
    GstPad* outer = gst_element_get_static_pad(sources->bin, sound.c_str());
    gst_ghost_pad_set_target(GST_GHOST_PAD(outer), nullptr);
    gst_object_unref(outer);
    SeekRecord record;
    Check(
        !SeekBegin(sources.get(), SkipsNothing, nullptr, &record),
        "a pad without a target was taken for a source's sound");
    Check(Links(record) == sound + ":-1", "a pad without a target was recorded as " + Links(record));
    gst_object_unref(sources->bin);
    Drop(heard);
  }
}

void Flush() {
  Sources sources = Pictures();
  AddSource(sources, 0);
  const std::string sound = AddSound(sources, 0);
  auto pictures = MakePeer("pictures");
  auto heard = MakePeer("sound");
  Check(Feed(sources, "src", *pictures) && Feed(sources, sound, *heard), "the stand-in was not linked");
  pictures->watched = heard->watched = sources.get();
  hm::sources::SeekRecord record;
  Check(hm::sources::SeekBegin(sources.get(), SkipsNothing, nullptr, &record), "the stand-in was refused");
  hm::sources::SeekFlush(sources.get(), record);
  Check(
      pictures->events == std::vector<std::string>{"flush-start"},
      "what the pictures feed was not told to flush, once, before the sources' waits were ended");
  Check(
      heard->events == std::vector<std::string>{"flush-start"},
      "what the sound feeds was not told to flush, once, before the sources' waits were ended");
  Check(sources->uri_playlist_terminal && sources->uri_playlist_delivery_aborted, "the sources' waits were not ended");
  gst_object_unref(sources->bin);
  Drop(pictures);
  Drop(heard);
}

void Stop() {
  static int decoder;
  for (const bool refused : {false, true}) {
    Sources sources = Pictures();
    AddSource(sources, 0);
    NvDsSrcBin& source = sources->sub_bins[0];
    source.src_elem = Make("identity");
    gst_bin_add(GST_BIN(source.bin), source.src_elem);
    g_object_set_data(G_OBJECT(source.src_elem), "hstream-uri-playlist-video-decoder", &decoder);
    source.uri_decode_pad_selection_mutex_initialized = TRUE;
    gst_bin_add(GST_BIN(sources->bin), GST_ELEMENT(g_object_new(keeps_running_get_type(), nullptr)));
    Check(
        gst_element_set_state(sources->bin, GST_STATE_READY) == GST_STATE_CHANGE_SUCCESS,
        "the stand-in did not reach READY");
    refuses_null = refused;
    const gboolean stopped = hm::sources::SeekStop(sources.get());
    refuses_null = false;
    const bool held = g_object_get_data(G_OBJECT(source.src_elem), "hstream-uri-playlist-video-decoder") != nullptr;
    GstState state = GST_STATE_VOID_PENDING;
    gst_element_get_state(source.src_elem, &state, nullptr, 0);
    if (refused) {
      Check(!stopped, "sources that did not stop were reported stopped");
      Check(held, "sources that did not stop gave up what they decoded with");
    } else {
      Check(stopped, "sources that stopped were reported as not stopped");
      Check(state == GST_STATE_NULL, "the sources did not go to NULL");
      Check(!held, "stopped sources kept what they decoded with");
    }
    gst_element_set_state(sources->bin, GST_STATE_NULL);
    gst_object_unref(sources->bin);
  }
}

void Unlink() {
  Sources sources = Pictures();
  AddSource(sources, 0);
  const std::string sound = AddSound(sources, 0);
  auto pictures = MakePeer("pictures");
  auto heard = MakePeer("sound");
  Check(Feed(sources, "src", *pictures) && Feed(sources, sound, *heard), "the stand-in was not linked");
  hm::sources::SeekRecord record;
  Check(hm::sources::SeekBegin(sources.get(), SkipsNothing, nullptr, &record), "the stand-in was refused");
  // A pad the sources no longer have is passed over.
  record.links.insert(record.links.begin(), {"gone", GST_PAD(gst_object_ref(pictures->pad)), -1});
  GstPad* shown = Pad(sources->bin, "src");
  GstPad* outer = Pad(sources->bin, sound);
  const int shown_before = References(shown);
  const int outer_before = References(outer);
  hm::sources::SeekUnlink(sources.get(), record);
  Check(!gst_pad_is_linked(pictures->pad), "the pictures still feed their pad");
  Check(!gst_pad_is_linked(heard->pad), "the sound still feeds its pad");
  Check(record.links.size() == 3, "unlinking changed the record");
  Check(
      References(shown) == shown_before && References(outer) == outer_before,
      "unlinking kept a reference to a pad of the sources");
  gst_object_unref(shown);
  gst_object_unref(outer);
  gst_object_unref(sources->bin);
  Drop(pictures);
  Drop(heard);
}

void Remove() {
  // Sources the pipeline holds.
  {
    Sources sources = Pictures();
    AddSource(sources, 0);
    sources->sub_bins[0].uri_list = g_new0(gchar*, 2);
    sources->sub_bins[0].uri_list[0] = g_strdup("file:///tmp/first.mp4");
    sources->sub_bins[0].num_uri_list = 1;
    g_mutex_init(&sources->uri_playlist_barrier_mutex);
    g_cond_init(&sources->uri_playlist_barrier_cond);
    sources->uri_playlist_barrier_initialized = TRUE;
    sources->has_uri_playlist = TRUE;
    GstElement* pipeline = gst_pipeline_new(nullptr);
    GstElement* bin = GST_ELEMENT(gst_object_ref(sources->bin));
    gst_bin_add(GST_BIN(pipeline), bin);
    Check(hm::sources::SeekRemove(sources.get(), pipeline), "sources of the pipeline were not removed");
    Check(GST_OBJECT_PARENT(bin) == nullptr, "the pipeline still holds the sources");
    const auto zeros = std::make_unique<NvDsSrcParentBin>();
    Check(std::memcmp(sources.get(), zeros.get(), sizeof *zeros) == 0, "the removed sources' record is not zeros");
    Check(
        hm::sources::Count(sources.get()) == 0 && !hm::sources::Element(sources.get()) &&
            !hm::sources::HasPlaylist(sources.get()),
        "removed sources do not answer as sources that were never made");
    gst_object_unref(bin);
    gst_object_unref(pipeline);
  }
  // Sources another pipeline holds are not this pipeline's to give up.
  {
    Sources sources = Pictures();
    sources->num_bins = 2;
    GstElement* holder = gst_pipeline_new(nullptr);
    GstElement* other = gst_pipeline_new(nullptr);
    GstElement* bin = sources->bin;
    gst_bin_add(GST_BIN(holder), bin);
    Check(!hm::sources::SeekRemove(sources.get(), other), "a pipeline gave up sources it does not hold");
    Check(sources->bin == bin && sources->num_bins == 2, "sources that were not removed lost their record");
    Check(GST_OBJECT_PARENT(bin) == GST_OBJECT(holder), "the sources left the pipeline that holds them");
    gst_object_unref(holder);
    gst_object_unref(other);
  }
}

// A playlist of two chapters that nothing opens.
NvDsSourceConfig Playlist() {
  NvDsSourceConfig config{};
  config.type = NV_DS_SOURCE_URI_MULTIPLE;
  config.enable = TRUE;
  config.uri = g_strdup("file:///tmp/seek-steps-first.mp4");
  config.uri_list = g_strdup("file:///tmp/seek-steps-first.mp4;file:///tmp/seek-steps-second.mp4");
  return config;
}

guint BatchSize(GstElement* mux) {
  guint size = 0;
  g_object_get(mux, "batch-size", &size, nullptr);
  return size;
}

void CreateAndConfigure() {
  using hm::sources::SeekConfigure;
  using hm::sources::SeekCreate;
  const char* hook = "HM_TEST_RUNTIME_SEEK_INJECT_REPLACEMENT_PLAYLIST_CALLBACK";
  const std::string fenced =
      "HSTREAM_URI_PLAYLIST_CALLBACK status=replacement-fenced action=replacement-switch source=0\n";
  // Sources are made from the configurations and the pipeline takes them, stopped.
  {
    // Two configurations stand there and the launch counts one.
    NvDsSourceConfig configs[2] = {Playlist(), Playlist()};
    Sources sources;
    GstElement* pipeline = gst_pipeline_new(nullptr);
    const gboolean created = SeekCreate(sources.get(), pipeline, 1, configs);
    Check(created, "sources were not made from a playlist's configuration");
    if (!created || !sources->bin || !sources->streammux) {
      // Nothing of the rest can be asked of sources that were not made.
      gst_object_unref(pipeline);
      for (auto& config : configs) {
        g_free(config.uri);
        g_free(config.uri_list);
      }
      return;
    }
    Check(sources->bin && GST_OBJECT_PARENT(sources->bin) == GST_OBJECT(pipeline), "the pipeline did not take them");
    Check(
        sources->num_bins == 1 && sources->has_uri_playlist && sources->streammux && sources->sub_bins[0].bin &&
            !sources->sub_bins[1].bin && sources->sub_bins[0].config == &configs[0],
        "the sources made are not the one playlist the launch counts, with what batches it");
    GstState state = GST_STATE_VOID_PENDING;
    gst_element_get_state(sources->bin, &state, nullptr, 0);
    Check(state == GST_STATE_NULL, "the sources made are not stopped");

    // The launch's settings for what batches them are given where the launch had settings.
    const guint unset = BatchSize(sources->streammux);
    NvDsStreammuxConfig mux{};
    mux.batch_size = unset + 5;
    g_unsetenv(hook);
    printed.clear();
    Check(SeekConfigure(sources.get(), &mux), "sources of a launch without mux settings were not configured");
    Check(BatchSize(sources->streammux) == unset, "settings the launch did not give were applied");
    Check(
        !g_atomic_int_get(&sources->sub_bins[0].uri_playlist_callbacks_enabled),
        "what the new sources ask of the main context is not held back");
    Check(printed.empty(), "the fence was tried without the hook: " + printed);
    mux.is_parsed = TRUE;
    Check(SeekConfigure(sources.get(), &mux), "sources of a launch with mux settings were not configured");
    Check(BatchSize(sources->streammux) == unset + 5, "the launch's settings were not applied");

    // The hook tries the fence: a callback asked of the new sources is not queued.
    g_setenv(hook, "1", TRUE);
    printed.clear();
    Check(SeekConfigure(sources.get(), &mux), "the fence did not hold a callback back");
    Check(printed == fenced, "the fence's hook printed: " + printed);
    g_unsetenv(hook);

    // A fence that does not hold. The fence is the source's flag, which the deferral exchanges for
    // FALSE where it is TRUE: a flag with another value stays as it is and lets a callback through,
    // which stands here for a fence that failed. The hook's callback is then queued, the playlist and
    // the hook say so, and the step fails.
    g_atomic_int_set(&sources->sub_bins[0].uri_playlist_callbacks_enabled, 2);
    printed.clear();
    g_setenv(hook, "1", TRUE);
    Check(!SeekConfigure(sources.get(), &mux), "a callback that the fence let through did not fail the step");
    g_unsetenv(hook);
    Check(
        printed ==
            "HSTREAM_URI_PLAYLIST_CALLBACK status=queued action=switch source=0\n"
            "HSTREAM_URI_PLAYLIST_CALLBACK status=unsafe-queued action=replacement-switch source=0\n",
        "a callback that the fence let through was reported as: " + printed);
    const gint let_through = g_atomic_int_get(&sources->sub_bins[0].uri_switch_source_id);
    Check(let_through > 0, "the callback that was let through is not the first source's");
    if (let_through > 0)
      g_source_remove(static_cast<guint>(let_through));
    Check(
        g_atomic_int_get(&sources->sub_bins[0].uri_switch_source_id) == 0,
        "the callback that was let through is still the source's after it was taken back");
    g_atomic_int_set(&sources->sub_bins[0].uri_playlist_callbacks_enabled, FALSE);

    // Sources that already asked something of the main context cannot be fenced, and are given their
    // settings first all the same.
    mux.batch_size = unset + 9;
    g_atomic_int_set(&sources->sub_bins[0].uri_switch_source_id, 1);
    printed.clear();
    g_setenv(hook, "1", TRUE);
    Check(!SeekConfigure(sources.get(), &mux), "sources with a callback of their own under way were fenced");
    g_unsetenv(hook);
    Check(BatchSize(sources->streammux) == unset + 9, "the settings do not come before the fence");
    Check(printed.empty(), "the fence was tried where it could not be set: " + printed);
    g_atomic_int_set(&sources->sub_bins[0].uri_switch_source_id, 0);

    gst_object_unref(pipeline);
    release_uri_playlist_generation_state(sources.get());
    for (auto& config : configs) {
      g_free(config.uri);
      g_free(config.uri_list);
    }
  }
  // A configuration no source can be made from.
  {
    NvDsSourceConfig config{};
    config.type = NV_DS_SOURCE_IPC;
    config.enable = TRUE;
    Sources sources;
    GstElement* pipeline = gst_pipeline_new(nullptr);
    Check(!SeekCreate(sources.get(), pipeline, 1, &config), "sources were made from a source that cannot be");
    Check(GST_BIN_NUMCHILDREN(pipeline) == 0, "the pipeline took sources that were not made");
    if (sources->bin)
      gst_object_unref(sources->bin);
    gst_object_unref(pipeline);
    release_uri_playlist_generation_state(sources.get());
  }
  // A pipeline that still has sources of that name does not take new ones.
  {
    NvDsSourceConfig config = Playlist();
    Sources sources;
    GstElement* pipeline = gst_pipeline_new(nullptr);
    gst_bin_add(GST_BIN(pipeline), gst_bin_new("multi_src_bin"));
    Check(!SeekCreate(sources.get(), pipeline, 1, &config), "a pipeline took a second set of sources");
    // The pipeline has let go of the sources it turned down: nothing of them is looked at here.
    Check(GST_BIN_NUMCHILDREN(pipeline) == 1, "the pipeline holds the sources it turned down");
    gst_object_unref(pipeline);
    release_uri_playlist_generation_state(sources.get());
    g_free(config.uri);
    g_free(config.uri_list);
  }
}

// New sources as SeekLink() finds them: the pictures' pad, and a source that can carry sound.
Sources Replacement(guint sound_count) {
  Sources sources = Pictures();
  AddSource(sources, 0);
  sources->sub_bins[0].uri_audio_link_count = sound_count;
  return sources;
}

void Link() {
  using hm::sources::SeekLink;
  using hm::sources::SeekRecord;
  const auto record_of = [](SeekRecord& record, const std::string& name, Peer& peer, int audio) {
    record.links.push_back({name, GST_PAD(gst_object_ref(peer.pad)), audio});
  };
  // Pictures and a source's sound: the sound's pads are made again under the names they had, each
  // pad is fed again and told that the flush is over, one link after the other.
  {
    Sources sources = Replacement(3);
    auto pictures = MakePeer("pictures");
    auto heard = MakePeer("sound");
    pictures->other = heard.get();
    heard->other = pictures.get();
    SeekRecord record;
    record_of(record, "src", *pictures, -1);
    record_of(record, "hmaudio_uri_src_sub_bin0_0", *heard, 0);
    GstPad* shown = Pad(sources->bin, "src");
    const int shown_before = References(shown);
    Check(SeekLink(sources.get(), record), "new sources were not linked to what the old ones fed");
    Check(References(shown) == shown_before, "linking kept a reference to the pictures' pad");
    gst_object_unref(shown);
    {
      // The same pads as the source bin makes them, fed the same way: each holds what its like holds.
      Sources model = Replacement(3);
      const std::string sound = AddSound(model, 0);
      auto fed = MakePeer("model");
      Check(Feed(model, sound, *fed), "the model was not linked");
      GstPad* made[] = {
          Pad(sources->bin, "hmaudio_uri_src_sub_bin0_0"), Pad(sources->sub_bins[0].bin, "uri_audio_src_3"), nullptr};
      GstPad* like[] = {Pad(model->bin, sound), Pad(model->sub_bins[0].bin, "uri_audio_src_3"), nullptr};
      if (made[1] && like[1]) {
        made[2] = Target(made[1]);
        like[2] = Target(like[1]);
      }
      for (int i = 0; i < 3; ++i) {
        Check(made[i] && like[i], "a pad of the sound is missing: " + std::to_string(i));
        if (made[i] && like[i])
          Check(
              References(made[i]) == References(like[i]),
              "a pad made for the sound holds other references than the source bin's own: " + std::to_string(i));
        if (made[i])
          gst_object_unref(made[i]);
        if (like[i])
          gst_object_unref(like[i]);
      }
      gst_object_unref(model->bin);
      Drop(fed);
    }
    Check(gst_pad_is_linked(pictures->pad) && gst_pad_is_linked(heard->pad), "a pad of the record is not fed");
    Check(
        pictures->events == std::vector<std::string>{"flush-stop reset preserve other-unlinked"},
        "what the pictures feed was not told the flush is over, with the camera kept, before the next link");
    Check(
        heard->events == std::vector<std::string>{"flush-stop reset preserve other-linked"},
        "what the sound feeds was not told the flush is over, with the camera kept");
    Check(sources->sub_bins[0].uri_audio_link_count == 4, "the source did not count the pad made for its sound");
    GstPad* lifted = gst_element_get_static_pad(sources->sub_bins[0].bin, "uri_audio_src_3");
    GstPad* outer = gst_element_get_static_pad(sources->bin, "hmaudio_uri_src_sub_bin0_0");
    Check(lifted && outer, "the sound's two pads were not made under their names");
    if (lifted && outer) {
      GstPad* inner = gst_ghost_pad_get_target(GST_GHOST_PAD(lifted));
      Check(
          inner && GST_OBJECT_PARENT(inner) == GST_OBJECT(sources->sub_bins[0].uri_audio_tee),
          "the sound's pad does not come from the source's tee");
      if (inner)
        gst_object_unref(inner);
      GstPad* middle = gst_ghost_pad_get_target(GST_GHOST_PAD(outer));
      Check(middle == lifted, "the sound's pad on the sources is not the source's own, lifted");
      if (middle)
        gst_object_unref(middle);
      GstPad* fed = gst_pad_get_peer(outer);
      Check(fed == heard->pad, "the sound does not feed the pad the record names for it");
      if (fed)
        gst_object_unref(fed);
    }
    if (lifted)
      gst_object_unref(lifted);
    if (outer)
      gst_object_unref(outer);
    gst_object_unref(sources->bin);
    Drop(pictures);
    Drop(heard);
  }
  // What GStreamer itself says, on this version, of the two refusals three of the failures below ask
  // of it: of a pad asked of an element that has no such template, and of a pad whose name is taken.
  int told_no_template = 0;
  int told_name_taken = 0;
  {
    GstElement* plain = GST_ELEMENT(gst_object_ref_sink(Make("identity")));
    int before = logged;
    if (GstPad* none = gst_element_request_pad_simple(plain, "src_%u"))
      gst_object_unref(none);
    told_no_template = logged - before;
    gst_object_unref(plain);
    GstElement* holder = GST_ELEMENT(gst_object_ref_sink(gst_bin_new(nullptr)));
    gst_element_add_pad(holder, gst_pad_new("taken", GST_PAD_SRC));
    before = logged;
    gst_element_add_pad(holder, gst_pad_new("taken", GST_PAD_SRC));
    told_name_taken = logged - before;
    gst_object_unref(holder);
  }
  // Each way the step fails, and that it stops there.
  struct Failure {
    const char* what;
    const char* says;
  };
  const Failure cases[] = {
      {"no tee", ""},
      {"source pad taken", ""},
      {"outer pad taken", ""},
      {"no pictures", "Source seek could not restore link src\n"},
      {"peer busy", "Source seek could not restore link src\n"},
      {"flush refused", "Source seek flush was rejected by link src\n"},
  };
  for (const Failure& failure : cases) {
    const std::string what = failure.what;
    Sources sources = Replacement(0);
    auto pictures = MakePeer("pictures");
    auto heard = MakePeer("sound");
    auto last = MakePeer("last");
    SeekRecord record;
    const bool sound_first = what == "no tee" || what == "source pad taken" || what == "outer pad taken";
    if (sound_first)
      record_of(record, "sound", *heard, 0);
    record_of(record, "src", *pictures, -1);
    record_of(record, "later", *last, 0);
    Sources busy = Pictures();
    if (what == "no tee") {
      gst_bin_remove(GST_BIN(sources->sub_bins[0].bin), sources->sub_bins[0].uri_audio_tee);
      sources->sub_bins[0].uri_audio_tee = Make("identity");
      gst_bin_add(GST_BIN(sources->sub_bins[0].bin), sources->sub_bins[0].uri_audio_tee);
    } else if (what == "source pad taken") {
      gst_element_add_pad(sources->sub_bins[0].bin, gst_pad_new("uri_audio_src_0", GST_PAD_SRC));
    } else if (what == "outer pad taken") {
      gst_element_add_pad(sources->bin, gst_pad_new("sound", GST_PAD_SRC));
    } else if (what == "no pictures") {
      GstPad* pad = gst_element_get_static_pad(sources->bin, "src");
      gst_element_remove_pad(sources->bin, pad);
      gst_object_unref(pad);
    } else if (what == "peer busy") {
      Check(Feed(busy, "src", *pictures), "the stand-in was not linked");
    } else {
      pictures->refuses_flush_stop = true;
    }
    complained.clear();
    const int logged_before = logged;
    Check(!SeekLink(sources.get(), record), "linking did not fail: " + what);
    Check(complained == failure.says, "linking that failed (" + what + ") said: " + complained);
    // A step that went on after its failure would hand GStreamer what it refuses: the failure is told
    // off as often as the one refusal it asks for is, and not once more.
    const int told = what == "no tee"                             ? told_no_template
        : what == "source pad taken" || what == "outer pad taken" ? told_name_taken
                                                                  : 0;
    Check(
        logged - logged_before == told,
        "linking that failed (" + what + ") was told off by GStreamer " + std::to_string(logged - logged_before) +
            " times, not " + std::to_string(told));
    Check(!gst_pad_is_linked(last->pad) && last->events.empty(), "linking went on after it failed: " + what);
    if (sound_first)
      Check(pictures->events.empty(), "the pictures were linked after the sound failed: " + what);
    if (what == "source pad taken")
      Check(sources->sub_bins[0].uri_audio_link_count == 1, "the pad's number was not taken before the pad");
    if (what == "flush refused")
      Check(gst_pad_is_linked(pictures->pad), "the link was not made before the flush's end was sent");
    gst_object_unref(sources->bin);
    gst_object_unref(busy->bin);
    Drop(pictures);
    Drop(heard);
    Drop(last);
  }
}

void Start() {
  Sources sources = Pictures();
  Check(!hm::sources::SeekStart(sources.get()), "sources in no pipeline were reported started");
  GstElement* pipeline = gst_pipeline_new(nullptr);
  gst_bin_add(GST_BIN(pipeline), sources->bin);
  gst_element_set_locked_state(sources->bin, TRUE);
  Check(
      gst_element_set_state(pipeline, GST_STATE_READY) == GST_STATE_CHANGE_SUCCESS,
      "the stand-in's pipeline did not reach READY");
  gst_element_set_locked_state(sources->bin, FALSE);
  GstState state = GST_STATE_VOID_PENDING;
  gst_element_get_state(sources->bin, &state, nullptr, 0);
  Check(state == GST_STATE_NULL, "the stand-in followed its pipeline by itself");
  Check(hm::sources::SeekStart(sources.get()), "sources of a pipeline were not started");
  gst_element_get_state(sources->bin, &state, nullptr, GST_SECOND);
  Check(state == GST_STATE_READY, "the sources did not take their pipeline's state");
  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(pipeline);
}

void Admission() {
  struct Sink {
    NvDsSinkType type;
    const char* name;
    bool renders;
  };
  const Sink sinks[] = {
      {NV_DS_SINK_FAKE, "the discard sink", false},
#if defined(IS_TEGRA)
      {NV_DS_SINK_RENDER_3D, "the 3D sink", true},
#else
      {NV_DS_SINK_RENDER_EGL, "the EGL sink", true},
#endif
      {NV_DS_SINK_ENCODE_FILE, "the Program archive", false},
      {NV_DS_SINK_UDPSINK, "the network sink", false},
      {NV_DS_SINK_RENDER_DRM, "the DRM sink", true},
      {NV_DS_SINK_MSG_CONV_BROKER, "the broker", false},
      {NV_DS_SINK_WEBRTC, "the WebRTC sink", false},
      {NV_DS_SINK_ENCODE_STITCHED_FILE, "the stitched archive", false},
      {NV_DS_SINK_ENCODE_PROGRAM_4K_FILE, "the 3840x2160 archive", false},
      {NV_DS_SINK_ENCODE_PROGRAM_MOBILE_FILE, "the mobile archive", false},
  };
  for (const Sink& sink : sinks) {
    Check(
        !sink_type_admits_seek(sink.type, FALSE) == !sink.renders,
        std::string(sink.name) + (sink.renders ? " refuses" : " admits") + " a seek of a run that renders");
    Check(
        !sink_type_admits_seek(sink.type, TRUE) == (sink.type != NV_DS_SINK_WEBRTC),
        std::string(sink.name) + (sink.type == NV_DS_SINK_WEBRTC ? " refuses" : " admits") +
            " a seek of a browser's private session");
  }
}

} // namespace

int main(int argc, char** argv) {
  // A step that never returns ends the test here, not at the suite's time limit.
  alarm(120);
  g_log_set_writer_func(CountLogged, nullptr, nullptr);
  gst_init(&argc, &argv);
  GST_DEBUG_CATEGORY_INIT(NVDS_APP, "NVDS_APP", 0, nullptr);
  g_set_print_handler(Print);
  g_set_printerr_handler(Complain);
  // A case that asks GStreamer for nothing it refuses is told nothing by GLib's log.
  const auto quiet = [](const char* name, void (*body)()) {
    const int before = logged;
    body();
    Check(
        logged == before,
        std::string(name) + " was told off by GStreamer " + std::to_string(logged - before) + " times");
  };
  quiet("what the sources feed", Begin);
  quiet("the flush", Flush);
  quiet("the stop", Stop);
  quiet("the unlink", Unlink);
  Remove();
  CreateAndConfigure();
  Link();
  quiet("the start", Start);
  quiet("admission", Admission);
  if (failures) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  return 0;
}
