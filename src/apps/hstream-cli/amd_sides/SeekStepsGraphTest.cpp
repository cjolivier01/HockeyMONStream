// The replacement of the sources at a seek (SeekSteps.h), on the device: the stereo source element
// (program/VaStereoSourceElement.h) plays synthetic chapters into a sink that discards, and is replaced
// through the nine steps while its graph plays.
//
// The test stands where the application's seek stands. It calls the steps in the application's order,
// pauses its pipeline between the flush and the stop, empties its bus after the removal, gives the new
// element its place before the element starts, and plays the pipeline again. Its sources' side makes an
// element as the real side makes one, keeps it by a reference of its own, and lets that go when the steps
// ask. As the real side, it lends the reader the old element's thread left to the element it makes next
// (LentReader.h, unit 29d). The source counts its pairs out at the sink, as a run's does.
//
// What it holds of the order a seek keeps (docs/gpu-backend-element-contracts.md, "Seek"), for what ends
// at the mux:
// - the start of the flush reaches what the sources feed while the old source still stands, before
//   anything of it is released;
// - no pair reaches the sink between the two events of the flush;
// - the end of the flush, with the running time started again and the word that the play tracker's camera
//   stays, reaches what the sources feed under the flush's number, before the first new pair and before
//   the new stream's segment;
// - the first new pair is the first pair at or after the place asked for: its time is zero, and the
//   cameras' sequences and the mux's count start at zero again;
// - both converters' pools of the old source are gone before the new source is made: no surface is alive;
// - the old source's reader is not gone (unit 29d): its thread leaves it where it was stopped while it
//   played, the side carries it to the new element, and the new element places it and plays from it. The
//   cameras stay open across the seek, and one reader serves a run of seeks. A reader that is not the new
//   source's (other settings) is ended by the new element, which makes its own; so is one that cannot be
//   placed, as where the seek is past the recording's end.
// And of the seeks themselves: forward, backward into the first chapter and across its end, with a pair
// held at the sink and the graph full behind it, straight after the start while the first reader is being
// made, one after another, to the last pair, behind which the stream ends, to the recording's end and
// behind its last pair, where the new element has nothing to play and says so, and past the end, which is
// the new element's error too; that a sought source plays on to the recording's end and ends the stream
// there; that a new source which is held before it starts, as the sources' side holds it until the
// application has published the replacement, stands in its hold with its reader at its place where the
// steps return, hands no pair on until it is let go, and then begins with the first pair at or after the
// place;
// that the last step's wait fails the step at its bound, and ends at once, as no failure of the step,
// where the reader fails, which the element says on the bus before the pipeline plays again, and where the
// source's waits are ended; that a new source which is finished while it is held, before its first pair,
// hands that pair on and ends the stream behind it; that the pipeline's bus is told that the start can be
// asked for; and that every surface is back and no chapter open when the graphs are gone.
// docs/gpu-backend-one-application-plan.md, units 29 and 29d.
#include <gst/gst.h>
#include <gstnvdsmeta.h>
#include <nvbufsurface.h>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "hstream/src/apps/apps-common/deepstream_sources.h"
#include "hstream/src/apps/apps-common/deepstream_streammux.h"
#include "hstream/src/libs/common/DecodedFrameSequenceMeta.h"
#include "hstream/src/libs/dsbase/PoolCounters.h"
#include "hstream/src/libs/gpu/vaapi/VaCameraTestFile.h"
#include "hstream/src/libs/gpu/vaapi/VaImportTestModes.h"
#include "hstream/src/libs/media/TestMp4.h"
#include "hstream/src/libs/program/AmdGraphPlugins.h"
#include "hstream/src/libs/program/VaStereoSourceElement.h"
#include "src/apps/hstream-cli/amd_sides/LentReader.h"
#include "src/apps/hstream-cli/amd_sides/RunSeek.h"
#include "src/apps/hstream-cli/amd_sides/SeekSteps.h"

namespace {
using hm::application::amd::EndLentReader;
using hm::application::amd::GiveLentReaderTo;
using hm::application::amd::LendReaderOf;
using hm::application::amd::LentReaderOfTheProcess;
using hm::application::amd::RunSeek;
using hm::application::amd::SeekOwner;
using hm::application::amd::SeekSteps;
using hm::program::VaStereoSourceElement;
using hm::program::VaStereoSourceSettings;
using hm::sources::SeekRecord;
using namespace std::chrono_literals;

// One pair's time on the pair clock: the left camera's 25 frames a second.
constexpr GstClockTime kFrame = 40 * GST_MSECOND;
// The left camera: two chapters of 3 and 21 frames. The right: one of 48 at twice the rate, and smaller.
constexpr unsigned kFirstChapter = 3, kPairs = 24;

long checks = 0;
int failures = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cout << "FAILED: " << what << std::endl;
  }
}

struct Files {
  std::filesystem::path left_first, left_second, right;
};

VaStereoSourceSettings Settings(const Files& files) {
  VaStereoSourceSettings settings{};
  settings.cameras[0] = {{files.left_first, files.left_second}, {}, hm::gpu::VaVideoCodec::kHevc, 384, 192, 25, 1};
  settings.cameras[1] = {{files.right}, {}, hm::gpu::VaVideoCodec::kHevc, 256, 128, 50, 1};
  settings.gpu_id = 0;
  settings.decoded_format = GST_VIDEO_FORMAT_P010_10LE;
  settings.queued_pairs = 2;
  settings.reader_pool_frames = 8;
  settings.operation_timeout = 5 * GST_SECOND;
  settings.cancellation_poll = GST_MSECOND;
  return settings;
}

// The left camera's frame time in its chapter for the pair that begins at the camera's frame `frame`.
GstClockTime LeftSource(unsigned frame) {
  return (frame < kFirstChapter ? frame : frame - kFirstChapter) * kFrame;
}

// How many descriptors of this process are open on a chapter.
int OpenChapters(const Files& files) {
  int open = 0;
  std::error_code ignored;
  for (const auto& entry : std::filesystem::directory_iterator("/proc/self/fd", ignored)) {
    std::error_code gone;
    const auto target = std::filesystem::read_symlink(entry.path(), gone);
    if (!gone && (target == files.left_first || target == files.left_second || target == files.right))
      ++open;
  }
  return open;
}

// One thing that reached the sink.
struct Arrival {
  enum Kind { kPair, kFlushStart, kFlushStop, kSegment, kEnd } kind;
  // A pair: the time its frames carry, each camera's own frame time in its chapter, the left camera's
  // sequence, and the mux's count of the left camera's frames.
  GstClockTime time = GST_CLOCK_TIME_NONE, left_source = GST_CLOCK_TIME_NONE, right_source = GST_CLOCK_TIME_NONE;
  uint64_t sequence = 0;
  gint frame_num = -1;
  // An event of a flush: the number it carries, what its end says, how many surfaces were alive when it
  // came, and whether the source that stood then was still started.
  guint32 number = GST_SEQNUM_INVALID;
  bool reset = false, preserve = false;
  unsigned long live = 0;
  bool source_stood = false;
};

// What a seek's steps came to.
struct Sought {
  // The step that failed, or nothing.
  std::string failed;
  // How long the pause and the stop of the old source took, in milliseconds.
  long stop_ms = 0;
  guint32 number = GST_SEQNUM_INVALID;
};

// The graph and the application's part in it: one source before a sink that discards.
struct Graph {
  const Files& files;
  VaStereoSourceSettings settings;
  const unsigned long initial = hm_dsbase_live_surfaces();
  GstElement* pipeline = gst_pipeline_new(nullptr);
  GstElement* sink = gst_element_factory_make("fakesink", nullptr);
  GstBus* bus = gst_element_get_bus(pipeline);
  std::unique_ptr<NvDsSrcParentBin> sources = std::make_unique<NvDsSrcParentBin>();
  // The side's own reference of the element that stands.
  GstElement* kept = nullptr;
  SeekOwner owner;
  RunSeek outputs;
  std::unique_ptr<SeekSteps> steps;

  std::mutex mutex;
  std::condition_variable changed;
  std::vector<Arrival> arrived;
  bool hold = false;
  // How long the sink takes over a pair, so that a recording of a second is not over before a seek.
  std::chrono::milliseconds pace{15};
  // The pairs that reached the sink since the source that stands was made: what its end waits for.
  std::atomic<uint64_t> out{0};
  // What a making found before it made anything: the surfaces alive, the chapters open, and whether a
  // reader stood lent; and whether the element it made took that reader.
  unsigned long live_at_make = 0;
  int chapters_at_make = -1;
  bool lent_at_make = false, given_at_make = false;
  // How long a seek's last step waits for a new source that is held back to stand in its hold.
  GstClockTime ready_bound = 30 * GST_SECOND;
  // The new source's element once a seek has made it, how many sources were made, and whether the last
  // step's wait has begun: for a thread that ends the source's waits while another makes the seek. A new
  // element is told by the count: it can stand where the one before it stood.
  std::atomic<GstElement*> made{nullptr};
  std::atomic<int> makings{0};
  std::atomic<bool> waiting{false};
  // What the bus said since the last seek emptied it: the stream's end, that the start of the element
  // that stands can be asked for, and the first error.
  struct Said {
    bool ended = false, ready = false;
    std::string error;
  };
  Said said;

  explicit Graph(const Files& chapters) : files(chapters), settings(Settings(chapters)) {
    settings.pairs_out = [this] { return out.load(); };
    owner.make = [this](guint, NvDsSourceConfig*, NvDsSrcParentBin* bin) -> gboolean {
      live_at_make = hm_dsbase_live_surfaces();
      chapters_at_make = OpenChapters(files);
      lent_at_make = LentReaderOfTheProcess().Holds();
      out.store(0);
      const auto made = VaStereoSourceElement::Create(settings);
      if (!made.ok()) {
        std::cout << "the source: " << made.status().ToString() << std::endl;
        return FALSE;
      }
      kept = GST_ELEMENT(gst_object_ref_sink(*made));
      // As the sources' side: the element that is made is given the reader the one before it left.
      given_at_make = GiveLentReaderTo(kept);
      this->made.store(kept);
      makings.fetch_add(1);
      bin->bin = kept;
      bin->streammux = VaStereoSourceElement::Mux(kept);
      bin->num_bins = 2;
      bin->has_uri_playlist = TRUE;
      bin->uri_playlist_exact_pairing_enabled = TRUE;
      bin->lossless_nvstreammux = TRUE;
      return TRUE;
    };
    owner.release = [this](NvDsSrcParentBin*) {
      // As the sources' side: the reader the stopped element's thread left goes to the source made next.
      if (kept) {
        LendReaderOf(kept);
        gst_object_unref(kept);
      }
      kept = nullptr;
    };
    owner.interrupt = [](NvDsSrcParentBin* bin) { VaStereoSourceElement::Interrupt(bin->bin); };
    // As the sources' side: a new source that is held back is waited for until it stands in its hold, for
    // as long as one operation may take; one that nothing holds is not.
    owner.ready = [this](NvDsSrcParentBin* bin) -> absl::Status {
      if (!VaStereoSourceElement::Held(bin->bin))
        return absl::OkStatus();
      waiting.store(true);
      const bool stands = VaStereoSourceElement::Hold(bin->bin, true, ready_bound);
      waiting.store(false);
      return stands ? absl::OkStatus()
                    : absl::DeadlineExceededError("its reader was not made and at its place in time");
    };
    steps = std::make_unique<SeekSteps>(owner, &outputs);
    g_object_set(sink, "sync", FALSE, "async", FALSE, "enable-last-sample", FALSE, nullptr);
    gst_bin_add(GST_BIN(pipeline), sink);
    GstPad* pad = gst_element_get_static_pad(sink, "sink");
    gst_pad_add_probe(
        pad,
        GstPadProbeType(
            GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM | GST_PAD_PROBE_TYPE_EVENT_FLUSH),
        AtSink,
        this,
        nullptr);
    gst_object_unref(pad);
  }
  ~Graph() {
    Stop();
    if (kept)
      gst_object_unref(kept);
    gst_object_unref(bus);
    gst_object_unref(pipeline);
    // As the application at a pass's end: a reader that was lent and that no source took ends.
    EndLentReader();
  }

  static GstPadProbeReturn AtSink(GstPad*, GstPadProbeInfo* info, gpointer data) {
    auto& self = *static_cast<Graph*>(data);
    std::unique_lock lock(self.mutex);
    if (GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_BUFFER) {
      Arrival pair{Arrival::kPair};
      if (auto* meta = gst_buffer_get_nvds_batch_meta(GST_PAD_PROBE_INFO_BUFFER(info))) {
        for (auto* node = meta->frame_meta_list; node; node = node->next) {
          const auto* frame = static_cast<const NvDsFrameMeta*>(node->data);
          const auto sequence = hm::decoded_frame_sequence(frame);
          if (!sequence || frame->source_id > 1)
            continue;
          if (frame->source_id == 0) {
            pair.time = frame->buf_pts;
            pair.left_source = sequence->source_pts;
            pair.sequence = sequence->sequence;
            pair.frame_num = frame->frame_num;
          } else {
            pair.right_source = sequence->source_pts;
          }
        }
      }
      self.arrived.push_back(pair);
      self.out.fetch_add(1);
      self.changed.notify_all();
      // A held sink keeps the pair it was given, and with it the graph before it, until it is let go or
      // a flush starts.
      self.changed.wait_for(lock, 30s, [&] { return !self.hold; });
      const auto pace = self.pace;
      lock.unlock();
      std::this_thread::sleep_for(pace);
      return GST_PAD_PROBE_OK;
    }
    GstEvent* event = GST_PAD_PROBE_INFO_EVENT(info);
    switch (GST_EVENT_TYPE(event)) {
      case GST_EVENT_FLUSH_START: {
        Arrival flush{Arrival::kFlushStart};
        flush.number = gst_event_get_seqnum(event);
        flush.live = hm_dsbase_live_surfaces();
        flush.source_stood = self.sources->bin && GST_STATE(self.sources->bin) > GST_STATE_READY;
        self.arrived.push_back(flush);
        self.hold = false;
        break;
      }
      case GST_EVENT_FLUSH_STOP: {
        Arrival flush{Arrival::kFlushStop};
        flush.number = gst_event_get_seqnum(event);
        gboolean reset = FALSE, preserve = FALSE;
        gst_event_parse_flush_stop(event, &reset);
        const GstStructure* fields = gst_event_get_structure(event);
        flush.reset = reset;
        flush.preserve =
            fields && gst_structure_get_boolean(fields, "hstream-preserve-playtracker", &preserve) && preserve;
        flush.live = hm_dsbase_live_surfaces();
        self.arrived.push_back(flush);
        break;
      }
      case GST_EVENT_SEGMENT:
        self.arrived.push_back(Arrival{Arrival::kSegment});
        break;
      case GST_EVENT_EOS:
        self.arrived.push_back(Arrival{Arrival::kEnd});
        break;
      default:
        return GST_PAD_PROBE_OK;
    }
    self.changed.notify_all();
    return GST_PAD_PROBE_OK;
  }

  // The first source, made as a seek makes the next, placed at the pair `frame` and played.
  bool Start(unsigned frame) {
    if (!owner.make(2, nullptr, sources.get()) || !gst_bin_add(GST_BIN(pipeline), sources->bin) ||
        !gst_element_link(sources->bin, sink))
      return false;
    return VaStereoSourceElement::Position(sources->bin, frame * kFrame, {0, 0}).ok() &&
        gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE;
  }

  // A seek to `target`, as the application makes one: the nine steps with its own work between them.
  // `held`: the new source is held before it starts, as the sources' side holds it until the application
  // has published the replacement; LetGo() is then the application's question for the start positions.
  // `publish`: the pipeline plays again, as it does where the application publishes the replacement;
  // without it the seek ends where the worker's steps end, and Publish() is the rest.
  Sought Seek(GstClockTime target, bool held = false, bool publish = true) {
    Sought sought;
    const auto failed = [&](const char* step) {
      sought.failed = step;
      return sought;
    };
    SeekRecord record;
    if (!steps->Begin(sources.get(), nullptr, nullptr, &record))
      return failed("what the sources feed");
    steps->Flush(sources.get(), record);
    sought.number = steps->sequence();
    const auto began = std::chrono::steady_clock::now();
    const bool stopped =
        gst_element_set_state(pipeline, GST_STATE_PAUSED) != GST_STATE_CHANGE_FAILURE && steps->Stop(sources.get());
    sought.stop_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
    if (!stopped)
      return failed("the stop");
    steps->Unlink(sources.get(), record);
    if (!steps->Remove(sources.get(), pipeline))
      return failed("the removal");
    // What the retiring source queued on the bus is not the new place's.
    gst_bus_set_flushing(bus, TRUE);
    gst_bus_set_flushing(bus, FALSE);
    said = {};
    NvDsStreammuxConfig mux{};
    if (!steps->Create(sources.get(), pipeline, 2, nullptr))
      return failed("the making");
    if (!steps->Configure(sources.get(), &mux))
      return failed("the mux's settings");
    if (!steps->Link(sources.get(), record))
      return failed("the link");
    if (!VaStereoSourceElement::Position(sources->bin, target, {0, 0}).ok())
      return failed("the new source's place");
    if (held && !VaStereoSourceElement::Hold(sources->bin, true, 0))
      return failed("the hold");
    gst_element_set_start_time(pipeline, 0);
    if (!steps->Start(sources.get()))
      return failed("the start");
    if (!held)
      outputs.End();
    if (publish && !Publish())
      return failed("the pipeline's play");
    return sought;
  }
  bool Publish() {
    return gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE;
  }
  // Lets a held source go: the seek is over for the run's outputs, and the new place's pairs come.
  void LetGo() {
    VaStereoSourceElement::Hold(sources->bin, false, 0);
    outputs.End();
  }

  void Hold() {
    std::lock_guard lock(mutex);
    hold = true;
  }
  void Release() {
    {
      std::lock_guard lock(mutex);
      hold = false;
    }
    changed.notify_all();
  }
  void Stop() {
    Release();
    gst_element_set_state(pipeline, GST_STATE_NULL);
  }
  bool Until(const std::function<bool()>& holds, std::chrono::milliseconds wait = 10s) {
    const auto deadline = std::chrono::steady_clock::now() + wait;
    while (!holds()) {
      if (std::chrono::steady_clock::now() >= deadline)
        return false;
      std::this_thread::sleep_for(5ms);
    }
    return true;
  }
  // What reached the sink from the start of the last flush on, or everything where there was none.
  std::vector<Arrival> SinceTheFlush() {
    std::lock_guard lock(mutex);
    size_t from = 0;
    for (size_t at = 0; at < arrived.size(); ++at)
      if (arrived[at].kind == Arrival::kFlushStart)
        from = at;
    return {arrived.begin() + from, arrived.end()};
  }
  size_t Count(Arrival::Kind kind) {
    size_t count = 0;
    for (const Arrival& arrival : SinceTheFlush())
      count += arrival.kind == kind;
    return count;
  }
  // Waits until the source has taken no further pair for a fifth of a second: the graph is full.
  uint64_t Full() {
    uint64_t taken = VaStereoSourceElement::Pairs(sources->bin);
    for (int quiet = 0; quiet < 4;) {
      std::this_thread::sleep_for(50ms);
      const uint64_t now = VaStereoSourceElement::Pairs(sources->bin);
      quiet = now == taken ? quiet + 1 : 0;
      taken = now;
    }
    return taken;
  }
  // Takes what the bus holds, waiting up to `wait` for the first message, and keeps what it says.
  void Listen(std::chrono::milliseconds wait) {
    GstClockTime timeout = wait.count() * GST_MSECOND;
    while (GstMessage* message = gst_bus_timed_pop(bus, timeout)) {
      timeout = 0;
      switch (GST_MESSAGE_TYPE(message)) {
        case GST_MESSAGE_EOS:
          said.ended = true;
          break;
        case GST_MESSAGE_APPLICATION:
          if (gst_message_has_name(message, "hstream-uri-playlist-initial-seek-ready") &&
              GST_MESSAGE_SRC(message) == GST_OBJECT(sources->bin))
            said.ready = true;
          break;
        case GST_MESSAGE_ERROR:
          if (said.error.empty()) {
            GError* error = nullptr;
            gchar* debug = nullptr;
            gst_message_parse_error(message, &error, &debug);
            said.error = std::string(error ? error->message : "") + " | " + (debug ? debug : "");
            if (GST_MESSAGE_SRC(message) != GST_OBJECT(sources->bin))
              said.error = "not the element's: " + said.error;
            g_clear_error(&error);
            g_free(debug);
          }
          break;
        default:
          break;
      }
      gst_message_unref(message);
    }
  }
  // Whether the element that stands has said, in the application message for it, that its start can be
  // asked for.
  bool StartCanBeAskedFor() {
    Listen(0ms);
    return said.ready;
  }
  // The first error on the bus within `wait`, as its text, marked where another than the element that
  // stands posted it; nothing where none comes.
  std::string Error(std::chrono::milliseconds wait = 10s) {
    Until(
        [&] {
          Listen(20ms);
          return !said.error.empty();
        },
        wait);
    return said.error;
  }
  // Whether the stream ended on the bus within `wait`, with no error.
  bool Ends(std::chrono::milliseconds wait = 10s) {
    Until(
        [&] {
          Listen(20ms);
          return said.ended || !said.error.empty();
        },
        wait);
    if (!said.error.empty())
      std::cout << "the graph failed: " << said.error << std::endl;
    return said.ended && said.error.empty();
  }
};

std::string Describe(const std::vector<Arrival>& arrivals) {
  std::string text;
  for (const Arrival& arrival : arrivals) {
    text += text.empty() ? "" : ", ";
    switch (arrival.kind) {
      case Arrival::kPair:
        text += "pair(time " + std::to_string(arrival.time) + " sequence " + std::to_string(arrival.sequence) +
            " count " + std::to_string(arrival.frame_num) + " left " + std::to_string(arrival.left_source) + " right " +
            std::to_string(arrival.right_source) + ")";
        break;
      case Arrival::kFlushStart:
        text += "flush-start(" + std::to_string(arrival.number) + " live " + std::to_string(arrival.live) +
            (arrival.source_stood ? " stood" : " stopped") + ")";
        break;
      case Arrival::kFlushStop:
        text += "flush-stop(" + std::to_string(arrival.number) + " live " + std::to_string(arrival.live) +
            (arrival.reset ? " reset" : "") + (arrival.preserve ? " preserve" : "") + ")";
        break;
      case Arrival::kSegment:
        text += "segment";
        break;
      case Arrival::kEnd:
        text += "end";
        break;
    }
  }
  return text;
}

// The pair at place `place` of a run of pairs that begins at the recording's pair `frame`.
bool IsThePair(const Arrival& arrival, unsigned frame, unsigned place) {
  return arrival.kind == Arrival::kPair && arrival.time == place * kFrame && arrival.sequence == place &&
      arrival.frame_num == static_cast<gint>(place) && arrival.left_source == LeftSource(frame + place) &&
      arrival.right_source == (frame + place) * kFrame;
}

// A seek to the pair `frame` went through, and what reached the sink from its flush on is the flush's two
// events, the new stream's segment and then the new place's pairs in their order, `pairs` of them at
// least. `played` says that the old source had delivered pairs, so its pools held surfaces and its thread,
// stopped while it played, left its reader: the new source plays from that reader, unless `own` says that
// the new source is made from other settings, whose element ends the reader it is given and makes its own.
void ExpectTheNewPlace(
    Graph& graph,
    const Sought& sought,
    unsigned frame,
    const std::string& what,
    bool played,
    size_t pairs = 2,
    bool own = false) {
  Expect(sought.failed.empty(), what + ": the seek failed at " + sought.failed);
  if (!sought.failed.empty())
    return;
  Expect(sought.stop_ms < 5000, what + ": the old source took " + std::to_string(sought.stop_ms) + " ms to stop");
  Expect(
      graph.Until([&] { return graph.Count(Arrival::kPair) >= pairs; }),
      what + ": " + std::to_string(graph.Count(Arrival::kPair)) + " pairs of the new place arrived");
  const auto since = graph.SinceTheFlush();
  const std::string all = Describe(since);
  Expect(
      since.size() >= 2 && since[0].kind == Arrival::kFlushStart && since[0].number == sought.number,
      what + ": the flush's start under the seek's number: " + all);
  Expect(
      !since.empty() && since[0].source_stood && (!played || since[0].live > graph.initial),
      what + ": the flush started while the old source stood, with nothing of it released: " + all);
  Expect(
      since.size() >= 2 && since[1].kind == Arrival::kFlushStop && since[1].number == sought.number && since[1].reset &&
          since[1].preserve,
      what +
          ": the flush's end follows its start with nothing between, under the same number, with the running "
          "time started again and the camera kept: " +
          all);
  Expect(
      since.size() >= 2 && since[1].live == graph.initial,
      what + ": surfaces of the old source were alive at the flush's end: " + all);
  size_t first = 2;
  while (first < since.size() && since[first].kind == Arrival::kSegment)
    ++first;
  Expect(first > 2, what + ": a new segment follows the flush's end, before the first pair: " + all);
  bool in_order = since.size() >= first + pairs;
  for (size_t place = 0; in_order && first + place < since.size(); ++place)
    in_order = since[first + place].kind == Arrival::kEnd || IsThePair(since[first + place], frame, place);
  Expect(in_order, what + ": the pairs from the place asked for, from time, sequence and count zero: " + all);
  Expect(
      graph.live_at_make == graph.initial,
      what + ": " + std::to_string(graph.live_at_make - graph.initial) +
          " surfaces of the old source were alive when the new one was made");
  const bool used = VaStereoSourceElement::UsedGivenReader(graph.sources->bin);
  if (played) {
    // The old source's reader went on: lent when the new source was made, its cameras open, given to the
    // new element, which plays from it or, where it is made from other settings, from one of its own.
    Expect(
        graph.lent_at_make && graph.given_at_make && graph.chapters_at_make > 0,
        what + ": the old source's reader was lent to the new one, its cameras open (" +
            std::to_string(graph.chapters_at_make) + " chapters)");
    Expect(used != own, what + (own ? ": a reader of other settings is not used" : ": the new source plays from it"));
  } else {
    // A source that was stopped before it had a reader lends none, and one stopped just behind it lends it.
    Expect(
        graph.lent_at_make == graph.given_at_make && (graph.lent_at_make || !used),
        what + ": a reader is given where one was lent, and used only then");
    std::cout << what << ": the old source "
              << (graph.lent_at_make ? "had made its reader, which the new one "
                                     : "was stopped before it had a reader; the new one made its own")
              << (graph.lent_at_make ? (used ? "plays from" : "did not use") : "") << std::endl;
  }
}

// Forward while the graph plays, and on to the recording's end.
void TestForward(const Files& files) {
  Graph graph(files);
  Expect(graph.Start(0), "the graph plays from the recording's start");
  Expect(graph.Until([&] { return graph.Count(Arrival::kPair) >= 2; }), "pairs of the start arrive");
  Expect(OpenChapters(files) > 0, "a source that plays has its chapters open");
  Expect(!graph.StartCanBeAskedFor(), "a start by the test's own hand says nothing on the bus");
  const Sought sought = graph.Seek(10 * kFrame);
  Expect(graph.outputs.Sequence() == sought.number, "the run's outputs were told the seek's number");
  ExpectTheNewPlace(graph, sought, 10, "forward", true);
  Expect(graph.StartCanBeAskedFor(), "the bus is told that the new source's start can be asked for");
  // The sought source plays on, and ends the stream once its last pair is out.
  Expect(graph.Ends(), "the stream ends at the recording's end");
  const auto since = graph.SinceTheFlush();
  Expect(
      graph.Count(Arrival::kPair) == kPairs - 10 && !since.empty() && since.back().kind == Arrival::kEnd,
      "the pairs from the tenth to the last, then the end: " + Describe(since));
  ExpectTheNewPlace(graph, sought, 10, "forward, to the end", true, kPairs - 10);
}

// Backward into the first chapter, and across its end.
void TestBackward(const Files& files) {
  Graph graph(files);
  Expect(graph.Start(8), "the graph plays from the second chapter");
  Expect(graph.Until([&] { return graph.Count(Arrival::kPair) >= 2; }), "pairs of the start arrive");
  const Sought sought = graph.Seek(1 * kFrame);
  ExpectTheNewPlace(graph, sought, 1, "backward", true, kFirstChapter + 2);
  Expect(graph.Ends(), "the stream ends at the recording's end");
  ExpectTheNewPlace(graph, sought, 1, "backward, to the end", true, kPairs - 1);
}

// With a pair held at the sink and the graph full behind it: the flush takes the pairs under way.
void TestWithPairsUnderWay(const Files& files) {
  Graph graph(files);
  graph.Hold();
  Expect(graph.Start(0), "the graph plays");
  Expect(graph.Until([&] { return graph.Count(Arrival::kPair) == 1; }), "the first pair reaches the held sink");
  const uint64_t taken = graph.Full();
  Expect(taken > 1 && taken < kPairs, "the graph is full with " + std::to_string(taken) + " pairs taken");
  const Sought sought = graph.Seek(12 * kFrame);
  ExpectTheNewPlace(graph, sought, 12, "with pairs under way", true);
}

// Straight after the start, while the first reader is being made.
void TestWhileTheReaderIsMade(const Files& files) {
  Graph graph(files);
  Expect(graph.Start(0), "the graph plays");
  const Sought sought = graph.Seek(5 * kFrame);
  ExpectTheNewPlace(graph, sought, 5, "straight after the start", false);
}

// One after another, each from where the one before put the run.
void TestOneAfterAnother(const Files& files) {
  Graph graph(files);
  Expect(graph.Start(0), "the graph plays");
  guint32 last = GST_SEQNUM_INVALID;
  for (const unsigned frame : {6u, 2u, 15u, 0u, 20u, 3u}) {
    Expect(graph.Until([&] { return graph.Count(Arrival::kPair) >= 2; }), "pairs arrive before the next seek");
    const Sought sought = graph.Seek(frame * kFrame);
    Expect(sought.number != last, "each seek has a number of its own");
    last = sought.number;
    ExpectTheNewPlace(graph, sought, frame, "one after another, to pair " + std::to_string(frame), true);
  }
}

// A reader that is not the new source's: the source that follows is made from other settings, another
// queue, so its element ends the reader it is given before it makes its own, and plays from the place.
void TestAReaderOfOtherSettings(const Files& files) {
  Graph graph(files);
  Expect(graph.Start(0), "the graph plays");
  Expect(graph.Until([&] { return graph.Count(Arrival::kPair) >= 2; }), "pairs of the start arrive");
  graph.settings.queued_pairs = 3;
  const Sought sought = graph.Seek(7 * kFrame);
  ExpectTheNewPlace(graph, sought, 7, "a source of other settings", true, 2, /*own=*/true);
  Expect(graph.Ends(), "the stream ends at the recording's end");
  ExpectTheNewPlace(graph, sought, 7, "a source of other settings, to the end", true, kPairs - 7, /*own=*/true);
}

// To the last pair: it comes alone, and the stream ends behind it.
void TestToTheLastPair(const Files& files) {
  Graph graph(files);
  Expect(graph.Start(0), "the graph plays");
  Expect(graph.Until([&] { return graph.Count(Arrival::kPair) >= 2; }), "pairs of the start arrive");
  const Sought sought = graph.Seek((kPairs - 1) * kFrame);
  ExpectTheNewPlace(graph, sought, kPairs - 1, "to the last pair", true, 1);
  Expect(graph.Ends(), "the stream ends behind the last pair");
  const auto since = graph.SinceTheFlush();
  Expect(
      graph.Count(Arrival::kPair) == 1 && !since.empty() && since.back().kind == Arrival::kEnd,
      "the last pair alone, then the end: " + Describe(since));
}

// To the recording's end, and behind its last pair, where no pair is: the steps go through, and the new
// source says that it has nothing to play, as an error of its own. No seek of the application asks for
// such a place, whose last one lies before the recording's last pair.
void TestToTheEnd(const Files& files) {
  for (const GstClockTime place : {kPairs * kFrame, (kPairs - 1) * kFrame + kFrame / 2}) {
    Graph graph(files);
    Expect(graph.Start(0), "the graph plays");
    Expect(graph.Until([&] { return graph.Count(Arrival::kPair) >= 2; }), "pairs of the start arrive");
    const Sought sought = graph.Seek(place);
    Expect(sought.failed.empty(), "the seek to a place with no pair failed at " + sought.failed);
    const std::string error = graph.Error();
    Expect(
        error.find("The requested start has no complete stereo frame") != std::string::npos &&
            error.find("not the element's") == std::string::npos,
        "the new element's error: " + error);
    const auto since = graph.SinceTheFlush();
    Expect(
        graph.Count(Arrival::kPair) == 0 && graph.Count(Arrival::kEnd) == 0 && since.size() >= 2 &&
            since[0].kind == Arrival::kFlushStart && since[1].kind == Arrival::kFlushStop,
        "the flush, no pair and no end: " + Describe(since));
    // The new element was given the old one's reader and failed with it: a thread that fails leaves none.
    Expect(graph.lent_at_make && graph.given_at_make, "the new source was given the old one's reader");
    Expect(
        graph.Until([&] { return OpenChapters(files) == 0; }, 5s) &&
            !VaStereoSourceElement::TakeReader(graph.sources->bin),
        "a source that fails at its place ends its reader: no chapter is open");
  }
}

// The hold for the publication: a new source that is held before it starts has its reader at its place,
// here the reader the old source left, and hands the graph no pair, for as long as it is held; the flush is
// over for what the sources feed, and the bus is told that the start can be asked for. Let go, its first
// pair is the first pair at or after the place asked for, from time, sequence and count zero: the pair the
// application answers a seek with, whenever it lets the source go. A graph that goes down with its source
// still held goes down. The cameras' chapters are open from the old source's stop on, whatever the new
// source has done, so what tells that the new source's thread has its reader at its place is the
// element's own word that it used the reader it was given, which it says once it has placed it.
void TestHeldForThePublication(const Files& files) {
  {
    Graph graph(files);
    Expect(graph.Start(0), "the graph plays");
    Expect(graph.Until([&] { return graph.Count(Arrival::kPair) >= 2; }), "pairs of the start arrive");
    const Sought sought = graph.Seek(9 * kFrame, /*held=*/true, /*publish=*/false);
    Expect(sought.failed.empty(), "the seek with its new source held failed at " + sought.failed);
    // The worker's last step waited for the source: where the steps return it stands in its hold, its
    // reader at its place, and the bus has been told. Nothing here waits for it.
    Expect(
        VaStereoSourceElement::Hold(graph.sources->bin, true, 0),
        "where the steps return, a held source stands in its hold");
    Expect(
        VaStereoSourceElement::UsedGivenReader(graph.sources->bin),
        "and has its reader at its place: the reader it was given");
    Expect(graph.StartCanBeAskedFor(), "and the bus is told that its start can be asked for");
    Expect(graph.Publish(), "the pipeline plays again");
    std::this_thread::sleep_for(400ms);
    const auto held = graph.SinceTheFlush();
    Expect(
        graph.Count(Arrival::kPair) == 0 && graph.Count(Arrival::kEnd) == 0 &&
            VaStereoSourceElement::Pairs(graph.sources->bin) == 0,
        "a held source hands no pair on, and ends nothing: " + Describe(held));
    Expect(
        held.size() >= 2 && held[0].kind == Arrival::kFlushStart && held[1].kind == Arrival::kFlushStop &&
            held[1].number == sought.number,
        "the flush is over for what the sources feed while the source is held: " + Describe(held));
    Expect(graph.outputs.UnderWay(), "the seek is under way for the run's outputs while the source is held");
    Expect(graph.said.error.empty(), "a held source says no error: " + graph.said.error);
    graph.LetGo();
    Expect(!graph.outputs.UnderWay(), "and is over for them once the source is let go");
    ExpectTheNewPlace(graph, sought, 9, "held for the publication, then let go", true);
    Expect(graph.Ends(), "the stream ends at the recording's end");
    ExpectTheNewPlace(graph, sought, 9, "held for the publication, to the end", true, kPairs - 9);
  }
  // Held, and never let go: the graph goes down all the same, and at once.
  const auto began = std::chrono::steady_clock::now();
  {
    Graph graph(files);
    Expect(graph.Start(0), "the graph plays");
    Expect(graph.Until([&] { return graph.Count(Arrival::kPair) >= 2; }), "pairs of the start arrive");
    const Sought sought = graph.Seek(4 * kFrame, /*held=*/true);
    Expect(sought.failed.empty(), "the second seek with its new source held failed at " + sought.failed);
    Expect(
        graph.Until([&] { return VaStereoSourceElement::UsedGivenReader(graph.sources->bin); }, 5s),
        "the held source has its reader at its place before it goes");
    Expect(graph.Count(Arrival::kPair) == 0, "and has handed no pair on");
  }
  const auto took =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
  Expect(took < 15000, "a graph whose source is still held goes down: " + std::to_string(took) + " ms in all");
  Expect(OpenChapters(files) == 0, "and leaves no chapter open");
}

// The last step's wait, where it does not end with a source that stands.
void TestTheWaitForAHeldSource(const Files& files) {
  // Its bound: a source that does not stand in the time it is given fails the step, which says what did
  // not stand, and the bus is not told that a start can be asked for. The graph then goes down.
  {
    Graph graph(files);
    Expect(graph.Start(0), "the graph plays");
    Expect(graph.Until([&] { return graph.Count(Arrival::kPair) >= 2; }), "pairs of the start arrive");
    graph.ready_bound = 0;
    const Sought sought = graph.Seek(7 * kFrame, /*held=*/true, /*publish=*/false);
    Expect(sought.failed == "the start", "a source given no time to stand fails the start: " + sought.failed);
    Expect(!graph.StartCanBeAskedFor(), "and the bus is not told that its start can be asked for");
    Expect(graph.Count(Arrival::kPair) == 0, "and no pair of the new place came");
  }
  // A reader that fails ends the wait: where the steps return the source's thread has ended, and its
  // error, the element's own, is on the bus before the pipeline plays again.
  {
    Graph graph(files);
    Expect(graph.Start(0), "the graph plays");
    Expect(graph.Until([&] { return graph.Count(Arrival::kPair) >= 2; }), "pairs of the start arrive");
    const auto began = std::chrono::steady_clock::now();
    const Sought sought = graph.Seek((kPairs + 1) * kFrame, /*held=*/true, /*publish=*/false);
    const auto took =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
    Expect(sought.failed.empty(), "the seek whose reader fails failed a step: " + sought.failed);
    Expect(
        VaStereoSourceElement::Hold(graph.sources->bin, true, 0),
        "where the steps return, the source whose reader failed is at work no longer");
    Expect(
        took < 15000, "a reader that fails ends the wait, and not the wait's bound: " + std::to_string(took) + " ms");
    const std::string error = graph.Error(2s);
    Expect(
        error.find("exceeds the synchronized video duration") != std::string::npos &&
            error.find("not the element's") == std::string::npos,
        "the element's error is on the bus before the pipeline plays again: " + error);
    Expect(graph.Count(Arrival::kPair) == 0 && graph.Count(Arrival::kEnd) == 0, "no pair and no end follow it");
  }
  // The source's waits are ended while the step waits, as the application ends them on the thread that
  // posts any error, and at a stop: the wait ends at once, the step is no failure, the source says no
  // error of its own, and let go it delivers nothing. A reader that is made sooner than this thread looks
  // leaves no wait to meet: the interruption then finds the source standing in its hold, and what follows
  // holds all the same. The test says which of the two it met.
  {
    Graph graph(files);
    Expect(graph.Start(0), "the graph plays");
    Expect(graph.Until([&] { return graph.Count(Arrival::kPair) >= 2; }), "pairs of the start arrive");
    const int before = graph.makings.load();
    Sought sought;
    std::chrono::steady_clock::time_point ended;
    std::atomic<bool> returned{false};
    std::thread worker([&] {
      sought = graph.Seek(6 * kFrame, /*held=*/true, /*publish=*/false);
      ended = std::chrono::steady_clock::now();
      returned.store(true);
    });
    // The new source has been made, and the last step waits for it or has returned with it.
    bool met = false;
    Expect(
        graph.Until(
            [&] {
              if (graph.makings.load() == before)
                return false;
              met = graph.waiting.load();
              return met || returned.load();
            },
            10s),
        "the last step waits for the new source, or has returned with it");
    const auto interrupted = std::chrono::steady_clock::now();
    VaStereoSourceElement::Interrupt(graph.made.load());
    worker.join();
    met = met && ended > interrupted;
    const auto took = met ? std::chrono::duration_cast<std::chrono::milliseconds>(ended - interrupted).count() : 0;
    std::cout << (met ? "the interruption met the last step's wait"
                      : "the last step's wait was over before the interruption")
              << std::endl;
    Expect(sought.failed.empty(), "a wait that the source's interruption ended failed a step: " + sought.failed);
    Expect(took < 2000, "the interruption ends the wait at once: " + std::to_string(took) + " ms");
    Expect(graph.Publish(), "the pipeline plays again");
    graph.LetGo();
    std::this_thread::sleep_for(300ms);
    graph.Listen(0ms);
    Expect(
        graph.Count(Arrival::kPair) == 0 && graph.Count(Arrival::kEnd) == 0,
        "an interrupted source delivers nothing where it is let go");
    Expect(graph.said.error.empty(), "and says no error of its own: " + graph.said.error);
  }
  Expect(OpenChapters(files) == 0, "the three graphs leave no chapter open");
}

// A stop behind a seek: the new source is finished while it is held for the publication, before it has
// handed a pair on. A stream has a pair before its end: the source hands the new place's first pair on,
// held as it is, and ends the stream behind it.
void TestFinishedWhileHeld(const Files& files) {
  Graph graph(files);
  Expect(graph.Start(0), "the graph plays");
  Expect(graph.Until([&] { return graph.Count(Arrival::kPair) >= 2; }), "pairs of the start arrive");
  const Sought sought = graph.Seek(12 * kFrame, /*held=*/true);
  Expect(sought.failed.empty(), "the seek with its new source held failed at " + sought.failed);
  std::this_thread::sleep_for(300ms);
  Expect(
      graph.Count(Arrival::kPair) == 0 && VaStereoSourceElement::Pairs(graph.sources->bin) == 0,
      "a held source hands no pair of the new place on");
  VaStereoSourceElement::Finish(graph.sources->bin, 5 * GST_SECOND);
  Expect(graph.Ends(), "a new source finished while it is held ends the stream");
  const auto since = graph.SinceTheFlush();
  size_t first = 2;
  while (first < since.size() && since[first].kind == Arrival::kSegment)
    ++first;
  Expect(
      graph.Count(Arrival::kPair) == 1 && graph.Count(Arrival::kEnd) == 1 && first + 1 < since.size() &&
          IsThePair(since[first], 12, 0) && since.back().kind == Arrival::kEnd,
      "the new place's first pair, and one end behind it: " + Describe(since));
}

// Past the recording's end: the steps go through, and the new element says why it plays nothing.
void TestPastTheEnd(const Files& files) {
  Graph graph(files);
  Expect(graph.Start(0), "the graph plays");
  Expect(graph.Until([&] { return graph.Count(Arrival::kPair) >= 2; }), "pairs of the start arrive");
  const Sought sought = graph.Seek((kPairs + 1) * kFrame);
  Expect(sought.failed.empty(), "the seek past the recording's end failed at " + sought.failed);
  const std::string error = graph.Error();
  Expect(
      error.find("exceeds the synchronized video duration") != std::string::npos &&
          error.find("not the element's") == std::string::npos,
      "the new element's error: " + error);
  Expect(graph.Count(Arrival::kPair) == 0 && graph.Count(Arrival::kEnd) == 0, "no pair and no end follow it");
}

int Run(const Files& files) {
  const unsigned long live = hm_dsbase_live_surfaces();
  TestForward(files);
  TestBackward(files);
  TestWithPairsUnderWay(files);
  TestWhileTheReaderIsMade(files);
  TestOneAfterAnother(files);
  TestAReaderOfOtherSettings(files);
  TestToTheLastPair(files);
  TestToTheEnd(files);
  TestHeldForThePublication(files);
  TestTheWaitForAHeldSource(files);
  TestFinishedWhileHeld(files);
  TestPastTheEnd(files);
  Expect(hm_dsbase_live_surfaces() == live, "every surface of the graphs is back");
  Expect(OpenChapters(files) == 0, "no chapter is left open");
  Expect(!LentReaderOfTheProcess().Holds(), "and no reader is left lent");
  return failures ? 1 : 0;
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  if (const auto plugins = hm::program::LoadAmdGraphPlugins(); !plugins.ok()) {
    std::cout << "FAILED: " << plugins.ToString() << std::endl;
    return 1;
  }
  int result = 1;
  try {
    hm::media::test::Directory directory;
    const auto place = std::filesystem::canonical(directory.path);
    const Files files{place / "left 1.mp4", place / "left 2.mp4", place / "right.mp4"};
    hm::gpu::test::WriteMain10Camera(files.left_first, 384, 192, 25, kFirstChapter, 96);
    hm::gpu::test::WriteMain10Camera(files.left_second, 384, 192, 25, kPairs - kFirstChapter, 80);
    hm::gpu::test::WriteMain10Camera(files.right, 256, 128, 50, 2 * kPairs, 120);
    result = hm::gpu::va_import_testing::UnderEachMode([&] { return Run(files); });
  } catch (const std::exception& problem) {
    std::cout << "FAILED: " << problem.what() << std::endl;
  }
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return result;
}
