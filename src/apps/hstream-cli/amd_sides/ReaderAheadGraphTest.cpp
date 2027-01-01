// The recording's reader begun beside the detector's preparation (ReaderAhead.h, unit 24c), on a device,
// with the launch's own two makers at work: model preparation (PrepareModels) compiles a detector through
// the launch's model cache while the process's thread opens two cameras and places them. The cameras are
// synthetic chapters, the model is the small one of ProgramBinsTestDevice.h, and the contexts are the
// application's own (an HmApp whose configurator has loaded the baseline and a game of this test's, handed
// to the preview side as the application hands them); no launch is made.
//
// What it holds:
// - a preparation of a line that plays compiles the detector while the cameras are opened and placed: it
//   says the model cache's one line, which a preparation says without a reader, and nothing else; the
//   reader then stands in the process's slot, at the launch's start;
// - the launch's first source, made from what the sources' side makes its element from and given what the
//   slot holds as that side gives it (GiveLentReaderTo, which waits for the making), takes the reader where
//   it stands, places none, and plays every pair from its start to the recording's end: the pairs of a
//   source that opened and placed its own, value for value. The same with a camera's offset;
// - the compiled detector's key: the model cache names one compiled program for a preparation with a
//   reader begun and for one without, in this process and in copies of this program that prepare against
//   the same cache, one that begins no reader and three that begin one; the cache holds one entry at the
//   end;
// - the signals: in a copy whose reader stands, no thread that is left has the mask the making's thread had.
//   The cameras' streaming threads take the signals the process's threads take; the threads that block
//   others are printed;
// - a preparation that is told to stop while its cameras are being opened keeps nothing: no detector, no
//   reader, no chapter open; and the release of what was prepared ends a reader that no source took;
// - a stop says nothing: copies of this program begin the reader and stop it from no time later to past the
//   placing. The opening is not cut, so no read of a chapter's header is, and FFmpeg says nothing of one in
//   any copy; nothing stands and no chapter is open behind the stop;
// - a process that ends with the thread in its opening: copies of this program begin the reader and end as
//   a process ends, from no time later to past the placing. Each ends by status 0, whether its reader was
//   still being made or stood in the slot, and no chapter is open where what the copy registered for its
//   end before it began the reader is run: the making and its reader have ended by then;
// - a reader that was given to a source which never starts: a copy prepares, makes its source as the
//   sources' side makes it, which gives it the reader, starts nothing and ends as a launch ends whose
//   pipeline's making failed behind its sources: the pass's release takes nothing back, and no chapter is
//   open where the copy's end runs what it registered first, the process's end having taken the reader back
//   and ended it. Another releases those sources as a stage's cleanup does: the reader stands in the slot
//   again, whole, and the pass's release ends it;
// - the launch's own makers behind a detector the launcher's reading refuses: the preparation ends at its
//   detector with the error and the words it has with no reader begun, and nothing of a reader stands
//   behind it;
// - with a model the run names (HSTREAM_AMD_TEST_ONNX: the shipped FP16 file's settings over that model,
//   in a configuration directory of its own), the cameras beside that model's compile, and the first
//   source behind it.
// The first pair's time behind a source's start is printed for a source that is given the reader and for
// one that makes its own: said, not held.
//
// It needs the shipped FP16 inference file as its argument and the private VA runtime in effect, under
// whose launcher it is run with LD_LIBRARY_PATH and GST_PLUGIN_PATH_1_0 handed on, as `make test-amd-video`
// runs its tests. Its home, its model cache and MIOpen's kernel cache are its own. With
// HSTREAM_AMD_TEST_ENDS, a number, the copies that end are played that many times over; with
// HSTREAM_AMD_TEST_KEEP the run's directory stays, for a copy that is run by hand.
// docs/gpu-backend-one-application-plan.md, unit 24c.
#include <fcntl.h>
#include <gst/gst.h>
#include <gstnvdsmeta.h>
#include <nvbufsurface.h>
#include <poll.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "hstream/src/apps/apps-common/deepstream_sources.h"
#include "hstream/src/libs/common/DecodedFrameSequenceMeta.h"
#include "hstream/src/libs/dsbase/PoolCounters.h"
#include "hstream/src/libs/gpu/vaapi/VaCameraTestFile.h"
#include "hstream/src/libs/program/VaStereoSourceElement.h"
#include "src/apps/apps-common/ApplicationSources.h"
#include "src/apps/hstream-cli/ApplicationPreview.h"
#include "src/apps/hstream-cli/ModelPreparation.h"
#include "src/apps/hstream-cli/PlayerFrameScan.h"
#include "src/apps/hstream-cli/amd_sides/LentReader.h"
#include "src/apps/hstream-cli/amd_sides/ProgramBinsTestDevice.h"
#include "src/apps/hstream-cli/amd_sides/ReaderAhead.h"
#include "src/apps/hstream-cli/amd_sides/RunRecord.h"
#include "src/apps/hstream-cli/deepstream_app.h"

extern char** environ;

namespace {
namespace fs = std::filesystem;
namespace amd = hm::application::amd;
namespace ahead = hm::application::amd::ahead;
using bins_test::Said;
using hm::program::VaStereoSourceElement;
using hm::program::VaStereoSourceSettings;
using namespace std::chrono_literals;

// One pair's time on the pair clock: the left camera's 25 frames a second.
constexpr GstClockTime kFrame = 40 * GST_MSECOND;
// The left camera: two chapters of 3 and 21 frames. The right: one of 48 at twice the rate, and smaller.
constexpr unsigned kFirstChapter = 3, kPairs = 24;
// Where the launch of these rows plays from: the sixth pair.
constexpr unsigned kStartPair = 5;

int failures = 0;
int checked = 0;
std::atomic<int> complaints{0};

void Expect(bool condition, const std::string& what) {
  ++checked;
  if (!condition) {
    ++failures;
    std::cout << "FAILED: " << what << std::endl;
  }
}

struct Files {
  fs::path left_first, left_second, right;
};
Files FilesUnder(const fs::path& root) {
  return {root / "left 1.mp4", root / "left 2.mp4", root / "right.mp4"};
}

// How many descriptors of this process are open on a chapter: a reader has its cameras' chapters open,
// and nothing else here has.
int OpenChapters(const Files& files) {
  std::error_code ignored;
  const fs::path chapters[] = {
      fs::weakly_canonical(files.left_first, ignored),
      fs::weakly_canonical(files.left_second, ignored),
      fs::weakly_canonical(files.right, ignored)};
  int open = 0;
  for (const auto& entry : fs::directory_iterator("/proc/self/fd", ignored)) {
    std::error_code gone;
    const auto target = fs::read_symlink(entry.path(), gone);
    if (!gone && (target == chapters[0] || target == chapters[1] || target == chapters[2]))
      ++open;
  }
  return open;
}

// A thread of this process: its name and the signals it blocks, as the kernel says them.
struct Thread {
  std::string name, blocked;
};
Thread ThreadOf(const fs::path& status) {
  Thread thread;
  std::ifstream lines(status);
  for (std::string line; std::getline(lines, line);) {
    if (line.rfind("Name:", 0) == 0)
      thread.name = line.substr(line.find_first_not_of(" \t", 5));
    if (line.rfind("SigBlk:", 0) == 0)
      thread.blocked = line.substr(line.find_first_not_of(" \t", 7));
  }
  return thread;
}
std::vector<Thread> Threads() {
  std::vector<Thread> threads;
  std::error_code ignored;
  for (const auto& entry : fs::directory_iterator("/proc/self/task", ignored))
    threads.push_back(ThreadOf(entry.path() / "status"));
  return threads;
}
// The signals a making's thread blocks, as the kernel says them of a thread that blocks the same: every
// signal but the faults' (ReaderAhead.h).
std::string TheMakingsMask() {
  std::string blocked;
  std::thread([&] {
    sigset_t all;
    sigfillset(&all);
    for (const int fault : {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGTRAP, SIGABRT, SIGSYS})
      sigdelset(&all, fault);
    pthread_sigmask(SIG_SETMASK, &all, nullptr);
    blocked = ThreadOf("/proc/thread-self/status").blocked;
  }).join();
  return blocked;
}

// The environment of the test and of its copies, under `root`: a home, a games' root and MIOpen's kernel
// cache of the run's own. Set after GStreamer has read its registry, which stays the account's.
void OwnEnvironment(const fs::path& root) {
  const fs::path home = root / "home";
  g_setenv("HOME", home.c_str(), TRUE);
  g_setenv("XDG_CONFIG_HOME", (home / "config").c_str(), TRUE);
  g_setenv("XDG_STATE_HOME", (home / "state").c_str(), TRUE);
  g_setenv("XDG_CACHE_HOME", (home / "cache").c_str(), TRUE);
  g_setenv("TMPDIR", (root / "tmp").c_str(), TRUE);
  g_setenv("HM_GAME_DIR", (root / "games").c_str(), TRUE);
  // A managed reader makes no first-run preferences in the home.
  g_setenv("HSTREAM_JOB_MANAGED_RUNTIME", "1", TRUE);
  g_unsetenv("HSTREAM_CALIBRATION_INVALIDATION_ID");
  g_setenv("MIOPEN_CUSTOM_CACHE_DIR", (root / "miopen").c_str(), TRUE);
}

// The model cache's directory, as the baseline names it under the run's home.
fs::path ModelCache(const fs::path& root) {
  return root / "home" / ".hstream" / "migraphx";
}

// The compiled programs the model cache holds: its entries' names.
std::vector<std::string> Entries(const fs::path& root) {
  std::vector<std::string> entries;
  std::error_code ignored;
  for (const auto& entry : fs::directory_iterator(ModelCache(root), ignored))
    if (const std::string name = entry.path().filename().string(); !name.empty() && name.front() != '.')
      entries.push_back(name);
  return entries;
}

// The keys the model cache named in what a preparation said, each with whether the program was there.
struct Named {
  std::string key;
  bool hit = false;
};
std::vector<Named> CacheKeys(const std::string& said) {
  std::vector<Named> keys;
  std::istringstream lines(said);
  for (std::string line; std::getline(lines, line);)
    for (const bool hit : {true, false}) {
      const std::string told = hit ? "MIGraphX cache hit: " : "MIGraphX cache miss: ";
      if (line.rfind(told, 0) == 0)
        keys.push_back({line.substr(told.size()), hit});
    }
  return keys;
}

// Whether what a preparation said is the model cache's one line and nothing else: what a preparation said
// before a reader was begun beside it.
bool OnlyTheCachesLine(const std::string& said, bool hit) {
  const std::string told = hit ? "MIGraphX cache hit: " : "MIGraphX cache miss: ";
  return said.rfind(told, 0) == 0 && said.size() == told.size() + 65 && said.back() == '\n' &&
      said.find_first_not_of("0123456789abcdef", told.size()) == said.size() - 1;
}

// What `call` writes to the standard output while it runs.
std::string OnTheStandardOutput(const std::function<void()>& call) {
  std::cout.flush();
  std::fflush(stdout);
  FILE* const file = std::tmpfile();
  const int saved = dup(STDOUT_FILENO);
  dup2(fileno(file), STDOUT_FILENO);
  call();
  std::cout.flush();
  std::fflush(stdout);
  dup2(saved, STDOUT_FILENO);
  close(saved);
  std::string text;
  std::rewind(file);
  char buffer[4096];
  for (size_t count; (count = std::fread(buffer, 1, sizeof buffer, file)) > 0;)
    text.append(buffer, count);
  std::fclose(file);
  return text;
}

// What an application gives its preview object, with stages of this test's (as amd_resolved_document_test
// makes one).
struct Application {
  std::map<std::string, guint64> windows;
  std::vector<guint64> source_windows;
  gint64 render_window = 0;
  hm::preview::RouteOwner routes;
  std::map<std::string, hm::application::PreviewChannel> channels;
  hm::pipeline_internal::PreviewOverlayRuntimeState overlays;
  gchar** game = nullptr;
  bool rink_requested = false, rink_active = false;
  volatile sig_atomic_t interrupted = 0, scan_interrupted = 0;
  std::optional<guint> layers;
  std::map<long, std::map<int, guintptr>> stage_windows;
  std::map<long, std::vector<std::shared_ptr<HmApp>>> stage_contexts;
  long stage = 0;
  gboolean quit = FALSE;
  GMainLoop* loop = nullptr;
  std::unique_ptr<hm::pipeline::PlayerFrameScan> scan;
  std::atomic<bool> recreation{false}, seek_blocks{false};
  std::mutex access;

  std::unique_ptr<hm::application::Preview> MakePreview() {
    return hm::application::MakePreview({windows, source_windows,   render_window,  routes,      channels,    overlays,
                                         game,    rink_requested,   rink_active,    interrupted, layers,      {},
                                         {},      stage_windows,    stage_contexts, stage,       quit,        loop,
                                         scan,    scan_interrupted, recreation,     access,      seek_blocks, nullptr,
                                         nullptr, nullptr,          nullptr});
  }
};

// One stage of the application with one context, whose configurator has loaded the baseline and the test's
// game: the pipeline's document as the configurator writes it for the two cameras, the stitcher at ten
// bits with the right camera's offset, and the test's detector; and the configuration as the application's
// parser leaves it of the same document, for a making of sources.
struct Stage {
  Application application;
  std::unique_ptr<hm::application::Preview> preview;
  std::shared_ptr<HmApp> context;
  YAML::Node document;
  YAML::Node pipeline;

  Stage(const Files& files, uint64_t right_ns) {
    preview = application.MakePreview();
    context = std::make_shared<HmApp>("ahead", "", 0);
    if (const absl::Status loaded = context->load_config(); !loaded.ok()) {
      std::cout << "FAILED: the test's game does not load: " << loaded << std::endl;
      std::exit(2);
    }
    application.stage_contexts[0].push_back(context);
    document.reset(context->configurator().config());
    document["pipeline"] = YAML::Load(
        "source0: {enable: 1, type: 3, gpu-id: 0, uri-list: ['file://" + files.left_first.string() + "', 'file://" +
        files.left_second.string() + "']}\n" + "source1: {enable: 1, type: 3, gpu-id: 0, uri-list: ['file://" +
        files.right.string() + "']}\n" +
        "hmstitcher: {enable: 1, gpu-id: 0, properties: {high-bit-depth: 1}, left-frame-offset-ns: 0, "
        "right-frame-offset-ns: " +
        std::to_string(right_ns) + "}\n" +
        "primary-gie: {enable: 1, gpu-id: 0, batch-size: 2, workspace-size: 4096, config-file: detector.yaml}\n");
    pipeline.reset(document["pipeline"]);
    NvDsConfig& config = context->config;
    config.num_source_sub_bins = 2;
    const std::string lists[2] = {
        "file://" + files.left_first.string() + ";file://" + files.left_second.string(),
        "file://" + files.right.string()};
    for (int camera = 0; camera < 2; ++camera) {
      NvDsSourceConfig& source = config.multi_source_config[camera];
      source.type = NV_DS_SOURCE_URI_MULTIPLE;
      source.enable = TRUE;
      source.source_id = camera;
      source.uri_list = g_strdup(lists[camera].c_str());
      // The pair's rate, which the configurator gives both cameras of a pair of two rates.
      source.camera_fps_n = 25;
      source.camera_fps_d = 1;
    }
    config.hmsticher_config.enable = TRUE;
    config.hmsticher_config.plugin_properties.push_back({"high-bit-depth", "1"});
    config.hmsticher_config.right_frame_offset_ns = right_ns;
  }

  // Model preparation, as the application asks it; what it said on stderr goes to `said`, and what it
  // wrote to the standard output, where a record of the application's would be, to `out` where that is
  // asked.
  absl::Status Prepare(
      const fs::path& directory,
      std::string* said,
      std::function<bool()> cancelled = [] { return false; },
      std::string* out = nullptr) {
    hm::application::ModelPreparation preparation;
    preparation.announce = [](const char*) {};
    preparation.cancelled = std::move(cancelled);
    absl::Status prepared;
    const std::string written = OnTheStandardOutput(
        [&] { *said = Said([&] { prepared = hm::application::PrepareModels(pipeline, directory, preparation); }); });
    if (out)
      *out = written;
    return prepared;
  }
};

struct Pair {
  // The time the batch's frames carry, each camera's own frame time in its chapter, and the sequence.
  GstClockTime time, left_source, right_source;
  uint64_t sequence;
  unsigned left_width, right_width;
};

// One source in a pipeline with a sink that discards.
struct Graph {
  GstElement* pipeline = gst_pipeline_new(nullptr);
  GstElement* element = nullptr;
  GstElement* sink = gst_element_factory_make("fakesink", nullptr);
  GstBus* bus = gst_element_get_bus(pipeline);
  std::mutex mutex;
  std::vector<Pair> pairs;
  bool end_at_sink = false;

  explicit Graph(const VaStereoSourceSettings& settings) {
    auto made = VaStereoSourceElement::Create(settings);
    Expect(made.ok(), "the source: " + made.status().ToString());
    element = made.ok() ? *made : gst_bin_new(nullptr);
    g_object_set(sink, "sync", FALSE, "async", FALSE, "enable-last-sample", FALSE, nullptr);
    gst_bin_add_many(GST_BIN(pipeline), element, sink, nullptr);
    Expect(made.ok() && gst_element_link(element, sink), "the source feeds the sink");
    GstPad* pad = gst_element_get_static_pad(sink, "sink");
    gst_pad_add_probe(
        pad, GstPadProbeType(GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM), AtSink, this, nullptr);
    gst_object_unref(pad);
  }
  ~Graph() {
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(bus);
    gst_object_unref(pipeline);
  }

  static GstPadProbeReturn AtSink(GstPad*, GstPadProbeInfo* info, gpointer data) {
    auto& self = *static_cast<Graph*>(data);
    std::lock_guard lock(self.mutex);
    if (GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM) {
      if (GST_EVENT_TYPE(GST_PAD_PROBE_INFO_EVENT(info)) == GST_EVENT_EOS)
        self.end_at_sink = true;
      return GST_PAD_PROBE_OK;
    }
    GstBuffer* buffer = GST_PAD_PROBE_INFO_BUFFER(info);
    Pair pair{GST_CLOCK_TIME_NONE, GST_CLOCK_TIME_NONE, GST_CLOCK_TIME_NONE, 0, 0, 0};
    auto* meta = gst_buffer_get_nvds_batch_meta(buffer);
    GstMapInfo map = GST_MAP_INFO_INIT;
    if (meta && meta->num_frames_in_batch == 2 && gst_buffer_map(buffer, &map, GST_MAP_READ)) {
      const auto* surface = reinterpret_cast<const NvBufSurface*>(map.data);
      for (auto* node = meta->frame_meta_list; node; node = node->next) {
        const auto* frame = static_cast<const NvDsFrameMeta*>(node->data);
        const auto sequence = hm::decoded_frame_sequence(frame);
        if (!sequence || frame->source_id > 1 || frame->batch_id > 1)
          continue;
        const auto& image = surface->surfaceList[frame->batch_id];
        if (frame->source_id == 0) {
          pair.time = frame->buf_pts;
          pair.left_source = sequence->source_pts;
          pair.sequence = sequence->sequence;
          pair.left_width = image.width;
        } else {
          pair.right_source = sequence->source_pts;
          pair.right_width = image.width;
        }
      }
      gst_buffer_unmap(buffer, &map);
    }
    self.pairs.push_back(pair);
    return GST_PAD_PROBE_OK;
  }

  size_t Arrived() {
    std::lock_guard lock(mutex);
    return pairs.size();
  }
  std::vector<Pair> Pairs() {
    std::lock_guard lock(mutex);
    return pairs;
  }
  // Plays, and says how long the first pair took to reach the sink, in milliseconds; -1 where none came.
  long PlayToTheFirstPair() {
    const auto began = std::chrono::steady_clock::now();
    if (gst_element_set_state(pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE)
      return -1;
    const auto bound = began + 30s;
    while (Arrived() == 0) {
      if (std::chrono::steady_clock::now() > bound)
        return -1;
      std::this_thread::sleep_for(1ms);
    }
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
  }
  // Whether the stream ended at the sink and on the bus within half a minute, with no error before it.
  bool Ends() {
    GstMessage* message =
        gst_bus_timed_pop_filtered(bus, 30 * GST_SECOND, GstMessageType(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
    const bool ended = message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS;
    if (message && !ended) {
      GError* error = nullptr;
      gchar* debug = nullptr;
      gst_message_parse_error(message, &error, &debug);
      std::cout << "the graph failed: " << (error ? error->message : "") << " | " << (debug ? debug : "") << std::endl;
      g_clear_error(&error);
      g_free(debug);
    }
    if (message)
      gst_message_unref(message);
    std::lock_guard lock(mutex);
    return ended && end_at_sink;
  }
};

// The left camera's frame time in its chapter for the pair that begins at the camera's frame `frame`.
GstClockTime LeftSource(unsigned frame) {
  return (frame < kFirstChapter ? frame : frame - kFirstChapter) * kFrame;
}

// Whether `pairs` are every pair from the pair `start` to the recording's end, from time and sequence
// nought, with the right camera `right_frames` of its own frames ahead.
bool PlayedFrom(const std::vector<Pair>& pairs, unsigned start, unsigned right_frames) {
  // A pair takes two of the right camera's frames, which are 20 ms each.
  const unsigned count = kPairs - start - (right_frames + 1) / 2;
  bool in_order = pairs.size() == count;
  for (size_t pair = 0; pair < pairs.size() && in_order; ++pair) {
    const auto& got = pairs[pair];
    in_order = got.time == pair * kFrame && got.sequence == pair && got.left_source == LeftSource(start + pair) &&
        got.right_source == (start + pair) * kFrame + right_frames * (kFrame / 2) && got.left_width == 384 &&
        got.right_width == 256;
    if (!in_order)
      std::cout << "pair " << pair << " of " << pairs.size() << ": frame time " << got.time << ", sequence "
                << got.sequence << ", left source " << got.left_source << ", right source " << got.right_source
                << ", widths " << got.left_width << " and " << got.right_width << std::endl;
  }
  if (pairs.size() != count)
    std::cout << pairs.size() << " pairs, and " << count << " were expected" << std::endl;
  return in_order;
}

bool Same(const std::vector<Pair>& a, const std::vector<Pair>& b) {
  bool equal = a.size() == b.size() && !a.empty();
  for (size_t pair = 0; pair < a.size() && equal; ++pair)
    equal = a[pair].time == b[pair].time && a[pair].sequence == b[pair].sequence &&
        a[pair].left_source == b[pair].left_source && a[pair].right_source == b[pair].right_source &&
        a[pair].left_width == b[pair].left_width && a[pair].right_width == b[pair].right_width;
  return equal;
}

// What the sources' side makes its element from, for the stage's configuration, and where the application
// then tells that source to begin: the side itself makes a source, is told the start, and lets it go.
struct Made {
  VaStereoSourceSettings settings;
  GstClockTime start = 0;
  std::array<double, 2> offsets{};
};
std::optional<Made> AsTheSideMakesOne(Stage& stage, uint64_t right_ns, GstClockTime start) {
  NvDsSrcParentBin& bin = stage.context->pipeline.multi_src_bin;
  const bool made = create_multi_source_bin(2, stage.context->config.multi_source_config, &bin);
  Expect(made, "the sources' side makes its source");
  if (!made)
    return std::nullopt;
  GstElement* const element = hm::sources::Element(&bin);
  const auto* settings = element ? VaStereoSourceElement::Settings(element) : nullptr;
  Expect(settings != nullptr, "and its element says what it was made from");
  Expect(
      element && !VaStereoSourceElement::GivenReaderConfig(element),
      "a source that is made where no reader was begun is given none");
  Expect(
      configure_uri_playlist_initial_offsets(&bin, 0, right_ns, 0, start), "the application tells it where to begin");
  const auto told = amd::run::Positioned();
  Expect(told.has_value(), "and the source has its start");
  std::optional<Made> from;
  if (settings && told) {
    from = Made{*settings, told->start, told->frame_offsets};
    // The side's count of the pairs that have left the graph, and its clock for the wait for them, are a
    // launch's: this test's graphs have no sinks' side, and a source made here queues its end behind its
    // last pair.
    from->settings.pairs_out = nullptr;
    from->settings.wait_clock = nullptr;
  }
  release_uri_playlist_generation_state(&bin);
  return from;
}

// A copy of this program, run with a word for what it is to do and the environment this program was
// started with: what it wrote to stdout, how it ended and how long it took. It is ended where two minutes
// pass.
struct Copy {
  bool ended = false;
  int status = 0;
  std::string out;
  long lasted_ms = 0;
  // The value of the copy's line `NAME value`, or nothing.
  std::optional<std::string> Line(const std::string& name) const {
    std::istringstream lines(out);
    for (std::string line; std::getline(lines, line);)
      if (line.rfind(name + " ", 0) == 0)
        return line.substr(name.size() + 1);
    return std::nullopt;
  }
};
std::vector<std::string> started_with;
Copy RunCopy(const char* shipped, const std::string& word, const fs::path& root, long delay_ms) {
  Copy copy;
  int out[2] = {-1, -1};
  if (pipe(out) != 0)
    return copy;
  std::cout.flush();
  std::fflush(nullptr);
  const std::string delay = std::to_string(delay_ms);
  std::vector<char*> environment;
  for (std::string& entry : started_with)
    environment.push_back(entry.data());
  environment.push_back(nullptr);
  const auto began = std::chrono::steady_clock::now();
  const pid_t child = fork();
  if (child == 0) {
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    dup2(out[1], STDOUT_FILENO);
    close(out[0]);
    close(out[1]);
    const char* const arguments[] = {"reader-ahead-copy", shipped, word.c_str(), root.c_str(), delay.c_str(), nullptr};
    execve("/proc/self/exe", const_cast<char* const*>(arguments), environment.data());
    std::_Exit(127);
  }
  close(out[1]);
  if (child < 0) {
    close(out[0]);
    return copy;
  }
  const auto bound = began + 120s;
  fcntl(out[0], F_SETFL, fcntl(out[0], F_GETFL) | O_NONBLOCK);
  for (bool open = true; open;) {
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(bound - std::chrono::steady_clock::now());
    if (left.count() <= 0) {
      kill(child, SIGKILL);
      break;
    }
    pollfd reads{out[0], POLLIN, 0};
    if (poll(&reads, 1, static_cast<int>(left.count())) <= 0)
      continue;
    char buffer[4096];
    const ssize_t got = read(out[0], buffer, sizeof buffer);
    if (got > 0)
      copy.out.append(buffer, static_cast<size_t>(got));
    else if (got == 0 || errno != EAGAIN)
      open = false;
  }
  close(out[0]);
  copy.ended = waitpid(child, &copy.status, 0) == child;
  copy.lasted_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
  return copy;
}

// What a copy that ends says where its end runs what it registered before it began its reader, which is
// behind the end of the process's making: how many of its chapters are still open.
Files chapters_of_the_copy;
void SayTheChaptersOpenAtTheEnd() {
  char line[64];
  const int length = std::snprintf(line, sizeof line, "OPEN_AT_THE_END %d\n", OpenChapters(chapters_of_the_copy));
  const ssize_t written = write(STDOUT_FILENO, line, static_cast<size_t>(length));
  (void)written;
}

// A text on one line: its line ends written as `\n`.
std::string OnOneLine(const std::string& text) {
  std::string line;
  for (const char c : text)
    line += c == '\n' ? std::string("\\n") : std::string(1, c);
  return line;
}

// What a copy does for its word.
//   prepares        model preparation for a line whose start was not kept: no reader is begun.
//   prepares-ahead  model preparation for a line that plays: the reader is begun beside the detector.
//     Both say what the preparation said (SAID) and whether a reader stood in the slot behind it (LENT),
//     release what was prepared and end in order.
//   ends            begins the reader alone, as the step begins it, waits `delay_ms`, says whether the
//     reader stood in the slot by then (LENT) and ends as a process ends, with whatever stands; and says
//     how many chapters are open where its end runs what it registered before the reader was begun
//     (OPEN_AT_THE_END).
//   stops           begins the reader alone, waits `delay_ms`, says whether the reader stood in the slot by
//     then (STOOD), and stops it as a preparation that is cancelled behind the step does (EndLentReader);
//     says how long the stop took (STOPPED_IN), how many chapters are open behind it (OPEN) and whether the
//     slot holds a reader (HOLDS). Its standard error is its standard output from its first line on: the
//     program that runs it reads everything a library said in it.
//   given-ends      prepares for a line that plays, makes its first source as the sources' side makes it,
//     which gives the source the reader (MADE, GIVEN, NOTED, OPEN_WITH_THE_SOURCE), starts nothing, releases
//     what was prepared as a pass's end does (HOLDS_BEHIND_THE_PASS, NOTED_BEHIND_THE_PASS,
//     OPEN_BEHIND_THE_PASS) and ends as a process ends: a launch whose pipeline's making failed behind its
//     sources. OPEN_AT_THE_END as for `ends`.
//   given-released  the same, with the sources released between the making and the pass's end, as a stage's
//     cleanup releases them (HOLDS_BEHIND_THE_SOURCES, NOTED_BEHIND_THE_SOURCES, OPEN_BEHIND_THE_SOURCES).
int AsACopy(const std::string& word, const fs::path& root, long delay_ms) {
  const Files files = FilesUnder(root);
  const fs::path directory = root / "configuration";
  Stage stage(files, 0);
  if (word == "prepares" || word == "prepares-ahead") {
    ahead::KeepPlays(
        word == "prepares-ahead" ? std::optional<ahead::Plays>(ahead::Plays{kStartPair * kFrame}) : std::nullopt);
    std::string said;
    const absl::Status prepared = stage.Prepare(directory, &said);
    std::cout << "PREPARED " << (prepared.ok() ? "ok" : prepared.ToString()) << std::endl;
    std::cout << "SAID " << OnOneLine(said) << std::endl;
    amd::AwaitReaderAhead(30 * GST_SECOND);
    std::cout << "LENT " << (amd::LentReaderOfTheProcess().Holds() ? 1 : 0) << std::endl;
    // The threads that are left behind the making, whose reader stands with its cameras' streaming threads:
    // how many block what the making's thread blocked, and which block other signals than this first
    // thread does.
    const std::string first = ThreadOf("/proc/thread-self/status").blocked, making = TheMakingsMask();
    int inherited = 0;
    std::string others;
    const auto threads = Threads();
    for (const Thread& thread : threads) {
      inherited += thread.blocked == making;
      if (thread.blocked != first)
        others += " " + thread.name + "=" + thread.blocked;
    }
    std::cout << "INHERITED " << inherited << std::endl;
    std::cout << "THREADS " << threads.size() << " in all; the first blocks " << first << ", a making's " << making
              << "; those that block other signals than the first:" << (others.empty() ? " none" : others) << std::endl;
    hm::application::ReleasePreparedModels();
    std::cout << "OPEN " << OpenChapters(files) << std::endl;
    return prepared.ok() ? 0 : 1;
  }
  if (word == "ends") {
    ahead::KeepPlays(ahead::Plays{kStartPair * kFrame});
    chapters_of_the_copy = files;
    std::atexit(SayTheChaptersOpenAtTheEnd);
    const bool begun = ahead::Begin(stage.document, stage.pipeline, ahead::OpenCameras);
    // With the monotonic clock's time, for a reading of what the process registers for its end from here.
    std::cout << "BEGUN " << (begun ? 1 : 0) << " at " << g_get_monotonic_time() << std::endl;
    std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
    std::cout << "LENT " << (amd::LentReaderOfTheProcess().Holds() ? 1 : 0) << std::endl;
    std::cout.flush();
    // The process ends: its statics are destroyed, the process's making among them.
    std::exit(begun ? 0 : 3);
  }
  if (word == "given-ends" || word == "given-released") {
    ahead::KeepPlays(ahead::Plays{kStartPair * kFrame});
    chapters_of_the_copy = files;
    // Registered ahead of the preparation, which makes the process's object: it runs behind that object's end.
    std::atexit(SayTheChaptersOpenAtTheEnd);
    std::string said;
    const absl::Status prepared = stage.Prepare(directory, &said);
    std::cout << "PREPARED " << (prepared.ok() ? "ok" : prepared.ToString()) << std::endl;
    // The launch's first source, as the sources' side makes it: the making waits for the reader that was
    // begun and gives it to the element. The source is never started.
    NvDsSrcParentBin& bin = stage.context->pipeline.multi_src_bin;
    const bool made = create_multi_source_bin(2, stage.context->config.multi_source_config, &bin);
    GstElement* const element = made ? hm::sources::Element(&bin) : nullptr;
    auto& slot = amd::LentReaderOfTheProcess();
    auto& note = amd::GivenReaderOfTheProcess();
    std::cout << "MADE " << (made ? 1 : 0) << std::endl;
    std::cout << "GIVEN " << (element && VaStereoSourceElement::GivenReaderConfig(element) ? 1 : 0) << std::endl;
    std::cout << "NOTED " << (note.Noted() ? 1 : 0) << std::endl;
    std::cout << "OPEN_WITH_THE_SOURCE " << OpenChapters(files) << std::endl;
    if (word == "given-released") {
      // A stage's cleanup of a pipeline that was made and never played: the sources' release.
      release_uri_playlist_generation_state(&bin);
      std::cout << "HOLDS_BEHIND_THE_SOURCES " << (slot.Holds() ? 1 : 0) << std::endl;
      std::cout << "NOTED_BEHIND_THE_SOURCES " << (note.Noted() ? 1 : 0) << std::endl;
      std::cout << "OPEN_BEHIND_THE_SOURCES " << OpenChapters(files) << std::endl;
    }
    // The pass's end, however the pass ends: the release of what model preparation kept.
    hm::application::ReleasePreparedModels();
    std::cout << "HOLDS_BEHIND_THE_PASS " << (slot.Holds() ? 1 : 0) << std::endl;
    std::cout << "NOTED_BEHIND_THE_PASS " << (note.Noted() ? 1 : 0) << std::endl;
    std::cout << "OPEN_BEHIND_THE_PASS " << OpenChapters(files) << std::endl;
    std::cout.flush();
    // The process ends, as a launch ends whose pipeline's making failed: nothing destroys the pipeline, and
    // the process's statics are destroyed, the process's object among them.
    std::exit(prepared.ok() && made ? 0 : 3);
  }
  if (word == "stops") {
    dup2(STDOUT_FILENO, STDERR_FILENO);
    ahead::KeepPlays(ahead::Plays{kStartPair * kFrame});
    const bool begun = ahead::Begin(stage.document, stage.pipeline, ahead::OpenCameras);
    std::cout << "BEGUN " << (begun ? 1 : 0) << std::endl;
    std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
    auto& slot = amd::LentReaderOfTheProcess();
    const bool stood = slot.Holds();
    const auto from = std::chrono::steady_clock::now();
    amd::EndLentReader();
    const auto took =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - from).count();
    std::cout << "STOOD " << (stood ? 1 : 0) << std::endl;
    std::cout << "STOPPED_IN " << took << std::endl;
    std::cout << "OPEN " << OpenChapters(files) << std::endl;
    std::cout << "HOLDS " << (slot.Holds() ? 1 : 0) << std::endl;
    return begun ? 0 : 3;
  }
  return 2;
}

// The rows with one detector: the test's small model, or the model the run names. `exact` is whether what
// a preparation says is held to the cache's one line: a model whose compile says more of its own is held
// to naming one key.
void TheReaderBesideTheCompile(
    const char* told,
    const fs::path& root,
    const fs::path& directory,
    const Files& files,
    bool exact) {
  const std::string say = std::string(told) + ": ";
  auto& slot = amd::LentReaderOfTheProcess();
  const GstClockTime start = kStartPair * kFrame;
  // Forty milliseconds: two frames of the right camera's fifty a second.
  for (const uint64_t right_ns : {uint64_t{0}, uint64_t{40 * GST_MSECOND}}) {
    const unsigned right_frames = right_ns ? 2 : 0;
    const std::string with = say + (right_ns ? "with the right camera's offset: " : "");
    // What the sources' side makes its element from, before any reader is begun; and what a source made
    // from that delivers with no reader given: the control.
    ahead::KeepPlays(std::nullopt);
    std::optional<Made> from;
    {
      Stage stage(files, right_ns);
      from = AsTheSideMakesOne(stage, right_ns, start);
    }
    Expect(from.has_value(), with + "the sources' side says what its source is made from");
    if (!from)
      return;
    Expect(
        from->start == start && from->offsets == (std::array<double, 2>{0, double(right_frames)}),
        with + "the source is told the launch's start and the cameras' offsets in frames");
    std::vector<Pair> control;
    long control_ms = -1;
    {
      Graph graph(from->settings);
      Expect(
          VaStereoSourceElement::Position(graph.element, from->start, from->offsets).ok(),
          with + "the control's start");
      control_ms = graph.PlayToTheFirstPair();
      Expect(
          control_ms >= 0 && graph.Ends(), with + "a source that opens its own cameras plays to the recording's end");
      control = graph.Pairs();
      Expect(PlayedFrom(control, kStartPair, right_frames), with + "every pair from its start");
      Expect(
          !VaStereoSourceElement::UsedGivenReader(graph.element), with + "a source that was given no reader used none");
    }
    Expect(OpenChapters(files) == 0, with + "no chapter is open before a reader is begun");

    // A line that plays: the reader is begun beside the detector's preparation.
    ahead::KeepPlays(ahead::Plays{start});
    Stage stage(files, right_ns);
    std::string said, out;
    const auto began = std::chrono::steady_clock::now();
    const absl::Status prepared = stage.Prepare(directory, &said, [] { return false; }, &out);
    const long prepared_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
    Expect(
        prepared.ok(),
        with + "the launch's models are prepared with a reader begun beside them: " + prepared.ToString());
    const auto named = CacheKeys(said);
    Expect(named.size() == 1, with + "the preparation names one compiled program: " + said);
    if (exact)
      Expect(
          named.size() == 1 && OnlyTheCachesLine(said, named.front().hit),
          with + "and says the model cache's one line and nothing else: " + said);
    // A record of the application's is a line of its standard output: the step writes none.
    Expect(out.empty(), with + "and nothing on its standard output, where a record would be: " + out);
    Expect(amd::ReaderAheadOfTheProcess().Standing() || slot.Holds(), with + "a reader was begun");
    // The launch's first source, made from what the side makes its element from, is given what the slot
    // holds as the side gives it: the giving waits for the making.
    {
      Graph graph(from->settings);
      Expect(amd::GiveLentReaderTo(graph.element), with + "the first source is given the reader that was begun ahead");
      Expect(
          !amd::ReaderAheadOfTheProcess().Standing() && !slot.Holds(),
          with + "nothing stands behind the giving: the making was waited for, and the slot is empty");
      Expect(amd::GivenReaderOfTheProcess().Noted(), with + "the giving is noted: the process's note names the source");
      Expect(
          VaStereoSourceElement::GivenReaderPlace(graph.element) == std::optional<GstClockTime>(start),
          with + "the reader stands at the launch's start");
      Expect(OpenChapters(files) > 0, with + "and has its chapters open");
      Expect(
          VaStereoSourceElement::Position(graph.element, from->start, from->offsets).ok(),
          with + "the source is told where it begins");
      const long first_ms = graph.PlayToTheFirstPair();
      Expect(first_ms >= 0 && graph.Ends(), with + "and plays to the recording's end");
      Expect(
          VaStereoSourceElement::UsedGivenReader(graph.element) &&
              VaStereoSourceElement::UsedGivenReaderWhereItStood(graph.element),
          with + "from the reader it was given, where that stood: it opened no camera and placed none");
      Expect(
          !amd::GivenReaderOfTheProcess().Noted() && !amd::GivenReaderOfTheProcess().TakeBack(),
          with + "its thread said the giver's word where it took the reader: the note is dropped, and nothing comes back");
      Expect(
          VaStereoSourceElement::FirstPairTime(graph.element) == std::optional<GstClockTime>(start),
          with + "its first pair's time is the launch's start");
      const auto pairs = graph.Pairs();
      Expect(
          PlayedFrom(pairs, kStartPair, right_frames),
          with + "every pair from its start, from time and sequence nought");
      Expect(Same(pairs, control), with + "the pairs of a source that opened and placed its own, value for value");
      std::cout << "TIMES " << with << "the preparation " << prepared_ms << " ms; the first pair " << first_ms
                << " ms behind the start of a source that was given the reader, and " << control_ms
                << " ms behind the start of one that made its own" << std::endl;
    }
    hm::application::ReleasePreparedModels();
    Expect(OpenChapters(files) == 0, with + "no chapter is open behind the source and the release");
  }

  // The compiled detector's key. A preparation of a line whose start was not kept begins no reader, and
  // names the program the preparation with a reader named.
  std::string key;
  {
    ahead::KeepPlays(std::nullopt);
    Stage stage(files, 0);
    std::string said;
    Expect(stage.Prepare(directory, &said).ok(), say + "a preparation with no start kept");
    const auto named = CacheKeys(said);
    Expect(named.size() == 1 && named.front().hit, say + "finds the compiled program in the cache: " + said);
    if (exact)
      Expect(named.size() == 1 && OnlyTheCachesLine(said, true), say + "and says the cache's one line: " + said);
    if (named.size() == 1)
      key = named.front().key;
    Expect(
        !amd::ReaderAheadOfTheProcess().Standing() && !slot.Holds() && OpenChapters(files) == 0,
        say + "and begins no reader");
    hm::application::ReleasePreparedModels();
  }
  const auto entries = Entries(root);
  Expect(
      std::count(entries.begin(), entries.end(), key) == 1,
      say + "the program it names is an entry of the model cache: " + key);

  // A reader no source took: the release of what was prepared ends it.
  {
    ahead::KeepPlays(ahead::Plays{start});
    Stage stage(files, 0);
    std::string said;
    Expect(stage.Prepare(directory, &said).ok(), say + "a preparation whose reader no source takes");
    const auto named = CacheKeys(said);
    Expect(
        named.size() == 1 && named.front().hit && named.front().key == key,
        say + "names the same program with a reader begun: " + said);
    Expect(amd::AwaitReaderAhead(30 * GST_SECOND) && slot.Holds(), say + "its reader stands in the slot");
    Expect(OpenChapters(files) > 0, say + "with its chapters open");
    hm::application::ReleasePreparedModels();
    Expect(
        !slot.Holds() && !amd::ReaderAheadOfTheProcess().Standing() && OpenChapters(files) == 0,
        say + "the release of what was prepared ends it: no chapter is open");
  }

  // A stop while the detector is prepared, the cameras being opened beside it: nothing is kept.
  {
    ahead::KeepPlays(ahead::Plays{start});
    Stage stage(files, 0);
    std::string said;
    const absl::Status stopped = stage.Prepare(directory, &said, [] { return true; });
    Expect(
        absl::IsCancelled(stopped), say + "a launch told to stop while its models are prepared: " + stopped.ToString());
    Expect(
        !slot.Holds() && !amd::ReaderAheadOfTheProcess().Standing() && OpenChapters(files) == 0,
        say + "keeps no reader: its making was stopped and waited for, and no chapter is open");
    Expect(
        stage.pipeline["primary-gie"]["config-file"].Scalar() == "detector.yaml",
        say + "and no detector: its section is as it was");
    hm::application::ReleasePreparedModels();
  }
  ahead::KeepPlays(std::nullopt);
}

// The compiled detector's key in other processes, against the cache this process filled: a copy that
// begins no reader, and copies that begin one, each names the one program the cache holds.
void TheKeyInOtherProcesses(const char* shipped, const fs::path& root) {
  const auto before = Entries(root);
  Expect(before.size() == 1, "the model cache holds one compiled program: " + std::to_string(before.size()));
  const std::string key = before.empty() ? std::string() : before.front();
  const auto asked = [&](const std::string& word, bool lent) {
    const Copy copy = RunCopy(shipped, word, root, 0);
    Expect(
        copy.ended && WIFEXITED(copy.status) && WEXITSTATUS(copy.status) == 0,
        "a copy that " + word + " ends by 0: status " + std::to_string(copy.status) + "\n" + copy.out);
    Expect(
        copy.Line("SAID") == std::optional<std::string>("MIGraphX cache hit: " + key + "\\n"),
        "a copy that " + word +
            " is told of the one compiled program, and says nothing else: " + copy.Line("SAID").value_or("(nothing)"));
    Expect(
        copy.Line("LENT") == std::optional<std::string>(lent ? "1" : "0"),
        std::string("and its reader ") + (lent ? "stood in its slot" : "was never begun"));
    // The making's thread takes no signal, and nothing that is left behind it has its mask: the cameras'
    // streaming threads, which the making asked for, take the signals the process's threads take.
    Expect(
        copy.Line("INHERITED") == std::optional<std::string>("0"),
        "no thread that is left behind the making blocks what the making's thread blocked: " +
            copy.Line("THREADS").value_or("(nothing)"));
    std::cout << "THREADS of a copy that " << word << ": " << copy.Line("THREADS").value_or("(nothing)") << std::endl;
    Expect(copy.Line("OPEN") == std::optional<std::string>("0"), "and no chapter is open behind its release");
  };
  asked("prepares", false);
  for (int again = 0; again < 3; ++again)
    asked("prepares-ahead", true);
  const auto after = Entries(root);
  Expect(after == before, "the model cache holds that one program behind them: " + std::to_string(after.size()));
}

// A stop that comes while the making opens its cameras or places them, as a preparation that is cancelled
// behind the step makes it: copies begin the reader and stop it after each of these times. The opening is
// not cut (ReaderAhead.h), so no read of a chapter's header is: FFmpeg, which says of a read that was cut
// that the file has no header, says nothing in any of them. The making is waited for, nothing stands in the
// slot and no chapter is open behind the stop.
void AStopSaysNothing(const char* shipped, const fs::path& root) {
  int at_work = 0, stood = 0;
  for (const long delay : {0L, 0L, 1L, 2L, 3L, 5L, 8L, 12L, 16L, 20L, 25L, 30L, 40L, 60L, 100L, 300L}) {
    const Copy copy = RunCopy(shipped, "stops", root, delay);
    const bool lent = copy.Line("STOOD") == std::optional<std::string>("1");
    const std::string how = lent ? ", its reader in the slot" : ", its reader being made";
    const std::string when = std::to_string(delay) + " ms after it began";
    Expect(
        copy.ended && WIFEXITED(copy.status) && WEXITSTATUS(copy.status) == 0 &&
            copy.Line("BEGUN") == std::optional<std::string>("1"),
        "a copy that stops its making " + when + " ends by 0: status " + std::to_string(copy.status) + how + "\n" +
            copy.out);
    // What the copy said that is no line of its own, its standard error among it.
    std::string others, of_a_header;
    std::istringstream lines(copy.out);
    for (std::string line; std::getline(lines, line);) {
      bool own = false;
      for (const char* name : {"BEGUN ", "STOOD ", "STOPPED_IN ", "OPEN ", "HOLDS "})
        own = own || line.rfind(name, 0) == 0;
      if (own)
        continue;
      others += line + "\n";
      if (line.find("moov") != std::string::npos || line.rfind("[mov", 0) == 0 ||
          line.find("atom") != std::string::npos)
        of_a_header += line + "\n";
    }
    Expect(
        of_a_header.empty(),
        "a making that is stopped " + when + " says nothing of a header" + how + ":\n" + of_a_header);
    Expect(
        copy.Line("OPEN") == std::optional<std::string>("0") && copy.Line("HOLDS") == std::optional<std::string>("0"),
        "and behind the stop no chapter is open and nothing stands in the slot: " +
            copy.Line("OPEN").value_or("(nothing)") + ", " + copy.Line("HOLDS").value_or("(nothing)") + how);
    (lent ? stood : at_work) += 1;
    std::cout << "STOPS " << delay << " ms: " << (lent ? "the reader stood in the slot" : "the reader was being made")
              << ", the stop took " << copy.Line("STOPPED_IN").value_or("?") << " ms, status " << copy.status
              << "; lines that are not the copy's own: " << (others.empty() ? "none" : "\n" + others) << std::endl;
  }
  Expect(at_work > 0, "a copy stopped its making while the reader was being made: " + std::to_string(at_work));
  Expect(stood > 0, "and a copy stopped with its reader in the slot: " + std::to_string(stood));
}

// A reader that was given to a source which never starts (LentReader.h, GivenNote). The source's thread
// never takes it, so an owner that runs takes it back: the process's end, where nothing released the
// sources, as in a launch whose pipeline's making failed behind them; the sources' release, where a
// stage's cleanup destroys a pipeline that never played, and then the pass's release ends it.
void AGivenReaderNeverTaken(const char* shipped, const fs::path& root) {
  const auto number = [](const Copy& copy, const char* name) {
    const auto line = copy.Line(name);
    return line ? std::atoi(line->c_str()) : -1;
  };
  const Copy failed = RunCopy(shipped, "given-ends", root, 0);
  Expect(
      failed.ended && WIFEXITED(failed.status) && WEXITSTATUS(failed.status) == 0 &&
          failed.Line("PREPARED") == std::optional<std::string>("ok") && number(failed, "MADE") == 1,
      "a copy that prepares, makes its first source and ends with the source never started ends by 0: status " +
          std::to_string(failed.status) + "\n" + failed.out);
  Expect(
      number(failed, "GIVEN") == 1 && number(failed, "NOTED") == 1 && number(failed, "OPEN_WITH_THE_SOURCE") > 0,
      "its source was given the reader that was begun ahead, the giving was noted, and the reader's chapters are open");
  Expect(
      number(failed, "HOLDS_BEHIND_THE_PASS") == 0 && number(failed, "NOTED_BEHIND_THE_PASS") == 1 &&
          number(failed, "OPEN_BEHIND_THE_PASS") > 0,
      "the pass's release takes nothing back from a source that may still play: the reader stands with its source");
  Expect(
      number(failed, "OPEN_AT_THE_END") == 0,
      "and no chapter is open where its end runs what it registered first: the process's end took the reader back "
      "and ended it: " +
          failed.Line("OPEN_AT_THE_END").value_or("(nothing)"));
  const Copy released = RunCopy(shipped, "given-released", root, 0);
  Expect(
      released.ended && WIFEXITED(released.status) && WEXITSTATUS(released.status) == 0 &&
          released.Line("PREPARED") == std::optional<std::string>("ok") && number(released, "MADE") == 1 &&
          number(released, "GIVEN") == 1 && number(released, "NOTED") == 1,
      "a copy that releases the sources it never started ends by 0, its source given the reader: status " +
          std::to_string(released.status) + "\n" + released.out);
  Expect(
      number(released, "HOLDS_BEHIND_THE_SOURCES") == 1 && number(released, "NOTED_BEHIND_THE_SOURCES") == 0 &&
          number(released, "OPEN_BEHIND_THE_SOURCES") > 0,
      "the release of sources that never started takes the reader back into the slot, whole, and the note goes");
  Expect(
      number(released, "HOLDS_BEHIND_THE_PASS") == 0 && number(released, "OPEN_BEHIND_THE_PASS") == 0,
      "the pass's release ends it there: no chapter is open");
  Expect(number(released, "OPEN_AT_THE_END") == 0, "and none where the copy's end runs what it registered first");
  std::cout << "GIVEN the copy that ends: " << failed.lasted_ms << " ms in all; the copy that releases: "
            << released.lasted_ms << " ms" << std::endl;
}

// The launch's own makers behind a detector that is refused. The launcher's own reading refuses an inference
// file that names no model, at the detector's maker, which is behind the step that begins the reader: with a
// line's start kept the launch's own opener has begun a reader on the device by then. The preparation ends
// with the error and the words it has with no reader begun, and what was begun ended with it.
void ARefusedDetectorBehindTheReader(const fs::path& root, const Files& files) {
  const fs::path refused = root / "configuration-the-detector-refuses";
  fs::create_directories(refused);
  std::ofstream(refused / "detector.yaml") << "property:\n  gie-unique-id: 1\n";
  auto& slot = amd::LentReaderOfTheProcess();
  absl::Status without, with;
  std::string said_without, said_with, out_with;
  {
    ahead::KeepPlays(std::nullopt);
    Stage stage(files, 0);
    without = stage.Prepare(refused, &said_without);
    hm::application::ReleasePreparedModels();
  }
  Expect(!without.ok(), "the launch's own detector refuses an inference file that names no model: " + without.ToString());
  {
    ahead::KeepPlays(ahead::Plays{kStartPair * kFrame});
    Stage stage(files, 0);
    with = stage.Prepare(refused, &said_with, [] { return false; }, &out_with);
    Expect(
        !with.ok() && with == without,
        "with a line's start kept the launch's own preparation ends at its detector, as before: " + with.ToString());
    Expect(
        said_with == said_without && out_with.empty(),
        "and says what it says with no reader begun, and nothing on its standard output: " + said_with + out_with);
    Expect(
        !amd::ReaderAheadOfTheProcess().Standing() && !slot.Holds() && !amd::GivenReaderOfTheProcess().Noted() &&
            OpenChapters(files) == 0,
        "nothing of a reader stands behind it, and no chapter is open");
    hm::application::ReleasePreparedModels();
  }
  ahead::KeepPlays(std::nullopt);
}

// A process that ends with the thread in its opening: copies begin the reader and end, as a process ends,
// after each of these times. The first end while the cameras are being opened or placed, the last with the
// reader standing in the slot, which the process's object ends.
void TheProcessEnds(const char* shipped, const fs::path& root, int times) {
  int at_work = 0, stood = 0;
  const long delays[] = {0,  0,  2,   5,   10,  15,  20,  25,  30,  35,  40,   50,
                         60, 80, 100, 120, 150, 200, 250, 300, 400, 600, 1000, 2000};
  for (int time = 0; time < times; ++time) {
    for (const long delay : delays) {
      const Copy copy = RunCopy(shipped, "ends", root, delay);
      const bool lent = copy.Line("LENT") == std::optional<std::string>("1");
      const std::string how = lent ? ", its reader in the slot" : ", its reader being made";
      Expect(
          copy.ended && WIFEXITED(copy.status) && WEXITSTATUS(copy.status) == 0 &&
              copy.Line("BEGUN").value_or("").rfind("1 ", 0) == 0,
          "a copy that begins its reader and ends " + std::to_string(delay) + " ms later ends by 0: status " +
              std::to_string(copy.status) + how + "\n" + copy.out);
      Expect(
          copy.Line("OPEN_AT_THE_END") == std::optional<std::string>("0"),
          "and no chapter is open behind the end of its making: " + copy.Line("OPEN_AT_THE_END").value_or("(nothing)") +
              how);
      (lent ? stood : at_work) += 1;
      std::cout << "ENDS " << delay << " ms: " << (lent ? "the reader stood in the slot" : "the reader was being made")
                << ", status " << copy.status << ", " << copy.lasted_ms << " ms in all" << std::endl;
    }
  }
  Expect(at_work > 0, "a copy ended while its reader was being made: " + std::to_string(at_work));
  Expect(stood > 0, "and a copy ended with its reader in the slot: " + std::to_string(stood));
}
} // namespace

int main(int argc, char** argv) {
  for (char** entry = environ; entry && *entry; ++entry)
    started_with.emplace_back(*entry);
  gst_init(&argc, &argv);
  if (argc != 2 && argc != 5) {
    std::cout << "usage: " << argv[0] << " config_infer_yolov8_hockey_fp16.yaml" << std::endl;
    return 2;
  }
  if (argc == 5) {
    // A copy: the environment and the files are its parent's.
    OwnEnvironment(argv[3]);
    return AsACopy(argv[2], argv[3], std::atol(argv[4]));
  }
  const char* const scratch = g_getenv("TEST_TMPDIR");
  const fs::path root = fs::weakly_canonical(
      fs::path(scratch && *scratch ? scratch : g_get_tmp_dir()) / ("reader-ahead-graph-" + std::to_string(getpid())));
  fs::remove_all(root);
  for (const char* made : {"games/ahead/_hockeymon", "home", "tmp", "miopen", "configuration"})
    fs::create_directories(root / made);
  OwnEnvironment(root);
  g_log_set_default_handler(
      [](const gchar* domain, GLogLevelFlags level, const gchar* message, gpointer) {
        if (level & (G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_WARNING | G_LOG_LEVEL_ERROR)) {
          ++complaints;
          std::cout << "COMPLAINT: " << (domain ? domain : "") << ": " << message << std::endl;
        }
      },
      nullptr);
  const Files files = FilesUnder(root);
  try {
    hm::gpu::test::WriteMain10Camera(files.left_first, 384, 192, 25, kFirstChapter, 96);
    hm::gpu::test::WriteMain10Camera(files.left_second, 384, 192, 25, kPairs - kFirstChapter, 80);
    hm::gpu::test::WriteMain10Camera(files.right, 256, 128, 50, 2 * kPairs, 120);
  } catch (const std::exception& problem) {
    std::cout << "FAILED: the cameras' chapters are not written: " << problem.what() << std::endl;
    return 1;
  }
  // The files a launch's configuration directory holds: the inference file and its model.
  const fs::path directory = root / "configuration";
  bins_test::WriteDetectorFiles(directory, argv[1]);
  const auto live = hm_dsbase_live_surfaces();

  Expect(Entries(root).empty(), "the run's model cache holds nothing before a preparation");
  TheReaderBesideTheCompile("the test's model", root, directory, files, /*exact=*/true);
  TheKeyInOtherProcesses(argv[1], root);
  AStopSaysNothing(argv[1], root);
  AGivenReaderNeverTaken(argv[1], root);
  ARefusedDetectorBehindTheReader(root, files);
  // The ends, once; or as many times over as the run asks for (HSTREAM_AMD_TEST_ENDS).
  const char* const ends = g_getenv("HSTREAM_AMD_TEST_ENDS");
  TheProcessEnds(argv[1], root, ends && std::atoi(ends) > 0 ? std::atoi(ends) : 1);
  // With a detector of the account's own where the run names its model: the cameras stand beside that
  // model's compile, in a configuration directory and under a cache's entry of their own.
  if (const char* onnx = g_getenv("HSTREAM_AMD_TEST_ONNX"); onnx && *onnx) {
    const fs::path real = root / "configuration-of-a-model";
    fs::create_directories(real);
    YAML::Node settings = YAML::LoadFile(argv[1]);
    settings.remove("pretrained-assets");
    settings["property"].remove("labelfile-path");
    settings["property"]["onnx-file"] = std::string(onnx);
    std::ofstream(real / "detector.yaml") << settings << "\n";
    TheReaderBesideTheCompile("the run's model", root, real, files, /*exact=*/false);
    Expect(Entries(root).size() == 2, "the model cache holds the two models' programs");
  }
  Expect(hm_dsbase_live_surfaces() == live, "every surface of these graphs is back");
  Expect(OpenChapters(files) == 0, "and no chapter is left open");
  Expect(complaints == 0, "GLib and GStreamer complained of nothing: " + std::to_string(complaints));
  hm::application::ReleasePreparedModels();
  // The run's directory goes, unless the run keeps it for a copy that is run by hand (HSTREAM_AMD_TEST_KEEP).
  if (const char* keep = g_getenv("HSTREAM_AMD_TEST_KEEP"); keep && *keep) {
    std::cout << "KEPT " << root.string() << std::endl;
  } else {
    std::error_code ignored;
    fs::remove_all(root, ignored);
  }
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
