// NVIDIA's side of the application's sources (ApplicationSources.h), linked with the model alone.
//
// Each of its fifteen functions is asked over source bins the test fills by hand: a bin that
// was never made, which is all zeros, and bins with one member set at a time, so that a function
// which read its neighbour's member would answer for the wrong one. The two that walk the
// sources are asked over every way a source can be left out, and the one that takes the
// pairing's lock is held to it by a second thread. No element is made and nothing is started:
// the elements here are addresses that nothing follows.
//
// RecoverFromError() follows a message's source through its parents, so its cases, and only
// they, make elements: a pipeline that is never started, with two sources in it. The restart it
// hands to the main loop is reset_source_pipeline(), which the source bin defines and this
// program does not link: the test defines it, sees which source would be started again, and
// resets nothing. Those cases end the test if they have not finished in half a minute, which is
// half of what the rule's size allows the whole test, since a walk that does not end cannot be
// stopped from outside it. GStreamer is started for them with nothing of the host's: it is given
// no directory to look for plugins in and a registry of the test's own, and the one element the
// sources ask for by its factory's name, a file reader, is a type of this file.
#include "src/apps/apps-common/ApplicationSources.h"

#include "hstream/src/apps/apps-common/deepstream_sources.h"

#include <malloc.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using Bin = std::unique_ptr<NvDsSrcParentBin>;

int failures = 0;

void Check(bool held, const std::string& what) {
  if (!held) {
    ++failures;
    std::cerr << "FAILED: " << what << '\n';
  }
}

// A source bin as the application holds one before its sources are made: every member zero.
Bin Unmade() {
  return std::make_unique<NvDsSrcParentBin>();
}

// Addresses that stand for elements, lists and configurations. Nothing asked here follows one.
GstElement* Stand(int index) {
  static char storage[64];
  return reinterpret_cast<GstElement*>(&storage[index]);
}

gchar** List() {
  static gchar* entries[2] = {nullptr, nullptr};
  return entries;
}

struct Flag {
  const char* name;
  gboolean NvDsSrcParentBin::* member;
  gboolean (*asked)(const NvDsSrcParentBin*);
};

const Flag kFlags[] = {
    {"ExactPair", &NvDsSrcParentBin::uri_playlist_exact_pairing_enabled, hm::sources::ExactPair},
    {"HasPlaylist", &NvDsSrcParentBin::has_uri_playlist, hm::sources::HasPlaylist},
    {"Live", &NvDsSrcParentBin::live_source, hm::sources::Live},
    {"MuxIsLossless", &NvDsSrcParentBin::lossless_nvstreammux, hm::sources::MuxIsLossless},
    {"InitialOffsetsConfigured",
     &NvDsSrcParentBin::uri_playlist_initial_offsets_configured,
     hm::sources::InitialOffsetsConfigured},
};

// What every function answers for a bin that was never made, or was torn down.
void CheckUnmade() {
  const Bin bin = Unmade();
  for (const Flag& flag : kFlags)
    Check(!flag.asked(bin.get()), std::string(flag.name) + " answers yes for sources that were never made");
  Check(!hm::sources::AllPlaylists(bin.get()), "AllPlaylists answers yes for no sources");
  Check(hm::sources::Count(bin.get()) == 0, "Count is not zero for sources that were never made");
  Check(hm::sources::Element(bin.get()) == nullptr, "Element gives one for sources that were never made");
  Check(hm::sources::Mux(bin.get()) == nullptr, "Mux gives one for sources that were never made");
  Check(!hm::sources::PairFrameRate(bin.get()), "PairFrameRate gives a rate for sources that were never made");
  Check(hm::sources::RecordedCameras(bin.get()).empty(), "RecordedCameras lists one for sources that were never made");
  Check(!hm::sources::InitialSeekPending(bin.get()), "InitialSeekPending answers yes for sources that were never made");
  hm::sources::ForgetMux(bin.get());
  const Bin zero = Unmade();
  Check(
      std::memcmp(bin.get(), zero.get(), sizeof(NvDsSrcParentBin)) == 0,
      "ForgetMux changed sources that were never made");
}

// Each of the five flags is its own member: with one set, its function says yes and the four
// others say no.
void CheckFlags() {
  for (const Flag& set : kFlags) {
    const Bin bin = Unmade();
    (*bin).*set.member = TRUE;
    for (const Flag& flag : kFlags) {
      const bool expected = &flag == &set;
      Check(
          bool(flag.asked(bin.get())) == expected,
          std::string(flag.name) + (expected ? " does not answer for its own member" : " answers for the member of ") +
              (expected ? "" : set.name));
    }
    Check(!hm::sources::AllPlaylists(bin.get()), std::string("AllPlaylists answers for the member of ") + set.name);
    Check(
        !hm::sources::InitialSeekPending(bin.get()),
        std::string("InitialSeekPending answers for the member of ") + set.name);
    Check(hm::sources::Count(bin.get()) == 0, std::string("Count answers for the member of ") + set.name);
  }
}

// The count, the two elements and the mux's flag.
void CheckCountAndElements() {
  const Bin bin = Unmade();
  bin->num_bins = 3;
  bin->num_fr_on = 7;
  Check(hm::sources::Count(bin.get()) == 3, "Count is not the number of sources made");
  bin->bin = Stand(1);
  bin->pre_mux_tee = Stand(2);
  bin->streammux = Stand(3);
  bin->nvmultiurisrcbin = Stand(4);
  bin->sub_bins[0].bin = Stand(5);
  Check(hm::sources::Element(bin.get()) == Stand(1), "Element is not the bin the pipeline adds");
  Check(hm::sources::Mux(bin.get()) == Stand(3), "Mux is not the sources' mux");

  // ForgetMux clears the mux's flag and nothing else: every other byte of a bin that is not
  // zero anywhere stays as it was.
  const Bin filled = Unmade();
  std::memset(static_cast<void*>(filled.get()), 0x5a, sizeof(NvDsSrcParentBin));
  const Bin expected = Unmade();
  std::memcpy(static_cast<void*>(expected.get()), filled.get(), sizeof(NvDsSrcParentBin));
  expected->lossless_nvstreammux = FALSE;
  Check(hm::sources::MuxIsLossless(filled.get()), "MuxIsLossless says no of a flag that is set");
  hm::sources::ForgetMux(filled.get());
  Check(!hm::sources::MuxIsLossless(filled.get()), "ForgetMux left the mux's flag set");
  Check(
      std::memcmp(filled.get(), expected.get(), sizeof(NvDsSrcParentBin)) == 0,
      "ForgetMux changed more than the mux's flag");
}

// The pipeline is gone: every network camera's depayloader is forgotten, at each place the bin
// has and whatever its count of sources says, and nothing else of the bin changes.
void CheckTearDown() {
  const NvDsSourceType kTypes[] = {
      NV_DS_SOURCE_RTSP,
      NV_DS_SOURCE_CAMERA_V4L2,
      NV_DS_SOURCE_URI,
      NV_DS_SOURCE_URI_MULTIPLE,
      NV_DS_SOURCE_RTSP,
      NV_DS_SOURCE_CAMERA_CSI,
      NV_DS_SOURCE_AUDIO_WAV,
      NV_DS_SOURCE_AUDIO_URI,
      NV_DS_SOURCE_ALSA_SRC,
      NV_DS_SOURCE_IPC,
  };
  NvDsSourceConfig configs[G_N_ELEMENTS(kTypes)] = {};
  NvDsSourceConfig network{};
  network.type = NV_DS_SOURCE_RTSP;
  // A bin that is zero nowhere, so that a store to any other member shows. Its places are then
  // given what the function follows: a configuration of each type at the first ten, which
  // begin with a network camera and hold a second one, a network camera at the last place the
  // bin has, and none at the places between.
  const Bin bin = Unmade();
  std::memset(static_cast<void*>(bin.get()), 0x5a, sizeof(NvDsSrcParentBin));
  for (guint place = 0; place < MAX_SOURCE_BINS; ++place) {
    bin->sub_bins[place].config = nullptr;
    bin->sub_bins[place].depay = Stand(static_cast<int>(place % 60));
  }
  for (guint place = 0; place < G_N_ELEMENTS(kTypes); ++place) {
    configs[place].type = kTypes[place];
    bin->sub_bins[place].config = &configs[place];
  }
  bin->sub_bins[MAX_SOURCE_BINS - 1].config = &network;
  // No source was counted: the places are the bin's, not the first few.
  bin->num_bins = 0;
  const Bin expected = Unmade();
  std::memcpy(static_cast<void*>(expected.get()), bin.get(), sizeof(NvDsSrcParentBin));
  for (guint place = 0; place < G_N_ELEMENTS(kTypes); ++place) {
    if (kTypes[place] == NV_DS_SOURCE_RTSP)
      expected->sub_bins[place].depay = nullptr;
  }
  expected->sub_bins[MAX_SOURCE_BINS - 1].depay = nullptr;

  hm::sources::TearDown(bin.get());
  for (guint place = 0; place < G_N_ELEMENTS(kTypes); ++place) {
    const bool forgotten = bin->sub_bins[place].depay == nullptr;
    Check(
        forgotten == (kTypes[place] == NV_DS_SOURCE_RTSP),
        std::string("TearDown ") + (forgotten ? "forgot" : "kept") + " the depayloader of a source of type " +
            std::to_string(kTypes[place]) + " at place " + std::to_string(place));
  }
  Check(bin->sub_bins[G_N_ELEMENTS(kTypes)].depay != nullptr, "TearDown followed a place without a configuration");
  Check(
      bin->sub_bins[MAX_SOURCE_BINS - 1].depay == nullptr,
      "TearDown kept the depayloader of a network camera at the bin's last place");
  Check(
      std::memcmp(bin.get(), expected.get(), sizeof(NvDsSrcParentBin)) == 0,
      "TearDown changed more than the network cameras' depayloaders");
  // Said again, it stores the same.
  hm::sources::TearDown(bin.get());
  Check(
      std::memcmp(bin.get(), expected.get(), sizeof(NvDsSrcParentBin)) == 0,
      "TearDown, said twice, changed the bin the second time");

  // Sources that were never made: nothing to forget and nothing changed.
  const Bin unmade = Unmade();
  hm::sources::TearDown(unmade.get());
  const Bin zero = Unmade();
  Check(
      std::memcmp(unmade.get(), zero.get(), sizeof(NvDsSrcParentBin)) == 0,
      "TearDown changed sources that were never made");
}

// What RecoverFromError() printed.
std::string printed;
void Capture(const gchar* text) {
  printed += text;
}

// The sources that were handed to the main loop to be started again, in order.
std::vector<NvDsSrcBin*> restarted;

// An element that no factory made, as one made of a type of a program's own is.
struct Plain {
  GstElement parent;
};
struct PlainClass {
  GstElementClass parent;
};
G_DEFINE_TYPE(Plain, plain, GST_TYPE_ELEMENT)
void plain_class_init(PlainClass*) {}
void plain_init(Plain*) {}

// The file reader of these cases. The sources ask two things of one: that a factory named
// filesrc made it, and its `location`. This type is registered under that name, so the cases
// load no plugin for their readers (CheckRecoverFromError() says how GStreamer is started).
struct Reader {
  GstElement parent;
  gchar* location;
};
struct ReaderClass {
  GstElementClass parent;
};
G_DEFINE_TYPE(Reader, reader, GST_TYPE_ELEMENT)
constexpr guint kReaderLocation = 1;
void reader_set_property(GObject* object, guint id, const GValue* value, GParamSpec* spec) {
  if (id != kReaderLocation) {
    G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, spec);
    return;
  }
  Reader* reader = reinterpret_cast<Reader*>(object);
  g_free(reader->location);
  reader->location = g_value_dup_string(value);
}
void reader_get_property(GObject* object, guint id, GValue* value, GParamSpec* spec) {
  if (id != kReaderLocation) {
    G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, spec);
    return;
  }
  g_value_set_string(value, reinterpret_cast<Reader*>(object)->location);
}
void reader_finalize(GObject* object) {
  g_free(reinterpret_cast<Reader*>(object)->location);
  G_OBJECT_CLASS(reader_parent_class)->finalize(object);
}
void reader_class_init(ReaderClass* reader_class) {
  GObjectClass* object_class = G_OBJECT_CLASS(reader_class);
  object_class->set_property = reader_set_property;
  object_class->get_property = reader_get_property;
  object_class->finalize = reader_finalize;
  g_object_class_install_property(
      object_class,
      kReaderLocation,
      g_param_spec_string(
          "location",
          "location",
          "The file this reader would read",
          nullptr,
          static_cast<GParamFlags>(G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));
  // A type without these four texts is not registered as a factory's.
  gst_element_class_set_static_metadata(
      GST_ELEMENT_CLASS(reader_class),
      "The test's file reader",
      "Source/File",
      "Holds a location and reads nothing",
      "application_sources_test");
}
void reader_init(Reader*) {}

// Two sources as create_multi_source_bin() leaves them, as far as an error's walk goes: the bin
// of them all, in a pipeline; in it each source's own bin; in that the source's element, which
// here is a bin with a file reader inside, and one more element beside it. And a file reader
// that belongs to no source.
struct Sources {
  Bin bin = Unmade();
  GstElement* pipeline = gst_pipeline_new("pipeline");
  GstElement* all = gst_bin_new("multi_src_bin");
  GstElement* own[2];
  GstElement* element[2];
  GstElement* reader[2];
  GstElement* beside[2];
  GstElement* outside = gst_element_factory_make("filesrc", "outside");

  Sources() {
    gst_bin_add(GST_BIN(pipeline), all);
    for (int source = 0; source < 2; ++source) {
      const std::string number = std::to_string(source);
      own[source] = gst_bin_new(("src_sub_bin" + number).c_str());
      element[source] = gst_bin_new(("src_elem" + number).c_str());
      reader[source] = gst_element_factory_make("filesrc", ("reader" + number).c_str());
      beside[source] = gst_bin_new(("beside" + number).c_str());
      if (reader[source]) {
        g_object_set(reader[source], "location", ("/recordings/camera" + number + ".mp4").c_str(), nullptr);
        gst_bin_add(GST_BIN(element[source]), reader[source]);
      }
      gst_bin_add_many(GST_BIN(own[source]), element[source], beside[source], nullptr);
      gst_bin_add(GST_BIN(all), own[source]);
      bin->sub_bins[source].bin = own[source];
      bin->sub_bins[source].src_elem = element[source];
    }
    if (outside)
      gst_bin_add(GST_BIN(pipeline), outside);
    bin->bin = all;
    bin->num_bins = 2;
  }
  ~Sources() {
    gst_object_unref(pipeline);
  }
  Sources(const Sources&) = delete;
  Sources& operator=(const Sources&) = delete;
};

// What one error came to.
struct Outcome {
  gboolean recovers;
  std::string printed;
  std::vector<NvDsSrcBin*> restarted;
  // Whether the bin is as it was but for the two sources' flags.
  bool rest_unchanged;
};

// Hands NVIDIA's side an error that `posted` posted, and lets the main loop run what was left
// for it. `domain` and `code` are the error's, `debug` what the element said beside it.
Outcome Error(
    Sources& sources,
    GstElement* posted,
    gboolean restart,
    const gchar* debug = "the element's own words",
    GQuark domain = GST_RESOURCE_ERROR,
    gint code = GST_RESOURCE_ERROR_READ) {
  GError* error = g_error_new_literal(domain, code, "Could not read from resource.");
  GstMessage* message = gst_message_new_error(GST_OBJECT_CAST(posted), error, debug);
  const Bin before = Unmade();
  std::memcpy(static_cast<void*>(before.get()), sources.bin.get(), sizeof(NvDsSrcParentBin));
  printed.clear();
  restarted.clear();
  Outcome outcome{};
  outcome.recovers = hm::sources::RecoverFromError(sources.bin.get(), message, error, debug, restart);
  // The restart is left for the default main context, and is not made in the call.
  const bool in_the_call = !restarted.empty();
  while (g_main_context_iteration(nullptr, FALSE)) {
  }
  // What is handed over is handed over once: the loop has nothing more of it.
  const std::size_t once = restarted.size();
  while (g_main_context_iteration(nullptr, FALSE)) {
  }
  Check(!in_the_call, "RecoverFromError started a source again inside the call, not from the main loop");
  Check(restarted.size() == once, "RecoverFromError left a restart with the main loop that runs again");
  outcome.printed = printed;
  outcome.restarted = restarted;
  for (int source = 0; source < 2; ++source)
    before->sub_bins[source].reconfiguring = sources.bin->sub_bins[source].reconfiguring;
  outcome.rest_unchanged = std::memcmp(before.get(), sources.bin.get(), sizeof(NvDsSrcParentBin)) == 0;
  gst_message_unref(message);
  g_error_free(error);
  return outcome;
}

// Whether an error was the run's: no source recovers, none is started again, no flag is set.
bool TheRuns(const Sources& sources, const Outcome& outcome) {
  return !outcome.recovers && outcome.restarted.empty() && !sources.bin->sub_bins[0].reconfiguring &&
      !sources.bin->sub_bins[1].reconfiguring && outcome.rest_unchanged;
}

// Whether an error was `source`'s to recover from by a restart handed to the main loop.
bool Restarts(const Sources& sources, const Outcome& outcome, int source) {
  return outcome.recovers && outcome.restarted == std::vector<NvDsSrcBin*>{&sources.bin->sub_bins[source]} &&
      sources.bin->sub_bins[source].reconfiguring && !sources.bin->sub_bins[1 - source].reconfiguring &&
      outcome.rest_unchanged;
}

std::string FileLine(int source, const std::string& path, const char* domain, gint code) {
  return "Source file error: source=" + std::to_string(source) + " path=" + path + " gst-domain=" + domain +
      " gst-code=" + std::to_string(code) + "\n";
}

// Ends the test, failed, if what it guards has not finished in time: a call that never comes
// back cannot be joined or stopped from here.
class Deadline {
 public:
  Deadline(std::chrono::seconds within, const char* what)
      : watcher_([this, within, what] {
          std::unique_lock<std::mutex> lock(mutex_);
          if (!finished_.wait_for(lock, within, [this] { return done_; })) {
            std::cerr << "FAILED: " << what << " did not finish in " << within.count() << " s\n";
            std::_Exit(1);
          }
        }) {}
  ~Deadline() {
    {
      const std::lock_guard<std::mutex> lock(mutex_);
      done_ = true;
    }
    finished_.notify_one();
    watcher_.join();
  }
  Deadline(const Deadline&) = delete;
  Deadline& operator=(const Deadline&) = delete;

 private:
  std::mutex mutex_;
  std::condition_variable finished_;
  bool done_ = false;
  // Last: the thread reads the members above.
  std::thread watcher_;
};

// An error of the pipeline's bus: which source posted it, the line for a file that could not be
// read, and the restart.
void CheckRecoverFromError() {
  // GStreamer starts with nothing of the host's. Its registry is a file of the test's own, which
  // is not there to be read, and it is given no directory to look for plugins in: so it loads no
  // plugin, starts no scanner of plugins and opens no device. Both spellings of each name are
  // set, since GStreamer reads the one that ends in its version first.
  const char* scratch = std::getenv("TEST_TMPDIR");
  const std::string registry =
      std::string(scratch ? scratch : g_get_tmp_dir()) + "/application-sources-test-registry.bin";
  for (const char* name : {"GST_REGISTRY_1_0", "GST_REGISTRY"})
    g_setenv(name, registry.c_str(), TRUE);
  for (const char* name :
       {"GST_PLUGIN_SYSTEM_PATH_1_0", "GST_PLUGIN_SYSTEM_PATH", "GST_PLUGIN_PATH_1_0", "GST_PLUGIN_PATH"})
    g_setenv(name, "", TRUE);
  g_setenv("GST_REGISTRY_FORK", "no", TRUE);
  // A registry that is read is left as it is. None is read here; were the file's name above taken
  // away, the caller's would be, and with no directory to look in GStreamer would write it back
  // without its plugins. With this it stays as it is, and the check below says that it was read.
  g_setenv("GST_REGISTRY_UPDATE", "no", TRUE);
  gst_init(nullptr, nullptr);
  {
    // Held here, since the cases below pass with the host's file reader too: every plugin this
    // GStreamer knows is one of the library's own, which has no file.
    GList* plugins = gst_registry_get_plugin_list(gst_registry_get());
    for (GList* plugin = plugins; plugin; plugin = plugin->next) {
      const gchar* file = gst_plugin_get_filename(GST_PLUGIN(plugin->data));
      Check(file == nullptr, std::string("GStreamer was started with a plugin of the host's: ") + (file ? file : ""));
    }
    gst_plugin_list_free(plugins);
  }
  Check(
      gst_element_register(nullptr, "filesrc", GST_RANK_NONE, reader_get_type()),
      "The test's file reader was not registered under the name filesrc");
  const Deadline deadline(std::chrono::seconds(30), "RecoverFromError's cases: a walk up an element's parents");
  const GPrintFunc earlier = g_set_printerr_handler(Capture);
  {
    const Sources made;
    if (!made.reader[0] || !made.reader[1] || !made.outside) {
      Check(false, "This GStreamer makes no filesrc: nothing of RecoverFromError was asked");
      g_set_printerr_handler(earlier);
      return;
    }
  }

  // Which source: the walk goes from the element that posted the error up through its parents,
  // and a source is found by its element or by its own bin.
  for (int source = 0; source < 2; ++source) {
    const std::string number = std::to_string(source);
    {
      // Its element.
      Sources sources;
      const Outcome outcome = Error(sources, sources.element[source], TRUE);
      Check(Restarts(sources, outcome, source), "An error of source " + number + "'s element is not that source's");
      Check(outcome.printed.empty(), "An error of a source's element, which reads no file, has a file's line");
    }
    {
      // Its own bin.
      Sources sources;
      const Outcome outcome = Error(sources, sources.own[source], TRUE);
      Check(Restarts(sources, outcome, source), "An error of source " + number + "'s bin is not that source's");
    }
    {
      // An element in its bin that is not inside its element: found by the bin.
      Sources sources;
      const Outcome outcome = Error(sources, sources.beside[source], TRUE);
      Check(
          Restarts(sources, outcome, source), "An error from inside source " + number + "'s bin is not that source's");
    }
    {
      // A source that has an element and no bin of its own: found by the element.
      Sources sources;
      sources.bin->sub_bins[source].bin = nullptr;
      const Outcome inside = Error(sources, sources.reader[source], TRUE);
      Check(
          Restarts(sources, inside, source),
          "An error from inside source " + number + "'s element is not that source's");
      sources.bin->sub_bins[source].reconfiguring = FALSE;
      const Outcome outside = Error(sources, sources.beside[source], TRUE);
      Check(
          TheRuns(sources, outside),
          "An error from beside the element of a source with no bin was taken for a source's");
    }
    {
      // The file reader inside its element, with the restart and without.
      Sources sources;
      const std::string path = "/recordings/camera" + number + ".mp4";
      const Outcome kept = Error(sources, sources.reader[source], FALSE);
      Check(TheRuns(sources, kept), "A source's error is recovered from though its sources are not started again");
      Check(
          kept.printed == FileLine(source, path, "gst-resource-error-quark", GST_RESOURCE_ERROR_READ),
          "The line for source " + number + "'s file is not the file's: " + kept.printed);
      const Outcome again =
          Error(sources, sources.reader[source], TRUE, "its words", GST_STREAM_ERROR, GST_STREAM_ERROR_DECODE);
      Check(Restarts(sources, again, source), "An error of source " + number + "'s file reader is not that source's");
      Check(
          again.printed == FileLine(source, path, "gst-stream-error-quark", GST_STREAM_ERROR_DECODE),
          "The file's line does not carry the error's own domain and code: " + again.printed);
    }
  }

  {
    // A file reader that was given no file.
    Sources sources;
    g_object_set(sources.reader[1], "location", nullptr, nullptr);
    const Outcome outcome = Error(sources, sources.reader[1], FALSE);
    Check(
        outcome.printed == FileLine(1, "(unknown)", "gst-resource-error-quark", GST_RESOURCE_ERROR_READ),
        "The line for a file reader without a file: " + outcome.printed);
  }
  {
    // A source's element that is itself the file reader.
    Sources sources;
    sources.bin->sub_bins[0].src_elem = sources.reader[0];
    sources.bin->sub_bins[0].bin = nullptr;
    const Outcome outcome = Error(sources, sources.reader[0], FALSE);
    Check(
        outcome.printed == FileLine(0, "/recordings/camera0.mp4", "gst-resource-error-quark", GST_RESOURCE_ERROR_READ),
        "The line for a source that is a file reader: " + outcome.printed);
  }
  {
    // An element inside a source that no factory made: no line, and the source is found.
    Sources sources;
    GstElement* plain = GST_ELEMENT(g_object_new(plain_get_type(), "name", "plain", nullptr));
    Check(gst_element_get_factory(plain) == nullptr, "The test's own element has a factory");
    gst_bin_add(GST_BIN(sources.element[1]), plain);
    const Outcome outcome = Error(sources, plain, TRUE);
    Check(Restarts(sources, outcome, 1), "An error of an element no factory made is not its source's");
    Check(outcome.printed.empty(), "An element no factory made has a file's line");
  }
  {
    // A message that names no element. There is nothing to walk up from, so the index stays where
    // the function began it, at the first source: with restarts that source is started again, as
    // bus_callback()'s lines did where they stood, and no file's line is printed; without restarts
    // the error is the run's.
    Sources sources;
    const Outcome with = Error(sources, nullptr, TRUE);
    Check(Restarts(sources, with, 0), "An error that names no element does not start the first source again");
    Check(with.printed.empty(), "An error that names no element has a file's line: " + with.printed);
    Sources others;
    const Outcome without = Error(others, nullptr, FALSE);
    Check(TheRuns(others, without), "An error that names no element is recovered from without restarts");
  }

  // Not a source's: nothing is printed, nothing is started again, and the error is the run's,
  // whatever the application says of restarts.
  {
    Sources sources;
    const Outcome reader = Error(sources, sources.outside, TRUE);
    Check(TheRuns(sources, reader), "An error of a file reader outside the sources was taken for a source's");
    Check(reader.printed.empty(), "A file reader outside the sources has a source's line: " + reader.printed);
    const Outcome whole = Error(sources, sources.all, TRUE);
    Check(TheRuns(sources, whole), "An error of the sources' bin itself was taken for one source's");
    const Outcome pipeline = Error(sources, sources.pipeline, TRUE);
    Check(TheRuns(sources, pipeline), "An error of the pipeline was taken for a source's");
  }
  {
    // The second source is not among the sources made when one was made.
    Sources sources;
    sources.bin->num_bins = 1;
    const Outcome second = Error(sources, sources.reader[1], TRUE);
    Check(TheRuns(sources, second), "An error past the sources made was taken for a source's");
    Check(second.printed.empty(), "An element past the sources made has a source's line: " + second.printed);
    const Outcome first = Error(sources, sources.reader[0], TRUE);
    Check(Restarts(sources, first, 0), "With one source made, its error is not its own");
  }
  {
    // No source was made: nobody's, though the elements stand where a source's would.
    Sources sources;
    sources.bin->num_bins = 0;
    const Outcome outcome = Error(sources, sources.reader[0], TRUE);
    Check(TheRuns(sources, outcome), "An error was taken for a source's though no source was made");
    Check(outcome.printed.empty(), "A line for a source's file though no source was made: " + outcome.printed);
  }

  // The restart. A source that is being started again is not handed over a second time, unless
  // the error is the server's own, and its error is still not the run's.
  {
    Sources sources;
    const Outcome first = Error(sources, sources.element[0], TRUE);
    Check(Restarts(sources, first, 0), "The first error of a source does not start it again");
    const Outcome second = Error(sources, sources.element[0], TRUE);
    Check(
        second.recovers && second.restarted.empty() && sources.bin->sub_bins[0].reconfiguring && second.rest_unchanged,
        "A source that is being started again was handed over again, or its error became the run's");
    const Outcome server =
        Error(sources, sources.element[0], TRUE, "rtspsrc: 500 (Internal Server Error) from the camera");
    Check(Restarts(sources, server, 0), "The server's own error does not start a source again that is being started");
    // The other source is its own.
    const Outcome other = Error(sources, sources.element[1], TRUE, "500 (Internal Server Error)");
    Check(
        other.recovers && other.restarted == std::vector<NvDsSrcBin*>{&sources.bin->sub_bins[1]} &&
            sources.bin->sub_bins[1].reconfiguring && other.rest_unchanged,
        "The server's own error starts a source twice, or not at all, that was not being started");
  }
  {
    // An element that said nothing beside its error: the first restart needs no words.
    Sources sources;
    const Outcome outcome = Error(sources, sources.element[1], TRUE, nullptr);
    Check(Restarts(sources, outcome, 1), "An error without the element's own words does not start its source again");
  }
  {
    // A source that is being started again and whose sources are not: the flag is left alone.
    Sources sources;
    sources.bin->sub_bins[1].reconfiguring = TRUE;
    const Outcome outcome = Error(sources, sources.element[1], FALSE, "500 (Internal Server Error)");
    Check(
        !outcome.recovers && outcome.restarted.empty() && sources.bin->sub_bins[1].reconfiguring &&
            outcome.rest_unchanged,
        "Without restarts a source's error was recovered from, or its flag changed");
  }
  {
    // The file's name is read into a copy of the function's own, which it frees: a thousand
    // errors of a file reader whose name is eight thousand characters leave no more memory in
    // use than the thousand before them did. Copies that were kept would be eight million bytes.
    Sources sources;
    const std::string path = "/" + std::string(8000, 'p');
    g_object_set(sources.reader[0], "location", path.c_str(), nullptr);
    const std::string line = FileLine(0, path, "gst-resource-error-quark", GST_RESOURCE_ERROR_READ);
    const auto thousand = [&] {
      bool lines = true;
      for (int error = 0; error < 1000; ++error)
        lines = Error(sources, sources.reader[0], FALSE).printed == line && lines;
      return lines;
    };
    const bool first = thousand();
    const long long before = static_cast<long long>(mallinfo2().uordblks);
    const bool second = thousand();
    const long long more = static_cast<long long>(mallinfo2().uordblks) - before;
    Check(first && second, "The line for a file with a long name is not the file's");
    Check(
        more < 4000000,
        "A thousand errors of a file reader left " + std::to_string(more) + " more bytes in use: its name is kept");
  }
  g_set_printerr_handler(earlier);
}

// The rate is the first source's, from the configuration it was made with, and there is none
// where the first source was not made, whatever the second holds.
void CheckPairFrameRate() {
  const Bin bin = Unmade();
  NvDsSourceConfig first{};
  first.camera_fps_n = 60000;
  first.camera_fps_d = 1001;
  NvDsSourceConfig second{};
  second.camera_fps_n = 30;
  second.camera_fps_d = 1;
  bin->sub_bins[1].config = &second;
  Check(!hm::sources::PairFrameRate(bin.get()), "PairFrameRate took the second source's rate for the first's");
  bin->sub_bins[0].config = &first;
  const auto rate = hm::sources::PairFrameRate(bin.get());
  Check(
      rate && rate->numerator == 60000 && rate->denominator == 1001,
      "PairFrameRate is not the first source's rate, frames to seconds");
}

// Whether every source is a playlist: there has to be a source, each of the sources made has
// to have a list with an entry, and what stands past the sources made is not asked.
void CheckAllPlaylists() {
  const auto playlist = [](NvDsSrcBin& source, bool list, guint entries) {
    source.uri_list = list ? List() : nullptr;
    source.num_uri_list = entries;
  };
  const Bin bin = Unmade();
  playlist(bin->sub_bins[0], true, 1);
  Check(!hm::sources::AllPlaylists(bin.get()), "AllPlaylists says yes with no source made");
  bin->num_bins = 1;
  Check(hm::sources::AllPlaylists(bin.get()), "AllPlaylists says no of one source that is a playlist");
  playlist(bin->sub_bins[0], false, 1);
  Check(!hm::sources::AllPlaylists(bin.get()), "AllPlaylists took a count without a list for a playlist");
  playlist(bin->sub_bins[0], true, 0);
  Check(!hm::sources::AllPlaylists(bin.get()), "AllPlaylists took a list without an entry for a playlist");
  playlist(bin->sub_bins[0], true, 2);
  bin->num_bins = 2;
  Check(!hm::sources::AllPlaylists(bin.get()), "AllPlaylists says yes though the second source is no playlist");
  playlist(bin->sub_bins[1], true, 1);
  Check(hm::sources::AllPlaylists(bin.get()), "AllPlaylists says no of two sources that are playlists");
  playlist(bin->sub_bins[0], false, 0);
  Check(!hm::sources::AllPlaylists(bin.get()), "AllPlaylists says yes though the first source is no playlist");
  playlist(bin->sub_bins[0], true, 1);
  // The third entry is no playlist: it counts only once three sources were made.
  Check(hm::sources::AllPlaylists(bin.get()), "AllPlaylists asked a source past the ones made");
  bin->num_bins = 3;
  Check(!hm::sources::AllPlaylists(bin.get()), "AllPlaylists did not ask the third of three sources");
}

// Which sources are cameras that play a recording, and what is told of each.
void CheckRecordedCameras() {
  const NvDsSourceType kTypes[] = {
      NV_DS_SOURCE_CAMERA_V4L2,
      NV_DS_SOURCE_URI,
      NV_DS_SOURCE_URI_MULTIPLE,
      NV_DS_SOURCE_RTSP,
      NV_DS_SOURCE_CAMERA_CSI,
      NV_DS_SOURCE_AUDIO_WAV,
      NV_DS_SOURCE_AUDIO_URI,
      NV_DS_SOURCE_ALSA_SRC,
      NV_DS_SOURCE_IPC,
  };
  // One source of each type: the two kinds of file are cameras that play a recording.
  for (const NvDsSourceType type : kTypes) {
    const Bin bin = Unmade();
    NvDsSourceConfig config{};
    config.type = type;
    bin->sub_bins[0].bin = Stand(1);
    bin->sub_bins[0].config = &config;
    const bool recorded = type == NV_DS_SOURCE_URI || type == NV_DS_SOURCE_URI_MULTIPLE;
    Check(
        hm::sources::RecordedCameras(bin.get()).size() == (recorded ? 1u : 0u),
        "RecordedCameras is wrong about a source of type " + std::to_string(type));
  }

  NvDsSourceConfig file{};
  file.type = NV_DS_SOURCE_URI;
  NvDsSourceConfig chapters{};
  chapters.type = NV_DS_SOURCE_URI_MULTIPLE;
  {
    // A source without its element, and one without its configuration, were not made.
    const Bin bin = Unmade();
    bin->sub_bins[0].config = &file;
    bin->sub_bins[1].bin = Stand(1);
    Check(hm::sources::RecordedCameras(bin.get()).empty(), "RecordedCameras lists a source that was not made");
  }
  const Bin bin = Unmade();
  // Sources at the first place, at two places with gaps before them and at the last place the
  // bin has, with no count of sources set: the list is of the bin's places, in their order.
  const int kPlaces[] = {0, 3, 7, MAX_SOURCE_BINS - 1};
  int element = 1;
  for (const int place : kPlaces) {
    NvDsSrcBin& source = bin->sub_bins[place];
    source.bin = Stand(element);
    // Other elements of the source, which are not the one that takes its position.
    source.src_elem = Stand(element + 10);
    source.tee = Stand(element + 20);
    source.config = place == 3 ? &chapters : &file;
    ++element;
  }
  // The four ways a list and its count can stand: only a list with an entry is a playlist.
  bin->sub_bins[0].uri_list = List();
  bin->sub_bins[0].num_uri_list = 2;
  bin->sub_bins[3].uri_list = List();
  bin->sub_bins[3].num_uri_list = 0;
  bin->sub_bins[7].uri_list = nullptr;
  bin->sub_bins[7].num_uri_list = 3;
  const std::vector<hm::sources::RecordedCamera> cameras = hm::sources::RecordedCameras(bin.get());
  Check(
      cameras.size() == 4,
      "RecordedCameras does not list the four recorded cameras: " + std::to_string(cameras.size()));
  if (cameras.size() == 4) {
    for (int index = 0; index < 4; ++index)
      Check(
          cameras[index].element == Stand(index + 1),
          "RecordedCameras is out of the sources' order, or gives another element, at " + std::to_string(index));
    Check(cameras[0].playlist, "RecordedCameras does not tell a list with entries for a playlist");
    Check(!cameras[1].playlist, "RecordedCameras tells a list without an entry for a playlist");
    Check(!cameras[2].playlist, "RecordedCameras tells a count without a list for a playlist");
    Check(!cameras[3].playlist, "RecordedCameras tells a source without a list for a playlist");
  }
}

// Asks on another thread, so that a wait for the lock can be seen from this one. A call that
// does not come back in ten seconds ends the test: its thread cannot be joined.
struct Asked {
  std::future<gboolean> answer;
  explicit Asked(NvDsSrcParentBin* bin)
      : answer(std::async(std::launch::async, [bin] { return hm::sources::InitialSeekPending(bin); })) {}
  bool Ready(std::chrono::milliseconds within) {
    return answer.wait_for(within) == std::future_status::ready;
  }
  bool Get() {
    if (!Ready(std::chrono::seconds(10))) {
      std::cerr << "FAILED: InitialSeekPending did not come back\n";
      std::_Exit(1);
    }
    return answer.get();
  }
};

// The pairing's lock is free after a question. A question that kept it ends the test here: the next one on
// this thread would wait for a lock its own thread holds.
void CheckLockGivenBack(NvDsSrcParentBin* bin) {
  if (g_mutex_trylock(&bin->uri_playlist_barrier_mutex)) {
    g_mutex_unlock(&bin->uri_playlist_barrier_mutex);
    return;
  }
  std::cerr << "FAILED: InitialSeekPending kept the pairing's lock\n";
  std::_Exit(1);
}

// Whether the start's seeks are still to be made, and the lock it is read under.
void CheckInitialSeekPending() {
  const Bin bin = Unmade();
  // Sources that were never made have no lock to take: with the mutex held here, the answer
  // comes back at once, and it is no whatever the member holds.
  bin->uri_playlist_initial_seek_pending = TRUE;
  g_mutex_lock(&bin->uri_playlist_barrier_mutex);
  {
    Asked asked(bin.get());
    Check(!asked.Get(), "InitialSeekPending answers yes for sources whose pairing was never set up");
  }
  g_mutex_unlock(&bin->uri_playlist_barrier_mutex);

  bin->uri_playlist_barrier_initialized = TRUE;
  Check(hm::sources::InitialSeekPending(bin.get()), "InitialSeekPending says no of seeks that are pending");
  CheckLockGivenBack(bin.get());
  bin->uri_playlist_initial_seek_pending = FALSE;
  Check(!hm::sources::InitialSeekPending(bin.get()), "InitialSeekPending says yes of seeks that are not pending");
  CheckLockGivenBack(bin.get());

  // With the lock held here the question waits, and it reads what was written while it waited.
  g_mutex_lock(&bin->uri_playlist_barrier_mutex);
  Asked asked(bin.get());
  Check(!asked.Ready(std::chrono::milliseconds(300)), "InitialSeekPending answered without the pairing's lock");
  bin->uri_playlist_initial_seek_pending = TRUE;
  g_mutex_unlock(&bin->uri_playlist_barrier_mutex);
  Check(asked.Get(), "InitialSeekPending did not read the member under the pairing's lock");
  // And it gave the lock back.
  CheckLockGivenBack(bin.get());
}

} // namespace

// The restart RecoverFromError() hands to the main loop. The source bin's own is not linked
// here: this one writes down the source it is given and resets nothing.
gboolean reset_source_pipeline(gpointer data) {
  restarted.push_back(static_cast<NvDsSrcBin*>(data));
  return FALSE;
}

int main() {
  CheckUnmade();
  CheckFlags();
  CheckCountAndElements();
  CheckTearDown();
  CheckRecoverFromError();
  CheckPairFrameRate();
  CheckAllPlaylists();
  CheckRecordedCameras();
  CheckInitialSeekPending();
  if (failures != 0) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  std::cout << "application_sources_test: NVIDIA's side answers as the members stand\n";
  return 0;
}
