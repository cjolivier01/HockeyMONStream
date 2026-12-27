// NVIDIA's audio branches (deepstream_hmaudio_bin.cpp), held on the graphs the builder makes and
// on what the application asks of the bin afterwards (deepstream_dsfieldmask.h).
//
//   hmaudio_bin_test GOLDEN          builds every case and compares its graphs with GOLDEN
//   hmaudio_bin_test --print FILE    writes the graphs to FILE
//
// The graphs. create_hmaudio_bin() is run for each kind of sink it knows, for each source of
// sound, for each way a configuration picks its sinks and for each way it ends without a bin.
// Every element it makes is plain GStreamer's; the sinks' muxers and the source bin are stand-ins
// of GStreamer's own, and the browser's sink is this repository's endpoint with no peer. Nothing
// is started: no device, no file and no network is opened, and the host's sound is not read: the
// process gives itself a sound configuration of its own before GStreamer is initialised (OwnSound,
// below). A case is written down as its result,
// what the builder said while it worked and, for the bin it made, each element with its factory,
// every property whose value is not a newly made element's, and every pad with what it is linked
// to. Nothing in those lines is GStreamer's own count or default, or a build's or a run's own
// number, so they are the builder's. A host that lacks a plugin is made here by taking the
// plugin's factory out of the registry for one case, an element that cannot be linked by
// putting one without pads in a factory's place, one that has nothing to give on by putting one
// with a sink pad alone there, and one that takes no sound by putting one there whose pad takes
// pictures. The golden file is those lines as the builder gave them while it still stood in
// deepstream_dsfieldmask.cpp: it was printed at the commit before the builder moved, by this
// source with the builder's fourth argument written as that commit takes it, so a difference
// here is a difference from the builder before the move.
//
// The four questions are asked of a bin never made and of bins filled here.

#include "hstream/src/apps/apps-common/WebRtcEndpoint.h"
#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"
#include "hstream/src/apps/apps-common/deepstream_sinks.h"
#include "hstream/src/apps/apps-common/deepstream_sources.h"
#include "hstream/src/gst-plugins/gst-program-watch/ProgramWatchPlayout.h"

#include <fcntl.h>
#include <glib/gstdio.h>
#include <gst/gst.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <regex>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

GST_DEBUG_CATEGORY(NVDS_APP);

// A bin that writes down the states it is asked for, and can refuse one.
struct RecordingBin {
  GstBin parent;
};
struct RecordingBinClass {
  GstBinClass parent;
};
G_DEFINE_TYPE(RecordingBin, recording_bin, GST_TYPE_BIN)

static std::vector<std::string>* recorded_transitions = nullptr;
static GstState* recorded_refusal = nullptr;

static GstStateChangeReturn recording_bin_change_state(GstElement* element, GstStateChange transition) {
  const GstState next = GST_STATE_TRANSITION_NEXT(transition);
  if (recorded_transitions) {
    recorded_transitions->push_back(gst_element_state_get_name(next));
  }
  if (recorded_refusal && next == *recorded_refusal) {
    return GST_STATE_CHANGE_FAILURE;
  }
  return GST_ELEMENT_CLASS(recording_bin_parent_class)->change_state(element, transition);
}
static void recording_bin_class_init(RecordingBinClass* klass) {
  GST_ELEMENT_CLASS(klass)->change_state = recording_bin_change_state;
}
static void recording_bin_init(RecordingBin*) {}

// What a builder gets in a factory's place for a case. An element without a pad, so that nothing
// can be linked to it; one with a sink pad alone, which takes what it is given and has nothing to
// give on; or one whose only pad takes pictures, so that a link of sound to it fails with pads
// on both sides. A type of its own for each factory it stands in for: an element's class
// remembers the one factory it was first registered with.
static GstStaticPadTemplate sink_alone_template =
    GST_STATIC_PAD_TEMPLATE("sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);
static GstStaticPadTemplate pictures_template =
    GST_STATIC_PAD_TEMPLATE("sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS("video/x-raw"));
static void padless_class_init(gpointer klass, gpointer) {
  gst_element_class_set_static_metadata(
      GST_ELEMENT_CLASS(klass), "Padless", "Generic", "An element without pads", "hmaudio_bin_test");
}
static void sink_alone_class_init(gpointer klass, gpointer) {
  gst_element_class_set_static_metadata(
      GST_ELEMENT_CLASS(klass), "Sink alone", "Generic", "An element with a sink pad alone", "hmaudio_bin_test");
  gst_element_class_add_static_pad_template(GST_ELEMENT_CLASS(klass), &sink_alone_template);
}
static void sink_alone_init(GTypeInstance* instance, gpointer) {
  gst_element_add_pad(GST_ELEMENT(instance), gst_pad_new_from_static_template(&sink_alone_template, "sink"));
}
static void pictures_class_init(gpointer klass, gpointer) {
  gst_element_class_set_static_metadata(
      GST_ELEMENT_CLASS(klass), "Pictures", "Generic", "An element whose only pad takes pictures", "hmaudio_bin_test");
  gst_element_class_add_static_pad_template(GST_ELEMENT_CLASS(klass), &pictures_template);
}
static void pictures_init(GTypeInstance* instance, gpointer) {
  gst_element_add_pad(GST_ELEMENT(instance), gst_pad_new_from_static_template(&pictures_template, "sink"));
}
enum class StandIn { kNone, kPadless, kSinkAlone, kPictures };
static GType stand_in_type(const std::string& factory, StandIn kind) {
  std::string name = "HmAudioBinTestPadless";
  GClassInitFunc class_init = padless_class_init;
  GInstanceInitFunc instance_init = nullptr;
  if (kind == StandIn::kSinkAlone) {
    name = "HmAudioBinTestSinkAlone";
    class_init = sink_alone_class_init;
    instance_init = sink_alone_init;
  } else if (kind == StandIn::kPictures) {
    name = "HmAudioBinTestPictures";
    class_init = pictures_class_init;
    instance_init = pictures_init;
  }
  for (const char c : factory) {
    name += g_ascii_isalnum(c) ? c : '_';
  }
  if (const GType known = g_type_from_name(name.c_str())) {
    return known;
  }
  return g_type_register_static_simple(
      GST_TYPE_ELEMENT,
      name.c_str(),
      sizeof(GstElementClass),
      class_init,
      sizeof(GstElement),
      instance_init,
      static_cast<GTypeFlags>(0));
}

namespace {

int failures = 0;

void Check(bool value, const std::string& what) {
  if (!value) {
    std::cerr << "FAILED: " << what << '\n';
    ++failures;
  }
}

// ---------------------------------------------------------------------------------------------
// A graph, written down.

std::string NameOf(GstObject* object) {
  return object ? GST_OBJECT_NAME(object) : "none";
}

// A pad as "element.pad". The inner end of a ghost pad is written as its ghost pad: its own name
// is a number GStreamer counts over the whole process.
std::string PadName(GstPad* pad) {
  if (!pad) {
    return "nothing";
  }
  GstObject* parent = gst_pad_get_parent(pad);
  std::string name;
  if (parent && GST_IS_GHOST_PAD(parent)) {
    name = "the inside of " + NameOf(parent);
  } else {
    name = NameOf(parent) + "." + GST_PAD_NAME(pad);
  }
  if (parent) {
    gst_object_unref(parent);
  }
  return name;
}

bool Serialisable(GType type, bool caps_too) {
  switch (G_TYPE_FUNDAMENTAL(type)) {
    case G_TYPE_BOOLEAN:
    case G_TYPE_INT:
    case G_TYPE_UINT:
    case G_TYPE_LONG:
    case G_TYPE_ULONG:
    case G_TYPE_INT64:
    case G_TYPE_UINT64:
    case G_TYPE_ENUM:
    case G_TYPE_FLAGS:
    case G_TYPE_FLOAT:
    case G_TYPE_DOUBLE:
    case G_TYPE_STRING:
      return true;
    default:
      return caps_too && type == GST_TYPE_CAPS;
  }
}

std::string FactoryOf(GstElement* element) {
  GstElementFactory* factory = gst_element_get_factory(element);
  return factory ? gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(factory)) : "no-factory";
}

// A property's value as text: caps and strings as they read, everything else as GStreamer writes it.
std::string Text(const GValue* value) {
  if (G_VALUE_TYPE(value) == GST_TYPE_CAPS) {
    const GstCaps* caps = gst_value_get_caps(value);
    gchar* text = caps ? gst_caps_to_string(caps) : nullptr;
    const std::string out = text ? text : "none";
    g_free(text);
    return out;
  }
  if (G_VALUE_HOLDS_STRING(value)) {
    const gchar* text = g_value_get_string(value);
    return text ? std::string("\"") + text + "\"" : "none";
  }
  gchar* text = gst_value_serialize(value);
  const std::string out = text ? text : "?";
  g_free(text);
  return out;
}

// The properties of an element that can be written and do not have the value a newly made element
// of its factory has: what a builder set. An element's own choices when it is made, and a default
// that another version of GStreamer has, are in both and so in no line. Caps are read off a
// capsfilter alone: other elements' own caps follow GStreamer's version.
std::vector<std::string> SetProperties(GstElement* element) {
  std::vector<std::string> lines;
  const std::string factory = FactoryOf(element);
  const bool caps_too = factory == "capsfilter";
  GstElement* fresh = gst_element_factory_make(factory.c_str(), nullptr);
  if (!fresh) {
    lines.push_back("  no second element of the factory " + factory);
    return lines;
  }
  gst_object_ref_sink(fresh);
  guint count = 0;
  GParamSpec** specs = g_object_class_list_properties(G_OBJECT_GET_CLASS(element), &count);
  for (guint i = 0; i < count; ++i) {
    GParamSpec* spec = specs[i];
    const std::string name = spec->name;
    if (!(spec->flags & G_PARAM_READABLE) || !(spec->flags & G_PARAM_WRITABLE) || name == "name" || name == "parent" ||
        !Serialisable(spec->value_type, caps_too)) {
      continue;
    }
    GValue value = G_VALUE_INIT, made = G_VALUE_INIT;
    g_value_init(&value, spec->value_type);
    g_value_init(&made, spec->value_type);
    g_object_get_property(G_OBJECT(element), spec->name, &value);
    g_object_get_property(G_OBJECT(fresh), spec->name, &made);
    const std::string text = Text(&value);
    if (text != Text(&made)) {
      lines.push_back("  set " + name + "=" + text);
    }
    g_value_unset(&value);
    g_value_unset(&made);
  }
  g_free(specs);
  gst_object_unref(fresh);
  std::sort(lines.begin(), lines.end());
  return lines;
}

// An element's pads with their peers. `targets` adds what a ghost pad stands for: asked for the
// builder's bin alone, whose ghost pads are the builder's; a child's are its own.
std::vector<std::string> Pads(GstElement* element, bool targets) {
  std::vector<std::string> lines;
  GstIterator* iterator = gst_element_iterate_pads(element);
  GValue item = G_VALUE_INIT;
  while (gst_iterator_next(iterator, &item) == GST_ITERATOR_OK) {
    GstPad* pad = GST_PAD(g_value_get_object(&item));
    GstPad* peer = gst_pad_get_peer(pad);
    std::string line = std::string("  pad ") + GST_PAD_NAME(pad) +
        (GST_PAD_DIRECTION(pad) == GST_PAD_SRC ? " src" : " sink") + " -> " + PadName(peer);
    if (targets && GST_IS_GHOST_PAD(pad)) {
      GstPad* target = gst_ghost_pad_get_target(GST_GHOST_PAD(pad));
      line += " (ghost of " + PadName(target) + ")";
      if (target) {
        gst_object_unref(target);
      }
    }
    lines.push_back(line);
    if (peer) {
      gst_object_unref(peer);
    }
    g_value_reset(&item);
  }
  g_value_unset(&item);
  gst_iterator_free(iterator);
  std::sort(lines.begin(), lines.end());
  return lines;
}

// The bin and its children, each by name. The children of a child are its own, not the builder's.
void Describe(GstElement* bin, std::ostream& out) {
  out << "bin " << GST_ELEMENT_NAME(bin) << " in " << NameOf(GST_OBJECT_PARENT(bin)) << '\n';
  for (const std::string& line : Pads(bin, true)) {
    out << line << '\n';
  }
  std::vector<std::pair<std::string, GstElement*>> children;
  GstIterator* iterator = gst_bin_iterate_elements(GST_BIN(bin));
  GValue item = G_VALUE_INIT;
  while (gst_iterator_next(iterator, &item) == GST_ITERATOR_OK) {
    GstElement* child = GST_ELEMENT(g_value_get_object(&item));
    children.emplace_back(GST_ELEMENT_NAME(child), child);
    g_value_reset(&item);
  }
  g_value_unset(&item);
  gst_iterator_free(iterator);
  std::sort(children.begin(), children.end());
  for (const auto& [name, child] : children) {
    out << "element " << name << " " << FactoryOf(child) << '\n';
    for (const std::string& line : SetProperties(child)) {
      out << line << '\n';
    }
    for (const std::string& line : Pads(child, false)) {
      out << line << '\n';
    }
  }
}

// ---------------------------------------------------------------------------------------------
// What a builder says while it works.

// A line as it is kept: without what a build or a run owns. A source line's number in the SDK's
// message macros, an address, and the caps of the two elements a failed link names (their text is
// GStreamer's, by version; whether there were any is the builder's) are taken out. A message of
// GLib's own logging is kept as its domain and level alone: its text is the library's.
std::string Plain(std::string line) {
  static const std::regex glib(
      R"(^\(.*:[0-9]+\): ([A-Za-z0-9_-]+-(CRITICAL|WARNING|ERROR|Message|INFO|DEBUG)) \*\*: .*$)");
  static const std::regex line_number(R"(<([A-Za-z_][A-Za-z0-9_]*):[0-9]+>)");
  static const std::regex address(R"(0x[0-9a-fA-F]+)");
  static const std::regex link(R"((Failed to link '[^']*') \((none|.*)\) and ('[^']*') \((none|.*)\))");
  while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
    line.pop_back();
  }
  std::smatch match;
  if (std::regex_match(line, match, glib)) {
    return "a message of " + match[1].str();
  }
  line = std::regex_replace(line, line_number, "<$1>");
  line = std::regex_replace(line, address, "0x");
  if (std::regex_search(line, match, link)) {
    const std::string first = match[2].str() == "none" ? "none" : "caps";
    const std::string second = match[4].str() == "none" ? "none" : "caps";
    line = match.prefix().str() + match[1].str() + " (" + first + ") and " + match[3].str() + " (" + second + ")" +
        match.suffix().str();
  }
  return line;
}

// Standard output and standard error, each turned into a file of the test's own from the
// construction on. Stop() reads them back in order, puts them out again where they would have
// gone, and gives the lines: "says ..." for standard output, then "warns ..." for standard error.
class Heard {
 public:
  Heard() {
    Start(STDOUT_FILENO, &out_);
    Start(STDERR_FILENO, &err_);
  }
  ~Heard() {
    Stop();
  }
  Heard(const Heard&) = delete;
  Heard& operator=(const Heard&) = delete;

  std::vector<std::string> Stop() {
    std::vector<std::string> lines;
    if (stopped_) {
      return lines;
    }
    stopped_ = true;
    Flush();
    const std::string said = End(STDOUT_FILENO, &out_), warned = End(STDERR_FILENO, &err_);
    for (const auto& [prefix, text] : {std::pair<const char*, const std::string&>{"says ", said}, {"warns ", warned}}) {
      std::istringstream stream(text);
      for (std::string line; std::getline(stream, line);) {
        line = Plain(line);
        if (!line.empty()) {
          lines.push_back(prefix + line);
        }
      }
    }
    return lines;
  }

 private:
  struct Stream {
    int saved = -1;
    int file = -1;
  };
  static void Flush() {
    std::cout.flush();
    std::cerr.flush();
    fflush(nullptr);
  }
  static void Start(int fd, Stream* stream) {
    Flush();
    gchar* name = nullptr;
    stream->file = g_file_open_tmp("hmaudio-bin-test-XXXXXX", &name, nullptr);
    if (name) {
      g_unlink(name);
      g_free(name);
    }
    stream->saved = dup(fd);
    if (stream->file < 0 || stream->saved < 0 || dup2(stream->file, fd) < 0) {
      std::cerr << "cannot listen to descriptor " << fd << '\n';
      std::exit(2);
    }
  }
  static std::string End(int fd, Stream* stream) {
    dup2(stream->saved, fd);
    close(stream->saved);
    std::string text;
    char buffer[4096];
    lseek(stream->file, 0, SEEK_SET);
    for (ssize_t count; (count = read(stream->file, buffer, sizeof buffer)) > 0;) {
      text.append(buffer, static_cast<size_t>(count));
    }
    close(stream->file);
    if (!text.empty() && write(fd, text.data(), text.size()) < 0) {
      // What was said is still in the lines.
    }
    return text;
  }
  Stream out_, err_;
  bool stopped_ = false;
};

// A factory taken out of the registry for a while, as on a host that lacks its plugin; with a
// stand-in, an element of that kind is made in its place under its name.
class Without {
 public:
  explicit Without(const char* factory, StandIn stand_in = StandIn::kNone)
      : registry_(gst_registry_get()), feature_(gst_registry_lookup_feature(registry_, factory)), name_(factory) {
    if (!feature_) {
      std::cerr << "FAILED: no factory " << factory << " to take away\n";
      ++failures;
      return;
    }
    gst_registry_remove_feature(registry_, feature_);
    if (stand_in != StandIn::kNone) {
      stand_in_ = gst_element_register(nullptr, factory, GST_RANK_NONE, stand_in_type(factory, stand_in));
    }
  }
  ~Without() {
    if (!feature_) {
      return;
    }
    if (stand_in_) {
      // The stand-in's factory leaves the registry and is kept: the elements it made name it.
      if (GstPluginFeature* mine = gst_registry_lookup_feature(registry_, name_.c_str())) {
        gst_registry_remove_feature(registry_, mine);
      }
    }
    gst_registry_add_feature(registry_, feature_);
    gst_object_unref(feature_);
  }
  Without(const Without&) = delete;
  Without& operator=(const Without&) = delete;

 private:
  GstRegistry* registry_;
  GstPluginFeature* feature_;
  std::string name_;
  bool stand_in_ = false;
};

// ---------------------------------------------------------------------------------------------
// A case's world: a pipeline, the sinks' configurations and record, the sources' record.

GstStaticPadTemplate audio_pad_template =
    GST_STATIC_PAD_TEMPLATE("audio_%u", GST_PAD_SRC, GST_PAD_SOMETIMES, GST_STATIC_CAPS("audio/x-raw"));
GstStaticPadTemplate video_pad_template =
    GST_STATIC_PAD_TEMPLATE("video_%u", GST_PAD_SRC, GST_PAD_SOMETIMES, GST_STATIC_CAPS("video/x-raw"));

struct World {
  explicit World(const std::string& name)
      : pipeline(gst_pipeline_new(name.c_str())),
        sink_configs(new NvDsSinkSubBinConfig[MAX_SINK_BINS]()),
        sinks(new NvDsSinkBin()),
        sources(new NvDsSrcParentBin()) {
    audio.enable = TRUE;
    audio.dest = DEST_SINK;
    audio.sink_id = -1;
    for (gint& id : audio.multi_sink_ids) {
      id = -1;
    }
  }
  ~World() {
    gst_object_unref(pipeline);
  }
  World(const World&) = delete;
  World& operator=(const World&) = delete;

  GstElement* Add(const char* factory, const std::string& name) {
    GstElement* element = gst_element_factory_make(factory, name.c_str());
    if (!element) {
      Check(false, std::string("no element ") + factory);
      return nullptr;
    }
    gst_bin_add(GST_BIN(pipeline), element);
    return element;
  }

  // A sink of the configuration, enabled, with its number for its id.
  NvDsSinkSubBinConfig& Sink(guint index, NvDsSinkType type) {
    NvDsSinkSubBinConfig& config = sink_configs[index];
    config.enable = TRUE;
    config.sink_id = index;
    config.type = type;
    return config;
  }
  NvDsSinkBinSubBin& Branch(guint index) {
    return sinks->sub_bins[index];
  }

  // A file sink whose muxer stands in the pipeline, as the sink bin's stands in its branch.
  void FileSink(guint index, NvDsSinkType type = NV_DS_SINK_ENCODE_FILE) {
    Sink(index, type);
    Branch(index).mux = Add("qtmux", "mux" + std::to_string(index));
  }
  void FakeSink(guint index) {
    Sink(index, NV_DS_SINK_FAKE);
    Branch(index).bin = Add("identity", "fake-branch" + std::to_string(index));
  }
  void RenderSink(guint index) {
#ifndef IS_TEGRA
    Sink(index, NV_DS_SINK_RENDER_EGL);
#else
    Sink(index, NV_DS_SINK_RENDER_3D);
#endif
    Branch(index).sink = Add("identity", "render-sink" + std::to_string(index));
  }
  NvDsSinkSubBinConfig& NetworkSink(guint index, const char* destination) {
    NvDsSinkSubBinConfig& config = Sink(index, NV_DS_SINK_UDPSINK);
    config.encoder_config.output_file_path = const_cast<gchar*>(destination);
    return config;
  }
  NvDsSinkSubBinConfig& BrowserSink(guint index) {
    NvDsSinkSubBinConfig& config = Sink(index, NV_DS_SINK_WEBRTC);
    GstElement* endpoint = hstream::webrtc_endpoint_create(("endpoint" + std::to_string(index)).c_str(), nullptr);
    Check(endpoint != nullptr, "no endpoint for a browser's sink");
    if (endpoint) {
      gst_bin_add(GST_BIN(pipeline), endpoint);
    }
    Branch(index).sink = endpoint;
    return config;
  }

  // The source bin's sound: from its audio tee, or from a decoder that has none.
  void SourceWithTee() {
    source_config.type = NV_DS_SOURCE_URI_MULTIPLE;
    GstElement* source_bin = gst_bin_new("test-source");
    GstElement* source = gst_element_factory_make("identity", "source-pcm");
    GstElement* tee = gst_element_factory_make("tee", "source-audio-tee");
    gst_bin_add(GST_BIN(pipeline), source_bin);
    gst_bin_add_many(GST_BIN(source_bin), source, tee, nullptr);
    gst_element_link(source, tee);
    NvDsSrcBin& source_record = sources->sub_bins[0];
    source_record.source_id = 0;
    source_record.config = &source_config;
    source_record.bin = source_bin;
    source_record.src_elem = source;
    source_record.uri_audio_tee = tee;
    audio.src = SRC_SOURCE_BIN;
    audio.source_id = 0;
  }
  void SourceWithoutTee() {
    source_config.type = NV_DS_SOURCE_URI;
    GstElement* source = Add("identity", "source-decoder");
    NvDsSrcBin& source_record = sources->sub_bins[0];
    source_record.source_id = 0;
    source_record.config = &source_config;
    source_record.bin = source;
    source_record.src_elem = source;
    audio.src = SRC_SOURCE_BIN;
    audio.source_id = 0;
  }
  void FileSource() {
    audio.src = SRC_FILE;
    g_strlcpy(audio.audio_location, "/no/such/directory/sound.mp4", sizeof(audio.audio_location));
  }

  // The builder, heard from here until the case is written: what its callbacks say afterwards is
  // the case's too.
  void Build() {
    heard = std::make_unique<Heard>();
    built = create_hmaudio_bin(GST_BIN(pipeline), &audio, &bin, sources.get(), sink_configs.get(), sinks.get());
  }

  void Write(const std::string& name, std::ostream& out) {
    const std::vector<std::string> said = heard ? heard->Stop() : std::vector<std::string>();
    out << "case " << name << '\n';
    out << "result " << (built ? "TRUE" : "FALSE") << '\n';
    for (const std::string& line : said) {
      out << line << '\n';
    }
    if (bin.bin) {
      Describe(bin.bin, out);
    } else {
      out << "no bin\n";
    }
    out << '\n';
  }

  GstElement* pipeline;
  std::unique_ptr<NvDsSinkSubBinConfig[]> sink_configs;
  std::unique_ptr<NvDsSinkBin> sinks;
  std::unique_ptr<NvDsSrcParentBin> sources;
  NvDsSourceConfig source_config{};
  NvDsHmAudioConfig audio{};
  NvDsHmAudioBin bin{};
  gboolean built{FALSE};
  std::unique_ptr<Heard> heard;
};

void Environment(const char* muted, const char* batch_directory, const char* watch) {
  auto set = [](const char* name, const char* value) {
    if (value) {
      g_setenv(name, value, TRUE);
    } else {
      g_unsetenv(name);
    }
  };
  set("HSTREAM_RENDER_AUDIO_MUTED", muted);
  set("HSTREAM_BATCH_PREVIEW_DIR", batch_directory);
  set("HSTREAM_PROGRAM_WATCH", watch);
}

// A pad that appears on an element, as a demuxer's or a decoder's does while it runs: with a
// template of its kind and, where `negotiated`, with the caps a stream has by then.
GstPad* AppearingPad(GstElement* element, GstStaticPadTemplate* pad_template, const char* name, bool negotiated) {
  GstPad* pad = gst_pad_new_from_static_template(pad_template, name);
  gst_pad_set_active(pad, TRUE);
  if (negotiated) {
    GstCaps* caps = gst_static_pad_template_get_caps(pad_template);
    gst_pad_push_event(pad, gst_event_new_stream_start(name));
    gst_pad_push_event(pad, gst_event_new_caps(caps));
    gst_caps_unref(caps);
  }
  gst_element_add_pad(element, pad);
  return pad;
}

GstElement* Child(World& world, const char* name) {
  GstElement* child = world.bin.bin ? gst_bin_get_by_name(GST_BIN(world.bin.bin), name) : nullptr;
  Check(child != nullptr, std::string("the bin has no ") + name);
  return child;
}

// ---------------------------------------------------------------------------------------------
// The cases, in an order that is part of the golden file: two of the builder's pad names count
// the links made in the process.

void Graphs(std::ostream& out) {
  set_render_playback_realtime(FALSE);
  Environment(nullptr, nullptr, nullptr);

  // --- no bin at all ---
  {
    World world("no-sink-enabled");
    world.SourceWithTee();
    world.Build();
    world.Write("no sink is enabled", out);
  }
  {
    World world("independent");
    world.SourceWithTee();
    world.FakeSink(0);
    world.audio.dest = DEST_INDEPENDENT;
    world.Build();
    world.Write("a destination that names no sink", out);
  }
  {
    World world("multi-none");
    world.SourceWithTee();
    world.FakeSink(0);
    world.audio.dest = DEST_MULTI_SINK;
    world.Build();
    world.Write("several sinks asked for and none named", out);
  }
  {
    World world("source-absent");
    world.FakeSink(0);
    world.audio.src = SRC_SOURCE_BIN;
    world.audio.source_id = 7;
    for (guint i = 0; i < MAX_SOURCE_BINS; ++i) {
      world.sources->sub_bins[i].source_id = i + 100;
    }
    world.Build();
    world.Write("a source that is not there", out);
  }
  {
    World world("source-unconfigured");
    world.FakeSink(0);
    world.audio.src = SRC_SOURCE_BIN;
    world.audio.source_id = 0;
    world.Build();
    world.Write("a source without its configuration", out);
  }
  {
    World world("source-live");
    world.SourceWithTee();
    world.source_config.type = NV_DS_SOURCE_RTSP;
    world.FakeSink(0);
    world.Build();
    world.Write("a source that is no file", out);
  }
  {
    World world("sinks-passed-over");
    world.SourceWithTee();
    // Not made, sent to the demux, of a kind that takes no sound, and not enabled.
    world.Sink(0, NV_DS_SINK_FAKE);
    world.FakeSink(1);
    world.sink_configs[1].link_to_demux = TRUE;
    world.Sink(2, NV_DS_SINK_RENDER_DRM);
    world.Branch(2).bin = world.Add("identity", "drm-branch");
    world.Sink(3, NV_DS_SINK_MSG_CONV_BROKER);
    world.Branch(3).bin = world.Add("identity", "broker-branch");
    world.FakeSink(4);
    world.sink_configs[4].enable = FALSE;
    world.Build();
    world.Write("sinks that take no sound", out);
  }

  // --- the source bin's sound, each kind of sink ---
  {
    World world("tee-file");
    world.SourceWithTee();
    world.FileSink(0);
    world.Build();
    world.Write("the source's tee into a file", out);
  }
  {
    World world("tee-archives");
    world.SourceWithTee();
    world.FileSink(0, NV_DS_SINK_ENCODE_FILE);
    world.FileSink(1, NV_DS_SINK_ENCODE_STITCHED_FILE);
    world.FileSink(2, NV_DS_SINK_ENCODE_PROGRAM_4K_FILE);
    world.FileSink(3, NV_DS_SINK_ENCODE_PROGRAM_MOBILE_FILE);
    world.Build();
    world.Write("the source's tee into the four archives", out);
  }
  {
    World world("tee-discard");
    world.SourceWithTee();
    world.FakeSink(0);
    world.Build();
    world.Write("the source's tee into the discard sink", out);
  }
  {
    World world("tee-render");
    world.SourceWithTee();
    world.RenderSink(0);
    world.Build();
    world.Write("the source's tee into the local monitor", out);
  }
  {
    Environment("1", nullptr, nullptr);
    World world("tee-render-muted");
    world.SourceWithTee();
    world.RenderSink(0);
    g_strlcpy(world.audio.alsa_dest_device, "hw:7,3", sizeof(world.audio.alsa_dest_device));
    world.Build();
    world.Write("the local monitor, muted at its start, on a named device", out);
    Environment(nullptr, nullptr, nullptr);
  }
  {
    set_render_playback_realtime(TRUE);
    World world("tee-render-paced");
    world.SourceWithTee();
    world.RenderSink(0);
    world.Build();
    world.Write("the local monitor at normal speed", out);
    set_render_playback_realtime(FALSE);
  }
  {
    World world("tee-rtsp");
    world.SourceWithTee();
    NvDsSinkSubBinConfig& config = world.NetworkSink(0, nullptr);
    config.encoder_config.udp_port = 5400;
    config.sync = 1;
    world.Branch(0).rtppay_or_flvmux = world.Add("identity", "video-payloader");
    world.Build();
    world.Write("the source's tee into an RTSP sink", out);
  }
  {
    World world("tee-rtmp");
    world.SourceWithTee();
    world.NetworkSink(0, "rtmp://localhost/live/key");
    world.Branch(0).rtppay_or_flvmux = world.Add("flvmux", "flv");
    world.Build();
    world.Write("the source's tee into an RTMP sink", out);
  }
  {
    World world("tee-browser");
    world.SourceWithTee();
    world.BrowserSink(0);
    world.Build();
    world.Write("the source's tee into a browser's sink", out);
  }
  {
    set_render_playback_realtime(TRUE);
    World world("tee-browser-private-paced");
    world.SourceWithTee();
    NvDsSinkSubBinConfig& config = world.BrowserSink(0);
    config.encoder_config.preview_endpoint = world.Branch(0).sink;
    world.Build();
    world.Write("a browser's private session at normal speed", out);
    set_render_playback_realtime(FALSE);
  }
  {
    World world("tee-browser-private");
    world.SourceWithTee();
    NvDsSinkSubBinConfig& config = world.BrowserSink(0);
    config.encoder_config.preview_endpoint = world.Branch(0).sink;
    world.Build();
    world.Write("a browser's private session as fast as the processing", out);
  }
  {
    World world("tee-browser-bound");
    world.SourceWithTee();
    world.BrowserSink(0).encoder_config.watch_max_age_ms = 750;
    world.Build();
    world.Write("a browser's sink with a playout bound and no batch viewer", out);
  }
  {
    Environment(nullptr, nullptr, "1");
    World world("tee-discard-bound");
    world.SourceWithTee();
    world.FakeSink(0);
    world.sink_configs[0].encoder_config.watch_max_age_ms = 750;
    world.Build();
    world.Write("a discard sink with a playout bound under a batch viewer", out);
    Environment(nullptr, nullptr, nullptr);
  }
  {
    set_render_playback_realtime(TRUE);
    World world("tee-browser-public-paced");
    world.SourceWithTee();
    world.BrowserSink(0);
    world.Build();
    world.Write("a browser's public sink at normal speed", out);
    set_render_playback_realtime(FALSE);
  }

  // --- which sinks a configuration picks ---
  {
    World world("one-of-three");
    world.SourceWithTee();
    world.FakeSink(0);
    world.FakeSink(1);
    world.FakeSink(2);
    world.audio.sink_id = 1;
    world.Build();
    world.Write("one sink named of three", out);
  }
  {
    World world("two-of-three");
    world.SourceWithTee();
    world.FakeSink(0);
    world.FakeSink(1);
    world.FakeSink(2);
    world.audio.dest = DEST_MULTI_SINK;
    world.audio.multi_sink_ids[0] = 2;
    world.audio.multi_sink_ids[5] = 0;
    world.audio.sink_id = 1;
    world.Build();
    world.Write("two sinks named of three", out);
  }
  {
    World world("first-of-two");
    world.SourceWithTee();
    world.FakeSink(0);
    world.FakeSink(1);
    world.audio.sink_id = 0;
    world.Build();
    world.Write("the first sink named of two", out);
  }
  {
    World world("ids-for-one-sink");
    world.SourceWithTee();
    world.FakeSink(0);
    world.FakeSink(1);
    world.FakeSink(2);
    // The ids of several sinks count only where several sinks are asked for.
    world.audio.multi_sink_ids[0] = 2;
    world.audio.sink_id = 1;
    world.Build();
    world.Write("several sinks' ids named where one sink is asked for", out);
  }
  {
    World world("made-by-any-member");
    world.SourceWithTee();
    // A branch counts as made by any one of four of its members.
    world.Sink(0, NV_DS_SINK_FAKE);
    world.Branch(0).bin = world.Add("identity", "by-bin");
    world.Sink(1, NV_DS_SINK_FAKE);
    world.Branch(1).mux = world.Add("identity", "by-mux");
    world.Sink(2, NV_DS_SINK_FAKE);
    world.Branch(2).sink = world.Add("identity", "by-sink");
    world.Sink(3, NV_DS_SINK_FAKE);
    world.Branch(3).rtppay_or_flvmux = world.Add("identity", "by-payloader");
    world.Sink(4, NV_DS_SINK_FAKE);
    world.Branch(4).queue = world.Add("identity", "by-queue-alone");
    world.Build();
    world.Write("a branch made by any of four members", out);
  }

  // --- a source without an audio tee: the decoder's pads as they appear ---
  {
    World world("decoder-pads");
    world.SourceWithoutTee();
    world.FakeSink(0);
    world.Build();
    GstElement* source = world.sources->sub_bins[0].src_elem;
    AppearingPad(source, &video_pad_template, "video_0", false);
    AppearingPad(source, &audio_pad_template, "audio_0", false);
    world.Write("a decoder's audio pad, once it appears", out);
  }

  // --- a file of its own ---
  {
    World world("file-file");
    world.FileSource();
    world.FileSink(0);
    world.Build();
    if (GstElement* demuxer = Child(world, "hmaudio_demuxer")) {
      AppearingPad(demuxer, &video_pad_template, "video_0", true);
      AppearingPad(demuxer, &audio_pad_template, "audio_0", true);
      gst_object_unref(demuxer);
    }
    world.Write("a file's sound into a file, as it was encoded", out);
  }
  {
    World world("file-uri-file");
    g_strlcpy(world.audio.audio_location, "file:///no/such/directory/sound.mp4", sizeof(world.audio.audio_location));
    world.FileSink(0);
    world.Build();
    world.Write("a file named by its address", out);
  }
  {
    World world("file-render-and-file");
    world.FileSource();
    world.RenderSink(0);
    world.FileSink(1);
    world.Build();
    if (GstElement* demuxer = Child(world, "hmaudio_demuxer")) {
      AppearingPad(demuxer, &audio_pad_template, "audio_0", true);
      gst_object_unref(demuxer);
    }
    if (GstElement* decoder = Child(world, "hmaudio_decoder")) {
      AppearingPad(decoder, &video_pad_template, "src_7", false);
      AppearingPad(decoder, &audio_pad_template, "src_8", false);
      gst_object_unref(decoder);
    }
    world.Write("a file's sound decoded for the local monitor and encoded again for a file", out);
  }
  {
    Environment(nullptr, nullptr, "1");
    World world("file-watch");
    world.FileSource();
    NvDsSinkSubBinConfig& config = world.BrowserSink(0);
    config.encoder_config.watch_max_age_ms = 750;
    world.Build();
    world.Write("a file's sound for a batch viewer's browser", out);
    Environment(nullptr, nullptr, nullptr);
  }
  {
    Environment(nullptr, "/no/such/batch", nullptr);
    World world("file-batch");
    world.FileSource();
    world.BrowserSink(0);
    world.Build();
    world.Write("a file's sound for a batch preview without a playout bound", out);
    Environment(nullptr, nullptr, nullptr);
  }
  {
    Environment(nullptr, "/no/such/batch", nullptr);
    World world("file-batch-bound");
    world.FileSource();
    world.BrowserSink(0).encoder_config.watch_max_age_ms = 750;
    world.Build();
    world.Write("a file's sound for a batch preview with a playout bound", out);
    Environment(nullptr, nullptr, nullptr);
  }
  {
    World world("file-browser");
    world.FileSource();
    world.BrowserSink(0);
    world.Build();
    world.Write("a file's sound decoded for a browser's sink", out);
  }
  {
    World world("file-rtsp");
    world.FileSource();
    world.NetworkSink(0, nullptr).encoder_config.udp_port = 5400;
    world.Branch(0).rtppay_or_flvmux = world.Add("identity", "video-payloader");
    world.Build();
    world.Write("a file's sound decoded for an RTSP sink", out);
  }

  // --- a device ---
  {
    World world("device-discard");
    world.FakeSink(0);
    world.Build();
    world.Write("a device's sound into the discard sink", out);
  }

  // --- a bin that cannot be begun ---
  {
    World world("name-taken");
    world.SourceWithTee();
    world.FakeSink(0);
    world.Add("identity", "hmaudio_bin");
    world.Build();
    // GStreamer lets go of an element its parent refuses: the record's bin is gone.
    world.bin.bin = nullptr;
    world.Write("a parent that has an element of the bin's name", out);
  }
  {
    World world("source-bin-gone");
    world.SourceWithTee();
    world.FakeSink(0);
    world.sources->sub_bins[0].bin = nullptr;
    world.Build();
    world.Write("a source whose own bin is not there", out);
  }

  // --- a sink whose branch cannot be finished ---
  {
    World world("file-without-muxer");
    world.SourceWithTee();
    world.Sink(0, NV_DS_SINK_ENCODE_FILE);
    world.Branch(0).bin = world.Add("identity", "file-branch");
    world.Build();
    world.Write("a file sink without its muxer", out);
  }
  {
    World world("rtmp-without-muxer");
    world.SourceWithTee();
    world.NetworkSink(0, "rtmp://localhost/live/key");
    world.Branch(0).bin = world.Add("identity", "rtmp-branch");
    world.Build();
    world.Write("an RTMP sink without its muxer", out);
  }
  {
    World world("rtsp-without-payloader");
    world.SourceWithTee();
    world.NetworkSink(0, "rtsp");
    world.Branch(0).bin = world.Add("identity", "rtsp-branch");
    world.Build();
    world.Write("an RTSP sink without its payloader", out);
  }
  {
    World world("browser-without-sink");
    world.SourceWithTee();
    world.Sink(0, NV_DS_SINK_WEBRTC);
    world.Branch(0).bin = world.Add("identity", "browser-branch");
    world.Build();
    world.Write("a browser's sink without its element", out);
  }
  {
    World world("second-branch-fails");
    world.SourceWithTee();
    world.FakeSink(0);
    world.Sink(1, NV_DS_SINK_ENCODE_FILE);
    world.Branch(1).bin = world.Add("identity", "file-branch");
    world.FakeSink(2);
    world.Build();
    world.Write("the second of three branches cannot be made", out);
  }

  // --- a sink whose own element takes no sound ---
  {
    World world("file-muxer-without-audio");
    world.SourceWithTee();
    world.Sink(0, NV_DS_SINK_ENCODE_FILE);
    world.Branch(0).mux = world.Add("identity", "mux0");
    world.Build();
    world.Write("a file sink whose muxer takes no sound", out);
  }
  {
    World world("rtmp-muxer-without-audio");
    world.SourceWithTee();
    world.NetworkSink(0, "rtmp://localhost/live/key");
    world.Branch(0).rtppay_or_flvmux = world.Add("identity", "flvmux0");
    world.Build();
    world.Write("an RTMP sink whose muxer takes no sound", out);
  }
  {
    World world("browser-sink-no-endpoint");
    world.SourceWithTee();
    world.Sink(0, NV_DS_SINK_WEBRTC);
    world.Branch(0).sink = world.Add("identity", "no-endpoint");
    world.Build();
    world.Write("a browser's sink that is no endpoint", out);
  }

  // --- a host that lacks a plugin, and an element nothing links to ---
  // Each factory the builders ask for, in each setting in which a host without it gets as far as
  // asking: first taken out of the registry, then, for the elements of a sink's branch, with an
  // element without pads in its place. The elements before the bin's tee are linked by the SDK's
  // macro, which reads the pads of an element that would not link without asking whether it has
  // any: no stand-in for those.
  using Setting = std::function<void(World&)>;
  const Setting tee_discard = [](World& world) {
    world.SourceWithTee();
    world.FakeSink(0);
  };
  const Setting tee_render = [](World& world) {
    world.SourceWithTee();
    world.RenderSink(0);
  };
  const Setting tee_file = [](World& world) {
    world.SourceWithTee();
    world.FileSink(0);
  };
  const Setting tee_rtsp = [](World& world) {
    world.SourceWithTee();
    world.NetworkSink(0, nullptr).encoder_config.udp_port = 5400;
    world.Branch(0).rtppay_or_flvmux = world.Add("identity", "video-payloader");
  };
  const Setting tee_rtmp = [](World& world) {
    world.SourceWithTee();
    world.NetworkSink(0, "rtmp://localhost/live/key");
    world.Branch(0).rtppay_or_flvmux = world.Add("flvmux", "flv");
  };
  const Setting tee_browser = [](World& world) {
    world.SourceWithTee();
    world.BrowserSink(0);
  };
  const Setting file_file = [](World& world) {
    world.FileSource();
    world.FileSink(0);
  };
  const Setting file_render = [](World& world) {
    world.FileSource();
    world.RenderSink(0);
  };
  const Setting file_watch = [](World& world) {
    world.FileSource();
    world.BrowserSink(0).encoder_config.watch_max_age_ms = 750;
  };
  const Setting device_discard = [](World& world) { world.FakeSink(0); };
  struct Asked {
    const char* factory;
    const char* setting_name;
    const Setting* setting;
    bool watch;
    bool of_a_branch;
  };
  const Asked asked[] = {
      {"audioconvert", "the source's tee into the discard sink", &tee_discard, false, false},
      {"audioresample", "the source's tee into the discard sink", &tee_discard, false, false},
      {"queue", "the source's tee into the discard sink", &tee_discard, false, false},
      {"tee", "the source's tee into the discard sink", &tee_discard, false, false},
      {"fakesink", "the source's tee into the discard sink", &tee_discard, false, true},
      {"volume", "the source's tee into the local monitor", &tee_render, false, true},
      {"alsasink", "the source's tee into the local monitor", &tee_render, false, true},
      {"voaacenc", "the source's tee into a file", &tee_file, false, true},
      {"aacparse", "the source's tee into a file", &tee_file, false, true},
      {"voaacenc", "the source's tee into an RTMP sink", &tee_rtmp, false, true},
      {"aacparse", "the source's tee into an RTMP sink", &tee_rtmp, false, true},
      {"capsfilter", "the source's tee into an RTSP sink", &tee_rtsp, false, true},
      {"rtpL16pay", "the source's tee into an RTSP sink", &tee_rtsp, false, true},
      {"udpsink", "the source's tee into an RTSP sink", &tee_rtsp, false, true},
      {"capsfilter", "the source's tee into a browser's sink", &tee_browser, false, true},
      {"opusenc", "the source's tee into a browser's sink", &tee_browser, false, true},
      {"rtpopuspay", "the source's tee into a browser's sink", &tee_browser, false, true},
      {"filesrc", "a file's sound into a file", &file_file, false, false},
      {"qtdemux", "a file's sound into a file", &file_file, false, false},
      {"aacparse", "a file's sound into a file", &file_file, false, true},
      {"decodebin", "a file's sound for the local monitor", &file_render, false, false},
      {"audioconvert", "a file's sound for a batch viewer's browser", &file_watch, true, true},
      {"audioresample", "a file's sound for a batch viewer's browser", &file_watch, true, true},
      {"aacparse", "a file's sound for a batch viewer's browser", &file_watch, true, true},
      {"avdec_aac", "a file's sound for a batch viewer's browser", &file_watch, true, true},
      {"alsasrc", "a device's sound into the discard sink", &device_discard, false, false},
  };
  for (const bool padless : {false, true}) {
    for (const Asked& one : asked) {
      if (padless && !one.of_a_branch) {
        continue;
      }
      Environment(nullptr, nullptr, one.watch ? "1" : nullptr);
      World world(std::string(padless ? "padless-" : "without-") + one.factory);
      (*one.setting)(world);
      {
        Without without(one.factory, padless ? StandIn::kPadless : StandIn::kNone);
        world.Build();
      }
      world.Write(
          std::string(padless ? "nothing links to the element of " : "a host without ") + one.factory + ": " +
              one.setting_name,
          out);
      Environment(nullptr, nullptr, nullptr);
    }
  }

  // --- elements that take the sound and have no pad to give it on, and one that takes none ---
  {
    World world("sink-alone-aacparse");
    tee_file(world);
    {
      Without without("aacparse", StandIn::kSinkAlone);
      world.Build();
    }
    world.Write("a parser with a sink pad alone: the source's tee into a file", out);
  }
  {
    World world("sink-alone-voaacenc");
    tee_file(world);
    {
      Without without("voaacenc", StandIn::kSinkAlone);
      world.Build();
    }
    world.Write("an encoder with a sink pad alone: the source's tee into a file", out);
  }
  {
    World world("pictures-voaacenc");
    tee_file(world);
    {
      Without without("voaacenc", StandIn::kPictures);
      world.Build();
    }
    world.Write("an encoder whose pad takes pictures: the source's tee into a file", out);
  }
  // --- the bin's own tee with a sink pad alone: the bin's queue links to it, and a branch's queue
  // asks it in vain for a pad of its own ---
  {
    World world("sink-alone-tee");
    tee_file(world);
    {
      Without without("tee", StandIn::kSinkAlone);
      world.Build();
    }
    world.Write("a tee that gives no pad to a branch: the source's tee into a file", out);
  }
  // --- a decoder's second audio pad, when its first is linked to the converter ---
  {
    World world("file-rtsp-second-pad");
    world.FileSource();
    world.NetworkSink(0, nullptr).encoder_config.udp_port = 5400;
    world.Branch(0).rtppay_or_flvmux = world.Add("identity", "video-payloader");
    world.Build();
    if (GstElement* decoder = Child(world, "hmaudio_decoder")) {
      AppearingPad(decoder, &audio_pad_template, "src_8", false);
      AppearingPad(decoder, &audio_pad_template, "src_9", false);
      gst_object_unref(decoder);
    }
    world.Write("a decoder's second audio pad, its first linked: a file's sound decoded for an RTSP sink", out);
  }
}

// ---------------------------------------------------------------------------------------------
// What the application asks of the bin.

std::vector<std::string> transitions;
GstState refused_state = GST_STATE_VOID_PENDING;

std::string Joined(const std::vector<std::string>& items) {
  std::string out;
  for (const std::string& item : items) {
    out += (out.empty() ? "" : " ") + item;
  }
  return out;
}

bool Muted(GstElement* volume) {
  gboolean muted = FALSE;
  g_object_get(volume, "mute", &muted, nullptr);
  return muted;
}

GstElement* AddTo(GstElement* bin, const char* factory, const std::string& name) {
  GstElement* element = gst_element_factory_make(factory, name.c_str());
  Check(element != nullptr, std::string("no element ") + factory);
  if (element) {
    gst_bin_add(GST_BIN(bin), element);
  }
  return element;
}

// What GLib and GStreamer complain of while a bin never made is asked. A question that goes on
// into a bin that is not there answers as if it had not, and is complained of: the answers alone
// do not show it.
int complaints = 0;
std::string last_complaint;

void Complained(const gchar* domain, GLogLevelFlags level, const gchar* message, gpointer data) {
  if (level & (G_LOG_LEVEL_ERROR | G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_WARNING)) {
    ++complaints;
    last_complaint = std::string(domain ? domain : "no domain") + ": " + (message ? message : "");
  }
  g_log_default_handler(domain, level, message, data);
}

void NeverMade() {
  NvDsHmAudioBin bin{};
  const GLogFunc usual = g_log_set_default_handler(Complained, nullptr);
  Check(hmaudio_bin_set_render_muted(&bin, TRUE) == 0, "a bin never made muted a branch");
  std::vector<GstElement*> device_sinks, transports;
  Check(!hmaudio_bin_paced_outputs(&bin, TRUE, &device_sinks, &transports), "a bin never made paces playback");
  Check(device_sinks.empty() && transports.empty(), "a bin never made has outputs");
  Check(hmaudio_bin_reset_for_seek(&bin), "a bin never made refused a seek's reset");
  Check(hmaudio_bin_seek_to_start(&bin, 5 * GST_SECOND), "a bin never made refused its start");
  g_log_set_default_handler(usual, nullptr);
  Check(
      complaints == 0,
      "a bin never made was asked into: GLib or GStreamer complained " + std::to_string(complaints) +
          " times, last: " + last_complaint);
}

// In production the Opus encoder and the WebRTC endpoint have different
// parent bins. The only link across that boundary should carry encoded Opus.
void WatchPlayoutAudioBranch() {
  Environment(nullptr, nullptr, "1");
  World world("watch-playout");
  world.SourceWithTee();
  auto& config = world.Sink(0, NV_DS_SINK_WEBRTC);
  config.encoder_config.watch_max_age_ms = 750;
  auto& branch = world.Branch(0);
  branch.bin = gst_bin_new("webrtc-sink");
  gst_bin_add(GST_BIN(world.pipeline), branch.bin);
  branch.sink = hstream::webrtc_endpoint_create("endpoint", nullptr);
  Check(branch.sink && gst_bin_add(GST_BIN(branch.bin), branch.sink), "create browser endpoint");
  Check(hm::preview::RegisterProgramWatchPlayout(), "register Program Watch playout");
  branch.watch_playout = gst_element_factory_make_full(
      "hmprogramwatchplayout", "frame-rate", 50, 1, "max-frames", 15u, "max-age-ms", 750u, nullptr);
  Check(branch.watch_playout && gst_bin_add(GST_BIN(branch.bin), branch.watch_playout), "create monitor");
  world.Build();
  world.heard->Stop();
  Check(world.built, "build audio path into the monitor in the sibling WebRTC bin");
  auto* input = gst_element_get_static_pad(branch.watch_playout, "audio_sink");
  Check(gst_pad_is_linked(input), "connect the Opus encoder to the monitor");
  gst_object_unref(input);
  auto* output = gst_element_get_static_pad(branch.watch_playout, "audio_src");
  auto* peer = gst_pad_get_peer(output);
  auto* pay = peer ? gst_pad_get_parent_element(peer) : nullptr;
  gboolean perfect = TRUE;
  if (pay && g_object_class_find_property(G_OBJECT_GET_CLASS(pay), "perfect-rtptime"))
    g_object_get(pay, "perfect-rtptime", &perfect, nullptr);
  Check(
      pay && GST_OBJECT_PARENT(pay) == GST_OBJECT(branch.bin) && !perfect, "payload mapped Opus time at the endpoint");
  gst_clear_object(&pay);
  gst_clear_object(&peer);
  gst_object_unref(output);
  Environment(nullptr, nullptr, nullptr);
}

void Mute() {
  NvDsHmAudioBin bin{};
  bin.bin = GST_ELEMENT(gst_object_ref_sink(gst_bin_new("hmaudio_bin")));
  GstElement* first = AddTo(bin.bin, "volume", "hmaudio_render_sink0_volume");
  GstElement* seventh = AddTo(bin.bin, "volume", "hmaudio_render_sink7_volume");
  GstElement* last = AddTo(bin.bin, "volume", "hmaudio_render_sink" + std::to_string(MAX_SINK_BINS - 1) + "_volume");
  // Not the local monitor's: a sink past the last there can be, another branch's, another name.
  GstElement* past = AddTo(bin.bin, "volume", "hmaudio_render_sink" + std::to_string(MAX_SINK_BINS) + "_volume");
  GstElement* file = AddTo(bin.bin, "volume", "hmaudio_file_sink0_volume");
  GstElement* longer = AddTo(bin.bin, "volume", "hmaudio_render_sink3_volume0");
  if (!first || !seventh || !last || !past || !file || !longer) {
    gst_object_unref(bin.bin);
    return;
  }
  Check(hmaudio_bin_set_render_muted(&bin, TRUE) == 3, "mute did not take three branches");
  Check(Muted(first) && Muted(seventh) && Muted(last), "a monitor's volume was not muted");
  Check(!Muted(past) && !Muted(file) && !Muted(longer), "an element that is no monitor's volume was muted");
  Check(hmaudio_bin_set_render_muted(&bin, FALSE) == 3, "unmute did not take three branches");
  Check(!Muted(first) && !Muted(seventh) && !Muted(last), "a monitor's volume stayed muted");
  // Any value but zero mutes.
  Check(hmaudio_bin_set_render_muted(&bin, 2) == 3 && Muted(first), "a value that is not 1 did not mute");
  const gint references = GST_OBJECT_REFCOUNT_VALUE(first);
  hmaudio_bin_set_render_muted(&bin, FALSE);
  Check(GST_OBJECT_REFCOUNT_VALUE(first) == references, "mute kept a reference to a volume");
  gst_object_unref(bin.bin);

  // No monitor: nothing is counted.
  NvDsHmAudioBin silent{};
  silent.bin = GST_ELEMENT(gst_object_ref_sink(gst_bin_new("hmaudio_bin")));
  AddTo(silent.bin, "volume", "hmaudio_file_sink0_volume");
  Check(hmaudio_bin_set_render_muted(&silent, TRUE) == 0, "a bin without a monitor muted a branch");
  gst_object_unref(silent.bin);
}

void PacedOutputs() {
  NvDsHmAudioBin bin{};
  bin.bin = GST_ELEMENT(gst_object_ref_sink(gst_bin_new("hmaudio_bin")));
  GstElement* device = AddTo(bin.bin, "alsasink", "device");
  GstElement* discard = AddTo(bin.bin, "fakesink", "discard");
  GstElement* encoder = AddTo(bin.bin, "opusenc", "browser");
  GstElement* inner = AddTo(bin.bin, "bin", "inner");
  GstElement* inner_device = inner ? AddTo(inner, "alsasink", "inner-device") : nullptr;
  GstElement* inner_encoder = inner ? AddTo(inner, "opusenc", "inner-browser") : nullptr;
  if (!device || !discard || !encoder || !inner_device || !inner_encoder) {
    gst_object_unref(bin.bin);
    return;
  }
  // An element that no factory made has no factory's name to compare: it is neither.
  GstElement* made_here = GST_ELEMENT(g_object_new(recording_bin_get_type(), "name", "made-here", nullptr));
  gst_bin_add(GST_BIN(bin.bin), made_here);
  // The walk leaves the bin and its elements with the references they had, once its answers are
  // given back.
  const std::vector<GstElement*> members{
      bin.bin, device, discard, encoder, inner, inner_device, inner_encoder, made_here};
  const auto references = [&members] {
    std::vector<gint> counts;
    for (GstElement* member : members) {
      counts.push_back(GST_OBJECT_REFCOUNT_VALUE(member));
    }
    return counts;
  };
  // The order the bin holds its elements in, which is the order of the answer.
  std::vector<GstElement*> expected_devices, expected_encoders;
  GstIterator* iterator = gst_bin_iterate_recurse(GST_BIN(bin.bin));
  GValue item = G_VALUE_INIT;
  while (gst_iterator_next(iterator, &item) == GST_ITERATOR_OK) {
    GstElement* element = GST_ELEMENT(g_value_get_object(&item));
    if (element == device || element == inner_device) {
      expected_devices.push_back(element);
    }
    if (element == encoder || element == inner_encoder) {
      expected_encoders.push_back(element);
    }
    g_value_reset(&item);
  }
  g_value_unset(&item);
  gst_iterator_free(iterator);

  const std::vector<gint> held_at_first = references();
  {
    GstElement* held = GST_ELEMENT(gst_object_ref(discard));
    std::vector<GstElement*> device_sinks{held}, transports;
    const gint before = GST_OBJECT_REFCOUNT_VALUE(device);
    Check(hmaudio_bin_paced_outputs(&bin, FALSE, &device_sinks, &transports), "a device's sink was not found");
    Check(device_sinks.size() == 3 && device_sinks[0] == held, "the answer did not keep what the list held");
    Check(
        expected_devices.size() == 2 &&
            std::vector<GstElement*>(device_sinks.begin() + (device_sinks.empty() ? 0 : 1), device_sinks.end()) ==
                expected_devices,
        "the devices' sinks are not the two audio sinks in the bin's order");
    Check(transports.empty(), "an encoder was taken for a session that is no browser's");
    Check(GST_OBJECT_REFCOUNT_VALUE(device) == before + 1, "a device's sink came without a reference");
    for (GstElement* element : device_sinks) {
      gst_object_unref(element);
    }
  }
  {
    std::vector<GstElement*> device_sinks, transports;
    const gint before = GST_OBJECT_REFCOUNT_VALUE(encoder);
    Check(hmaudio_bin_paced_outputs(&bin, TRUE, &device_sinks, &transports), "nothing was found for a browser");
    Check(device_sinks.size() == 2, "a browser's session lost the devices' sinks");
    Check(
        expected_encoders.size() == 2 && transports == expected_encoders,
        "the browser's encoders are not the two Opus encoders in the bin's order");
    Check(device_sinks == expected_devices, "a browser's session has other devices' sinks than a local one");
    Check(GST_OBJECT_REFCOUNT_VALUE(encoder) == before + 1, "an encoder came without a reference");
    for (GstElement* element : device_sinks) {
      gst_object_unref(element);
    }
    for (GstElement* element : transports) {
      gst_object_unref(element);
    }
  }
  Check(references() == held_at_first, "the walk kept a reference to the bin or to one of its elements");
  gst_object_unref(bin.bin);

  // An encoder alone paces only a browser's session; a discard sink paces nothing.
  NvDsHmAudioBin encoded{};
  encoded.bin = GST_ELEMENT(gst_object_ref_sink(gst_bin_new("hmaudio_bin")));
  AddTo(encoded.bin, "opusenc", "browser");
  AddTo(encoded.bin, "fakesink", "discard");
  AddTo(encoded.bin, "voaacenc", "another-encoder");
  {
    std::vector<GstElement*> device_sinks, transports;
    Check(!hmaudio_bin_paced_outputs(&encoded, FALSE, &device_sinks, &transports), "an encoder paces a local session");
    Check(device_sinks.empty() && transports.empty(), "a local session without a device has outputs");
    Check(hmaudio_bin_paced_outputs(&encoded, TRUE, &device_sinks, &transports), "an encoder does not pace a browser");
    Check(device_sinks.empty() && transports.size() == 1, "a browser's session without a device: not one encoder");
    for (GstElement* element : transports) {
      gst_object_unref(element);
    }
  }
  gst_object_unref(encoded.bin);
}

void ResetForSeek() {
  recorded_transitions = &transitions;
  recorded_refusal = &refused_state;
  // Inside a paused pipeline: READY, then the parent's state again.
  GstElement* pipeline = gst_pipeline_new("reset");
  NvDsHmAudioBin bin{};
  bin.bin = GST_ELEMENT(g_object_new(recording_bin_get_type(), "name", "hmaudio_bin", nullptr));
  gst_bin_add(GST_BIN(pipeline), bin.bin);
  gst_element_set_state(pipeline, GST_STATE_PAUSED);
  transitions.clear();
  Check(hmaudio_bin_reset_for_seek(&bin), "the reset of a paused bin failed");
  Check(Joined(transitions) == "READY PAUSED", "the reset asked for [" + Joined(transitions) + "]");
  // READY refused: FALSE, and the parent's state is not asked for.
  refused_state = GST_STATE_READY;
  transitions.clear();
  Check(!hmaudio_bin_reset_for_seek(&bin), "a bin that refused READY was taken for reset");
  Check(Joined(transitions) == "READY", "after a refused READY the reset asked for [" + Joined(transitions) + "]");
  refused_state = GST_STATE_VOID_PENDING;
  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(pipeline);

  // Without a parent there is no state to follow: FALSE.
  NvDsHmAudioBin orphan{};
  orphan.bin = GST_ELEMENT(gst_object_ref_sink(g_object_new(recording_bin_get_type(), "name", "orphan", nullptr)));
  transitions.clear();
  Check(!hmaudio_bin_reset_for_seek(&orphan), "a bin without a parent was taken for reset");
  Check(Joined(transitions) == "READY", "a bin without a parent was asked for [" + Joined(transitions) + "]");
  gst_element_set_state(orphan.bin, GST_STATE_NULL);
  gst_object_unref(orphan.bin);
  recorded_transitions = nullptr;
  recorded_refusal = nullptr;
}

void SeekToStart() {
  // A bin whose sink has nothing before it: the seek fails.
  NvDsHmAudioBin unfed{};
  unfed.bin = GST_ELEMENT(gst_object_ref_sink(gst_bin_new("hmaudio_bin")));
  AddTo(unfed.bin, "fakesink", "unfed");
  Check(!hmaudio_bin_seek_to_start(&unfed, 2 * GST_SECOND), "a bin that cannot seek was taken for sought");
  gst_object_unref(unfed.bin);

  // A bin with a source that can: the seek lands where it was asked.
  GstElement* pipeline = gst_pipeline_new("seek");
  NvDsHmAudioBin bin{};
  bin.bin = gst_bin_new("hmaudio_bin");
  gst_bin_add(GST_BIN(pipeline), bin.bin);
  GstElement* source = AddTo(bin.bin, "audiotestsrc", "tone");
  GstElement* sink = AddTo(bin.bin, "fakesink", "end");
  if (source && sink && gst_element_link(source, sink)) {
    gst_element_set_state(pipeline, GST_STATE_PAUSED);
    Check(
        gst_element_get_state(pipeline, nullptr, nullptr, 10 * GST_SECOND) == GST_STATE_CHANGE_SUCCESS,
        "the test's own pipeline did not pause");
    Check(hmaudio_bin_seek_to_start(&bin, 2 * GST_SECOND), "a bin that can seek refused its start");
    Check(
        gst_element_get_state(pipeline, nullptr, nullptr, 10 * GST_SECOND) == GST_STATE_CHANGE_SUCCESS,
        "the pipeline did not settle after the seek");
    gint64 position = -1;
    Check(
        gst_element_query_position(bin.bin, GST_FORMAT_TIME, &position) && position == gint64{2} * GST_SECOND,
        "the seek landed at " + std::to_string(position));
  } else {
    Check(false, "the test's own tone could not be linked");
  }
  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(pipeline);
}

std::string Slurp(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  std::ostringstream text;
  text << file.rdbuf();
  return text.str();
}

std::vector<std::string> Lines(const std::string& text) {
  std::vector<std::string> lines;
  std::istringstream stream(text);
  for (std::string line; std::getline(stream, line);) {
    lines.push_back(line);
  }
  return lines;
}

// The host's sound is not this test's to touch. A builder's callback dumps the graph when a
// decoder's pad appears; the dump reads every property of every element, and the card's name of
// an ALSA sink is one. For that name ALSA reads its configuration, which on a desktop is the
// host's and names a sound server's plugin, and the plugin looks for its server and for the
// system bus. So the process gives itself this before GStreamer is initialised:
//
//   ALSA_CONFIG_PATH  one file in the test's own directory, read in the place of the host's (it
//       names the one file ALSA starts from): a default device that plays and records nothing,
//       a default control that is none, and nothing of the host's included. The two sound
//       elements the builders make are ALSA's, so this keeps the cases from the host's sound,
//       and the check after the cases (SoundPluginsMapped) holds it.
//
// The rest is for a run in which a sound server's client comes into the process all the same,
// so that a run which fails that check has reached nothing of the host's either. Each address
// such a client asks is a name in the test's own directory, where nothing listens:
//
//   PIPEWIRE_REMOTE, PULSE_SERVER  the two servers' sockets;
//   DBUS_SYSTEM_BUS_ADDRESS, DBUS_SESSION_BUS_ADDRESS  the buses a client asks for the real-time
//       kit and for the desktop's portal;
//   XDG_RUNTIME_DIR  taken out of the environment: it is where the account's servers and its
//       session bus are found by a client that is given no address. Bazel hands a test none.
class OwnSound {
 public:
  OwnSound() {
    if (const char* given = std::getenv("TEST_TMPDIR")) {
      directory_ = given;
    } else if (gchar* made = g_dir_make_tmp("hmaudio-bin-test-XXXXXX", nullptr)) {
      directory_ = made;
      made_ = true;
      g_free(made);
    }
    file_ = directory_ + "/hmaudio-bin-test-asound.conf";
    std::ofstream file(file_);
    file << "pcm.hmaudio_bin_test_null { type null }\n"
            "pcm.!default { type linear slave { pcm hmaudio_bin_test_null format S16_LE } }\n"
            "ctl.!default { type null }\n";
    file.close();
    const std::string nowhere = directory_ + "/hmaudio-bin-test-no-";
    ok_ = !directory_.empty() && file && g_setenv("ALSA_CONFIG_PATH", file_.c_str(), TRUE) &&
        g_setenv("PIPEWIRE_REMOTE", (nowhere + "pipewire").c_str(), TRUE) &&
        g_setenv("PULSE_SERVER", ("unix:" + nowhere + "pulse").c_str(), TRUE) &&
        g_setenv("DBUS_SYSTEM_BUS_ADDRESS", ("unix:path=" + nowhere + "system-bus").c_str(), TRUE) &&
        g_setenv("DBUS_SESSION_BUS_ADDRESS", ("unix:path=" + nowhere + "session-bus").c_str(), TRUE);
    g_unsetenv("XDG_RUNTIME_DIR");
  }
  ~OwnSound() {
    g_unlink(file_.c_str());
    if (made_) {
      g_rmdir(directory_.c_str());
    }
  }
  OwnSound(const OwnSound&) = delete;
  OwnSound& operator=(const OwnSound&) = delete;
  bool ok() const {
    return ok_;
  }

 private:
  std::string directory_, file_;
  bool made_ = false;
  bool ok_ = false;
};

// ALSA's plugins that the process has mapped. A sound server's client comes into a process as
// one (libasound_module_ctl_pipewire.so and its kind), and only where a sound configuration
// names it: the test's own names none.
std::string SoundPluginsMapped() {
  std::string found;
  std::ifstream maps("/proc/self/maps");
  for (std::string line; std::getline(maps, line);) {
    const size_t at = line.find("libasound_module_");
    if (at == std::string::npos) {
      continue;
    }
    const std::string name = line.substr(at);
    if (found.find(name) == std::string::npos) {
      found += (found.empty() ? "" : " ") + name;
    }
  }
  return found;
}

} // namespace

int main(int argc, char** argv) {
  const std::string first = argc > 1 ? argv[1] : "";
  const std::string second = argc > 2 ? argv[2] : "";
  if (first.empty() || (first == "--print" && second.empty())) {
    std::cerr << "usage: hmaudio_bin_test GOLDEN | --print FILE\n";
    return 2;
  }
  const OwnSound own_sound;
  if (!own_sound.ok()) {
    std::cerr << "cannot write the test's own sound configuration\n";
    return 2;
  }
  // The golden file is named from where the test was started.
  const std::string golden_text = first == "--print" ? "" : Slurp(first);
  // A decoder's pad writes a graph file where the process stands: that is the test's own
  // directory from here on, never the tree the test was started in.
  if (const char* scratch = std::getenv("TEST_TMPDIR")) {
    if (chdir(scratch) != 0) {
      std::cerr << "cannot enter " << scratch << '\n';
      return 2;
    }
  }
  gst_init(&argc, &argv);
  GST_DEBUG_CATEGORY_INIT(NVDS_APP, "NVDS_APP", 0, nullptr);

  std::ostringstream graphs;
  Graphs(graphs);
  Check(
      SoundPluginsMapped().empty(),
      "the cases read a sound configuration that is not the test's own: mapped " + SoundPluginsMapped());
  if (first == "--print") {
    std::ofstream file(second, std::ios::binary);
    file << graphs.str();
    file.close();
    if (!file) {
      std::cerr << "cannot write " << second << '\n';
      return 2;
    }
    std::cout << "hmaudio_bin_test: wrote " << Lines(graphs.str()).size() << " lines to " << second << '\n';
    return failures == 0 ? 0 : 1;
  }

  const std::vector<std::string> expected = Lines(golden_text), made = Lines(graphs.str());
  Check(!expected.empty(), "the golden file " + first + " is empty or cannot be read");
  std::string current_case = "before the first case";
  for (size_t i = 0; i < std::max(expected.size(), made.size()); ++i) {
    const std::string want = i < expected.size() ? expected[i] : "<the golden file ends>";
    const std::string got = i < made.size() ? made[i] : "<the graphs end>";
    if (got.rfind("case ", 0) == 0) {
      current_case = got;
    }
    if (want != got) {
      Check(
          false,
          "graphs differ at line " + std::to_string(i + 1) + ", in " + current_case + ":\n  golden: " + want +
              "\n  built:  " + got);
      break;
    }
  }

  NeverMade();
  Mute();
  PacedOutputs();
  WatchPlayoutAudioBranch();
  ResetForSeek();
  SeekToStart();

  if (failures != 0) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  std::cout << "hmaudio_bin_test: passed, " << made.size() << " lines of graphs\n";
  return 0;
}
