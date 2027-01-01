// The sinks' bin of an AMD instance with archives (ArchiveSinks.h), with stand-ins for its outputs: what
// the bin is made of and named, what it refuses, when the outputs open, that a pair is said once the last
// output has taken its picture, that the end of the stream waits for every output and that an error takes
// its place, a stitched picture alone, the element a stitched output brings into a playing pipeline, an
// element the bin cannot take, the events that come before the first panorama, and a pipeline that is taken
// down with no end. A stand-in reads the element its branch ends in as an output of the AMD launcher's does,
// on a thread of its own. The render sink's branch, which is Program's preview, and a sink that discards
// beside it (unit 28): what they are made of, that the preview's output is one of the bin's, and the words
// of an error that is the preview's. A seek across the bin (unit 29): the outputs' beginning, every branch's
// count from nought once the flush is over, the first picture of the new place, and no opening in between.
// No device is needed.
// docs/gpu-backend-one-application-plan.md, units 26, 28 and 29.
#include <gst/app/gstappsrc.h>
#include <gst/gst.h>
#include <sys/resource.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "hstream/src/libs/program/ProgramHandoffSink.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveSinks.h"

namespace {
using hm::application::amd::ArchiveOutput;
using hm::application::amd::ArchivePictureTaken;
using hm::application::amd::ArchiveSinksEndSeen;
using hm::application::amd::ArchiveSinksOutputs;
using hm::application::amd::ArchiveSinksSeekFlushed;
using hm::application::amd::ArchiveSinksTakeStitchedCanvas;
using hm::application::amd::BeginArchiveSinksSeek;
using hm::application::amd::MakeArchiveSinks;
using hm::application::amd::PauseArchiveSinks;

int failures = 0;
int checks = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAILED: " << what << std::endl;
    // A sweep of single edits asks one thing of a run: whether anything fails. With this variable set the
    // test ends at its first failure, and does not wait out what would fail after it.
    if (std::getenv("HSTREAM_TEST_ENDS_AT_FIRST_FAILURE")) {
      std::cout << checks << " checks, " << failures << " failed" << std::endl;
      std::_Exit(1);
    }
  }
}

bool Until(const std::function<bool()>& holds, int milliseconds = 10000) {
  for (int waited = 0; waited < milliseconds && !holds(); waited += 5)
    g_usleep(5000);
  return holds();
}

std::string Name(gpointer object) {
  return object ? GST_OBJECT_NAME(object) : "";
}

template <class T>
T Property(gpointer object, const char* name) {
  T value{};
  g_object_get(G_OBJECT(object), name, &value, nullptr);
  return value;
}

// An event of the test's own. The test keeps one reference: how many the event has says who else keeps it.
struct Held {
  GstEvent* const event;
  explicit Held(GstEvent* made) : event(made) {}
  ~Held() {
    gst_event_unref(event);
  }
  Held(const Held&) = delete;
  Held& operator=(const Held&) = delete;
  // A reference for a call that takes one.
  GstEvent* Give() const {
    return gst_event_ref(event);
  }
  int References() const {
    return GST_MINI_OBJECT_REFCOUNT_VALUE(event);
  }
};

// An end-of-stream message of the test's own, said for `source`. The test keeps one reference: how many the
// message has says who else keeps it.
struct HeldEnd {
  GstMessage* const message;
  explicit HeldEnd(GstElement* source) : message(gst_message_new_eos(GST_OBJECT(source))) {}
  ~HeldEnd() {
    gst_message_unref(message);
  }
  HeldEnd(const HeldEnd&) = delete;
  HeldEnd& operator=(const HeldEnd&) = delete;
  // A reference for a call that takes one.
  GstMessage* Give() const {
    return gst_message_ref(message);
  }
  int References() const {
    return GST_MINI_OBJECT_REFCOUNT_VALUE(message);
  }
};

// An event of a stream's start that GStreamer holds for no pad, as the batch layer's own are: serialized,
// and not sticky.
GstEvent* OfTheStart() {
  return gst_event_new_custom(GST_EVENT_CUSTOM_DOWNSTREAM, gst_structure_new_empty("of-the-start"));
}

// Whether `pad` holds a sticky event of this type.
bool Sticky(GstPad* pad, GstEventType type) {
  GstEvent* event = gst_pad_get_sticky_event(pad, type, 0);
  if (event)
    gst_event_unref(event);
  return event != nullptr;
}

// How many references the pad `name` of `element` has besides the one this question takes: one, its
// element's, where nothing else kept one.
int PadReferences(GstElement* element, const char* name) {
  GstPad* pad = gst_element_get_static_pad(element, name);
  if (!pad)
    return -1;
  const int references = GST_OBJECT_REFCOUNT_VALUE(pad) - 1;
  gst_object_unref(pad);
  return references;
}

// What the pad that turns events down saw: how many it turned down, and how many it was handed after the
// first of them.
std::atomic<int> turned_down{0}, after_turned_down{0};

// What a test sets for one stand-in output and reads of it. It outlives the output.
struct Controls {
  std::mutex mutex;
  std::condition_variable changed;
  // Set by the test: the output takes no picture, or does not finish, while one is set; and what its
  // finishing answers.
  bool hold_pictures = false, hold_finish = false;
  absl::Status whole;
  // Set by the test: run once, when the output is given up, on the thread that gives it up and before the
  // stand-in stops. A bin that goes down gives its outputs up before its pads go down: this is that moment.
  std::function<void()> at_cancel;
  // Set by the test: what a pause of the process is answered, and whether the output has nothing to pause.
  absl::Status pause_answer, resume_answer;
  bool nothing_to_pause = false;
  // Set by the test: run once, when the output is first asked to pause, on the thread that pauses the
  // process and before the output answers.
  std::function<void()> at_pause;
  // Set by the test: what the output answers where a seek begins, and at the first picture of the place a
  // seek came to.
  absl::Status seek_answer, first_answer;
  // Read by the test: the numbers of the seeks the output was asked to begin, and how many pictures it had
  // taken each time it was told of a new place's first picture.
  std::vector<uint32_t> seeks;
  std::vector<uint64_t> taken_at_first;
  // Read by the test.
  uint64_t taken = 0;
  int finishes = 0, cancels = 0, pauses = 0, resumes = 0;
  // How often the output's finishing has answered, with the output not given up: the bin has its answer
  // from here, and hands the branch's end on at once.
  int finished = 0;
  // Set by the test: a finishing that is given up stays in the output a fifth of a second longer, as a
  // thread that is in an archive's flush does. Read by the test: the output went while a thread was in it.
  bool linger_in_finish = false, gone_while_finishing = false;
  // Paused for a pause of the process: the output takes no picture.
  bool paused = false;
  bool reading_ended = false, destroyed = false;
  // The serialized events the output read before its first picture, by name.
  std::vector<std::string> before_first_picture;
  std::vector<GstClockTime> timestamps;

  void Set(const std::function<void()>& change) {
    {
      std::lock_guard<std::mutex> lock(mutex);
      change();
    }
    changed.notify_all();
  }
  template <class T>
  T Get(const std::function<T()>& read) {
    std::lock_guard<std::mutex> lock(mutex);
    return read();
  }
  uint64_t Taken() {
    return Get<uint64_t>([this] { return taken; });
  }
};

// An output that stands for one of the AMD launcher's: a thread that reads the element its branch ends in
// as a bridge does, says each picture it takes, ends that element when the stream's end comes, and is
// whole when its test lets it be. Paused, it takes no picture and reads no end until it is resumed; once
// it has read its stream's end it has nothing to pause.
class StandIn : public ArchiveOutput {
 public:
  // `element` is what a stitched output brings: the stand-in keeps it.
  StandIn(GstElement* handoff, std::shared_ptr<Controls> controls, ArchivePictureTaken taken, GstElement* element)
      : handoff_(GST_ELEMENT(gst_object_ref(handoff))),
        element_(element),
        controls_(std::move(controls)),
        taken_(std::move(taken)),
        reader_([this] { Read(); }) {}
  ~StandIn() override {
    Stop();
    reader_.join();
    gst_object_unref(handoff_);
    if (element_)
      gst_object_unref(element_);
    controls_->Set([this] {
      controls_->destroyed = true;
      controls_->gone_while_finishing = controls_->gone_while_finishing || finishing_now_.load();
    });
  }
  absl::Status Finish() override {
    std::unique_lock<std::mutex> lock(controls_->mutex);
    finishing_now_.store(true);
    ++controls_->finishes;
    controls_->changed.notify_all();
    controls_->changed.wait(
        lock, [this] { return cancelled_ || (controls_->reading_ended && !controls_->hold_finish); });
    if (!cancelled_)
      ++controls_->finished;
    const bool given_up = cancelled_;
    const absl::Status whole = controls_->whole;
    // What the test reads of this output outlives it; the output's own state is not touched from here.
    const std::shared_ptr<Controls> controls = controls_;
    if (given_up && controls->linger_in_finish) {
      lock.unlock();
      g_usleep(200000);
      lock.lock();
    }
    // An output that went meanwhile has said so: its flag is not written behind it.
    if (!controls->destroyed)
      finishing_now_.store(false);
    return given_up ? absl::CancelledError("the stand-in was given up") : whole;
  }
  void Cancel() override {
    std::function<void()> first;
    controls_->Set([&] {
      ++controls_->cancels;
      first.swap(controls_->at_cancel);
    });
    if (first)
      first();
    Stop();
  }
  GstElement* Element() override {
    return element_;
  }
  absl::StatusOr<bool> SetPaused(bool paused) override {
    std::function<void()> first;
    if (paused)
      controls_->Set([&] { first.swap(controls_->at_pause); });
    if (first)
      first();
    std::lock_guard<std::mutex> lock(controls_->mutex);
    ++(paused ? controls_->pauses : controls_->resumes);
    const absl::Status answer = paused ? controls_->pause_answer : controls_->resume_answer;
    if (!answer.ok())
      return answer;
    if (controls_->nothing_to_pause || (paused && end_read_))
      return false;
    controls_->paused = paused;
    controls_->changed.notify_all();
    return true;
  }
  // The pictures it takes from here on are counted from 0 again, as an output of the launcher's counts
  // them behind a seek.
  absl::Status BeginSeek(uint32_t sequence) override {
    std::lock_guard<std::mutex> lock(controls_->mutex);
    controls_->seeks.push_back(sequence);
    again_ = true;
    return controls_->seek_answer;
  }
  absl::Status AtFirstPicture() override {
    std::lock_guard<std::mutex> lock(controls_->mutex);
    controls_->taken_at_first.push_back(controls_->taken);
    return controls_->first_answer;
  }

 private:
  void Stop() {
    controls_->Set([this] { cancelled_ = true; });
    hm::program::EndProgramHandoff(handoff_, GST_FLOW_FLUSHING);
  }
  bool Cancelled() {
    std::lock_guard<std::mutex> lock(controls_->mutex);
    return cancelled_;
  }
  void Read() {
    uint64_t sequence = 0;
    for (;;) {
      GstMiniObject* item = nullptr;
      const GstFlowReturn flow = hm::program::WaitProgramHandoff(handoff_, &item);
      if (flow == GST_FLOW_ERROR || Cancelled()) {
        if (item)
          gst_mini_object_unref(item);
        break;
      }
      if (!item)
        continue;
      if (GST_IS_EVENT(item)) {
        const GstEventType type = GST_EVENT_TYPE(item);
        if (sequence == 0)
          controls_->Set([&] { controls_->before_first_picture.push_back(gst_event_type_get_name(type)); });
        gst_mini_object_unref(item);
        if (type != GST_EVENT_EOS)
          continue;
        {
          // The end of a paused output waits with it for the resume.
          std::unique_lock<std::mutex> lock(controls_->mutex);
          controls_->changed.wait(lock, [this] { return cancelled_ || !controls_->paused; });
          if (cancelled_)
            break;
          end_read_ = true;
        }
        hm::program::EndProgramHandoff(handoff_, GST_FLOW_EOS);
        break;
      }
      const GstClockTime timestamp = GST_BUFFER_PTS(GST_BUFFER_CAST(item));
      gst_mini_object_unref(item);
      {
        std::unique_lock<std::mutex> lock(controls_->mutex);
        controls_->changed.wait(
            lock, [this] { return cancelled_ || (!controls_->hold_pictures && !controls_->paused); });
        if (cancelled_)
          break;
        if (std::exchange(again_, false))
          sequence = 0;
      }
      taken_(sequence++, timestamp);
      controls_->Set([&] {
        ++controls_->taken;
        controls_->timestamps.push_back(timestamp);
      });
    }
    controls_->Set([this] { controls_->reading_ended = true; });
  }

  GstElement* const handoff_;
  GstElement* const element_;
  const std::shared_ptr<Controls> controls_;
  const ArchivePictureTaken taken_;
  // With the controls' mutex. The stream's end has been read: the output ends, and has nothing to pause.
  bool cancelled_ = false, end_read_ = false;
  // A thread is in Finish.
  std::atomic<bool> finishing_now_{false};
  // With the controls' mutex. A seek began: the next picture is counted as the first.
  bool again_ = false;
  std::thread reader_;
};

// What the test's openers saw and said.
struct Asked {
  std::mutex mutex;
  // The places asked for, in order, with the name of the element handed over, or the panorama's caps.
  std::vector<std::pair<guint, std::string>> program, stitched;
  // The pairs said, and how often the end was.
  std::vector<std::pair<uint64_t, GstClockTime>> pairs;
  int ends = 0;
  // The same count for a reader that may not wait: the bus's synchronous handler.
  std::atomic<int> ends_now{0};
  // How often the saying of the end has begun: counted before the mutex is asked for, so that a test that
  // holds the mutex can wait until the bin is saying the run's end out.
  std::atomic<int> ends_begun{0};
  // What happened, in order: `pair`, `end`.
  std::vector<std::string> log;
  // Told each time a pair is said.
  std::condition_variable pair_said;

  size_t Pairs() {
    std::lock_guard<std::mutex> lock(mutex);
    return pairs.size();
  }
  // Waits for the saying of so many pairs itself, and by no pace of this host: a host that is busy beside
  // the test can use up any time a wait by the clock is given. The two minutes only end a run in which the
  // pairs never come. True where exactly so many are said.
  bool PairsSaid(size_t count) {
    std::unique_lock<std::mutex> lock(mutex);
    pair_said.wait_for(lock, std::chrono::minutes(2), [&] { return pairs.size() >= count; });
    return pairs.size() == count;
  }
  int Ends() {
    std::lock_guard<std::mutex> lock(mutex);
    return ends;
  }
  size_t Opened() {
    std::lock_guard<std::mutex> lock(mutex);
    return program.size() + stitched.size();
  }
};

constexpr guint kPreview = 1, kProgram = 2, kStitched = 5, kCopy = 6, kMobile = 7;

// A configuration: a sink that discards in place 0 and the render sink in place 1; the Program archive,
// the stitched archive, the 4K copy and the mobile copy in the places the structural file has them; each
// enabled where the test asks; another source's archive and one behind the demux, which are not this bin's.
std::vector<NvDsSinkSubBinConfig> Sinks(std::initializer_list<guint> enabled) {
  std::vector<NvDsSinkSubBinConfig> sinks(10);
  sinks[0].type = NV_DS_SINK_FAKE;
  sinks[kPreview].type = NV_DS_SINK_RENDER_EGL;
  sinks[kProgram].type = NV_DS_SINK_ENCODE_FILE;
  sinks[kStitched].type = NV_DS_SINK_ENCODE_STITCHED_FILE;
  sinks[kCopy].type = NV_DS_SINK_ENCODE_PROGRAM_4K_FILE;
  sinks[kMobile].type = NV_DS_SINK_ENCODE_PROGRAM_MOBILE_FILE;
  for (const guint place : enabled)
    sinks[place].enable = TRUE;
  sinks[8].enable = TRUE;
  sinks[8].type = NV_DS_SINK_ENCODE_FILE;
  sinks[8].source_id = 1;
  sinks[9].enable = TRUE;
  sinks[9].type = NV_DS_SINK_ENCODE_FILE;
  sinks[9].link_to_demux = TRUE;
  return sinks;
}

// What the next graph is made with beyond its arguments (unit 30b): a closed bin, and what its maker asks as
// it goes up. A test sets it before it makes a graph; the graph takes it and leaves it as it was at first.
struct Making {
  bool closed = false;
  std::function<absl::Status()> going_up;
};
Making making;

// A bin in a pipeline behind stand-in sources: `program` pushes Program's pictures and `panorama` the
// stitched ones, where the bin takes them.
struct Graph {
  std::vector<NvDsSinkSubBinConfig> sinks;
  // A NvDsSinkBin is a hundred kilobytes: not on a thread's stack twice.
  std::unique_ptr<NvDsSinkBin> bin = std::make_unique<NvDsSinkBin>();
  std::shared_ptr<Asked> asked = std::make_shared<Asked>();
  // What the render sink's branch was asked for: the sink's place and the branch's name.
  std::vector<std::pair<guint, std::string>> preview_branches;
  std::map<guint, std::shared_ptr<Controls>> controls;
  // What an opener answers instead of an output, by place.
  std::map<guint, absl::Status> refused;
  // What the stitched opener brings for the panorama.
  enum class Brings {
    kABin, // a bin of a queue and the element its output reads, as the launcher's stitched branch is
    kNothing, // an output without an element
    kRefusesCaps, // the bin, with a pad that does not take the stream's caps
    kRefusesTheRest, // the bin, with a pad that does not take an event that is not sticky
    kNamedAsAChild, // the bin, under the name of a child the sinks have
    kNoPad, // the bin, without the pad `sink`
    kPadTaken, // the bin, with a pad `sink` that is linked from elsewhere once it has the stream's start
    kASink, // the element its output reads, by itself
  };
  Brings brings = Brings::kABin;
  // The pad that takes the element's pad for itself, for kPadTaken.
  GstPad* feeder = nullptr;
  // The places whose Program opener waits, once asked, until the test lets it answer.
  std::mutex hold_mutex;
  std::condition_variable hold_changed;
  std::set<guint> held;
  GstElement* pipeline = gst_pipeline_new(nullptr);
  GstElement* program = nullptr;
  GstElement* panorama = nullptr;
  // The stitched stand-in's element and the element its output reads, as the opener made them.
  GstElement* stitched_element = nullptr;
  GstElement* stitched_handoff = nullptr;
  absl::Status made;
  // What the pipeline said of its own state, and the errors, as they were posted.
  std::mutex said_mutex;
  std::vector<std::string> states;
  std::vector<std::string> errors;
  std::vector<GThread*> error_threads;
  // How often the run's end had been said out each time the pipeline's own end was posted.
  std::vector<int> ends_at_the_pipelines_end;
  // What a test does while an error is posted, on the thread that posts it, as an application's
  // synchronous handler runs there.
  std::function<void()> while_an_error_is_posted;
  // Set by the test: the next Program picture is the first of the place a seek came to. Asked for every
  // Program picture: how often.
  std::atomic<bool> first_of_a_place{false};
  std::atomic<int> first_asked{0};

  // `callbacks`: whether the bin is told where to say a pair and the end, and whom to ask whether a
  // picture is the first of the place a seek came to. `panorama_caps`: whether the panorama's stand-in
  // source says what its pictures are. `preview_words`: what the bin is told to call the render sink's
  // output; none: the bin's own words for it.
  explicit Graph(
      std::initializer_list<guint> enabled,
      bool callbacks = true,
      bool panorama_caps = true,
      const std::string& preview_words = "")
      : sinks(Sinks(enabled)) {
    for (const guint place : enabled)
      controls[place] = std::make_shared<Controls>();
    ArchiveSinksOutputs outputs;
    outputs.pending_events = 16;
    outputs.closed = making.closed;
    outputs.going_up = making.going_up;
    making = Making{};
    if (!preview_words.empty())
      outputs.preview_words = preview_words;
    outputs.open_program = [this](guint place, GstElement* handoff, ArchivePictureTaken taken)
        -> absl::StatusOr<std::unique_ptr<ArchiveOutput>> {
      {
        std::lock_guard<std::mutex> lock(asked->mutex);
        asked->program.emplace_back(place, Name(handoff));
      }
      {
        std::unique_lock<std::mutex> lock(hold_mutex);
        hold_changed.wait(lock, [&] { return held.count(place) == 0; });
      }
      if (refused.count(place)) {
        // An OK here stands for an opener that says it opened and hands back no output.
        if (refused.at(place).ok())
          return std::unique_ptr<ArchiveOutput>();
        return refused.at(place);
      }
      return std::unique_ptr<ArchiveOutput>(new StandIn(handoff, controls.at(place), std::move(taken), nullptr));
    };
    outputs.open_stitched = [this](guint place, const GstCaps* caps, ArchivePictureTaken taken)
        -> absl::StatusOr<std::unique_ptr<ArchiveOutput>> {
      {
        gchar* text = gst_caps_to_string(caps);
        std::lock_guard<std::mutex> lock(asked->mutex);
        asked->stitched.emplace_back(place, text);
        g_free(text);
      }
      if (refused.count(place)) {
        // An OK here stands for an opener that says it opened and hands back no output.
        if (refused.at(place).ok())
          return std::unique_ptr<ArchiveOutput>();
        return refused.at(place);
      }
      stitched_handoff = hm::program::NewProgramHandoffSink(16);
      if (brings == Brings::kASink) {
        stitched_element = GST_ELEMENT(gst_object_ref_sink(stitched_handoff));
      } else {
        // What the AMD launcher's stitched branch is to a graph: a bin of a queue and the element its
        // output reads, which prerolls unless told otherwise.
        stitched_element = GST_ELEMENT(gst_object_ref_sink(
            gst_bin_new(brings == Brings::kNamedAsAChild ? "sink_bin_queue" : "stitched_stand_in")));
        GstElement* queue = gst_element_factory_make("queue", nullptr);
        gst_bin_add_many(GST_BIN(stitched_element), queue, stitched_handoff, nullptr);
        gst_element_link(queue, stitched_handoff);
        if (brings != Brings::kNoPad) {
          GstPad* entry = gst_element_get_static_pad(queue, "sink");
          GstPad* pad = gst_ghost_pad_new("sink", entry);
          if (brings == Brings::kRefusesCaps)
            gst_pad_set_event_function(pad, TurnDownCaps);
          if (brings == Brings::kRefusesTheRest)
            gst_pad_set_event_function(pad, TurnDownTheRest);
          if (brings == Brings::kPadTaken) {
            // A bin unlinks an element's pads when it takes the element, so the pad is linked later: when
            // it is handed the stream's start, which is before the bin gives it the panorama's pad.
            feeder = GST_PAD(gst_object_ref_sink(gst_pad_new("feeder", GST_PAD_SRC)));
            gst_pad_set_event_function_full(pad, LinkedAtTheStart, feeder, nullptr);
          }
          gst_element_add_pad(stitched_element, pad);
          gst_object_unref(entry);
        }
      }
      // An opener that brings no element still has an output: the test keeps the element it did not hand
      // over. Of an element the bin is not to keep, the test keeps a reference of its own, to look at it
      // afterwards.
      if (KeepsElement() && brings != Brings::kNothing)
        gst_object_ref(stitched_element);
      return std::unique_ptr<ArchiveOutput>(new StandIn(
          stitched_handoff,
          controls.at(place),
          std::move(taken),
          brings == Brings::kNothing ? nullptr : stitched_element));
    };
    // The render sink's branch is a bin of its maker's: here a plain one, by the name asked for.
    outputs.preview_branch = [this](guint place, const char* name) {
      preview_branches.emplace_back(place, name);
      return gst_bin_new(name);
    };
    if (callbacks) {
      outputs.first_of_a_place = [this] {
        ++first_asked;
        return first_of_a_place.exchange(false);
      };
      outputs.pair_out = [asked = asked](uint64_t sequence, GstClockTime timestamp) {
        std::lock_guard<std::mutex> lock(asked->mutex);
        asked->pairs.emplace_back(sequence, timestamp);
        asked->log.push_back("pair");
        asked->pair_said.notify_all();
      };
      outputs.end_out = [asked = asked] {
        ++asked->ends_begun;
        std::lock_guard<std::mutex> lock(asked->mutex);
        ++asked->ends;
        asked->ends_now.store(asked->ends);
        asked->log.push_back("end");
      };
    }
    made = MakeArchiveSinks(sinks.size(), sinks.data(), bin.get(), 0, std::move(outputs));
    Expect(made.ok(), "the archives' bin: " + made.ToString());
    if (!made.ok())
      return;
    gst_bin_add(GST_BIN(pipeline), bin->bin);
    program = Source("video/x-raw(memory:NVMM),format=RGBA,width=16,height=16,framerate=25/1", "sink");
    if (ArchiveSinksTakeStitchedCanvas(bin.get()))
      panorama = Source(
          panorama_caps ? "video/x-raw(memory:NVMM),format=BGR10A2_LE,width=64,height=16,framerate=25/1" : nullptr,
          "stitched_sink");
    GstBus* bus = gst_element_get_bus(pipeline);
    gst_bus_set_sync_handler(bus, Said, this, nullptr);
    gst_object_unref(bus);
  }
  ~Graph() {
    LetGo();
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(pipeline);
    if (feeder) {
      if (GstPad* peer = gst_pad_get_peer(feeder)) {
        gst_pad_unlink(feeder, peer);
        gst_object_unref(peer);
      }
      gst_object_unref(feeder);
    }
    if (KeepsElement() && stitched_element)
      gst_object_unref(stitched_element);
  }

  // Whether the test keeps the element the stitched opener made: where the bin is not to keep it.
  bool KeepsElement() const {
    return brings != Brings::kABin && brings != Brings::kASink && brings != Brings::kRefusesTheRest;
  }

  // A Program opener that waits, and the test's word that every opener may answer.
  void Hold(guint place) {
    std::lock_guard<std::mutex> lock(hold_mutex);
    held.insert(place);
  }
  void LetGo() {
    {
      std::lock_guard<std::mutex> lock(hold_mutex);
      held.clear();
    }
    hold_changed.notify_all();
  }

  // A pad that takes every event but the stream's caps, and one that takes every event but one that is
  // not sticky.
  static gboolean TurnDown(GstPad* pad, GstObject* parent, GstEvent* event, bool this_one) {
    if (turned_down.load() > 0)
      ++after_turned_down;
    if (this_one) {
      ++turned_down;
      gst_event_unref(event);
      return FALSE;
    }
    return gst_pad_event_default(pad, parent, event);
  }
  static gboolean TurnDownCaps(GstPad* pad, GstObject* parent, GstEvent* event) {
    return TurnDown(pad, parent, event, GST_EVENT_TYPE(event) == GST_EVENT_CAPS);
  }
  static gboolean TurnDownTheRest(GstPad* pad, GstObject* parent, GstEvent* event) {
    return TurnDown(pad, parent, event, !GST_EVENT_IS_STICKY(event));
  }
  // A pad that another pad links itself to when the stream's start comes.
  static gboolean LinkedAtTheStart(GstPad* pad, GstObject* parent, GstEvent* event) {
    if (GST_EVENT_TYPE(event) == GST_EVENT_STREAM_START)
      Expect(gst_pad_link(GST_PAD(pad->eventdata), pad) == GST_PAD_LINK_OK, "the test links the element's pad itself");
    return gst_pad_event_default(pad, parent, event);
  }

  GstElement* Source(const char* caps_text, const char* pad) {
    GstElement* source = gst_element_factory_make("appsrc", nullptr);
    g_object_set(source, "format", GST_FORMAT_TIME, nullptr);
    if (caps_text) {
      GstCaps* caps = gst_caps_from_string(caps_text);
      g_object_set(source, "caps", caps, nullptr);
      gst_caps_unref(caps);
    }
    gst_bin_add(GST_BIN(pipeline), source);
    Expect(
        gst_element_link_pads(source, "src", bin->bin, pad),
        std::string("a stand-in source feeds the pad `") + pad + "`");
    return source;
  }

  static GstBusSyncReply Said(GstBus*, GstMessage* message, gpointer data) {
    Graph* graph = static_cast<Graph*>(data);
    bool an_error = false;
    {
      std::lock_guard<std::mutex> lock(graph->said_mutex);
      if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_STATE_CHANGED &&
          GST_MESSAGE_SRC(message) == GST_OBJECT(graph->pipeline)) {
        GstState from, to;
        gst_message_parse_state_changed(message, &from, &to, nullptr);
        graph->states.push_back(std::string(gst_element_state_get_name(from)) + ">" + gst_element_state_get_name(to));
      } else if (
          GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS && GST_MESSAGE_SRC(message) == GST_OBJECT(graph->pipeline)) {
        graph->ends_at_the_pipelines_end.push_back(graph->asked->ends_now.load());
      } else if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR) {
        GError* error = nullptr;
        gst_message_parse_error(message, &error, nullptr);
        graph->errors.push_back(Name(GST_MESSAGE_SRC(message)) + ": " + (error ? error->message : ""));
        // A synchronous handler runs on the thread that posts.
        graph->error_threads.push_back(g_thread_self());
        g_clear_error(&error);
        an_error = true;
      }
    }
    if (an_error && graph->while_an_error_is_posted)
      graph->while_an_error_is_posted();
    return GST_BUS_PASS;
  }
  // The thread each error was posted on.
  std::vector<GThread*> ErrorThreads() {
    std::lock_guard<std::mutex> lock(said_mutex);
    return error_threads;
  }
  std::vector<std::string> States() {
    std::lock_guard<std::mutex> lock(said_mutex);
    return states;
  }
  std::vector<int> EndsAtThePipelinesEnd() {
    std::lock_guard<std::mutex> lock(said_mutex);
    return ends_at_the_pipelines_end;
  }
  std::vector<std::string> Errors() {
    std::lock_guard<std::mutex> lock(said_mutex);
    return errors;
  }

  bool Play() {
    const bool playing = gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE;
    Expect(playing, "the graph plays");
    return playing;
  }
  void Push(GstElement* source, GstClockTime timestamp) {
    GstBuffer* buffer = gst_buffer_new_allocate(nullptr, 16, nullptr);
    GST_BUFFER_PTS(buffer) = timestamp;
    Expect(gst_app_src_push_buffer(GST_APP_SRC(source), buffer) == GST_FLOW_OK, "a picture is taken from the test");
  }
  void End(GstElement* source) {
    Expect(gst_app_src_end_of_stream(GST_APP_SRC(source)) == GST_FLOW_OK, "the test ends a stream");
  }
  // An event sent down from a stand-in source on the test's own thread, while the source waits for the
  // test's next picture: it has been through the bin's pad when the call returns.
  bool PushNow(GstElement* source, GstEvent* event) {
    GstPad* pad = gst_element_get_static_pad(source, "src");
    const bool taken = gst_pad_push_event(pad, event);
    gst_object_unref(pad);
    return taken;
  }
  // A picture sent down from a stand-in source on the test's own thread, while the source waits for the
  // test's next picture, behind a segment of the test's where the source has sent none yet: it has been
  // through the bin's pad when the call returns. The source's stream has started.
  GstFlowReturn PushPictureNow(GstElement* source, GstClockTime timestamp) {
    GstPad* pad = gst_element_get_static_pad(source, "src");
    if (!Sticky(pad, GST_EVENT_SEGMENT)) {
      GstSegment segment;
      gst_segment_init(&segment, GST_FORMAT_TIME);
      gst_pad_push_event(pad, gst_event_new_segment(&segment));
    }
    GstBuffer* buffer = gst_buffer_new_allocate(nullptr, 16, nullptr);
    GST_BUFFER_PTS(buffer) = timestamp;
    const GstFlowReturn flow = gst_pad_push(pad, buffer);
    gst_object_unref(pad);
    return flow;
  }
  // The bin's pad for the panorama. The caller's reference.
  GstPad* Canvas() {
    return gst_element_get_static_pad(bin->bin, "stitched_sink");
  }
  // Whether a stream has started: its caps are at the bin's pad `name`, behind its start.
  bool Started(const char* name) {
    GstPad* pad = gst_element_get_static_pad(bin->bin, name);
    const bool started = pad && Until([&] { return Sticky(pad, GST_EVENT_CAPS); });
    if (pad)
      gst_object_unref(pad);
    return started;
  }
  bool PanoramaStarted() {
    return Started("stitched_sink");
  }
  // How many outputs of each kind were asked for.
  size_t ProgramAsked() {
    std::lock_guard<std::mutex> lock(asked->mutex);
    return asked->program.size();
  }
  size_t StitchedAsked() {
    std::lock_guard<std::mutex> lock(asked->mutex);
    return asked->stitched.size();
  }
  // Whether the pad for the panorama has an element behind it.
  bool CanvasHasTarget() {
    GstPad* canvas = Canvas();
    GstPad* target = canvas ? gst_ghost_pad_get_target(GST_GHOST_PAD(canvas)) : nullptr;
    const bool has = target != nullptr;
    if (target)
      gst_object_unref(target);
    if (canvas)
      gst_object_unref(canvas);
    return has;
  }
  // The pipeline's end on the bus within `milliseconds`, behind any error that is there before it.
  bool EndedBehindErrors(int milliseconds) {
    GstBus* bus = gst_element_get_bus(pipeline);
    GstMessage* message = gst_bus_timed_pop_filtered(bus, milliseconds * GST_MSECOND, GST_MESSAGE_EOS);
    if (message)
      gst_message_unref(message);
    gst_object_unref(bus);
    return message != nullptr;
  }
  // The pipeline's end on the bus within `milliseconds`: true for the end, false for none or an error.
  bool Ended(int milliseconds) {
    GstBus* bus = gst_element_get_bus(pipeline);
    GstMessage* message = gst_bus_timed_pop_filtered(
        bus, milliseconds * GST_MSECOND, GstMessageType(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
    const bool ended = message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS;
    if (message)
      gst_message_unref(message);
    gst_object_unref(bus);
    return ended;
  }
  Controls& At(guint place) {
    return *controls.at(place);
  }
};

constexpr GstClockTime kFrame = 40 * GST_MSECOND;

std::string NotYet(const std::string& what) {
  return "The AMD application does not yet support " + what + " (create_sink_bin)";
}

void TestTheBin() {
  Graph graph({kProgram, kStitched, kCopy, kMobile});
  if (!graph.made.ok())
    return;
  const NvDsSinkBin& bin = *graph.bin;
  Expect(
      GST_IS_BIN(bin.bin) && Name(bin.bin) == "sink_bin" &&
          std::string(G_OBJECT_TYPE_NAME(bin.bin)) == "HmAmdArchiveSinks",
      "the bin, of the side's own class");
  Expect(Name(bin.queue) == "sink_bin_queue" && Name(bin.tee) == "sink_bin_tee", "its queue and its tee");
  const auto says = [&](const char* key) {
    const gchar* value = gst_element_class_get_metadata(GST_ELEMENT_GET_CLASS(bin.bin), key);
    return std::string(value ? value : "");
  };
  Expect(
      says(GST_ELEMENT_METADATA_LONGNAME) == "AMD archive sinks" && says(GST_ELEMENT_METADATA_KLASS) == "Sink/Video" &&
          says(GST_ELEMENT_METADATA_DESCRIPTION) ==
              "Hands Program's pictures and the stitched panorama to the archives' outputs" &&
          says(GST_ELEMENT_METADATA_AUTHOR) == "HStream",
      "the class says what it is: " + says(GST_ELEMENT_METADATA_LONGNAME) + ", " + says(GST_ELEMENT_METADATA_KLASS));
  // The builder keeps no reference of a pad it looked at: each has its element's alone.
  Expect(
      PadReferences(bin.bin, "sink") == 1 && PadReferences(bin.queue, "sink") == 1,
      "the bin's pad `sink` and its queue's have their elements' references alone: " +
          std::to_string(PadReferences(bin.bin, "sink")) + " and " + std::to_string(PadReferences(bin.queue, "sink")));
  Expect(Property<gboolean>(bin.tee, "allow-not-linked") == TRUE, "the tee takes a branch that is not linked");
  Expect(bin.num_bins == 4, "four branches are counted: " + std::to_string(bin.num_bins));
  // A pipeline ends when each of its sinks has ended, and takes a bin for a sink by this flag.
  Expect(GST_OBJECT_FLAG_IS_SET(bin.bin, GST_ELEMENT_FLAG_SINK), "the bin is a sink to the bin that takes it");
  Expect(!bin.stitched_queue && !bin.stitched_tee, "no member for the stitched canvas: the pad says it");
  GstPad* input = gst_element_get_static_pad(bin.bin, "sink");
  Expect(input && GST_IS_GHOST_PAD(input), "the pad `sink`");
  if (input)
    gst_object_unref(input);
  GstPad* canvas = gst_element_get_static_pad(bin.bin, "stitched_sink");
  Expect(canvas && GST_IS_GHOST_PAD(canvas), "the pad `stitched_sink`");
  if (canvas) {
    GstPad* target = gst_ghost_pad_get_target(GST_GHOST_PAD(canvas));
    Expect(!target, "which has no target before a panorama comes");
    if (target)
      gst_object_unref(target);
    const int references = GST_OBJECT_REFCOUNT_VALUE(canvas);
    Expect(
        ArchiveSinksTakeStitchedCanvas(&bin) && ArchiveSinksTakeStitchedCanvas(&bin) &&
            GST_OBJECT_REFCOUNT_VALUE(canvas) == references,
        "asking whether the sinks take the stitched canvas keeps no reference of the pad");
    gst_object_unref(canvas);
  }
  Expect(ArchiveSinksTakeStitchedCanvas(&bin), "the sinks take the stitched canvas");
  for (const guint place : {kProgram, kCopy, kMobile}) {
    const NvDsSinkBinSubBin& branch = bin.sub_bins[place];
    const std::string number = std::to_string(place);
    Expect(
        Name(branch.bin) == "sink_sub_bin" + number && Name(branch.queue) == "sink_sub_bin_queue" + number &&
            Name(branch.sink) == "sink_sub_bin_sink" + number,
        "the branch of place " + number + ", named by it");
    if (!branch.bin || !branch.queue || !branch.sink)
      continue;
    Expect(
        std::string(G_OBJECT_TYPE_NAME(branch.sink)) == "ProgramHandoffSink",
        "its sink is the element an output of the launcher's reads");
    Expect(
        PadReferences(branch.queue, "sink") == 1,
        "its queue's pad has its element's reference alone: " + std::to_string(PadReferences(branch.queue, "sink")));
    Expect(
        Property<guint>(branch.queue, "max-size-buffers") == 1 &&
            Property<guint>(branch.queue, "max-size-bytes") == 0 &&
            Property<guint64>(branch.queue, "max-size-time") == 0,
        "its queue holds one picture");
    Expect(
        gst_object_has_as_ancestor(GST_OBJECT(branch.sink), GST_OBJECT(branch.bin)) &&
            gst_object_has_as_ancestor(GST_OBJECT(branch.queue), GST_OBJECT(branch.bin)) &&
            GST_OBJECT_PARENT(branch.bin) == GST_OBJECT(bin.bin),
        "its queue and its sink are in the branch, and the branch in the bin");
    Expect(
        !branch.transform && !branch.cap_filter && !branch.batch_demux && !branch.enc_caps_filter && !branch.encoder &&
            !branch.codecparse && !branch.mux && !branch.rtppay_or_flvmux && !branch.watch_playout,
        "the branch has no encoder in the graph");
    Expect(Property<gboolean>(branch.sink, "sync") == FALSE, "a sink whose sync is 0 keeps no clock");
    Expect(
        Property<gboolean>(branch.sink, "async") == FALSE,
        "an archive's element waits for no picture at a change of state, in a bin without a render sink too");
  }
  // The stitched archive's place has no branch until a panorama comes; nor has a place that is not this bin's.
  for (const guint place : {0u, kStitched, 8u, 9u})
    Expect(
        !bin.sub_bins[place].bin && !bin.sub_bins[place].queue && !bin.sub_bins[place].sink,
        "no branch in place " + std::to_string(place));
  Expect(graph.asked->Opened() == 0, "no output is opened when the bin is made");

  // The sink's sync reaches its branch's element, and its encoder's settings as NVIDIA's builder writes it.
  auto sinks = Sinks({kProgram, kStitched, kCopy});
  sinks[kCopy].sync = 1;
  sinks[kStitched].sync = 1;
  auto timed = std::make_unique<NvDsSinkBin>();
  ArchiveSinksOutputs outputs;
  outputs.pending_events = 16;
  outputs.open_program = [](guint, GstElement*, ArchivePictureTaken) { return absl::UnavailableError("not asked"); };
  outputs.open_stitched = [](guint, const GstCaps*, ArchivePictureTaken) {
    return absl::UnavailableError("not asked");
  };
  Expect(
      MakeArchiveSinks(sinks.size(), sinks.data(), timed.get(), 0, outputs).ok(),
      "a bin with a sink that keeps the clock");
  if (timed->bin) {
    gst_object_ref_sink(timed->bin);
    Expect(
        Property<gboolean>(timed->sub_bins[kCopy].sink, "sync") == TRUE &&
            Property<gboolean>(timed->sub_bins[kProgram].sink, "sync") == FALSE,
        "the sink's sync on its branch's element");
    Expect(
        sinks[kCopy].encoder_config.sync == 1 && sinks[kProgram].encoder_config.sync == 0 &&
            sinks[kStitched].encoder_config.sync == 1,
        "the sink's sync in its encoder's settings");
    Expect(sinks[8].encoder_config.sync == 0 && sinks[0].encoder_config.sync == 0, "and in no other sink's");
    gst_object_unref(timed->bin);
  }
  // A bin without a stitched archive has no pad for the canvas; a bin never made has nothing.
  Graph program({kProgram});
  if (program.made.ok()) {
    Expect(!ArchiveSinksTakeStitchedCanvas(program.bin.get()), "a bin of Program archives takes no stitched canvas");
    Expect(!gst_element_get_static_pad(program.bin->bin, "stitched_sink"), "and has no pad for it");
    Expect(program.bin->num_bins == 1, "one branch is counted");
  }
  const auto never = std::make_unique<NvDsSinkBin>();
  Expect(!ArchiveSinksTakeStitchedCanvas(never.get()), "a bin never made takes no stitched canvas");
  Expect(!ArchiveSinksTakeStitchedCanvas(nullptr), "nor does no bin");
}

void TestAStitchedArchiveAlone() {
  for (const bool first : {false, true}) {
    // The stitched archive in place 5, or in place 0: Program's pictures are dropped in the first place
    // that is not an archive's.
    std::vector<NvDsSinkSubBinConfig> sinks(4);
    const guint stitched = first ? 0 : 3;
    sinks[stitched].enable = TRUE;
    sinks[stitched].type = NV_DS_SINK_ENCODE_STITCHED_FILE;
    auto bin = std::make_unique<NvDsSinkBin>();
    ArchiveSinksOutputs outputs;
    outputs.open_stitched = [](guint, const GstCaps*, ArchivePictureTaken) {
      return absl::UnavailableError("not asked");
    };
    const auto made = MakeArchiveSinks(sinks.size(), sinks.data(), bin.get(), 0, outputs);
    Expect(made.ok(), "a bin for a stitched archive alone: " + made.ToString());
    if (!made.ok())
      continue;
    gst_object_ref_sink(bin->bin);
    const guint place = first ? 1 : 0;
    const std::string number = std::to_string(place);
    const NvDsSinkBinSubBin& branch = bin->sub_bins[place];
    Expect(
        Name(branch.bin) == "sink_sub_bin" + number && Name(branch.queue) == "sink_sub_bin_queue" + number &&
            Name(branch.sink) == "sink_sub_bin_sink" + number,
        "Program's pictures have a branch in place " + number);
    if (branch.sink) {
      GstElementFactory* factory = gst_element_get_factory(branch.sink);
      Expect(factory && Name(factory) == "fakesink", "whose sink discards");
      Expect(
          Property<gboolean>(branch.sink, "enable-last-sample") == FALSE &&
              Property<gboolean>(branch.sink, "sync") == FALSE && Property<gboolean>(branch.sink, "async") == FALSE &&
              Property<gboolean>(branch.sink, "qos") == FALSE,
          "keeps no picture and no clock, and does not wait for one");
      Expect(
          PadReferences(branch.sink, "sink") == 1 && PadReferences(branch.queue, "sink") == 1,
          "its pad and its queue's have their elements' references alone: " +
              std::to_string(PadReferences(branch.sink, "sink")) + " and " +
              std::to_string(PadReferences(branch.queue, "sink")));
    }
    Expect(!bin->sub_bins[stitched].bin && !bin->sub_bins[stitched].sink, "the stitched archive's place has no branch");
    Expect(bin->num_bins == 2, "two branches are counted");
    Expect(ArchiveSinksTakeStitchedCanvas(bin.get()), "the sinks take the stitched canvas");
    gst_object_unref(bin->bin);
  }
}

void TestRefused() {
  const auto refused = [](std::vector<NvDsSinkSubBinConfig> sinks, guint index, const std::string& words) {
    auto bin = std::make_unique<NvDsSinkBin>();
    ArchiveSinksOutputs outputs;
    outputs.pending_events = 16;
    outputs.open_program = [](guint, GstElement*, ArchivePictureTaken) { return absl::UnavailableError("not asked"); };
    outputs.open_stitched = [](guint, const GstCaps*, ArchivePictureTaken) {
      return absl::UnavailableError("not asked");
    };
    const auto made = MakeArchiveSinks(sinks.size(), sinks.data(), bin.get(), index, outputs);
    Expect(absl::IsUnimplemented(made) && made.message() == NotYet(words), words + ": " + made.ToString());
    const auto none = std::make_unique<NvDsSinkBin>();
    Expect(std::memcmp(bin.get(), none.get(), sizeof(NvDsSinkBin)) == 0, words + ": the bin is as it was");
  };
  refused(Sinks({}), 0, "a source without a sink");
  // Source 2 has no sink at all; source 1's is an archive, which is made.
  refused(Sinks({kProgram}), 2, "a source without a sink");
  refused(Sinks({0}), 0, "a sink of type 1");
  refused(Sinks({0, kProgram}), 0, "a sink of type 1");
  auto sinks = Sinks({kProgram, kCopy});
  sinks[kCopy].type = NV_DS_SINK_WEBRTC;
  refused(sinks, 0, "a sink of type 7");
  sinks = Sinks({kProgram, kCopy});
  sinks[kCopy].type = NV_DS_SINK_RENDER_DRM;
  refused(sinks, 0, "a sink of type 5");
  // A sink that discards is the bin's beside a render sink alone.
  refused(Sinks({0, kStitched}), 0, "a sink of type 1");
  sinks = Sinks({kPreview, kCopy});
  sinks[kCopy].type = NV_DS_SINK_RENDER_EGL;
  refused(sinks, 0, "more than one render sink for a source");
  sinks = Sinks({kStitched, kCopy});
  sinks[kCopy].type = NV_DS_SINK_ENCODE_STITCHED_FILE;
  refused(sinks, 0, "more than one stitched archive for a source");

  // What is missing.
  auto all = Sinks({kProgram, kStitched});
  auto bin = std::make_unique<NvDsSinkBin>();
  const auto none = std::make_unique<NvDsSinkBin>();
  ArchiveSinksOutputs outputs;
  outputs.pending_events = 16;
  outputs.open_program = [](guint, GstElement*, ArchivePictureTaken) { return absl::UnavailableError("not asked"); };
  outputs.open_stitched = [](guint, const GstCaps*, ArchivePictureTaken) {
    return absl::UnavailableError("not asked");
  };
  const auto invalid = [](const absl::Status& made, const std::string& words) {
    return absl::IsInvalidArgument(made) && made.message() == words;
  };
  const std::string no_place = "The archive sinks were asked for without their configuration or their place";
  const std::string no_outputs =
      "The archive sinks were asked for without the outputs of the archives the configuration enables";
  Expect(invalid(MakeArchiveSinks(all.size(), nullptr, bin.get(), 0, outputs), no_place), "no configuration");
  Expect(invalid(MakeArchiveSinks(all.size(), all.data(), nullptr, 0, outputs), no_place), "no place for the bin");
  auto without = outputs;
  without.open_program = nullptr;
  Expect(
      invalid(MakeArchiveSinks(all.size(), all.data(), bin.get(), 0, without), no_outputs),
      "a Program archive without what opens its output");
  without = outputs;
  without.open_stitched = nullptr;
  Expect(
      invalid(MakeArchiveSinks(all.size(), all.data(), bin.get(), 0, without), no_outputs),
      "a stitched archive without what opens its output");
  without = outputs;
  without.pending_events = 0;
  Expect(
      invalid(MakeArchiveSinks(all.size(), all.data(), bin.get(), 0, without), no_outputs),
      "a Program archive's element with no room for an event");
  // A render sink without what makes its branch's bin, without what opens its output, and with no room
  // for an event.
  auto window = Sinks({kPreview});
  Expect(
      invalid(MakeArchiveSinks(window.size(), window.data(), bin.get(), 0, outputs), no_outputs),
      "a render sink without the bin of its branch");
  auto with_branch = outputs;
  with_branch.preview_branch = [](guint, const char* name) { return gst_bin_new(name); };
  without = with_branch;
  without.open_program = nullptr;
  Expect(
      invalid(MakeArchiveSinks(window.size(), window.data(), bin.get(), 0, without), no_outputs),
      "a render sink without what opens its output");
  without = with_branch;
  without.pending_events = 0;
  Expect(
      invalid(MakeArchiveSinks(window.size(), window.data(), bin.get(), 0, without), no_outputs),
      "a render sink's element with no room for an event");
  Expect(std::memcmp(bin.get(), none.get(), sizeof(NvDsSinkBin)) == 0, "the bin is as it was after each");
  // A branch whose bin was not handed over, or that is no bin: nothing is made, and what was handed over
  // is let go of.
  for (const bool handed : {false, true}) {
    GWeakRef seen;
    g_weak_ref_init(&seen, nullptr);
    auto broken = outputs;
    broken.preview_branch = [&](guint, const char*) -> GstElement* {
      if (!handed)
        return nullptr;
      GstElement* element = gst_element_factory_make("identity", nullptr);
      g_weak_ref_set(&seen, element);
      return element;
    };
    auto beside = Sinks({kPreview, kProgram});
    const absl::Status made = MakeArchiveSinks(beside.size(), beside.data(), bin.get(), 0, broken);
    Expect(
        absl::IsInternal(made) && made.message() == "Could not make the sinks' bin for the archives",
        std::string("a render sink's branch that is ") + (handed ? "no bin" : "not handed over") + ": " +
            made.ToString());
    Expect(std::memcmp(bin.get(), none.get(), sizeof(NvDsSinkBin)) == 0, "the bin is as it was");
    gpointer left = g_weak_ref_get(&seen);
    Expect(!left, "what was handed over has gone");
    if (left)
      g_object_unref(left);
    g_weak_ref_clear(&seen);
  }
  // A configuration without a stitched archive needs nothing that opens one.
  auto program_alone = Sinks({kProgram});
  without = outputs;
  without.open_stitched = nullptr;
  auto alone = std::make_unique<NvDsSinkBin>();
  Expect(
      MakeArchiveSinks(program_alone.size(), program_alone.data(), alone.get(), 0, without).ok(),
      "a bin without a stitched archive is made without what opens one");
  if (alone->bin)
    gst_object_unref(gst_object_ref_sink(alone->bin));
  // Source 1 has an archive of its own: its bin is made from the same configuration.
  auto other = std::make_unique<NvDsSinkBin>();
  Expect(
      MakeArchiveSinks(all.size(), all.data(), other.get(), 1, outputs).ok(),
      "another source's archive is its own bin's");
  if (other->bin) {
    gst_object_ref_sink(other->bin);
    Expect(
        Name(other->sub_bins[8].bin) == "sink_sub_bin8" && !other->sub_bins[kProgram].bin, "with its own branch alone");
    gst_object_unref(other->bin);
  }
  // A configuration longer than the application's own: a sink past its last place is not this bin's.
  std::vector<NvDsSinkSubBinConfig> longer(MAX_SINK_BINS + 1);
  for (const guint place : {kProgram, guint{MAX_SINK_BINS}}) {
    longer[place].enable = TRUE;
    longer[place].type = NV_DS_SINK_ENCODE_FILE;
  }
  auto first = std::make_unique<NvDsSinkBin>();
  Expect(
      MakeArchiveSinks(longer.size(), longer.data(), first.get(), 0, outputs).ok() && first->num_bins == 1,
      "a sink past the application's last place is not counted: " + std::to_string(first->num_bins));
  if (first->bin)
    gst_object_unref(gst_object_ref_sink(first->bin));
}

// A bin whose own elements cannot be made: the registry is without the factory of each in turn. Nothing is
// made, the place for the bin is as it was, and the status says so.
void TestElementsThatCannotBeMade() {
  GstRegistry* registry = gst_registry_get();
  const auto without = [&](const char* factory, std::vector<NvDsSinkSubBinConfig> sinks) {
    const std::string what = std::string("without the factory `") + factory + "`";
    GstPluginFeature* feature = gst_registry_lookup_feature(registry, factory);
    Expect(feature != nullptr, what + ": the registry has it to begin with");
    if (!feature)
      return;
    gst_registry_remove_feature(registry, feature);
    auto bin = std::make_unique<NvDsSinkBin>();
    const auto none = std::make_unique<NvDsSinkBin>();
    ArchiveSinksOutputs outputs;
    outputs.pending_events = 16;
    outputs.open_program = [](guint, GstElement*, ArchivePictureTaken) { return absl::UnavailableError("not asked"); };
    outputs.open_stitched = [](guint, const GstCaps*, ArchivePictureTaken) {
      return absl::UnavailableError("not asked");
    };
    // What the bin is given goes with the bin that could not be made.
    auto given = std::make_shared<int>(0);
    outputs.end_out = [given] {};
    const auto made = MakeArchiveSinks(sinks.size(), sinks.data(), bin.get(), 0, outputs);
    gst_registry_add_feature(registry, feature);
    gst_object_unref(feature);
    Expect(
        absl::IsInternal(made) && made.message() == "Could not make the sinks' bin for the archives",
        what + " the bin cannot be made: " + made.ToString());
    Expect(std::memcmp(bin.get(), none.get(), sizeof(NvDsSinkBin)) == 0, what + " the place for the bin is as it was");
    outputs = ArchiveSinksOutputs();
    Expect(given.use_count() == 1, what + " nothing of the bin is left: " + std::to_string(given.use_count()));
    GstElement* again = gst_element_factory_make(factory, nullptr);
    Expect(again != nullptr, what + ": the test put the factory back");
    if (again)
      gst_object_unref(gst_object_ref_sink(again));
  };
  // The bin's queue and each branch's; the bin's tee; and the sink that drops Program's pictures where the
  // stitched archive is the only one.
  without("queue", Sinks({kProgram, kStitched}));
  without("tee", Sinks({kProgram, kStitched}));
  without("queue", Sinks({kStitched}));
  without("tee", Sinks({kStitched}));
  without("fakesink", Sinks({kStitched}));
}

// Two Program archives: when their outputs open, when a pair is said, and when the end goes out.
void TestTwoProgramArchives() {
  Graph graph({kProgram, kCopy});
  if (!graph.made.ok() || !graph.Play())
    return;
  g_usleep(100000);
  Expect(graph.asked->Opened() == 0, "a playing graph without a picture has opened no output");
  // The 4K copy's output takes no picture yet.
  graph.At(kCopy).Set([&] { graph.At(kCopy).hold_pictures = true; });
  for (unsigned picture = 0; picture < 3; ++picture)
    graph.Push(graph.program, picture * kFrame);
  Expect(Until([&] { return graph.At(kProgram).Taken() == 3; }), "the Program archive's output takes three pictures");
  {
    std::lock_guard<std::mutex> lock(graph.asked->mutex);
    Expect(
        graph.asked->program.size() == 2 &&
            graph.asked->program[0] == std::make_pair(kProgram, std::string("sink_sub_bin_sink2")) &&
            graph.asked->program[1] == std::make_pair(kCopy, std::string("sink_sub_bin_sink6")),
        "each output was opened once, in the order of the places, with its branch's element");
  }
  g_usleep(150000);
  Expect(
      graph.asked->Pairs() == 0 && graph.At(kCopy).Taken() == 0,
      "no pair is out while one output has taken no picture");
  graph.At(kCopy).Set([&] { graph.At(kCopy).hold_pictures = false; });
  Expect(Until([&] { return graph.asked->Pairs() == 3; }), "three pairs are out once the last output has taken them");
  {
    std::lock_guard<std::mutex> lock(graph.asked->mutex);
    bool in_order = graph.asked->pairs.size() == 3;
    for (size_t pair = 0; in_order && pair < 3; ++pair)
      in_order = graph.asked->pairs[pair].first == pair && graph.asked->pairs[pair].second == pair * kFrame;
    Expect(in_order, "the pairs in order, each with its picture's timestamp");
  }
  Expect(
      graph.At(kProgram).before_first_picture == std::vector<std::string>({"stream-start", "caps", "segment"}),
      "an output reads the stream's start before its first picture, though it opened after it");

  // The end: kept back until both outputs are whole.
  graph.At(kProgram).Set([&] { graph.At(kProgram).hold_finish = true; });
  graph.End(graph.program);
  Expect(
      Until([&] {
        return graph.At(kProgram).Get<bool>([&] { return graph.At(kProgram).finishes == 1; }) &&
            graph.At(kCopy).Get<bool>([&] { return graph.At(kCopy).finishes == 1; });
      }),
      "each output is asked to finish, once");
  Expect(!graph.Ended(300), "the pipeline's end waits while an output is not whole");
  Expect(graph.asked->Ends() == 0, "and the end is not said out");
  graph.At(kProgram).Set([&] { graph.At(kProgram).hold_finish = false; });
  Expect(graph.Ended(10000), "the pipeline's end comes once every output is whole");
  Expect(graph.asked->Ends() == 1, "the end is said out, once");
  {
    std::lock_guard<std::mutex> lock(graph.asked->mutex);
    Expect(!graph.asked->log.empty() && graph.asked->log.back() == "end", "after the last pair");
  }
  Expect(graph.Errors().empty(), "no error was said");
  // Going down after the end: whole outputs are not given up, and they go with the pipeline's stop.
  Expect(gst_element_set_state(graph.pipeline, GST_STATE_NULL) == GST_STATE_CHANGE_SUCCESS, "the graph stops");
  for (const guint place : {kProgram, kCopy})
    Expect(
        graph.At(place).Get<bool>(
            [&] { return graph.At(place).cancels == 0 && graph.At(place).finishes == 1 && graph.At(place).destroyed; }),
        "the output of place " + std::to_string(place) + " was finished once, not given up, and is gone");
  // A bin that has run is not started again: its outputs wrote their files. It says so on the bus.
  Expect(
      gst_element_set_state(graph.pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE,
      "a bin that has gone down is not started again");
  const auto said = graph.Errors();
  Expect(
      said.size() == 1 &&
          said[0] == "sink_bin: These archive sinks have run: a pipeline makes its sinks again for another run",
      "and says why: " + (said.empty() ? std::string("nothing") : said[0]));
}

// The render sink's branch is Program's preview: a branch like an archive's, in a bin its maker hands over,
// whose output is one more of the bin's. A sink that discards may stand beside it.
void TestAPreview() {
  {
    // What the bin is made of.
    auto sinks = Sinks({0, kPreview, kProgram});
    sinks[kPreview].sync = 1;
    auto bin = std::make_unique<NvDsSinkBin>();
    std::vector<std::pair<guint, std::string>> asked;
    GstElement* handed = nullptr;
    ArchiveSinksOutputs outputs;
    outputs.pending_events = 16;
    outputs.open_program = [](guint, GstElement*, ArchivePictureTaken) { return absl::UnavailableError("not asked"); };
    outputs.preview_branch = [&](guint place, const char* name) {
      asked.emplace_back(place, name);
      handed = gst_bin_new(name);
      return handed;
    };
    const absl::Status made = MakeArchiveSinks(sinks.size(), sinks.data(), bin.get(), 0, outputs);
    Expect(made.ok(), "a bin with a render sink, a sink that discards and an archive: " + made.ToString());
    if (made.ok()) {
      gst_object_ref_sink(bin->bin);
      Expect(
          asked == std::vector<std::pair<guint, std::string>>{{kPreview, "sink_sub_bin1"}},
          "the branch's bin is asked for once, for the render sink's place, by the branch's name");
      const NvDsSinkBinSubBin& branch = bin->sub_bins[kPreview];
      Expect(
          branch.bin == handed && Name(branch.queue) == "sink_sub_bin_queue1" &&
              Name(branch.sink) == "sink_sub_bin_sink1",
          "the render sink's branch is the bin that was handed over, with a queue and the element its output reads");
      if (branch.bin && branch.queue && branch.sink) {
        Expect(
            GST_OBJECT_PARENT(branch.queue) == GST_OBJECT(handed) &&
                GST_OBJECT_PARENT(branch.sink) == GST_OBJECT(handed) &&
                GST_OBJECT_PARENT(handed) == GST_OBJECT(bin->bin),
            "filled as a branch is, and the sinks' own");
        Expect(Property<guint>(branch.queue, "max-size-buffers") == 1, "its queue holds one picture");
        Expect(
            !gst_element_get_factory(branch.sink) &&
                std::string(G_OBJECT_TYPE_NAME(branch.sink)) == G_OBJECT_TYPE_NAME(bin->sub_bins[kProgram].sink),
            "its element is the one an archive's output reads");
        Expect(
            Property<gboolean>(branch.sink, "sync") == FALSE,
            "the preview's branch keeps no clock, whatever its sink's sync says");
        // No branch beside a render sink waits for a picture when the pipeline changes its state.
        Expect(
            Property<gboolean>(branch.sink, "async") == FALSE &&
                Property<gboolean>(bin->sub_bins[kProgram].sink, "async") == FALSE,
            "neither the preview's element nor an archive's beside it waits for a picture at a change of state");
      }
      Expect(
          sinks[kPreview].encoder_config.sync == 0 && sinks[0].encoder_config.sync == 0,
          "the render sink's sync is written into no encoder's settings");
      const NvDsSinkBinSubBin& discard = bin->sub_bins[0];
      Expect(
          Name(discard.bin) == "sink_sub_bin0" && Name(discard.queue) == "sink_sub_bin_queue0" &&
              Name(discard.sink) == "sink_sub_bin_sink0",
          "the sink that discards has its branch in its own place");
      if (discard.sink) {
        GstElementFactory* factory = gst_element_get_factory(discard.sink);
        Expect(factory && Name(factory) == "fakesink", "whose sink discards");
        Expect(
            Property<gboolean>(discard.sink, "enable-last-sample") == FALSE &&
                Property<gboolean>(discard.sink, "sync") == FALSE &&
                Property<gboolean>(discard.sink, "async") == FALSE && Property<gboolean>(discard.sink, "qos") == FALSE,
            "keeps no picture and no clock, and does not wait for one");
      }
      Expect(Name(bin->sub_bins[kProgram].bin) == "sink_sub_bin2", "the archive's branch is in its place");
      Expect(bin->num_bins == 3, "three branches are counted");
      // The branches leave the tee in the order of the configuration.
      std::vector<std::string> order;
      for (GList* pad = bin->tee ? GST_ELEMENT_PADS(bin->tee) : nullptr; pad; pad = pad->next) {
        if (GST_PAD_DIRECTION(GST_PAD(pad->data)) != GST_PAD_SRC)
          continue;
        GstPad* peer = gst_pad_get_peer(GST_PAD(pad->data));
        GstObject* parent = peer ? gst_pad_get_parent(peer) : nullptr;
        order.push_back(Name(parent));
        if (parent)
          gst_object_unref(parent);
        if (peer)
          gst_object_unref(peer);
      }
      Expect(
          order == std::vector<std::string>({"sink_sub_bin0", "sink_sub_bin1", "sink_sub_bin2"}),
          "the branches leave the tee in the order of their places");
      Expect(!ArchiveSinksTakeStitchedCanvas(bin.get()), "a bin without a stitched archive takes no canvas");
      gst_object_unref(bin->bin);
    }
  }
  {
    // A render sink alone: one branch, and no sink that discards beside it.
    Graph alone({kPreview});
    if (alone.made.ok()) {
      Expect(alone.bin->num_bins == 1 && !alone.bin->sub_bins[0].bin, "a render sink alone has its branch alone");
      Expect(alone.Play(), "it plays");
      alone.Push(alone.program, 0);
      Expect(Until([&] { return alone.asked->Pairs() == 1; }), "a pair is out once the preview has taken its picture");
      alone.End(alone.program);
      Expect(alone.Ended(10000), "and the end comes once the preview has drawn what it was given");
      Expect(alone.Errors().empty(), "no error was said");
    }
  }
  {
    // The preview's output is one of the bin's: opened with the archives' in the order of the places, a
    // pair is out when it has taken its picture too, and the end waits for it.
    Graph graph({0, kPreview, kProgram});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.At(kPreview).Set([&] { graph.At(kPreview).hold_pictures = true; });
    for (unsigned picture = 0; picture < 2; ++picture)
      graph.Push(graph.program, picture * kFrame);
    Expect(Until([&] { return graph.At(kProgram).Taken() == 2; }), "the archive's output takes two pictures");
    {
      std::lock_guard<std::mutex> lock(graph.asked->mutex);
      Expect(
          graph.asked->program.size() == 2 &&
              graph.asked->program[0] == std::make_pair(kPreview, std::string("sink_sub_bin_sink1")) &&
              graph.asked->program[1] == std::make_pair(kProgram, std::string("sink_sub_bin_sink2")),
          "the preview's output is opened with the archive's, in the order of the places, and no output for "
          "the sink that discards");
    }
    Expect(
        graph.preview_branches == std::vector<std::pair<guint, std::string>>{{kPreview, "sink_sub_bin1"}},
        "the branch's bin was asked for once");
    g_usleep(150000);
    Expect(
        graph.asked->Pairs() == 0 && graph.At(kPreview).Taken() == 0,
        "no pair is out while the preview has taken no picture");
    graph.At(kPreview).Set([&] { graph.At(kPreview).hold_pictures = false; });
    Expect(Until([&] { return graph.asked->Pairs() == 2; }), "two pairs are out once the preview has taken them");
    graph.At(kPreview).Set([&] { graph.At(kPreview).hold_finish = true; });
    graph.End(graph.program);
    Expect(
        Until([&] { return graph.At(kPreview).Get<bool>([&] { return graph.At(kPreview).finishes == 1; }); }),
        "the preview's output is asked to finish");
    Expect(!graph.Ended(300), "the pipeline's end waits while the preview has not drawn what it was given");
    graph.At(kPreview).Set([&] { graph.At(kPreview).hold_finish = false; });
    Expect(graph.Ended(10000), "and comes once it has");
    Expect(graph.asked->Ends() == 1 && graph.Errors().empty(), "the end is said out once, and no error");
  }
  {
    // A pipeline that is asked to wait in PAUSED while the preview holds the graph back: the archive beside
    // it has taken every picture that reached it, and no other comes. The pipeline has waited at once, and
    // plays again.
    Graph graph({kPreview, kProgram});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    graph.At(kPreview).Set([&] { graph.At(kPreview).hold_pictures = true; });
    Expect(
        gst_element_set_state(graph.pipeline, GST_STATE_PAUSED) == GST_STATE_CHANGE_SUCCESS,
        "a pipeline whose sinks' bin has a render sink waits in PAUSED without a new picture");
    GstState state = GST_STATE_NULL;
    Expect(
        gst_element_get_state(graph.pipeline, &state, nullptr, 0) == GST_STATE_CHANGE_SUCCESS &&
            state == GST_STATE_PAUSED,
        "and has changed its state");
    Expect(gst_element_set_state(graph.pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_SUCCESS, "it plays again");
    graph.At(kPreview).Set([&] { graph.At(kPreview).hold_pictures = false; });
    graph.Push(graph.program, kFrame);
    Expect(Until([&] { return graph.asked->Pairs() == 2; }), "and the next pair is out");
    Expect(graph.Errors().empty(), "no error was said");
  }
  // An error that is the preview's names it.
  {
    Graph graph({kPreview, kProgram});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.refused[kPreview] = absl::UnavailableError("no window takes it");
    graph.Push(graph.program, 0);
    Expect(Until([&] { return !graph.Errors().empty(); }), "a preview that cannot be opened is an error on the bus");
    const auto errors = graph.Errors();
    Expect(
        errors.size() == 1 && errors[0] == "sink_bin: Program's preview could not be opened: no window takes it",
        "from the bin, in the preview's name: " + (errors.empty() ? std::string("none") : errors[0]));
    Expect(graph.ProgramAsked() == 1, "the archive behind it was not asked for");
  }
  {
    Graph graph({kPreview});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.refused[kPreview] = absl::OkStatus();
    graph.Push(graph.program, 0);
    Expect(Until([&] { return !graph.Errors().empty(); }), "a preview's opener that makes none is an error");
    const auto errors = graph.Errors();
    Expect(
        errors.size() == 1 && errors[0] == "sink_bin: Program's preview could not be opened: its opener made none",
        "in the preview's name: " + (errors.empty() ? std::string("none") : errors[0]));
  }
  {
    // An archive that cannot be opened beside a preview that can is still an archive's.
    Graph graph({kPreview, kProgram});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.refused[kProgram] = absl::UnavailableError("no encoder takes it");
    graph.Push(graph.program, 0);
    Expect(Until([&] { return !graph.Errors().empty(); }), "an archive that cannot be opened is an error");
    const auto errors = graph.Errors();
    Expect(
        errors.size() == 1 && errors[0] == "sink_bin: An archive's output could not be opened: no encoder takes it",
        "in the archive's name: " + (errors.empty() ? std::string("none") : errors[0]));
  }
  {
    Graph graph({kPreview, kProgram});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.At(kPreview).Set([&] { graph.At(kPreview).whole = absl::UnavailableError("its window was closed"); });
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    graph.End(graph.program);
    Expect(Until([&] { return !graph.Errors().empty(); }), "a preview that did not end in order is an error");
    const auto errors = graph.Errors();
    Expect(
        errors.size() == 1 && errors[0] == "sink_bin: Program's preview did not end: its window was closed",
        "in the preview's name: " + (errors.empty() ? std::string("none") : errors[0]));
  }
  {
    // A pause that the preview refuses, and one that an archive beside it refuses.
    for (const guint refuses : {kPreview, kProgram}) {
      Graph graph({kPreview, kProgram});
      if (!graph.made.ok() || !graph.Play())
        return;
      graph.Push(graph.program, 0);
      Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
      graph.At(refuses).Set([&] { graph.At(refuses).pause_answer = absl::InternalError("its device is gone"); });
      const absl::StatusOr<bool> paused = PauseArchiveSinks(graph.bin->bin, true);
      Expect(absl::IsInternal(paused.status()), "an output that cannot be paused: " + paused.status().ToString());
      const std::string words = std::string(refuses == kPreview ? "Program's preview" : "An archive's output") +
          " could not be paused: its device is gone";
      Expect(
          Until([&] { return graph.Errors().size() == 1; }) && graph.Errors()[0] == "sink_bin: " + words,
          "the bin says whose: " + (graph.Errors().empty() ? std::string("none") : graph.Errors()[0]));
    }
    // Both refuse: the first that was asked, in the order of the places, is the one named.
    Graph both({kPreview, kProgram});
    if (!both.made.ok() || !both.Play())
      return;
    both.Push(both.program, 0);
    Expect(Until([&] { return both.asked->Pairs() == 1; }), "a pair is out");
    both.At(kPreview).Set([&] { both.At(kPreview).pause_answer = absl::InternalError("its device is gone"); });
    both.At(kProgram).Set([&] { both.At(kProgram).pause_answer = absl::InternalError("its encoder is gone"); });
    const absl::StatusOr<bool> paused = PauseArchiveSinks(both.bin->bin, true);
    Expect(
        absl::IsInternal(paused.status()) && paused.status().message() == "its device is gone",
        "two outputs that cannot be paused: the first one's status: " + paused.status().ToString());
    Expect(
        Until([&] { return both.Errors().size() == 1; }) &&
            both.Errors()[0] == "sink_bin: Program's preview could not be paused: its device is gone",
        "and its name: " + (both.Errors().empty() ? std::string("none") : both.Errors()[0]));
  }
  {
    // A resume that the preview refuses, and one that an archive beside it refuses.
    for (const guint refuses : {kPreview, kProgram}) {
      Graph graph({kPreview, kProgram});
      if (!graph.made.ok() || !graph.Play())
        return;
      graph.Push(graph.program, 0);
      Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
      graph.At(refuses).Set([&] { graph.At(refuses).resume_answer = absl::InternalError("its clock is gone"); });
      Expect(PauseArchiveSinks(graph.bin->bin, true).ok(), "the pause");
      const absl::StatusOr<bool> resumed = PauseArchiveSinks(graph.bin->bin, false);
      Expect(absl::IsInternal(resumed.status()), "an output that cannot be resumed: " + resumed.status().ToString());
      const std::string words = std::string(refuses == kPreview ? "Program's preview" : "An archive's output") +
          " could not be resumed: its clock is gone";
      Expect(
          Until([&] { return graph.Errors().size() == 1; }) && graph.Errors()[0] == "sink_bin: " + words,
          "the bin says whose: " + (graph.Errors().empty() ? std::string("none") : graph.Errors()[0]));
    }
    // Both refuse: the first that was asked, in the order of the places, is the one named.
    Graph both({kPreview, kProgram});
    if (!both.made.ok() || !both.Play())
      return;
    both.Push(both.program, 0);
    Expect(Until([&] { return both.asked->Pairs() == 1; }), "a pair is out");
    both.At(kPreview).Set([&] { both.At(kPreview).resume_answer = absl::InternalError("its clock is gone"); });
    both.At(kProgram).Set([&] { both.At(kProgram).resume_answer = absl::InternalError("its encoder is gone"); });
    Expect(PauseArchiveSinks(both.bin->bin, true).ok(), "the pause");
    const absl::StatusOr<bool> resumed = PauseArchiveSinks(both.bin->bin, false);
    Expect(
        absl::IsInternal(resumed.status()) && resumed.status().message() == "its clock is gone",
        "two outputs that cannot be resumed: the first one's status: " + resumed.status().ToString());
    Expect(
        Until([&] { return both.Errors().size() == 1; }) &&
            both.Errors()[0] == "sink_bin: Program's preview could not be resumed: its clock is gone",
        "and its name: " + (both.Errors().empty() ? std::string("none") : both.Errors()[0]));
  }
}

// The words the bin is given for the render sink's output (unit 29b). On a launch that only stitches that
// output is the stitched monitor, and each sentence of the bin's that names it says so: it cannot be opened,
// did not end, cannot be paused or resumed, cannot begin a seek or take up the place one came to. A bin that
// is given no words says Program's preview, which the cases of a preview and of a seek hold; an archive's
// output beside the monitor is still an archive's.
void TestTheWordsOfTheRenderSinksOutput() {
  const std::string words = "The preview of stitched";
  const auto first = [](Graph& graph) { return graph.Errors().empty() ? std::string("none") : graph.Errors()[0]; };
  {
    ArchiveSinksOutputs outputs;
    Expect(
        outputs.preview_words == "Program's preview", "a bin's outputs name Program's preview unless told otherwise");
  }
  {
    Graph graph({kPreview, kProgram}, true, true, words);
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.refused[kPreview] = absl::UnavailableError("no window takes it");
    graph.Push(graph.program, 0);
    Expect(Until([&] { return !graph.Errors().empty(); }), "a monitor that cannot be opened is an error on the bus");
    Expect(
        graph.Errors().size() == 1 && first(graph) == "sink_bin: " + words + " could not be opened: no window takes it",
        "from the bin, in the monitor's name: " + first(graph));
  }
  {
    Graph graph({kPreview}, true, true, words);
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.refused[kPreview] = absl::OkStatus();
    graph.Push(graph.program, 0);
    Expect(Until([&] { return !graph.Errors().empty(); }), "a monitor's opener that makes none is an error");
    Expect(
        graph.Errors().size() == 1 &&
            first(graph) == "sink_bin: " + words + " could not be opened: its opener made none",
        "in the monitor's name: " + first(graph));
  }
  {
    // An archive that cannot be opened beside a monitor that can is still an archive's.
    Graph graph({kPreview, kProgram}, true, true, words);
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.refused[kProgram] = absl::UnavailableError("no encoder takes it");
    graph.Push(graph.program, 0);
    Expect(Until([&] { return !graph.Errors().empty(); }), "an archive that cannot be opened is an error");
    Expect(
        graph.Errors().size() == 1 &&
            first(graph) == "sink_bin: An archive's output could not be opened: no encoder takes it",
        "in the archive's name, whatever the render sink's output is called: " + first(graph));
  }
  {
    Graph graph({kPreview, 0}, true, true, words);
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.At(kPreview).Set([&] { graph.At(kPreview).whole = absl::UnavailableError("its window was closed"); });
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    graph.End(graph.program);
    Expect(Until([&] { return !graph.Errors().empty(); }), "a monitor that did not end in order is an error");
    Expect(
        graph.Errors().size() == 1 && first(graph) == "sink_bin: " + words + " did not end: its window was closed",
        "in the monitor's name: " + first(graph));
  }
  {
    // A pause and a resume the monitor refuses, and those an archive beside it refuses.
    for (const guint refuses : {kPreview, kProgram}) {
      const std::string whose = refuses == kPreview ? words : "An archive's output";
      {
        Graph graph({kPreview, kProgram}, true, true, words);
        if (!graph.made.ok() || !graph.Play())
          return;
        graph.Push(graph.program, 0);
        Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
        graph.At(refuses).Set([&] { graph.At(refuses).pause_answer = absl::InternalError("its device is gone"); });
        const absl::StatusOr<bool> paused = PauseArchiveSinks(graph.bin->bin, true);
        Expect(absl::IsInternal(paused.status()), "an output that cannot be paused: " + paused.status().ToString());
        Expect(
            Until([&] { return graph.Errors().size() == 1; }) &&
                first(graph) == "sink_bin: " + whose + " could not be paused: its device is gone",
            "the bin says whose: " + first(graph));
      }
      {
        Graph graph({kPreview, kProgram}, true, true, words);
        if (!graph.made.ok() || !graph.Play())
          return;
        graph.Push(graph.program, 0);
        Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
        graph.At(refuses).Set([&] { graph.At(refuses).resume_answer = absl::InternalError("its clock is gone"); });
        Expect(PauseArchiveSinks(graph.bin->bin, true).ok(), "the pause");
        const absl::StatusOr<bool> resumed = PauseArchiveSinks(graph.bin->bin, false);
        Expect(absl::IsInternal(resumed.status()), "an output that cannot be resumed: " + resumed.status().ToString());
        Expect(
            Until([&] { return graph.Errors().size() == 1; }) &&
                first(graph) == "sink_bin: " + whose + " could not be resumed: its clock is gone",
            "the bin says whose: " + first(graph));
      }
    }
  }
  {
    // A seek the monitor cannot begin, and a place it cannot take up.
    Graph graph({0, kPreview}, true, true, words);
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out before the seek");
    graph.At(kPreview).Set([&] { graph.At(kPreview).seek_answer = absl::DeadlineExceededError("the window"); });
    const absl::Status stuck = BeginArchiveSinksSeek(graph.bin->bin, 43);
    Expect(
        absl::IsDeadlineExceeded(stuck) && stuck.message() == words + " could not begin a seek: the window",
        "a monitor that cannot begin a seek: " + stuck.ToString());
    Expect(graph.Errors().empty(), "which is the caller's to say: the bin posts nothing");
    graph.At(kPreview).Set([&] { graph.At(kPreview).seek_answer = absl::OkStatus(); });
    ArchiveSinksSeekFlushed(graph.bin->bin);
    Expect(BeginArchiveSinksSeek(graph.bin->bin, 44).ok(), "one more seek");
    ArchiveSinksSeekFlushed(graph.bin->bin);
    graph.At(kPreview).Set(
        [&] { graph.At(kPreview).first_answer = absl::FailedPreconditionError("the first pair there is not known"); });
    graph.first_of_a_place = true;
    graph.Push(graph.program, 30 * kFrame);
    Expect(Until([&] { return graph.Errors().size() == 1; }), "an error is said");
    Expect(
        first(graph) ==
            "sink_bin: " + words + " could not take up the place a seek came to: the first pair there is not known",
        "in the bin's name, with whose output it is and why: " + first(graph));
  }
}

// An end that is no branch's, and a branch's end said again: the bin finishes an output once, for the end
// of its own branch, and no end said again goes on to the pipeline.
// A seek across the bin (BeginArchiveSinksSeek, ArchiveSinksSeekFlushed; unit 29): the open outputs begin
// it under its number; once its flush is over every branch counts from nought, the branch that discards
// among them, so the pairs that are out are numbered from 0 again; the first picture of the new place is
// said to the outputs before it goes on; no output opens between the seek's beginning and the end of its
// flush; and what an output that cannot begin a seek, or cannot take the new place up, comes to.
void TestASeek() {
  const auto pairs = [](Graph& graph) {
    std::lock_guard<std::mutex> lock(graph.asked->mutex);
    std::vector<uint64_t> numbers;
    for (const auto& pair : graph.asked->pairs)
      numbers.push_back(pair.first);
    return numbers;
  };
  const auto seeks = [](Graph& graph, guint place) {
    return graph.At(place).Get<std::vector<uint32_t>>([&] { return graph.At(place).seeks; });
  };
  const auto firsts = [](Graph& graph, guint place) {
    return graph.At(place).Get<std::vector<uint64_t>>([&] { return graph.At(place).taken_at_first; });
  };
  {
    // An element that is none of these sinks, and none at all.
    GstElement* other = gst_element_factory_make("fakesink", nullptr);
    Expect(
        BeginArchiveSinksSeek(other, 3).ok() && BeginArchiveSinksSeek(nullptr, 3).ok(),
        "an element that is no archive sinks has nothing to begin");
    ArchiveSinksSeekFlushed(other);
    ArchiveSinksSeekFlushed(nullptr);
    gst_object_unref(gst_object_ref_sink(other));
  }
  {
    // A preview beside a sink that discards: three pairs, a seek, two pairs of the new place.
    Graph graph({0, kPreview});
    if (!graph.made.ok() || !graph.Play())
      return;
    for (unsigned picture = 0; picture < 3; ++picture)
      graph.Push(graph.program, picture * kFrame);
    Expect(Until([&] { return graph.asked->Pairs() == 3; }), "three pairs are out before the seek");
    Expect(graph.first_asked >= 3, "every Program picture asks whether it is the first of a new place");
    Expect(firsts(graph, kPreview).empty(), "no output is told of a first picture in a run that has not sought");
    Expect(BeginArchiveSinksSeek(graph.bin->bin, 41).ok(), "the seek begins at the bin");
    Expect(
        seeks(graph, kPreview) == std::vector<uint32_t>{41},
        "the preview's output begins the seek under its number, once");
    ArchiveSinksSeekFlushed(graph.bin->bin);
    graph.first_of_a_place = true;
    for (unsigned picture = 0; picture < 2; ++picture)
      graph.Push(graph.program, (10 + picture) * kFrame);
    Expect(Until([&] { return graph.asked->Pairs() == 5; }), "the new place's two pairs are out");
    Expect(
        pairs(graph) == (std::vector<uint64_t>{0, 1, 2, 0, 1}),
        "the pairs of the new place are numbered from 0 again: every branch counts from nought, the one that "
        "discards among them");
    Expect(
        firsts(graph, kPreview) == std::vector<uint64_t>{3},
        "the output is told of the new place's first picture once, before it has taken that picture");
    // A second seek: the same again.
    Expect(BeginArchiveSinksSeek(graph.bin->bin, 42).ok(), "the second seek begins");
    ArchiveSinksSeekFlushed(graph.bin->bin);
    graph.first_of_a_place = true;
    graph.Push(graph.program, 20 * kFrame);
    Expect(Until([&] { return graph.asked->Pairs() == 6; }), "the third place's pair is out");
    Expect(pairs(graph).back() == 0, "numbered from 0 again");
    Expect(seeks(graph, kPreview) == (std::vector<uint32_t>{41, 42}), "the output began both seeks");
    Expect(firsts(graph, kPreview) == (std::vector<uint64_t>{3, 5}), "and was told of both first pictures");
    Expect(graph.Errors().empty(), "no error was said");

    // An output that cannot begin a seek: the bin answers in its name, and says nothing on the bus.
    graph.At(kPreview).Set([&] { graph.At(kPreview).seek_answer = absl::DeadlineExceededError("the window"); });
    const absl::Status stuck = BeginArchiveSinksSeek(graph.bin->bin, 43);
    Expect(
        absl::IsDeadlineExceeded(stuck) && stuck.message() == "Program's preview could not begin a seek: the window",
        "an output that cannot begin a seek: " + stuck.ToString());
    Expect(graph.Errors().empty(), "which is the caller's to say: the bin posts nothing");
    graph.At(kPreview).Set([&] { graph.At(kPreview).seek_answer = absl::OkStatus(); });
    ArchiveSinksSeekFlushed(graph.bin->bin);

    // An output that cannot take the new place up has failed the run: an error of the bin, once, on the
    // thread that brings the picture.
    Expect(BeginArchiveSinksSeek(graph.bin->bin, 44).ok(), "one more seek");
    ArchiveSinksSeekFlushed(graph.bin->bin);
    graph.At(kPreview).Set(
        [&] { graph.At(kPreview).first_answer = absl::FailedPreconditionError("the first pair there is not known"); });
    graph.first_of_a_place = true;
    graph.Push(graph.program, 30 * kFrame);
    Expect(Until([&] { return graph.Errors().size() == 1; }), "an error is said");
    Expect(
        graph.Errors() ==
            std::vector<std::string>{"sink_bin: Program's preview could not take up the place a "
                                     "seek came to: the first pair there is not known"},
        "in the bin's name, with whose output it is and why");
    Expect(
        !graph.ErrorThreads().empty() && graph.ErrorThreads().front() != g_thread_self(),
        "on the thread that brings the picture");

    // The bin has failed, and its run is ending on that error: a seek that still comes asks no output to
    // begin it, and the picture that comes as a place's first is said to none. The error stays the one.
    Expect(BeginArchiveSinksSeek(graph.bin->bin, 45).ok(), "a seek at a bin that has failed has nothing to begin");
    Expect(
        seeks(graph, kPreview) == (std::vector<uint32_t>{41, 42, 43, 44}),
        "and asks no output: the output began the four before the failure");
    ArchiveSinksSeekFlushed(graph.bin->bin);
    const std::vector<uint64_t> told = firsts(graph, kPreview);
    const int asked = graph.first_asked;
    graph.first_of_a_place = true;
    graph.Push(graph.program, 31 * kFrame);
    Expect(Until([&] { return graph.first_asked > asked; }), "the next picture asks whether it is a place's first");
    g_usleep(100 * G_TIME_SPAN_MILLISECOND);
    Expect(firsts(graph, kPreview) == told, "no output is told of a first picture at a bin that has failed");
    Expect(graph.Errors().size() == 1, "and no error is said again");
  }
  {
    // Two outputs, a preview and an archive beside it. Both are asked to begin a seek, in the branches'
    // order, whatever the first answers, and the answer is the first refusal, in that output's name. The
    // same for the new place's first picture: both are told, and the bin's error names the first.
    Graph graph({kPreview, kProgram});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(graph.asked->PairsSaid(1), "a pair is out of both outputs");
    graph.At(kPreview).Set([&] { graph.At(kPreview).seek_answer = absl::DeadlineExceededError("the window"); });
    graph.At(kProgram).Set([&] { graph.At(kProgram).seek_answer = absl::AbortedError("its file"); });
    const absl::Status both = BeginArchiveSinksSeek(graph.bin->bin, 101);
    Expect(
        absl::IsDeadlineExceeded(both) && both.message() == "Program's preview could not begin a seek: the window",
        "two outputs that cannot begin a seek: the first refusal is the answer: " + both.ToString());
    Expect(
        seeks(graph, kPreview) == std::vector<uint32_t>{101} && seeks(graph, kProgram) == std::vector<uint32_t>{101},
        "and both were asked");
    ArchiveSinksSeekFlushed(graph.bin->bin);
    graph.At(kProgram).Set([&] { graph.At(kProgram).seek_answer = absl::OkStatus(); });
    const absl::Status first = BeginArchiveSinksSeek(graph.bin->bin, 102);
    Expect(
        absl::IsDeadlineExceeded(first) && first.message() == "Program's preview could not begin a seek: the window",
        "an output that begins the seek behind one that cannot does not make the answer good: " + first.ToString());
    ArchiveSinksSeekFlushed(graph.bin->bin);
    graph.At(kPreview).Set([&] { graph.At(kPreview).seek_answer = absl::OkStatus(); });
    graph.At(kProgram).Set([&] { graph.At(kProgram).seek_answer = absl::AbortedError("its file"); });
    const absl::Status second = BeginArchiveSinksSeek(graph.bin->bin, 103);
    Expect(
        absl::IsAborted(second) && second.message() == "An archive's output could not begin a seek: its file",
        "the second output's refusal behind a first that began: " + second.ToString());
    Expect(
        seeks(graph, kPreview) == (std::vector<uint32_t>{101, 102, 103}) &&
            seeks(graph, kProgram) == (std::vector<uint32_t>{101, 102, 103}),
        "each seek asked both outputs");
    Expect(graph.Errors().empty(), "and the bin posted nothing: the answers are the caller's to say");
    graph.At(kProgram).Set([&] { graph.At(kProgram).seek_answer = absl::OkStatus(); });
    ArchiveSinksSeekFlushed(graph.bin->bin);
    graph.At(kPreview).Set(
        [&] { graph.At(kPreview).first_answer = absl::FailedPreconditionError("no pair of the window's"); });
    graph.At(kProgram).Set(
        [&] { graph.At(kProgram).first_answer = absl::FailedPreconditionError("no pair of the file's"); });
    graph.first_of_a_place = true;
    graph.Push(graph.program, 10 * kFrame);
    Expect(
        Until([&] { return graph.Errors().size() == 1; }), "two outputs that cannot take the new place up: an error");
    Expect(
        graph.Errors() ==
            std::vector<std::string>{"sink_bin: Program's preview could not take up the place a "
                                     "seek came to: no pair of the window's"},
        "in the first output's name, once: " + (graph.Errors().empty() ? std::string("none") : graph.Errors().front()));
    Expect(
        firsts(graph, kPreview).size() == 1 && firsts(graph, kProgram).size() == 1,
        "and both outputs were told of the picture");
  }
  {
    // A seek before the first picture: nothing is open to begin it, and a picture that comes before its
    // flush is over opens nothing: it is the old place's, and the flush takes it back. The first picture
    // behind the flush opens the outputs.
    Graph graph({0, kPreview});
    if (!graph.made.ok() || !graph.Play())
      return;
    Expect(graph.Started("sink"), "the stream has started");
    Expect(BeginArchiveSinksSeek(graph.bin->bin, 51).ok(), "a seek with no output open begins");
    // The picture is through the bin's pad when the push returns: the bin's own queue takes it from there.
    GstFlowReturn flow = graph.PushPictureNow(graph.program, 0);
    Expect(flow == GST_FLOW_OK, std::string("a picture of the old place comes: ") + gst_flow_get_name(flow));
    Expect(graph.ProgramAsked() == 0, "a picture between a seek's beginning and the end of its flush opens no output");
    GstEvent* start = gst_event_new_flush_start();
    gst_event_set_seqnum(start, 51);
    Expect(graph.PushNow(graph.program, start), "the flush begins, and takes the picture back");
    GstEvent* stop = gst_event_new_flush_stop(TRUE);
    gst_event_set_seqnum(stop, 51);
    Expect(graph.PushNow(graph.program, stop), "the flush ends");
    Expect(graph.ProgramAsked() == 0, "no output was opened meanwhile");
    ArchiveSinksSeekFlushed(graph.bin->bin);
    flow = graph.PushPictureNow(graph.program, 5 * kFrame);
    Expect(flow == GST_FLOW_OK, std::string("the first picture behind the flush goes on: ") + gst_flow_get_name(flow));
    Expect(graph.ProgramAsked() == 1, "and opens the preview's output");
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "its pair is out");
    Expect(pairs(graph) == std::vector<uint64_t>{0} && seeks(graph, kPreview).empty(), "as a run's first pair");
    Expect(graph.Errors().empty(), "no error was said");
  }
  {
    // A seek that begins while an output is being opened waits for the opening, and the output begins the
    // seek once it stands.
    Graph graph({kPreview});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Hold(kPreview);
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.ProgramAsked() == 1; }), "the output is being opened");
    std::atomic<bool> begun{false};
    absl::Status began;
    std::thread seek([&] {
      began = BeginArchiveSinksSeek(graph.bin->bin, 61);
      begun = true;
    });
    g_usleep(300 * G_TIME_SPAN_MILLISECOND);
    Expect(!begun, "a seek waits for an opening that is under way");
    graph.LetGo();
    seek.join();
    Expect(began.ok() && seeks(graph, kPreview) == std::vector<uint32_t>{61}, "and the output that opened begins it");
  }
  {
    // A bin that has gone down has nothing to begin.
    Graph graph({kPreview});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    gst_element_set_state(graph.pipeline, GST_STATE_NULL);
    Expect(BeginArchiveSinksSeek(graph.bin->bin, 71).ok(), "a seek at a bin that has gone down");
    Expect(seeks(graph, kPreview).empty(), "asks no output");
    ArchiveSinksSeekFlushed(graph.bin->bin);
  }
  const auto finishes = [](Graph& graph, guint place) {
    return graph.At(place).Get<int>([&] { return graph.At(place).finishes; });
  };
  {
    // A seek and the stream's end. The application takes a seek for as long as its pipeline plays, and the
    // source ends its stream by itself: the old place's end can come to a branch behind the seek's
    // beginning. Each branch's end is said here as the branch's own bin says it. Until the seek's flush is
    // over it is the old place's: it finishes no output, ends no branch, is not said out and goes no
    // further. The branches then play the new place as any other: its first picture is said to the
    // preview's output, the next seek asks that output, and the stream's end there finishes it, once.
    Graph graph({0, kPreview});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out before the seek");
    Expect(!ArchiveSinksEndSeen(graph.bin->bin), "the stream's end has reached no branch of a run that plays");
    Expect(BeginArchiveSinksSeek(graph.bin->bin, 81).ok(), "a seek begins");
    for (const guint place : {kPreview, guint{0}}) {
      const HeldEnd old(graph.bin->sub_bins[place].bin);
      Expect(
          gst_element_post_message(graph.bin->sub_bins[place].bin, old.Give()),
          "a branch says the old place's end behind the seek's beginning");
      Expect(old.References() == 1, "it is dropped, and nobody keeps it: " + std::to_string(old.References()));
    }
    Expect(!graph.Ended(200), "an end said before a seek's flush is over is no end to the pipeline");
    Expect(
        finishes(graph, kPreview) == 0 && graph.asked->Ends() == 0 && graph.Errors().empty(),
        "it finishes no output and is not said out");
    Expect(!ArchiveSinksEndSeen(graph.bin->bin), "and has reached no branch: it was the old place's");
    ArchiveSinksSeekFlushed(graph.bin->bin);
    graph.first_of_a_place = true;
    graph.Push(graph.program, 10 * kFrame);
    Expect(Until([&] { return graph.asked->Pairs() == 2; }), "the new place's pair is out");
    Expect(pairs(graph) == (std::vector<uint64_t>{0, 0}), "numbered from 0, by both branches");
    Expect(
        firsts(graph, kPreview) == std::vector<uint64_t>{1},
        "the output is told of the new place's first picture: its branch stands as open");
    Expect(BeginArchiveSinksSeek(graph.bin->bin, 82).ok(), "the next seek begins");
    Expect(seeks(graph, kPreview) == (std::vector<uint32_t>{81, 82}), "and asks the output again");
    ArchiveSinksSeekFlushed(graph.bin->bin);
    graph.End(graph.program);
    Expect(graph.Ended(10000), "the stream's end behind the seeks is the pipeline's end");
    Expect(
        finishes(graph, kPreview) == 1 && graph.asked->Ends() == 1 && graph.Errors().empty(),
        "it finishes the output once, and the end is said out once");
  }
  {
    // The stream's end is at the bin before the seek: the preview's output is being finished by it. An
    // output shows its run once, so the seek does not begin: the bin answers so and asks no output, and
    // the run ends as it was ending. Once every branch has ended the answer is the same.
    Graph graph({0, kPreview});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    graph.At(kPreview).Set([&] { graph.At(kPreview).hold_finish = true; });
    graph.End(graph.program);
    Expect(Until([&] { return finishes(graph, kPreview) == 1; }), "the preview's output is asked to finish");
    Expect(ArchiveSinksEndSeen(graph.bin->bin), "the stream's end has reached a branch: who takes a seek is told so");
    const absl::Status ending = BeginArchiveSinksSeek(graph.bin->bin, 91);
    Expect(
        absl::IsFailedPrecondition(ending) && ending.message() == "The stream's end has reached the sinks",
        "no seek begins while an output is finished by the stream's end: " + ending.ToString());
    Expect(seeks(graph, kPreview).empty() && graph.Errors().empty(), "no output is asked, and nothing is posted");
    graph.At(kPreview).Set([&] { graph.At(kPreview).hold_finish = false; });
    Expect(graph.Ended(10000), "the run ends as it was ending");
    Expect(graph.asked->Ends() == 1, "and its end is said out once");
    const absl::Status ended = BeginArchiveSinksSeek(graph.bin->bin, 92);
    Expect(
        absl::IsFailedPrecondition(ended) && ended.message() == "The stream's end has reached the sinks",
        "nor once every branch has ended: " + ended.ToString());
    Expect(seeks(graph, kPreview).empty(), "no output is asked then either");
    Expect(ArchiveSinksEndSeen(graph.bin->bin), "the end has reached the branches for good");
    GstElement* other = gst_element_factory_make("fakesink", nullptr);
    Expect(
        !ArchiveSinksEndSeen(other) && !ArchiveSinksEndSeen(nullptr),
        "an element that is no archive sinks, and none, have no branch an end can reach");
    gst_object_unref(gst_object_ref_sink(other));
  }
  {
    // The end has reached the branch that discards alone: that branch has no output and has said its end to
    // the bin, which hears a branch's end once. No seek begins behind it either.
    Graph graph({0, kPreview});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    Expect(
        gst_element_post_message(
            graph.bin->sub_bins[0].bin, gst_message_new_eos(GST_OBJECT(graph.bin->sub_bins[0].bin))),
        "the branch that discards says its end");
    Expect(ArchiveSinksEndSeen(graph.bin->bin), "the end has reached a branch");
    const absl::Status behind = BeginArchiveSinksSeek(graph.bin->bin, 95);
    Expect(
        absl::IsFailedPrecondition(behind) && behind.message() == "The stream's end has reached the sinks",
        "no seek begins once a branch without an output has ended: " + behind.ToString());
    Expect(seeks(graph, kPreview).empty(), "and the preview's output is not asked");
    // The refusal changed nothing of the bin, and no seek is under way: the end the preview's branch says
    // behind it is heard as any end, and its output is finished by it.
    Expect(
        gst_element_post_message(
            graph.bin->sub_bins[kPreview].bin, gst_message_new_eos(GST_OBJECT(graph.bin->sub_bins[kPreview].bin))),
        "the preview's branch says its end behind the refusal");
    Expect(
        Until([&] { return finishes(graph, kPreview) == 1; }),
        "an end said behind a seek that did not begin finishes its output");
  }
  {
    // A preview alone, which the stream's end is finishing: no branch has ended yet, and no seek begins.
    Graph graph({kPreview});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    graph.At(kPreview).Set([&] { graph.At(kPreview).hold_finish = true; });
    graph.End(graph.program);
    Expect(Until([&] { return finishes(graph, kPreview) == 1; }), "the preview's output is asked to finish");
    Expect(ArchiveSinksEndSeen(graph.bin->bin), "the end has reached the one branch, which has not ended");
    const absl::Status finishing = BeginArchiveSinksSeek(graph.bin->bin, 96);
    Expect(
        absl::IsFailedPrecondition(finishing) && finishing.message() == "The stream's end has reached the sinks",
        "no seek begins while the one output is being finished: " + finishing.ToString());
    Expect(seeks(graph, kPreview).empty(), "and that output is not asked");
    graph.At(kPreview).Set([&] { graph.At(kPreview).hold_finish = false; });
    Expect(graph.Ended(10000), "the run ends as it was ending");
  }
}

void TestEndsSaidAgain() {
  // An end that names no element, while the stitched archive's branch has none yet: it is no branch's, and
  // the end is said out only when the panorama's stream has ended too.
  {
    Graph apart({kProgram, kStitched});
    if (!apart.made.ok() || !apart.Play() || !apart.PanoramaStarted())
      return;
    apart.Push(apart.program, 0);
    Expect(Until([&] { return apart.At(kProgram).Taken() == 1; }), "Program's picture is taken");
    Expect(
        gst_element_post_message(apart.bin->queue, gst_message_new_eos(nullptr)),
        "the test says an end that names no element");
    apart.End(apart.program);
    Expect(apart.Ended(10000), "the pipeline's end comes when Program's stream has ended");
    Expect(
        apart.asked->Ends() == 0,
        "an end that names no element is not the end of a branch that has no element: the end is not said out");
    Expect(apart.PushNow(apart.panorama, gst_event_new_eos()), "the panorama's stream ends at the pad");
    Expect(apart.asked->Ends() == 1 && apart.Errors().empty(), "and then the end is said out, once");
  }
  Graph graph({kProgram, kCopy});
  if (!graph.made.ok() || !graph.Play())
    return;
  graph.Push(graph.program, 0);
  Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
  const auto finishes = [&] {
    return graph.At(kProgram).Get<int>([&] { return graph.At(kProgram).finishes; }) +
        graph.At(kCopy).Get<int>([&] { return graph.At(kCopy).finishes; });
  };
  // An end said by a child that no branch ends in: the bin's own queue.
  Expect(
      gst_element_post_message(graph.bin->queue, gst_message_new_eos(GST_OBJECT(graph.bin->queue))),
      "the test says an end for the bin's queue");
  g_usleep(100000);
  Expect(
      finishes() == 0 && graph.asked->Ends() == 0 && graph.Errors().empty(),
      "an end that is no branch's finishes no output");
  graph.Push(graph.program, kFrame);
  Expect(Until([&] { return graph.asked->Pairs() == 2; }), "and the pictures go on");
  // The stream's end, with the Program archive's output held: its branch's end, said again while the
  // output is finished, starts nothing and is no end to the pipeline.
  GstElement* branch = graph.bin->sub_bins[kProgram].bin;
  graph.At(kProgram).Set([&] { graph.At(kProgram).hold_finish = true; });
  graph.End(graph.program);
  Expect(Until([&] { return finishes() == 2; }), "each output is asked to finish");
  Expect(
      Until([&] { return graph.At(kCopy).Get<bool>([&] { return graph.At(kCopy).reading_ended; }); }),
      "and the copy has read its end");
  g_usleep(50000);
  const HeldEnd again(branch);
  Expect(gst_element_post_message(branch, again.Give()), "the test says the Program archive's end again");
  Expect(
      again.References() == 1,
      "an end said again is dropped, and nobody keeps it: " + std::to_string(again.References()));
  Expect(!graph.Ended(200), "an end said again while its output is finished is no end to the pipeline");
  Expect(finishes() == 2 && graph.asked->Ends() == 0, "and finishes nothing a second time");
  graph.At(kProgram).Set([&] { graph.At(kProgram).hold_finish = false; });
  Expect(graph.Ended(10000), "the pipeline's end comes once the output is whole");
  // And once more after the branch has ended: it goes on to the bin, which keeps it, as it must when a
  // paused pipeline plays again. One branch's end is not the bin's: the copy's is not there a second time.
  const HeldEnd third(branch);
  Expect(gst_element_post_message(branch, third.Give()), "the test says the Program archive's end a third time");
  Expect(
      third.References() == 2,
      "an end said after its branch has ended goes on to the bin, which keeps it: " +
          std::to_string(third.References()));
  Expect(!graph.Ended(200), "one branch's end said again is no second end of the pipeline");
  Expect(
      finishes() == 2 && graph.asked->Ends() == 1 && graph.Errors().empty(),
      "it finishes nothing, and the end was said out once");
  // The copy's as well: every branch has said its end again, and the bin says its own again.
  GstElement* copy = graph.bin->sub_bins[kCopy].bin;
  Expect(gst_element_post_message(copy, gst_message_new_eos(GST_OBJECT(copy))), "the test says the copy's end again");
  Expect(graph.Ended(10000), "every branch's end said again is the pipeline's end again");
  Expect(
      finishes() == 2 && graph.asked->Ends() == 1 && graph.Errors().empty(),
      "nothing is finished a second time, and the end is said out once all the same");
}

// One change of the pipeline's state, over when the call returns.
bool To(Graph& graph, GstState state) {
  if (gst_element_set_state(graph.pipeline, state) == GST_STATE_CHANGE_FAILURE)
    return false;
  GstState now = GST_STATE_VOID_PENDING;
  return gst_element_get_state(graph.pipeline, &now, nullptr, 5 * GST_SECOND) == GST_STATE_CHANGE_SUCCESS &&
      now == state;
}

// The application's keys `p` and `r`: the pipeline waits in PAUSED for a tenth of a second and plays again.
bool Keys(Graph& graph) {
  if (!To(graph, GST_STATE_PAUSED))
    return false;
  g_usleep(100000);
  return To(graph, GST_STATE_PLAYING);
}

// The output of `place` has answered that it is whole, and its branch's end has gone on to the bin: the
// bin's thread hands the end on at once behind the answer.
bool EndGoneOn(Graph& graph, guint place) {
  const bool answered = Until([&] { return graph.At(place).Get<int>([&] { return graph.At(place).finished; }) == 1; });
  g_usleep(100000);
  return answered;
}

// The pipeline waits in PAUSED and plays again between two branches' ends: the application's keys `p` and
// `r`, and `q` on a paused pipeline. GStreamer's bin lets go of every end it kept on its way to PAUSED, and
// a sink that is at its end says so again when the pipeline plays. The bin hands such an end on where the
// branch has ended, so its own end comes once the last output is whole.
void TestAPauseBetweenTwoEnds() {
  const auto hold = [](Graph& graph, guint place, bool held) {
    graph.At(place).Set([&] { graph.At(place).hold_finish = held; });
  };
  const auto finished_once = [](Graph& graph, std::initializer_list<guint> places) {
    for (const guint place : places)
      if (graph.At(place).Get<int>([&] { return graph.At(place).finishes; }) != 1)
        return false;
    return true;
  };
  // Two archives. The copy is whole and its end has gone on; the keys, once and twice; then the Program
  // archive is whole.
  for (const int times : {1, 2}) {
    const std::string keys = times == 1 ? "the keys" : "the keys twice";
    Graph graph({kProgram, kCopy});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    hold(graph, kProgram, true);
    graph.End(graph.program);
    Expect(EndGoneOn(graph, kCopy), "the copy is whole and its end has gone on");
    for (int time = 0; time < times; ++time)
      Expect(Keys(graph), keys + ": the pipeline waits and plays again");
    Expect(!graph.Ended(200), "the pipeline's end waits for the Program archive behind " + keys);
    hold(graph, kProgram, false);
    Expect(graph.Ended(10000), "and comes once the Program archive is whole, behind " + keys);
    Expect(
        finished_once(graph, {kProgram, kCopy}) && graph.asked->Ends() == 1 && graph.Errors().empty(),
        "each output was finished once and the end said out once, behind " + keys);
    Expect(
        graph.EndsAtThePipelinesEnd() == std::vector<int>{1},
        "the run's end was said out before the pipeline's, which came once, behind " + keys);
  }
  // Both outputs are finished across the keys: neither end had gone on, and each goes on when its output
  // is whole.
  {
    Graph graph({kProgram, kCopy});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    hold(graph, kProgram, true);
    hold(graph, kCopy, true);
    graph.End(graph.program);
    Expect(Until([&] { return finished_once(graph, {kProgram, kCopy}); }), "each output is asked to finish");
    Expect(Keys(graph), "the keys while both outputs are finished");
    Expect(!graph.Ended(200), "the pipeline's end waits for both");
    hold(graph, kCopy, false);
    hold(graph, kProgram, false);
    Expect(graph.Ended(10000), "the pipeline's end comes once both are whole");
    Expect(
        finished_once(graph, {kProgram, kCopy}) && graph.asked->Ends() == 1 && graph.Errors().empty(),
        "each output was finished once and the end said out once");
  }
  // The copy is whole while the pipeline waits: its end goes on to a bin in PAUSED, which keeps it.
  {
    Graph graph({kProgram, kCopy});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    hold(graph, kProgram, true);
    hold(graph, kCopy, true);
    graph.End(graph.program);
    Expect(Until([&] { return finished_once(graph, {kProgram, kCopy}); }), "each output is asked to finish");
    Expect(To(graph, GST_STATE_PAUSED), "the pipeline waits");
    hold(graph, kCopy, false);
    Expect(EndGoneOn(graph, kCopy), "the copy is whole while the pipeline waits");
    Expect(To(graph, GST_STATE_PLAYING), "the pipeline plays again");
    hold(graph, kProgram, false);
    Expect(graph.Ended(10000), "the pipeline's end comes once the Program archive is whole");
    Expect(graph.asked->Ends() == 1 && graph.Errors().empty(), "the end is said out once, with no error");
  }
  // A preview beside the sink that discards. The branch that discards has no output: it has ended, and its
  // end has gone on, the moment the stream's end reaches it.
  {
    Graph graph({0, kPreview});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    hold(graph, kPreview, true);
    graph.End(graph.program);
    Expect(Until([&] { return finished_once(graph, {kPreview}); }), "the preview's output is asked to finish");
    g_usleep(100000);
    Expect(Keys(graph), "the keys while the preview draws to its end");
    Expect(!graph.Ended(200), "the pipeline's end waits for the preview");
    hold(graph, kPreview, false);
    Expect(
        graph.Ended(10000),
        "the pipeline's end comes once the preview has drawn to its end, though the branch that discards "
        "ended before the keys");
    Expect(
        finished_once(graph, {kPreview}) && graph.asked->Ends() == 1 && graph.Errors().empty(),
        "the preview's output was finished once and the end said out once");
  }
  // The stitched archive alone. Program's pictures are dropped at a sink of the bin's own, whose branch
  // has ended when their stream has; the panorama's stream ends behind the keys.
  {
    Graph graph({kStitched});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    graph.Push(graph.panorama, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    graph.End(graph.program);
    g_usleep(100000);
    Expect(!graph.Ended(100), "the pipeline's end waits for the stitched archive");
    Expect(Keys(graph), "the keys while the panorama's stream is open");
    graph.End(graph.panorama);
    Expect(
        graph.Ended(10000),
        "the pipeline's end comes once the stitched archive is whole, though Program's pictures ended before "
        "the keys");
    Expect(
        finished_once(graph, {kStitched}) && graph.asked->Ends() == 1 && graph.Errors().empty(),
        "the stitched archive was finished once and the end said out once");
  }
  // Behind the pipeline's end: every branch says its end again when the pipeline plays again, and the bin
  // says its own again, as a bin of GStreamer's does. Nothing is finished or said out a second time.
  {
    Graph graph({kProgram, kCopy});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    graph.End(graph.program);
    Expect(graph.Ended(10000), "the pipeline's end comes");
    Expect(Keys(graph), "the keys behind the pipeline's end");
    Expect(graph.Ended(10000), "the pipeline's end comes again behind the keys");
    Expect(
        finished_once(graph, {kProgram, kCopy}) && graph.asked->Ends() == 1 && graph.Errors().empty(),
        "nothing is finished and nothing is said out a second time");
  }
  // The last output is whole and the run's own end is being said out: an end its branch says again
  // meanwhile is dropped, because the branch's first end is on its way behind the run's and stands for it.
  // Handed on, it would be the bin's own end ahead of the run's.
  {
    Graph graph({kProgram, kCopy});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    hold(graph, kProgram, true);
    graph.End(graph.program);
    Expect(EndGoneOn(graph, kCopy), "the copy is whole and its end has gone on");
    GstElement* branch = graph.bin->sub_bins[kProgram].bin;
    {
      // The run's end cannot be said out while the test holds what the saying takes.
      std::unique_lock<std::mutex> saying(graph.asked->mutex);
      hold(graph, kProgram, false);
      Expect(
          Until([&] { return graph.At(kProgram).Get<int>([&] { return graph.At(kProgram).finished; }) == 1; }),
          "the Program archive is whole");
      g_usleep(100000);
      const HeldEnd again(branch);
      Expect(gst_element_post_message(branch, again.Give()), "the test says the Program archive's end again");
      Expect(
          again.References() == 1,
          "an end said again while the branch's first end is on its way is dropped: " +
              std::to_string(again.References()));
      Expect(!graph.Ended(200), "and the pipeline's end does not come ahead of the run's own");
    }
    Expect(graph.Ended(10000), "the pipeline's end comes once the run's end is said out");
    Expect(
        graph.EndsAtThePipelinesEnd() == std::vector<int>{1} && graph.asked->Ends() == 1 && graph.Errors().empty(),
        "the run's end was said out once, before the pipeline's");
  }
  // The same where the last branch to end has no output: the sink of the bin's own beside the stitched
  // archive, whose end comes when Program's stream has ended behind the panorama's.
  {
    Graph graph({kStitched});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    graph.Push(graph.panorama, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    graph.End(graph.panorama);
    Expect(EndGoneOn(graph, kStitched), "the stitched archive is whole and its end has gone on");
    GstElement* branch = graph.bin->sub_bins[0].bin;
    {
      std::unique_lock<std::mutex> saying(graph.asked->mutex);
      graph.End(graph.program);
      // The branch's own end has come and the bin is saying the run's end out, which waits for the mutex
      // held here: only then is an end of the test's a second one. Posted before that it would be the
      // branch's first, and the run's end would be asked for on this thread, which holds the mutex.
      const bool saying_out = Until([&] { return graph.asked->ends_begun.load() == 1; });
      Expect(saying_out, "the discarding branch's end has come, and the run's end is being said out");
      if (!saying_out)
        return;
      const HeldEnd again(branch);
      Expect(gst_element_post_message(branch, again.Give()), "the test says the discarding branch's end again");
      Expect(
          again.References() == 1,
          "an end said again while the run's end is said out for a branch without an output is dropped: " +
              std::to_string(again.References()));
      Expect(!graph.Ended(200), "and the pipeline's end does not come ahead of the run's own");
    }
    Expect(graph.Ended(10000), "the pipeline's end comes once the run's end is said out");
    Expect(
        graph.EndsAtThePipelinesEnd() == std::vector<int>{1} && graph.asked->Ends() == 1 && graph.Errors().empty(),
        "the run's end was said out once, before the pipeline's");
  }
}

// A bin that is told nowhere to say a pair or the end: it says neither, and plays and ends all the same.
void TestWithoutSomewhereToSay() {
  Graph graph({kProgram, kStitched}, false);
  if (!graph.made.ok() || !graph.Play())
    return;
  graph.Push(graph.program, 0);
  graph.Push(graph.panorama, 0);
  Expect(
      Until([&] { return graph.At(kProgram).Taken() == 1 && graph.At(kStitched).Taken() == 1; }),
      "a pair is taken with nowhere to say it, and with nobody to ask whether a picture is a place's first");
  graph.End(graph.panorama);
  graph.End(graph.program);
  Expect(graph.Ended(10000), "and the pipeline's end comes with nowhere to say the end");
  Expect(graph.Errors().empty() && graph.asked->Pairs() == 0 && graph.asked->Ends() == 0, "nothing was said");
  // Streams that end before any picture, with nowhere to say it: Program's last, and the panorama's last.
  for (const bool program_last : {true, false}) {
    Graph none({kProgram, kStitched}, false);
    if (!none.made.ok() || !none.Play() || !none.PanoramaStarted())
      return;
    if (program_last)
      Expect(none.PushNow(none.panorama, gst_event_new_eos()), "the panorama's stream ends at the pad");
    none.End(none.program);
    Expect(none.Ended(10000), "the end of a stream without pictures comes");
    if (!program_last)
      Expect(none.PushNow(none.panorama, gst_event_new_eos()), "and the panorama's stream ends at the pad");
    Expect(none.Errors().empty(), "with no error");
  }
}

// An output that is not whole: an error on the bus where the end would have been.
void TestAnOutputThatIsNotWhole() {
  Graph graph({kProgram, kCopy, kStitched});
  if (!graph.made.ok() || !graph.Play() || !graph.PanoramaStarted())
    return;
  graph.At(kCopy).Set([&] { graph.At(kCopy).whole = absl::DataLossError("2 of 3 pictures are in the file"); });
  graph.Push(graph.program, 0);
  Expect(Until([&] { return graph.At(kCopy).Taken() == 1; }), "the copy takes Program's picture");
  // The copy's end, said by the test for its branch ahead of the stream's: the bin keeps it back while the
  // copy's output is finished, and the output waits for the stream's end to finish.
  GstElement* branch = graph.bin->sub_bins[kCopy].bin;
  const HeldEnd end(branch);
  gst_element_post_message(branch, end.Give());
  Expect(
      end.References() == 2,
      "the bin keeps a branch's end back while its output is finished: " + std::to_string(end.References()));
  graph.End(graph.program);
  Expect(Until([&] { return !graph.Errors().empty(); }), "an output that is not whole is an error on the bus");
  const auto errors = graph.Errors();
  Expect(
      errors.size() == 1 && errors[0] == "sink_bin: An archive is not whole: 2 of 3 pictures are in the file",
      "from the bin, with the output's words: " + (errors.empty() ? std::string("none") : errors[0]));
  Expect(
      Until([&] { return end.References() == 1; }, 3000),
      "the end that was kept back is dropped, and nobody keeps it: " + std::to_string(end.References()));
  Expect(!graph.Ended(300), "and no end follows it");
  Expect(graph.asked->Ends() == 0, "nor is the end said out");
  // The other output is finished on a thread of its own, which its branch's end starts.
  Expect(
      Until([&] { return graph.At(kProgram).Get<bool>([&] { return graph.At(kProgram).finishes == 1; }); }),
      "the other output was finished all the same");
  // The run has failed: the first panorama, which comes after it, opens nothing.
  Expect(graph.PushPictureNow(graph.panorama, 0) == GST_FLOW_OK, "a panorama comes after the failure");
  Expect(
      graph.StitchedAsked() == 0 && graph.Errors().size() == 1,
      "after an output that is not whole nothing more is opened, and nothing more is said");
}

// An output that cannot be opened: an error on the bus, and nothing else: the pictures go on.
void TestAnOutputThatCannotBeOpened() {
  for (const bool waiting : {false, true}) {
    Graph graph({kProgram, kCopy, kMobile});
    if (!graph.made.ok())
      continue;
    graph.refused[kCopy] = absl::UnavailableError("no encoder takes it");
    // A pipeline that stands in PAUSED when its first picture comes, as the application's does where its
    // device is no integrated one and the picture is there before it plays, or one that plays at once.
    // Either has arrived in the call: no sink of the bin waits for a picture.
    const auto started = gst_element_set_state(graph.pipeline, waiting ? GST_STATE_PAUSED : GST_STATE_PLAYING);
    Expect(started == GST_STATE_CHANGE_SUCCESS, "the graph starts, in the call");
    graph.Push(graph.program, 0);
    Expect(Until([&] { return !graph.Errors().empty(); }), "an output that cannot be opened is an error on the bus");
    const auto errors = graph.Errors();
    Expect(
        errors.size() == 1 && errors[0] == "sink_bin: An archive's output could not be opened: no encoder takes it",
        "from the bin, with the opener's words: " + (errors.empty() ? std::string("none") : errors[0]));
    {
      std::lock_guard<std::mutex> lock(graph.asked->mutex);
      Expect(
          graph.asked->program.size() == 2 && graph.asked->program[0].first == kProgram &&
              graph.asked->program[1].first == kCopy,
          "the outputs after the one that failed were not asked for");
    }
    if (waiting) {
      // The failure is the error on the bus, where the application reads it. No change of state is pending:
      // a wait for the pipeline's state answers at once, with the state it has. (A bin whose child has said
      // an error answers such a wait with a failure; what matters to who waits is that it is answered.)
      GstState state = GST_STATE_NULL;
      const gint64 asked = g_get_monotonic_time();
      const GstStateChangeReturn reached = gst_element_get_state(graph.pipeline, &state, nullptr, 10 * GST_SECOND);
      Expect(
          reached != GST_STATE_CHANGE_ASYNC && state == GST_STATE_PAUSED &&
              g_get_monotonic_time() - asked < 2 * G_USEC_PER_SEC,
          std::string("a wait for the pipeline's state answers at once behind the error: ") +
              gst_element_state_change_return_get_name(reached) + " in " + gst_element_state_get_name(state));
    }
    // More pictures change nothing: no output is opened for them, and none is given up before the stop.
    graph.Push(graph.program, kFrame);
    g_usleep(100000);
    Expect(graph.asked->Opened() == 2 && graph.Errors().size() == 1, "later pictures open nothing and say nothing");
    // The opening that failed is over: a pause of the process does not wait for it.
    const absl::StatusOr<bool> paused = PauseArchiveSinks(graph.bin->bin, true);
    Expect(paused.ok(), "a pause behind an output that could not be opened is answered: " + paused.status().ToString());
    Expect(PauseArchiveSinks(graph.bin->bin, false).ok(), "and so is the resume");
    Expect(
        graph.At(kProgram).Get<bool>([&] { return graph.At(kProgram).cancels == 0; }),
        "the output that had opened is not given up before the pipeline stops");
    Expect(gst_element_set_state(graph.pipeline, GST_STATE_NULL) == GST_STATE_CHANGE_SUCCESS, "the graph stops");
    Expect(
        graph.At(kProgram).Get<bool>([&] {
          return graph.At(kProgram).cancels == 1 && graph.At(kProgram).finishes == 0 && graph.At(kProgram).destroyed;
        }),
        "and is given up, unfinished, when it does");
    Expect(graph.asked->Ends() == 0, "no end is said out");
  }
  // An opener that hands back nothing.
  Graph graph({kProgram});
  if (!graph.made.ok() || !graph.Play())
    return;
  graph.refused[kProgram] = absl::OkStatus();
  graph.Push(graph.program, 0);
  Expect(Until([&] { return !graph.Errors().empty(); }), "an opener that makes no output is an error on the bus");
  const auto errors = graph.Errors();
  Expect(
      errors.size() == 1 && errors[0] == "sink_bin: An archive's output could not be opened: its opener made none",
      "in the bin's words: " + (errors.empty() ? std::string("none") : errors[0]));

  // Two outputs that cannot be opened, at one time: the Program archive's opener is still asked when the
  // stitched archive's has failed. The first failure is said, and that is all.
  Graph both({kProgram, kStitched});
  if (!both.made.ok() || !both.Play())
    return;
  both.refused[kProgram] = absl::UnavailableError("no encoder takes it");
  both.refused[kStitched] = absl::UnavailableError("the panorama does not fit");
  both.Hold(kProgram);
  both.Push(both.program, 0);
  Expect(Until([&] { return both.asked->Opened() == 1; }), "the Program archive's opener is asked, and waits");
  both.Push(both.panorama, 0);
  Expect(Until([&] { return !both.Errors().empty(); }), "the stitched archive's failure is said meanwhile");
  both.LetGo();
  g_usleep(200000);
  const auto said = both.Errors();
  Expect(
      said.size() == 1 &&
          said[0] == "sink_bin: The stitched archive's output could not be opened: the panorama does not fit",
      "and the failure that follows it is not: " + std::to_string(said.size()) + " said");
}

// A pipeline that is taken down with no end.
void TestAStopWithoutAnEnd() {
  {
    // While an output is finished. The thread that finishes it is in the output until the finishing has
    // answered, as it is in an archive's flush: the bin waits for the thread before it lets the output go.
    Graph graph({kProgram});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    graph.At(kProgram).Set([&] {
      graph.At(kProgram).hold_finish = true;
      graph.At(kProgram).linger_in_finish = true;
    });
    graph.End(graph.program);
    Expect(
        Until([&] { return graph.At(kProgram).Get<int>([&] { return graph.At(kProgram).finishes; }) == 1; }),
        "the output is asked to finish");
    Expect(
        gst_element_set_state(graph.pipeline, GST_STATE_NULL) == GST_STATE_CHANGE_SUCCESS,
        "the graph stops while the output is finished");
    Expect(
        graph.At(kProgram).Get<bool>([&] {
          return graph.At(kProgram).cancels == 1 && graph.At(kProgram).destroyed &&
              !graph.At(kProgram).gone_while_finishing;
        }),
        "the output is given up, and goes only once the thread that finishes it has left it");
    Expect(graph.asked->Ends() == 0 && graph.Errors().empty(), "no end and no error is said");
  }
  {
    // While pictures flow.
    Graph graph({kProgram, kCopy});
    if (!graph.made.ok() || !graph.Play())
      return;
    for (unsigned picture = 0; picture < 2; ++picture)
      graph.Push(graph.program, picture * kFrame);
    Expect(Until([&] { return graph.asked->Pairs() == 2; }), "two pairs are out");
    Expect(
        gst_element_set_state(graph.pipeline, GST_STATE_NULL) == GST_STATE_CHANGE_SUCCESS,
        "the graph stops with no end");
    for (const guint place : {kProgram, kCopy})
      Expect(
          graph.At(place).Get<bool>([&] {
            return graph.At(place).cancels == 1 && graph.At(place).finishes == 0 && graph.At(place).destroyed;
          }),
          "the output of place " + std::to_string(place) + " is given up once, never finished, and gone");
    Expect(graph.asked->Ends() == 0 && graph.Errors().empty(), "no end and no error is said");
  }
  {
    // While an output is being finished: the stop does not wait for it, and its end is dropped unsaid.
    Graph graph({kProgram});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.At(kProgram).Set([&] { graph.At(kProgram).hold_finish = true; });
    graph.Push(graph.program, 0);
    graph.End(graph.program);
    Expect(
        Until([&] { return graph.At(kProgram).Get<bool>([&] { return graph.At(kProgram).finishes == 1; }); }),
        "the output is being finished");
    Expect(!graph.Ended(200), "and its end is kept back");
    const gint64 begun = g_get_monotonic_time();
    Expect(
        gst_element_set_state(graph.pipeline, GST_STATE_NULL) == GST_STATE_CHANGE_SUCCESS, "the graph stops meanwhile");
    Expect(g_get_monotonic_time() - begun < 5 * G_USEC_PER_SEC, "without waiting for the output");
    Expect(
        graph.At(kProgram).Get<bool>([&] { return graph.At(kProgram).cancels == 1 && graph.At(kProgram).destroyed; }),
        "the output is given up and gone");
    Expect(graph.asked->Ends() == 0 && graph.Errors().empty(), "its end is dropped: no end and no error is said");
  }
  {
    // While an output is being opened: the bin gives it up as soon as it has it.
    Graph graph({kProgram, kCopy});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Hold(kCopy);
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Opened() == 2; }), "the copy's opener is asked, and waits");
    bool stopped = false;
    std::thread stop(
        [&] { stopped = gst_element_set_state(graph.pipeline, GST_STATE_NULL) == GST_STATE_CHANGE_SUCCESS; });
    Expect(
        Until([&] { return graph.At(kProgram).Get<bool>([&] { return graph.At(kProgram).cancels == 1; }); }),
        "the bin, going down, gives up the output that is open");
    Expect(
        graph.At(kCopy).Get<bool>([&] { return graph.At(kCopy).cancels == 0; }),
        "while the copy's is not the bin's yet");
    graph.LetGo();
    stop.join();
    Expect(stopped, "the graph stops once the opener has answered");
    Expect(
        graph.At(kCopy).Get<bool>(
            [&] { return graph.At(kCopy).cancels == 1 && graph.At(kCopy).finishes == 0 && graph.At(kCopy).destroyed; }),
        "the output that opened meanwhile is given up once, never finished, and gone");
    Expect(graph.asked->Ends() == 0 && graph.Errors().empty(), "no end and no error is said");
  }
  {
    // Before any picture: nothing was opened, and nothing is given up.
    Graph graph({kProgram, kStitched});
    if (!graph.made.ok() || !graph.Play())
      return;
    Expect(
        gst_element_set_state(graph.pipeline, GST_STATE_NULL) == GST_STATE_CHANGE_SUCCESS,
        "a graph without a picture stops");
    Expect(graph.asked->Opened() == 0, "and has opened nothing");
  }
  {
    // With an event kept for the stitched archive's element, which never came: it goes with the stop.
    Graph graph({kProgram, kStitched});
    if (!graph.made.ok() || !graph.Play())
      return;
    Expect(graph.PanoramaStarted(), "the panorama's stream has started");
    Held kept(OfTheStart());
    Expect(graph.PushNow(graph.panorama, kept.Give()) && kept.References() == 2, "an event of the start is kept");
    Expect(
        gst_element_set_state(graph.pipeline, GST_STATE_NULL) == GST_STATE_CHANGE_SUCCESS,
        "the graph stops before a panorama");
    Expect(kept.References() == 1, "and the event is not kept past the stop: " + std::to_string(kept.References()));
  }
  {
    // A bin that is never started goes with its last reference.
    auto sinks = Sinks({kProgram, kStitched});
    auto bin = std::make_unique<NvDsSinkBin>();
    ArchiveSinksOutputs outputs;
    outputs.pending_events = 16;
    outputs.open_program = [](guint, GstElement*, ArchivePictureTaken) { return absl::UnavailableError("not asked"); };
    outputs.open_stitched = [](guint, const GstCaps*, ArchivePictureTaken) {
      return absl::UnavailableError("not asked");
    };
    // What the bin is given goes with it: this stands for whatever its openers hold.
    auto given = std::make_shared<int>(0);
    outputs.end_out = [given] {};
    Expect(MakeArchiveSinks(sinks.size(), sinks.data(), bin.get(), 0, outputs).ok(), "a bin that is never started");
    outputs = ArchiveSinksOutputs();
    Expect(given.use_count() == 2, "keeps what it was given");
    if (bin->bin)
      gst_object_unref(gst_object_ref_sink(bin->bin));
    Expect(given.use_count() == 1, "and lets it go with its last reference: " + std::to_string(given.use_count()));
  }
}

// A stream that ends before any picture: nothing is opened, and the end goes out at once.
void TestAnEndWithoutPictures() {
  Graph graph({kProgram, kStitched});
  if (!graph.made.ok() || !graph.Play())
    return;
  graph.End(graph.panorama);
  graph.End(graph.program);
  Expect(graph.Ended(10000), "the pipeline's end comes from a stream without pictures");
  Expect(graph.asked->Opened() == 0, "no output was opened");
  // The two streams end on two threads: the end is out when the second has.
  Expect(Until([&] { return graph.asked->Ends() == 1; }), "the end is said out");
  g_usleep(50000);
  Expect(graph.asked->Ends() == 1, "once");
  Expect(graph.Errors().empty(), "no error was said");

  // One stream after the other. Program's ends: the pipeline's end comes, because the stitched archive has
  // nothing in the graph yet; the end is said out when the panorama's stream has ended too, at the pad.
  Graph apart({kProgram, kStitched});
  if (!apart.made.ok() || !apart.Play())
    return;
  Expect(apart.PanoramaStarted(), "the panorama's stream has started");
  apart.End(apart.program);
  Expect(apart.Ended(10000), "the pipeline's end comes when Program's stream has ended");
  Expect(apart.asked->Ends() == 0, "the end is not said out while the panorama's stream is open");
  Expect(apart.PushNow(apart.panorama, gst_event_new_eos()), "the panorama's stream ends at the pad");
  Expect(apart.asked->Ends() == 1 && apart.asked->Opened() == 0, "and the end is said out, with nothing opened");
  GstPad* canvas = apart.Canvas();
  Expect(!Sticky(canvas, GST_EVENT_EOS), "the pad keeps no end: nothing is behind it to end");
  // Said again, the Program archive's end is the pipeline's end again: its branch is the bin's one sink while
  // the stitched archive has no element, and a branch that has ended hands on an end it says again. Nothing
  // is said out for it.
  GstElement* branch = apart.bin->sub_bins[kProgram].bin;
  Expect(
      gst_element_post_message(branch, gst_message_new_eos(GST_OBJECT(branch))),
      "the test says the Program archive's end again");
  Expect(apart.Ended(10000), "the end of the bin's one sink, said again, is the pipeline's end again");
  Expect(gst_pad_send_event(canvas, gst_event_new_eos()), "the test ends the panorama's stream again");
  gst_object_unref(canvas);
  Expect(apart.asked->Ends() == 1 && apart.Errors().empty(), "the end was said out once, with no error");
}

// The stitched archive beside a Program archive: its output brings its element into a playing pipeline.
void TestTheStitchedArchive() {
  Graph graph({kProgram, kStitched});
  if (!graph.made.ok() || !graph.Play())
    return;
  GstState state = GST_STATE_NULL;
  // No sink of the bin waits for a picture: the pipeline plays before Program's first picture is in.
  Expect(
      gst_element_get_state(graph.pipeline, &state, nullptr, 0) == GST_STATE_CHANGE_SUCCESS &&
          state == GST_STATE_PLAYING,
      "the graph plays before a picture comes");
  graph.Push(graph.program, 0);
  Expect(Until([&] { return graph.asked->Opened() == 1; }), "Program's first picture opens its archive's output");
  const auto before = graph.States();
  Expect(!before.empty() && before.back() == "PAUSED>PLAYING", "the pipeline said that it plays");
  Expect(graph.asked->Opened() == 1, "Program's picture opened the Program archive's output alone");

  // An event of the stream's start that GStreamer holds for no pad, as the batch layer's own are: it
  // comes behind the segment and ahead of the first panorama.
  Expect(
      gst_element_send_event(
          graph.panorama, gst_event_new_custom(GST_EVENT_CUSTOM_DOWNSTREAM, gst_structure_new_empty("of-the-start"))),
      "the test sends an event that is not sticky");
  // The first panorama, into the playing pipeline.
  graph.Push(graph.panorama, 0);
  Expect(Until([&] { return graph.At(kStitched).Taken() == 1; }), "the stitched archive's output takes the panorama");
  {
    std::lock_guard<std::mutex> lock(graph.asked->mutex);
    Expect(
        graph.asked->stitched.size() == 1 && graph.asked->stitched[0].first == kStitched &&
            graph.asked->stitched[0].second.find("width=(int)64") != std::string::npos &&
            graph.asked->stitched[0].second.find("BGR10A2_LE") != std::string::npos,
        "it was opened once, for its place, with the panorama's caps");
  }
  Expect(
      graph.stitched_element && GST_OBJECT_PARENT(graph.stitched_element) == GST_OBJECT(graph.bin->bin),
      "the element it brought is in the bin");
  GstPad* canvas = gst_element_get_static_pad(graph.bin->bin, "stitched_sink");
  GstPad* target = canvas ? gst_ghost_pad_get_target(GST_GHOST_PAD(canvas)) : nullptr;
  Expect(
      target && graph.stitched_element && GST_OBJECT_PARENT(target) == GST_OBJECT(graph.stitched_element),
      "and has the pad `stitched_sink`");
  if (target)
    gst_object_unref(target);
  if (canvas)
    gst_object_unref(canvas);
  if (graph.stitched_element) {
    GstState element = GST_STATE_NULL;
    Expect(
        gst_element_get_state(graph.stitched_element, &element, nullptr, 0) == GST_STATE_CHANGE_SUCCESS &&
            element == GST_STATE_PLAYING,
        "in the bin's state");
    Expect(Property<gboolean>(graph.stitched_handoff, "async") == FALSE, "its sink does not preroll");
  }
  // Every event that came before the element reaches it once, in its order, ahead of the panorama: the
  // sticky ones, and the one GStreamer holds for no pad.
  Expect(
      graph.At(kStitched).before_first_picture ==
          std::vector<std::string>({"stream-start", "caps", "segment", "custom-downstream"}),
      "the output reads stream-start, caps, segment and the event that is not sticky, once each and in that "
      "order, before its first panorama: " +
          [&] {
            std::string read;
            for (const auto& name : graph.At(kStitched).before_first_picture)
              read += name + " ";
            return read;
          }());
  // The pipeline stays as it was: an element added to it did not take it back to PAUSED.
  Expect(
      gst_element_get_state(graph.pipeline, &state, nullptr, 0) == GST_STATE_CHANGE_SUCCESS &&
          state == GST_STATE_PLAYING,
      "the pipeline still plays");
  Expect(graph.States() == before, "and has said no second change of its state");
  Expect(graph.Errors().empty(), "no error was said");

  // A pair is out when the Program archive has its picture and the stitched archive its panorama.
  Expect(Until([&] { return graph.asked->Pairs() == 1; }), "the first pair is out");
  graph.Push(graph.panorama, kFrame);
  Expect(Until([&] { return graph.At(kStitched).Taken() == 2; }), "a second panorama is taken");
  g_usleep(100000);
  Expect(graph.asked->Pairs() == 1, "which is no pair without its Program picture");
  graph.Push(graph.program, kFrame);
  Expect(Until([&] { return graph.asked->Pairs() == 2; }), "the pair is out with it");
  Expect(graph.asked->Opened() == 2 && graph.States() == before, "nothing more was opened or changed");

  // The end waits for both.
  graph.At(kStitched).Set([&] { graph.At(kStitched).hold_finish = true; });
  graph.End(graph.panorama);
  graph.End(graph.program);
  Expect(!graph.Ended(300), "the pipeline's end waits for the stitched archive");
  graph.At(kStitched).Set([&] { graph.At(kStitched).hold_finish = false; });
  Expect(graph.Ended(10000), "and comes once it is whole");
  Expect(graph.asked->Ends() == 1 && graph.Errors().empty(), "the end is said out once, with no error");
}

// The stitched archive behind a stitcher that says its caps twice before its first panorama (unit 30m): the
// cameras' size where it starts without its maps, and its canvas's once its first output is sized. Both
// events come to the pad `stitched_sink` ahead of the first panorama and are kept. The output is opened with
// the caps the stream has by then, and its element is handed one caps event, the later one, in the first
// one's place: the stream a stitcher that had its canvas from its start would have sent.
void TestTheStitchedArchiveBehindTwoCaps() {
  Graph graph({kStitched});
  if (!graph.made.ok() || !graph.Play())
    return;
  Expect(graph.PanoramaStarted(), "the panorama's stream has started, with the caps of the cameras' size");
  Held between(OfTheStart());
  Expect(graph.PushNow(graph.panorama, between.Give()), "an event that is not sticky comes behind the first caps");
  // The stand-in source says its second caps as a source does: the caps are its own from here on, and their
  // event comes on its thread, ahead of the segment and the first panorama. (Caps pushed past the source
  // would be taken back by it: it says its own again when the element's pad is linked behind it.)
  GstCaps* canvas =
      gst_caps_from_string("video/x-raw(memory:NVMM),format=BGR10A2_LE,width=96,height=24,framerate=25/1");
  gst_app_src_set_caps(GST_APP_SRC(graph.panorama), canvas);
  gst_caps_unref(canvas);
  graph.Push(graph.panorama, 0);
  Expect(Until([&] { return graph.At(kStitched).Taken() == 1; }), "the stitched archive's output takes the panorama");
  {
    std::lock_guard<std::mutex> lock(graph.asked->mutex);
    Expect(
        graph.asked->stitched.size() == 1 && graph.asked->stitched[0].first == kStitched &&
            graph.asked->stitched[0].second.find("width=(int)96") != std::string::npos &&
            graph.asked->stitched[0].second.find("height=(int)24") != std::string::npos,
        "it was opened once, with the caps of the canvas's size: " +
            (graph.asked->stitched.empty() ? std::string("not opened") : graph.asked->stitched[0].second));
  }
  // One caps event reaches the element, where the first one stood: behind the stream's start and ahead of
  // the event that came between the two.
  Expect(
      graph.At(kStitched).before_first_picture ==
          std::vector<std::string>({"stream-start", "caps", "custom-downstream", "segment"}),
      "the output reads stream-start, one caps event, the event that came behind the first caps, and the "
      "segment, before its first panorama: " +
          [&] {
            std::string read;
            for (const auto& name : graph.At(kStitched).before_first_picture)
              read += name + " ";
            return read;
          }());
  // And that event is the later one: the element's pad has the canvas's caps.
  GstPad* pad = graph.Canvas();
  GstPad* target = pad ? gst_ghost_pad_get_target(GST_GHOST_PAD(pad)) : nullptr;
  GstCaps* has = target ? gst_pad_get_current_caps(target) : nullptr;
  int width = 0, height = 0;
  if (has) {
    const GstStructure* fields = gst_caps_get_structure(has, 0);
    gst_structure_get_int(fields, "width", &width);
    gst_structure_get_int(fields, "height", &height);
    gst_caps_unref(has);
  }
  Expect(
      width == 96 && height == 24,
      "the element's pad has the caps of the canvas's size: " + std::to_string(width) + "x" + std::to_string(height));
  if (target)
    gst_object_unref(target);
  if (pad)
    gst_object_unref(pad);
  Expect(graph.Errors().empty(), "no error was said");
  graph.Push(graph.program, 0);
  Expect(Until([&] { return graph.asked->Pairs() == 1; }), "the pair is out once Program's picture is dropped");
  graph.End(graph.panorama);
  graph.End(graph.program);
  Expect(graph.Ended(10000), "the pipeline's end comes");
  Expect(graph.asked->Ends() == 1 && graph.Errors().empty(), "the end is said out once, with no error");
}

// The stitched archive alone: Program's pictures are dropped and still counted.
void TestAStitchedPictureAlone() {
  Graph graph({kStitched});
  if (!graph.made.ok() || !graph.Play())
    return;
  graph.Push(graph.program, 0);
  graph.Push(graph.program, kFrame);
  g_usleep(100000);
  Expect(
      graph.asked->Pairs() == 0 && graph.asked->Opened() == 0, "Program's pictures alone are no pair and open nothing");
  graph.Push(graph.panorama, 0);
  Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out once the stitched archive has its panorama");
  graph.Push(graph.panorama, kFrame);
  Expect(Until([&] { return graph.asked->Pairs() == 2; }), "and the second with the second");
  graph.Push(graph.panorama, 2 * kFrame);
  Expect(Until([&] { return graph.At(kStitched).Taken() == 3; }), "a third panorama is taken");
  g_usleep(100000);
  Expect(graph.asked->Pairs() == 2, "which is no pair before Program's third picture is dropped");
  graph.Push(graph.program, 2 * kFrame);
  Expect(Until([&] { return graph.asked->Pairs() == 3; }), "and is one after");
  graph.End(graph.panorama);
  graph.End(graph.program);
  Expect(graph.Ended(10000), "the pipeline's end comes");
  Expect(graph.asked->Ends() == 1 && graph.Errors().empty(), "the end is said out once, with no error");
  {
    std::lock_guard<std::mutex> lock(graph.asked->mutex);
    Expect(
        graph.asked->pairs.size() == 3 && graph.asked->pairs[2] == std::make_pair(uint64_t{2}, 2 * kFrame),
        "the pairs carry their pictures' timestamps");
  }
}

// A stitched archive that cannot be opened, one whose opener brings no element, and one whose opener says
// it opened and hands back nothing.
void TestAStitchedArchiveThatCannotBeOpened() {
  enum { kRefused, kNoElement, kNoOutput };
  for (const int how : {kRefused, kNoElement, kNoOutput}) {
    const bool no_element = how != kRefused;
    Graph graph({kProgram, kStitched});
    if (!graph.made.ok() || !graph.Play())
      continue;
    if (how == kNoElement)
      graph.brings = Graph::Brings::kNothing;
    else if (how == kNoOutput)
      graph.refused[kStitched] = absl::OkStatus();
    else
      graph.refused[kStitched] = absl::UnavailableError("the panorama does not fit");
    graph.Push(graph.panorama, 0);
    Expect(
        Until([&] { return !graph.Errors().empty(); }),
        "a stitched archive that cannot be opened is an error on the bus");
    const auto errors = graph.Errors();
    const std::string expected = std::string("sink_bin: The stitched archive's output could not be opened: ") +
        (no_element ? "its opener brought no element for the panorama" : "the panorama does not fit");
    Expect(
        errors.size() == 1 && errors[0] == expected,
        "in these words: " + (errors.empty() ? std::string("none") : errors[0]));
    // Panoramas are dropped from here on, the end among them; Program's pictures open nothing more.
    graph.Push(graph.panorama, kFrame);
    graph.Push(graph.program, 0);
    graph.End(graph.panorama);
    g_usleep(150000);
    Expect(
        graph.asked->Opened() == 1 && graph.Errors().size() == 1, "nothing more is opened, and nothing more is said");
    Expect(!graph.CanvasHasTarget(), "the pad `stitched_sink` has no target");
    Expect(gst_element_set_state(graph.pipeline, GST_STATE_NULL) == GST_STATE_CHANGE_SUCCESS, "the graph stops");
    Expect(graph.asked->Ends() == 0, "no end is said out");
    if (how == kNoElement)
      Expect(
          graph.At(kStitched).Get<bool>([&] { return graph.At(kStitched).destroyed; }),
          "an output that brought no element is gone");
  }

  // The streams of a run that failed end, each without anything behind it: the end is not said out.
  Graph graph({kProgram, kStitched});
  if (!graph.made.ok() || !graph.Play())
    return;
  graph.refused[kStitched] = absl::UnavailableError("the panorama does not fit");
  // Program's picture first: its output opens, and the pipeline plays.
  graph.Push(graph.program, 0);
  Expect(Until([&] { return graph.At(kProgram).Taken() == 1; }), "the Program archive's output takes its picture");
  graph.Push(graph.panorama, 0);
  Expect(Until([&] { return !graph.Errors().empty(); }), "the stitched archive's output is refused");
  Expect(graph.PushNow(graph.panorama, gst_event_new_eos()), "the panorama's stream ends at the pad");
  graph.End(graph.program);
  Expect(graph.EndedBehindErrors(10000), "the pipeline's end comes behind the error");
  Expect(
      graph.At(kProgram).Get<bool>([&] { return graph.At(kProgram).finishes == 1; }),
      "with the Program archive's output finished");
  Expect(graph.asked->Ends() == 0 && graph.Errors().size() == 1, "the end of a run that failed is not said out");
}

// A stitched archive whose element the bin cannot take. It is an error in the bin's words; the output is
// given up; and the element is as it came: no child of the bin, stopped, with the pad `stitched_sink` left
// without a target and nothing kept of what waited for the element.
void TestAStitchedElementTheBinCannotTake() {
  struct Case {
    Graph::Brings brings;
    const char* what;
    const char* words;
  };
  for (const Case& wrong :
       {Case{
            Graph::Brings::kRefusesCaps,
            "does not take the stream's caps",
            "its element did not take the panorama's caps event"},
        Case{
            Graph::Brings::kNamedAsAChild,
            "has the name of a child of the sinks",
            "its element could not be added to the sinks"},
        Case{Graph::Brings::kNoPad, "has no pad `sink`", "its element could not be started"},
        Case{
            Graph::Brings::kPadTaken, "has its pad linked already", "its element could not take the panorama's pad"}}) {
    const std::string what = std::string("an element that ") + wrong.what;
    Graph graph({kProgram, kStitched});
    if (!graph.made.ok() || !graph.Play())
      continue;
    graph.brings = wrong.brings;
    turned_down = 0;
    after_turned_down = 0;
    // An event of the stream's start behind the segment, which the test keeps a reference of.
    Held event(OfTheStart());
    Expect(gst_element_send_event(graph.panorama, event.Give()), what + ": the test sends an event of the start");
    graph.Push(graph.panorama, 0);
    Expect(Until([&] { return !graph.Errors().empty(); }), what + " is an error on the bus");
    const auto errors = graph.Errors();
    Expect(
        errors.size() == 1 &&
            errors[0] == std::string("sink_bin: The stitched archive's output could not be opened: ") + wrong.words,
        what + ", in these words: " + (errors.empty() ? std::string("none") : errors[0]));
    Expect(
        Until([&] {
          return graph.At(kStitched).Get<bool>(
              [&] { return graph.At(kStitched).cancels == 1 && graph.At(kStitched).destroyed; });
        }),
        what + ": the output is given up once, and gone");
    GstElement* element = graph.stitched_element;
    Expect(element && GST_OBJECT_PARENT(element) == nullptr, what + " is no child of the bin");
    GstState state = GST_STATE_PLAYING;
    Expect(
        element && gst_element_get_state(element, &state, nullptr, 0) == GST_STATE_CHANGE_SUCCESS &&
            state == GST_STATE_NULL,
        what + " is stopped");
    Expect(!graph.CanvasHasTarget(), what + ": the pad `stitched_sink` has no target");
    if (wrong.brings == Graph::Brings::kRefusesCaps) {
      Expect(
          turned_down.load() == 1 && after_turned_down.load() == 0,
          what + " is handed nothing after the event it turned down: " + std::to_string(after_turned_down.load()));
    }
    if (wrong.brings != Graph::Brings::kPadTaken)
      Expect(
          event.References() == 1,
          what + ": no event that waited for it is kept: " + std::to_string(event.References()));
    if (element && wrong.brings != Graph::Brings::kNoPad)
      Expect(
          PadReferences(element, "sink") == 1,
          what + ": its pad has its own reference alone: " + std::to_string(PadReferences(element, "sink")));
    // Panoramas are dropped from here on.
    graph.Push(graph.panorama, kFrame);
    g_usleep(100000);
    Expect(graph.asked->Opened() == 1 && graph.Errors().size() == 1, what + ": nothing more is opened or said");
    Expect(
        gst_element_set_state(graph.pipeline, GST_STATE_NULL) == GST_STATE_CHANGE_SUCCESS, what + ": the graph stops");
    Expect(graph.asked->Ends() == 0, what + ": no end is said out");
  }
}

// What a stitched archive's element may be and do: turn down an event that is not sticky, and be a sink
// by itself.
void TestOtherStitchedElements() {
  {
    Graph graph({kProgram, kStitched});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.brings = Graph::Brings::kRefusesTheRest;
    turned_down = 0;
    after_turned_down = 0;
    // Program's picture first: the pipeline plays, and an output takes its pictures.
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.At(kProgram).Taken() == 1; }), "the Program archive's output takes its picture");
    Expect(gst_element_send_event(graph.panorama, OfTheStart()), "the test sends an event that is not sticky");
    graph.Push(graph.panorama, 0);
    Expect(
        Until([&] { return graph.At(kStitched).Taken() == 1; }),
        "an element that turns down an event that is not sticky takes the panorama all the same");
    Expect(turned_down.load() == 1 && graph.Errors().empty(), "having turned the event down, with no error");
    Expect(graph.CanvasHasTarget(), "it has the pad `stitched_sink`");
  }
  {
    Graph graph({kProgram, kStitched});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.brings = Graph::Brings::kASink;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.At(kProgram).Taken() == 1; }), "the Program archive's output takes its picture");
    graph.Push(graph.panorama, 0);
    Expect(
        Until([&] { return graph.At(kStitched).Taken() == 1; }),
        "an element that is a sink by itself takes the panorama");
    Expect(
        graph.stitched_element && GST_OBJECT_PARENT(graph.stitched_element) == GST_OBJECT(graph.bin->bin) &&
            Property<gboolean>(graph.stitched_element, "async") == FALSE,
        "in the bin, set not to preroll");
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    graph.End(graph.panorama);
    graph.End(graph.program);
    Expect(graph.Ended(10000), "and the pipeline's end comes");
    Expect(graph.asked->Ends() == 1 && graph.Errors().empty(), "the end is said out once, with no error");
  }
}

// A panorama that comes without caps: nothing says what it is, and its opener is not asked.
void TestAPanoramaWithoutCaps() {
  Graph graph({kProgram, kStitched}, true, false);
  if (!graph.made.ok() || !graph.Play())
    return;
  graph.Push(graph.panorama, 0);
  Expect(Until([&] { return !graph.Errors().empty(); }), "a panorama without caps is an error on the bus");
  const auto errors = graph.Errors();
  Expect(
      errors.size() == 1 &&
          errors[0] ==
              "sink_bin: The stitched archive's output could not be opened: the panorama came without its caps",
      "in these words: " + (errors.empty() ? std::string("none") : errors[0]));
  Expect(graph.asked->Opened() == 0, "and its opener was not asked");
}

// The events that come to the pad `stitched_sink` before the first panorama: which are kept for the
// element, how many, and what becomes of them when the opening fails.
void TestEventsBeforeThePanorama() {
  Graph graph({kProgram, kStitched});
  if (!graph.made.ok() || !graph.Play())
    return;
  // The stream's start and its caps are the first two.
  Expect(graph.PanoramaStarted(), "the panorama's stream has started");
  Held first(OfTheStart());
  Expect(graph.PushNow(graph.panorama, first.Give()), "an event that is not sticky is taken at the pad");
  Expect(first.References() == 2, "and kept for the element: " + std::to_string(first.References()));
  // An event out of band has no place in the stream's order: it is not the element's to be handed later.
  Held aside(gst_event_new_custom(GST_EVENT_CUSTOM_DOWNSTREAM_OOB, gst_structure_new_empty("aside")));
  graph.PushNow(graph.panorama, aside.Give());
  Expect(aside.References() == 1, "an event out of band is not kept: " + std::to_string(aside.References()));
  int taken = 1;
  while (taken < 80 && graph.Errors().empty()) {
    graph.PushNow(graph.panorama, OfTheStart());
    ++taken;
  }
  Expect(
      taken == 63,
      "64 events are kept, the stream's start, its caps and 62 more, and the next is an error: " +
          std::to_string(taken));
  const auto errors = graph.Errors();
  Expect(
      errors.size() == 1 &&
          errors[0] ==
              "sink_bin: The stitched archive's output could not be opened: more than 64 events came before the "
              "first panorama",
      "in these words: " + (errors.empty() ? std::string("none") : errors[0]));
  Expect(first.References() == 1, "what was kept goes with the failure: " + std::to_string(first.References()));
  Held late(OfTheStart());
  graph.PushNow(graph.panorama, late.Give());
  Expect(late.References() == 1, "an event after the failure is not kept: " + std::to_string(late.References()));
  graph.Push(graph.panorama, 0);
  g_usleep(100000);
  Expect(
      graph.asked->Opened() == 0 && graph.Errors().size() == 1,
      "a panorama after it opens nothing, and nothing more is said");
}

// An end whose output cannot be finished, because the process can start no thread to finish it on: an
// error on the bus in the end's place. The test takes the process's own allowance of threads away for
// that moment. Where the kernel does not hold this process to its allowance the case is not run, and says so.
void TestAnEndThatCannotBeFinished() {
  Graph graph({kProgram, kStitched});
  if (!graph.made.ok() || !graph.Play() || !graph.PanoramaStarted())
    return;
  graph.Push(graph.program, 0);
  Expect(Until([&] { return graph.At(kProgram).Taken() == 1; }), "Program's picture is taken");
  struct rlimit allowed{};
  if (getrlimit(RLIMIT_NPROC, &allowed) != 0) {
    std::cout << "an end that cannot be finished: not run, the allowance of threads cannot be read" << std::endl;
    return;
  }
  struct rlimit none = allowed;
  none.rlim_cur = 1;
  bool held_to_it = setrlimit(RLIMIT_NPROC, &none) == 0;
  if (held_to_it) {
    try {
      std::thread probe([] {});
      probe.join();
      held_to_it = false;
    } catch (const std::system_error&) {
    }
  }
  if (!held_to_it) {
    setrlimit(RLIMIT_NPROC, &allowed);
    std::cout << "an end that cannot be finished: not run, this process is not held to its allowance of threads"
              << std::endl;
    return;
  }
  // The Program archive's end, said by the test for its branch: the bin has it before the call returns.
  GstElement* branch = graph.bin->sub_bins[kProgram].bin;
  const HeldEnd end(branch);
  gst_element_post_message(branch, end.Give());
  const bool said = !graph.Errors().empty();
  setrlimit(RLIMIT_NPROC, &allowed);
  Expect(said, "an end that cannot be finished is an error on the bus");
  Expect(end.References() == 1, "the end is dropped, and nobody keeps it: " + std::to_string(end.References()));
  const auto errors = graph.Errors();
  const std::string words = "sink_bin: An archive could not be finished: ";
  Expect(
      errors.size() == 1 && errors[0].compare(0, words.size(), words) == 0 && errors[0].size() > words.size(),
      "in the bin's words, with the system's: " + (errors.empty() ? std::string("none") : errors[0]));
  Expect(!graph.EndedBehindErrors(300), "and no end follows it");
  Expect(
      graph.At(kProgram).Get<bool>([&] { return graph.At(kProgram).finishes == 0; }) && graph.asked->Ends() == 0,
      "the output was not asked to finish, and the end is not said out");
  // The run has failed: the first panorama, which comes after it, opens nothing.
  Expect(graph.PushPictureNow(graph.panorama, 0) == GST_FLOW_OK, "a panorama comes after the failure");
  Expect(
      graph.StitchedAsked() == 0 && graph.Errors().size() == 1,
      "after an end that could not be finished nothing more is opened, and nothing more is said");
  Expect(gst_element_set_state(graph.pipeline, GST_STATE_NULL) == GST_STATE_CHANGE_SUCCESS, "the graph stops");
  Expect(
      graph.At(kProgram).Get<bool>([&] { return graph.At(kProgram).cancels == 1 && graph.At(kProgram).destroyed; }),
      "and the output is given up and gone");
}

// What comes while a bin gives its outputs up on its way down, when its pads still take what comes:
// nothing is finished for it, nothing opened and nothing kept. The test's stand-in says the moment.
void TestWhileTheOutputsAreGivenUp() {
  // An end: the Program archive's branch says its end while its output is given up.
  {
    Graph graph({kProgram});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    GstElement* branch = graph.bin->sub_bins[kProgram].bin;
    bool said = false;
    graph.At(kProgram).at_cancel = [&] {
      said = gst_element_post_message(branch, gst_message_new_eos(GST_OBJECT(branch)));
    };
    Expect(gst_element_set_state(graph.pipeline, GST_STATE_READY) == GST_STATE_CHANGE_SUCCESS, "the graph goes down");
    Expect(said, "the test says the branch's end while its output is given up");
    const int finishes = graph.At(kProgram).Get<int>([&] { return graph.At(kProgram).finishes; });
    const int cancels = graph.At(kProgram).Get<int>([&] { return graph.At(kProgram).cancels; });
    Expect(
        finishes == 0 && cancels == 1,
        "an end that comes while the outputs are given up finishes nothing: " + std::to_string(finishes));
    Expect(!graph.Ended(100) && graph.asked->Ends() == 0 && graph.Errors().empty(), "and is no end of the stream");
  }
  // Program's first picture: the stitched archive's output is open and given up, and the picture comes.
  {
    Graph graph({kProgram, kStitched});
    if (!graph.made.ok() || !graph.Play() || !graph.Started("sink") || !graph.PanoramaStarted())
      return;
    // The first panorama goes down on the test's own thread: it has been through the bin's pad when the
    // call returns, so its output is open and the bin's. Of a panorama the source sends by itself the test
    // only knows when its opener is asked, which is before the bin has the output: a bin that goes down in
    // between gives that output up later, on the thread that opened it, and Program's picture is then sent
    // from another moment than the row means.
    Expect(graph.PushPictureNow(graph.panorama, 0) == GST_FLOW_OK, "the first panorama comes");
    Expect(graph.StitchedAsked() == 1, "and has opened the stitched archive's output");
    GstFlowReturn flow = GST_FLOW_ERROR;
    graph.At(kStitched).at_cancel = [&] { flow = graph.PushPictureNow(graph.program, 0); };
    Expect(gst_element_set_state(graph.pipeline, GST_STATE_READY) == GST_STATE_CHANGE_SUCCESS, "the graph goes down");
    Expect(
        flow == GST_FLOW_OK,
        std::string("the test sends Program's first picture while the outputs are given up: ") +
            gst_flow_get_name(flow));
    Expect(
        graph.ProgramAsked() == 0 && graph.Errors().empty(),
        "a first Program picture that comes while the outputs are given up opens nothing");
  }
  // A seek, and the picture that comes as the first of its place: the preview's output is open and given
  // up. The output is asked for neither: it is going.
  {
    Graph graph({kPreview});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    absl::Status began = absl::UnknownError("no seek was begun");
    GstFlowReturn flow = GST_FLOW_ERROR;
    graph.At(kPreview).at_cancel = [&] {
      began = BeginArchiveSinksSeek(graph.bin->bin, 121);
      ArchiveSinksSeekFlushed(graph.bin->bin);
      graph.first_of_a_place = true;
      flow = graph.PushPictureNow(graph.program, kFrame);
    };
    Expect(gst_element_set_state(graph.pipeline, GST_STATE_READY) == GST_STATE_CHANGE_SUCCESS, "the graph goes down");
    Expect(began.ok(), "a seek that begins while the outputs are given up has nothing to begin: " + began.ToString());
    Expect(
        graph.At(kPreview).Get<size_t>([&] { return graph.At(kPreview).seeks.size(); }) == 0,
        "and asks no output to begin it");
    Expect(
        !graph.first_of_a_place,
        std::string("the test sends a picture then, which asks whether it is a place's first: ") +
            gst_flow_get_name(flow));
    Expect(
        graph.At(kPreview).Get<size_t>([&] { return graph.At(kPreview).taken_at_first.size(); }) == 0 &&
            graph.Errors().empty(),
        "an output that is given up is not told of a place's first picture");
  }
  // An event and the first panorama: the Program archive's output is open and given up, and they come.
  {
    Graph graph({kProgram, kStitched});
    if (!graph.made.ok() || !graph.Play() || !graph.PanoramaStarted())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.At(kProgram).Taken() == 1; }), "Program's picture is taken");
    const Held late(OfTheStart());
    int kept = 0;
    GstFlowReturn flow = GST_FLOW_ERROR;
    graph.At(kProgram).at_cancel = [&] {
      graph.PushNow(graph.panorama, late.Give());
      kept = late.References();
      flow = graph.PushPictureNow(graph.panorama, 0);
    };
    Expect(gst_element_set_state(graph.pipeline, GST_STATE_READY) == GST_STATE_CHANGE_SUCCESS, "the graph goes down");
    Expect(kept == 1, "an event that comes while the outputs are given up is not kept: " + std::to_string(kept));
    Expect(flow == GST_FLOW_OK, "the test sends the first panorama while the outputs are given up");
    Expect(
        graph.StitchedAsked() == 0 && !graph.CanvasHasTarget() && graph.Errors().empty(),
        "a first panorama that comes while the outputs are given up opens nothing");
  }
}

// What a graph leaves when it is gone: nothing of the bin's keeps the panorama's caps, the element the
// stitched archive's output brought, or the element that output reads.
void TestWhatAGraphLeaves() {
  GstCaps* caps = nullptr;
  gpointer element = nullptr, handoff = nullptr;
  {
    Graph graph({kStitched});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    graph.Push(graph.panorama, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    GstPad* canvas = graph.Canvas();
    caps = gst_pad_get_current_caps(canvas);
    gst_object_unref(canvas);
    element = graph.stitched_element;
    handoff = graph.stitched_handoff;
    g_object_add_weak_pointer(G_OBJECT(element), &element);
    g_object_add_weak_pointer(G_OBJECT(handoff), &handoff);
    graph.End(graph.panorama);
    graph.End(graph.program);
    Expect(graph.Ended(10000), "the pipeline's end comes");
  }
  Expect(
      !element && !handoff,
      "with the graph gone, so are the element the stitched archive's output brought and the one it reads");
  Expect(caps != nullptr, "the panorama's pad had the stream's caps");
  if (!caps)
    return;
  Expect(
      GST_MINI_OBJECT_REFCOUNT_VALUE(caps) == 1,
      "and the test's reference to the panorama's caps is the only one: " +
          std::to_string(GST_MINI_OBJECT_REFCOUNT_VALUE(caps)));
  gst_caps_unref(caps);
}

// The outputs open in a pipeline that waits for its sinks' first picture, and take pictures once it plays.
// How many pauses and resumes the output of `place` was asked for.
std::pair<int, int> PausesOf(Graph& graph, guint place) {
  return graph.At(place).Get<std::pair<int, int>>(
      [&] { return std::make_pair(graph.At(place).pauses, graph.At(place).resumes); });
}

// How often the output of `place` was asked to finish.
int FinishesOf(Graph& graph, guint place) {
  return graph.At(place).Get<int>([&] { return graph.At(place).finishes; });
}

// The Program stream of `graph` ends while the first of its two outputs is asked to pause: on the thread
// that pauses, before that output answers, and with each output's end read and each asked to finish by
// then. `ended`: whether it did.
void EndWhileAsked(Graph& graph, std::atomic<bool>* ended) {
  graph.At(kProgram).Set([&graph, ended] {
    graph.At(kProgram).at_pause = [&graph, ended] {
      const bool taken = gst_app_src_end_of_stream(GST_APP_SRC(graph.program)) == GST_FLOW_OK;
      const auto read = [&graph](guint place) {
        return graph.At(place).Get<bool>([&] { return graph.At(place).reading_ended; });
      };
      const auto both = [&] {
        return read(kProgram) && read(kCopy) && FinishesOf(graph, kProgram) == 1 && FinishesOf(graph, kCopy) == 1;
      };
      *ended = taken && Until(both);
    };
  });
}

// A pause of the process on a thread of its own: whether it has returned, and what it answered.
struct Pausing {
  std::atomic<bool> returned{false};
  absl::StatusOr<bool> answer{false};
  std::thread thread;
  explicit Pausing(GstElement* sinks)
      : thread([this, sinks] {
          answer = PauseArchiveSinks(sinks, true);
          returned = true;
        }) {}
  ~Pausing() {
    thread.join();
  }
};

// An opening that fails, and a pause of the process asked while its error is posted. A pause waits for an
// opening that is under way, and it is asked under the run's pause's lock; a posted error runs the
// application's synchronous handler on the thread that posts it. So the error is posted once the opening it
// came from is over: a pause asked from inside the handler returns while the handler still runs. Posted
// inside the opening, that pause would wait for the handler's own thread.
void TestAFailedOpeningAndAPause() {
  for (const bool stitched : {false, true}) {
    // The second Program archive's opener fails, with the first one's output open; or the stitched
    // archive's does, with nothing open.
    Graph graph(stitched ? std::initializer_list<guint>{kStitched} : std::initializer_list<guint>{kProgram, kCopy});
    if (!graph.made.ok())
      continue;
    const guint failing = stitched ? kStitched : kCopy;
    graph.refused[failing] = absl::UnavailableError("no encoder takes it");
    std::atomic<bool> asked{false}, in_time{false};
    std::unique_ptr<Pausing> pausing;
    graph.while_an_error_is_posted = [&] {
      pausing = std::make_unique<Pausing>(graph.bin->bin);
      in_time = Until([&] { return pausing->returned.load(); }, 3000);
      asked = true;
    };
    if (!graph.Play())
      continue;
    graph.Push(stitched ? graph.panorama : graph.program, 0);
    const std::string which = stitched ? "the stitched archive's opening: " : "a Program archive's opening: ";
    Expect(Until([&] { return asked.load(); }), which + "its failure is posted, and the test's handler has run");
    if (!asked)
      continue;
    Expect(
        in_time.load(),
        which +
            "a pause asked while the error is posted returns while the handler still runs: it does not wait "
            "for the opening that failed");
    Expect(Until([&] { return pausing->returned.load(); }), which + "the pause returns");
    Expect(pausing->answer.ok() && *pausing->answer, which + "and is made: " + pausing->answer.status().ToString());
    const auto errors = graph.Errors();
    Expect(
        errors.size() == 1 &&
            errors[0] ==
                std::string(stitched ? "sink_bin: The stitched archive's output" : "sink_bin: An archive's output") +
                    " could not be opened: no encoder takes it",
        which + "the error arrives once, in the bin's words: " + (errors.empty() ? std::string("none") : errors[0]));
    if (!stitched)
      Expect(
          graph.At(kProgram).Get<bool>([&] { return graph.At(kProgram).cancels == 0; }),
          "the output that had opened is paused with the process, not given up");
    Expect(PauseArchiveSinks(graph.bin->bin, false).ok(), which + "the resume");
    graph.while_an_error_is_posted = nullptr;
  }
}

void TestAPausedProcess() {
  {
    // Two outputs that play: paused, they take no picture and no pair is out; resumed, they go on.
    Graph graph({kProgram, kCopy});
    if (!graph.made.ok() || !graph.Play())
      return;
    for (unsigned picture = 0; picture < 3; ++picture)
      graph.Push(graph.program, picture * kFrame);
    Expect(Until([&] { return graph.asked->Pairs() == 3; }), "three pairs are out before the pause");
    const absl::StatusOr<bool> paused = PauseArchiveSinks(graph.bin->bin, true);
    Expect(paused.ok() && *paused, "the pause is made: " + paused.status().ToString());
    Expect(
        PausesOf(graph, kProgram) == std::make_pair(1, 0) && PausesOf(graph, kCopy) == std::make_pair(1, 0),
        "each open output is paused, once");
    for (unsigned picture = 3; picture < 5; ++picture)
      graph.Push(graph.program, picture * kFrame);
    g_usleep(200000);
    Expect(
        graph.asked->Pairs() == 3 && graph.At(kProgram).Taken() == 3 && graph.At(kCopy).Taken() == 3,
        "no picture is taken and no pair is out while the process is paused");
    const absl::StatusOr<bool> resumed = PauseArchiveSinks(graph.bin->bin, false);
    Expect(resumed.ok() && *resumed, "the resume is made: " + resumed.status().ToString());
    Expect(
        PausesOf(graph, kProgram) == std::make_pair(1, 1) && PausesOf(graph, kCopy) == std::make_pair(1, 1),
        "each output the pause paused is resumed, once");
    Expect(Until([&] { return graph.asked->Pairs() == 5; }), "the pictures that waited are taken after the resume");
    Expect(graph.Errors().empty(), "a pause and a resume say no error");
  }
  {
    // Paused before the first picture: no output opens until the resume, and the picture waits.
    Graph graph({kProgram, kCopy});
    if (!graph.made.ok() || !graph.Play())
      return;
    const absl::StatusOr<bool> paused = PauseArchiveSinks(graph.bin->bin, true);
    Expect(paused.ok() && *paused, "a pause with no output open is made: a resume is owed");
    graph.Push(graph.program, 0);
    g_usleep(300000);
    Expect(graph.asked->Opened() == 0, "no output opens while the process is paused");
    Expect(PauseArchiveSinks(graph.bin->bin, false).ok(), "the resume");
    Expect(
        Until([&] { return graph.asked->Opened() == 2 && graph.asked->Pairs() == 1; }),
        "the outputs open at the picture that waited, once the process goes on");
    Expect(
        PausesOf(graph, kProgram) == std::make_pair(0, 0) && PausesOf(graph, kCopy) == std::make_pair(0, 0),
        "an output that opened after the resume was asked nothing");
  }
  {
    // Paused before the first panorama: the stitched archive's output opens at the resume.
    Graph graph({kStitched});
    if (!graph.made.ok() || !graph.Play())
      return;
    Expect(PauseArchiveSinks(graph.bin->bin, true).ok(), "the pause");
    graph.Push(graph.panorama, 0);
    g_usleep(300000);
    Expect(graph.StitchedAsked() == 0, "the stitched output does not open while the process is paused");
    Expect(PauseArchiveSinks(graph.bin->bin, false).ok(), "the resume");
    Expect(Until([&] { return graph.StitchedAsked() == 1; }), "it opens once the process goes on");
  }
  {
    // An output that is being opened when the pause comes is waited for, and paused then.
    Graph graph({kProgram, kCopy});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Hold(kCopy);
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.ProgramAsked() == 2; }), "the second output is being opened");
    {
      Pausing pausing(graph.bin->bin);
      g_usleep(200000);
      Expect(!pausing.returned, "a pause waits for an output that is being opened");
      graph.LetGo();
      Expect(Until([&] { return pausing.returned.load(); }), "and is made once the outputs are open");
      Expect(pausing.answer.ok() && *pausing.answer, "the pause is made");
    }
    Expect(
        PausesOf(graph, kProgram) == std::make_pair(1, 0) && PausesOf(graph, kCopy) == std::make_pair(1, 0),
        "both outputs are paused, the one that was being opened too");
    Expect(PauseArchiveSinks(graph.bin->bin, false).ok(), "the resume");
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "the picture is taken after the resume");
  }
  {
    // An output that is being finished when the pause comes is waited for, and is not paused: it has ended.
    Graph graph({kProgram, kCopy});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    graph.At(kProgram).Set([&] { graph.At(kProgram).hold_finish = true; });
    graph.End(graph.program);
    Expect(
        Until([&] { return graph.At(kProgram).Get<bool>([&] { return graph.At(kProgram).finishes == 1; }); }),
        "an output is being finished");
    {
      Pausing pausing(graph.bin->bin);
      g_usleep(200000);
      Expect(!pausing.returned, "a pause waits for an output that is being finished");
      graph.At(kProgram).Set([&] { graph.At(kProgram).hold_finish = false; });
      Expect(Until([&] { return pausing.returned.load(); }), "and is made once that output is whole");
      Expect(pausing.answer.ok() && *pausing.answer, "the pause is made");
    }
    Expect(
        PausesOf(graph, kProgram) == std::make_pair(0, 0) && PausesOf(graph, kCopy) == std::make_pair(0, 0),
        "an output whose end has been seen is not paused");
    Expect(PauseArchiveSinks(graph.bin->bin, false).ok(), "the resume");
    Expect(graph.Ended(10000), "the stream ends");
  }
  {
    // An output that is being finished when the pause comes is not whole: the pause waits no longer, and is
    // made for the others.
    Graph graph({kProgram, kCopy});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    graph.At(kProgram).Set([&] {
      graph.At(kProgram).hold_finish = true;
      graph.At(kProgram).whole = absl::DataLossError("a picture is missing");
    });
    graph.End(graph.program);
    Expect(Until([&] { return FinishesOf(graph, kProgram) == 1; }), "an output is being finished");
    {
      Pausing pausing(graph.bin->bin);
      g_usleep(200000);
      Expect(!pausing.returned, "a pause waits for an output that is being finished");
      graph.At(kProgram).Set([&] { graph.At(kProgram).hold_finish = false; });
      Expect(Until([&] { return pausing.returned.load(); }), "and waits no longer once that output is not whole");
      Expect(pausing.answer.ok() && *pausing.answer, "the pause is made");
      gst_element_set_state(graph.pipeline, GST_STATE_READY);
    }
    Expect(
        Until([&] { return graph.Errors().size() == 1; }) &&
            graph.Errors()[0].find("An archive is not whole: a picture is missing") != std::string::npos,
        "the output that is not whole is said, once");
  }
  {
    // The run fails elsewhere while a pause waits for an output that is being finished: the pause waits no
    // longer, with that output still being finished.
    Graph graph({kProgram, kStitched});
    if (!graph.made.ok() || !graph.Play())
      return;
    Expect(graph.PanoramaStarted(), "the panorama's stream has started");
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.At(kProgram).Taken() == 1; }), "Program's output has taken a picture");
    graph.At(kProgram).Set([&] { graph.At(kProgram).hold_finish = true; });
    graph.End(graph.program);
    Expect(Until([&] { return FinishesOf(graph, kProgram) == 1; }), "Program's output is being finished");
    {
      Pausing pausing(graph.bin->bin);
      g_usleep(200000);
      Expect(!pausing.returned, "a pause waits for an output that is being finished");
      for (int event = 0; event < 80 && graph.Errors().empty(); ++event)
        graph.PushNow(graph.panorama, OfTheStart());
      Expect(graph.Errors().size() == 1, "the stitched archive's start fails the run");
      Expect(Until([&] { return pausing.returned.load(); }, 3000), "the pause waits no longer");
      Expect(pausing.answer.ok() && *pausing.answer, "and is made");
      Expect(
          graph.At(kProgram).Get<bool>([&] { return graph.At(kProgram).hold_finish; }) && graph.asked->Ends() == 0,
          "with Program's output still being finished");
      gst_element_set_state(graph.pipeline, GST_STATE_READY);
    }
  }
  {
    // The bin goes down while a pause waits for an output that is being finished: the pause waits no
    // longer, there is nothing to pause, and no output of a bin that goes down is asked. The bin is held
    // where it gives its first output up until the pause has answered: its other output is still open.
    Graph graph({kProgram, kStitched});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    graph.Push(graph.panorama, 0);
    Expect(graph.asked->PairsSaid(1), "a pair is out of both outputs");
    graph.At(kProgram).Set([&] { graph.At(kProgram).hold_finish = true; });
    graph.End(graph.program);
    Expect(Until([&] { return FinishesOf(graph, kProgram) == 1; }), "Program's output is being finished");
    {
      Pausing pausing(graph.bin->bin);
      g_usleep(200000);
      Expect(!pausing.returned, "a pause waits for an output that is being finished");
      std::atomic<bool> answered_meanwhile{false};
      graph.At(kProgram).Set([&] {
        graph.At(kProgram).at_cancel = [&] { answered_meanwhile = Until([&] { return pausing.returned.load(); }); };
      });
      gst_element_set_state(graph.pipeline, GST_STATE_NULL);
      Expect(answered_meanwhile, "the pause answers while the bin gives its outputs up");
      Expect(Until([&] { return pausing.returned.load(); }), "the pause waits no longer");
      Expect(pausing.answer.ok() && !*pausing.answer, "a bin that goes down has nothing to pause");
    }
    Expect(PausesOf(graph, kStitched) == std::make_pair(0, 0), "its open output is not asked");
  }
  {
    // The stream ends while the outputs are asked: each has read its end and has nothing to pause, and
    // the pause waits for the one that is still being finished.
    Graph graph({kProgram, kCopy});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    graph.At(kCopy).Set([&] { graph.At(kCopy).hold_finish = true; });
    std::atomic<bool> ended_while_asked{false};
    EndWhileAsked(graph, &ended_while_asked);
    {
      Pausing pausing(graph.bin->bin);
      g_usleep(300000);
      Expect(!pausing.returned, "a pause waits for an output whose end came while the outputs were asked");
      Expect(ended_while_asked, "the stream ended while the first output was asked");
      Expect(
          PausesOf(graph, kProgram) == std::make_pair(1, 0) && PausesOf(graph, kCopy) == std::make_pair(1, 0),
          "each output was asked, once");
      Expect(graph.asked->Ends() == 0, "the stream's end is not out before the last output is whole");
      graph.At(kCopy).Set([&] { graph.At(kCopy).hold_finish = false; });
      Expect(Until([&] { return pausing.returned.load(); }), "and is made once that output is whole");
      Expect(pausing.answer.ok() && *pausing.answer, "the pause is made: " + pausing.answer.status().ToString());
      Expect(Until([&] { return graph.asked->Ends() == 1; }), "the stream's end is out with the last output whole");
      gst_element_set_state(graph.pipeline, GST_STATE_READY);
    }
    Expect(graph.Errors().empty(), "an end during a pause's asking says no error");
  }
  {
    // The same, and the output that is still being finished is not whole: the pause is made for the
    // others, and the error is that output's.
    Graph graph({kProgram, kCopy});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    graph.At(kCopy).Set([&] {
      graph.At(kCopy).hold_finish = true;
      graph.At(kCopy).whole = absl::DataLossError("a picture is missing");
    });
    std::atomic<bool> ended_while_asked{false};
    EndWhileAsked(graph, &ended_while_asked);
    {
      Pausing pausing(graph.bin->bin);
      g_usleep(300000);
      Expect(!pausing.returned && ended_while_asked, "a pause waits for an output that is ending");
      graph.At(kCopy).Set([&] { graph.At(kCopy).hold_finish = false; });
      Expect(Until([&] { return pausing.returned.load(); }), "and waits no longer once that output has failed");
      Expect(pausing.answer.ok() && *pausing.answer, "the pause is made for the others");
      gst_element_set_state(graph.pipeline, GST_STATE_READY);
    }
    Expect(
        Until([&] { return graph.Errors().size() == 1; }) &&
            graph.Errors()[0].find("An archive is not whole: a picture is missing") != std::string::npos,
        "the output that is not whole is said, once");
  }
  {
    // The same, and the bin goes down while the pause waits: there is nothing to pause.
    Graph graph({kProgram, kCopy});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    graph.At(kCopy).Set([&] { graph.At(kCopy).hold_finish = true; });
    std::atomic<bool> ended_while_asked{false};
    EndWhileAsked(graph, &ended_while_asked);
    {
      Pausing pausing(graph.bin->bin);
      g_usleep(300000);
      Expect(!pausing.returned && ended_while_asked, "a pause waits for an output that is ending");
      const gint64 began = g_get_monotonic_time();
      gst_element_set_state(graph.pipeline, GST_STATE_NULL);
      Expect(g_get_monotonic_time() - began < 5 * G_USEC_PER_SEC, "the bin goes down at once");
      Expect(Until([&] { return pausing.returned.load(); }), "and the pause waits no longer");
      Expect(pausing.answer.ok() && !*pausing.answer, "a bin that went down meanwhile has nothing to pause");
    }
  }
  {
    // The stream ends while the process is paused: the end waits with the paused outputs, which are
    // resumed and finished then.
    Graph graph({kProgram, kCopy});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    const absl::StatusOr<bool> paused = PauseArchiveSinks(graph.bin->bin, true);
    Expect(paused.ok() && *paused, "the pause is made");
    graph.End(graph.program);
    Expect(
        Until([&] { return FinishesOf(graph, kProgram) == 1 && FinishesOf(graph, kCopy) == 1; }),
        "the bin has seen each branch's end, and asks each output to finish");
    g_usleep(200000);
    Expect(
        graph.asked->Ends() == 0 && !graph.Ended(0),
        "no end is out while the process is paused: it waits with the outputs");
    Expect(
        PausesOf(graph, kProgram) == std::make_pair(1, 0) && PausesOf(graph, kCopy) == std::make_pair(1, 0),
        "nothing more is asked of a paused output whose end came");
    Expect(PauseArchiveSinks(graph.bin->bin, false).ok(), "the resume");
    Expect(
        PausesOf(graph, kProgram) == std::make_pair(1, 1) && PausesOf(graph, kCopy) == std::make_pair(1, 1),
        "an output whose end came while it was paused is resumed");
    Expect(graph.Ended(10000), "the stream ends once the process goes on");
    Expect(graph.asked->Ends() == 1 && graph.Errors().empty(), "the end is out, once, and no error is said");
  }
  {
    // The bin goes down while a paused output's end waits: the output is given up, and nothing waits.
    Graph graph({kProgram});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    Expect(PauseArchiveSinks(graph.bin->bin, true).ok(), "the pause");
    graph.End(graph.program);
    Expect(Until([&] { return FinishesOf(graph, kProgram) == 1; }), "the paused output is asked to finish");
    const gint64 began = g_get_monotonic_time();
    gst_element_set_state(graph.pipeline, GST_STATE_NULL);
    Expect(
        g_get_monotonic_time() - began < 5 * G_USEC_PER_SEC, "a bin whose paused output's end waits goes down at once");
    Expect(
        graph.At(kProgram).Get<int>([&] { return graph.At(kProgram).cancels; }) >= 1 && graph.asked->Ends() == 0,
        "the output is given up, and no end is out");
  }
  {
    // An output with nothing to pause is not resumed; the other is.
    Graph graph({kProgram, kCopy});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    graph.At(kCopy).Set([&] { graph.At(kCopy).nothing_to_pause = true; });
    const absl::StatusOr<bool> paused = PauseArchiveSinks(graph.bin->bin, true);
    Expect(paused.ok() && *paused, "the pause is made");
    Expect(PauseArchiveSinks(graph.bin->bin, false).ok(), "the resume");
    Expect(
        PausesOf(graph, kProgram) == std::make_pair(1, 1) && PausesOf(graph, kCopy) == std::make_pair(1, 0),
        "an output that had nothing to pause is not resumed");
  }
  {
    // An output that cannot be paused: the status is its, the bin says the error once, the other output
    // goes on and outputs may open again.
    Graph graph({kProgram, kCopy});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    graph.At(kCopy).Set([&] { graph.At(kCopy).pause_answer = absl::InternalError("its encoder is gone"); });
    const absl::StatusOr<bool> paused = PauseArchiveSinks(graph.bin->bin, true);
    Expect(
        absl::IsInternal(paused.status()) && paused.status().message() == "its encoder is gone",
        "an output that cannot be paused: " + paused.status().ToString());
    Expect(Until([&] { return graph.Errors().size() == 1; }), "the bin says an error");
    g_usleep(200000);
    Expect(
        graph.Errors().size() == 1 &&
            graph.Errors()[0].find("An archive's output could not be paused: its encoder is gone") != std::string::npos,
        "the bin says it, once");
    // A pause is asked under the run's pause's lock, and a post runs the application's synchronous handler
    // on the posting thread: the error is said from another thread than the one that asked.
    Expect(
        graph.ErrorThreads().size() == 1 && graph.ErrorThreads()[0] != g_thread_self(),
        "from another thread than the one that asked for the pause");
    Expect(
        PausesOf(graph, kProgram) == std::make_pair(1, 1) && PausesOf(graph, kCopy) == std::make_pair(1, 0),
        "the output that was paused is resumed, and the one that could not be is asked no more");
    graph.Push(graph.program, kFrame);
    Expect(Until([&] { return graph.asked->Pairs() == 2; }), "the run is not left paused");
  }
  {
    // An output that cannot be resumed.
    Graph graph({kProgram});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    graph.At(kProgram).Set([&] { graph.At(kProgram).resume_answer = absl::InternalError("its clock is gone"); });
    Expect(PauseArchiveSinks(graph.bin->bin, true).ok(), "the pause");
    const absl::StatusOr<bool> resumed = PauseArchiveSinks(graph.bin->bin, false);
    Expect(absl::IsInternal(resumed.status()), "an output that cannot be resumed: " + resumed.status().ToString());
    Expect(Until([&] { return graph.Errors().size() == 1; }), "the bin says an error");
    g_usleep(200000);
    Expect(
        graph.Errors().size() == 1 &&
            graph.Errors()[0].find("An archive's output could not be resumed: its clock is gone") != std::string::npos,
        "the bin says it, once");
    Expect(
        graph.ErrorThreads().size() == 1 && graph.ErrorThreads()[0] != g_thread_self(),
        "from another thread than the one that asked for the resume");
  }
  {
    // One output cannot be paused, and the other, which was, cannot be resumed when the pause is undone:
    // the error is the pause's, once.
    Graph graph({kProgram, kCopy});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    graph.At(kProgram).Set([&] { graph.At(kProgram).resume_answer = absl::InternalError("its clock is gone"); });
    graph.At(kCopy).Set([&] { graph.At(kCopy).pause_answer = absl::InternalError("its encoder is gone"); });
    const absl::StatusOr<bool> paused = PauseArchiveSinks(graph.bin->bin, true);
    Expect(
        absl::IsInternal(paused.status()) && paused.status().message() == "its encoder is gone",
        "the status is the output's that could not be paused: " + paused.status().ToString());
    Expect(PausesOf(graph, kProgram) == std::make_pair(1, 1), "the other output's pause is undone");
    Expect(Until([&] { return graph.Errors().size() == 1; }), "the bin says an error");
    g_usleep(200000);
    Expect(
        graph.Errors().size() == 1 &&
            graph.Errors()[0].find("An archive's output could not be paused: its encoder is gone") != std::string::npos,
        "the pause's, once: the resume that undoes it says none of its own");
  }
  {
    // The bin goes down while a pause asks an output: the output is kept until it has answered.
    Graph graph({kProgram, kCopy});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    std::atomic<bool> gone_while_asked{true};
    std::thread down;
    graph.At(kProgram).Set([&] {
      graph.At(kProgram).at_pause = [&] {
        down = std::thread([&] { gst_element_set_state(graph.pipeline, GST_STATE_NULL); });
        g_usleep(300000);
        gone_while_asked = graph.At(kProgram).Get<bool>([&] { return graph.At(kProgram).destroyed; });
      };
    });
    const absl::StatusOr<bool> paused = PauseArchiveSinks(graph.bin->bin, true);
    Expect(!gone_while_asked, "an output that is being asked is not destroyed");
    Expect(paused.ok() && !*paused, "the bin went down meanwhile: nothing to pause");
    if (down.joinable())
      down.join();
    Expect(
        graph.At(kProgram).Get<bool>([&] { return graph.At(kProgram).destroyed; }) &&
            graph.At(kCopy).Get<bool>([&] { return graph.At(kCopy).destroyed; }),
        "the outputs go once the pause has asked them");
  }
  {
    // The bin goes down while a picture waits for the resume: the picture waits no longer, no output opens.
    Graph graph({kProgram});
    if (!graph.made.ok() || !graph.Play())
      return;
    Expect(PauseArchiveSinks(graph.bin->bin, true).ok(), "the pause");
    graph.Push(graph.program, 0);
    g_usleep(200000);
    const gint64 began = g_get_monotonic_time();
    gst_element_set_state(graph.pipeline, GST_STATE_NULL);
    Expect(g_get_monotonic_time() - began < 5 * G_USEC_PER_SEC, "a paused bin goes down at once");
    Expect(graph.asked->Opened() == 0, "and opens no output on its way");
    const absl::StatusOr<bool> after = PauseArchiveSinks(graph.bin->bin, true);
    Expect(after.ok() && !*after, "a bin that has gone down has nothing to pause");
  }
  {
    // The bin goes down while its outputs are paused: they are given up.
    Graph graph({kProgram, kCopy});
    if (!graph.made.ok() || !graph.Play())
      return;
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out");
    Expect(PauseArchiveSinks(graph.bin->bin, true).ok(), "the pause");
    const gint64 began = g_get_monotonic_time();
    gst_element_set_state(graph.pipeline, GST_STATE_NULL);
    Expect(g_get_monotonic_time() - began < 5 * G_USEC_PER_SEC, "a bin with paused outputs goes down at once");
    Expect(
        graph.At(kProgram).Get<int>([&] { return graph.At(kProgram).cancels; }) >= 1 &&
            graph.At(kCopy).Get<int>([&] { return graph.At(kCopy).cancels; }) >= 1,
        "its paused outputs are given up");
    const absl::StatusOr<bool> resumed = PauseArchiveSinks(graph.bin->bin, false);
    Expect(resumed.ok(), "a resume of a bin that went down paused: " + resumed.status().ToString());
    Expect(
        PausesOf(graph, kProgram) == std::make_pair(1, 0) && PausesOf(graph, kCopy) == std::make_pair(1, 0),
        "it asks no output: the bin has given them up");
  }
  // What is none of these sinks has nothing to pause.
  GstElement* other = gst_bin_new(nullptr);
  gst_object_ref_sink(other);
  for (GstElement* none : {static_cast<GstElement*>(nullptr), other}) {
    const absl::StatusOr<bool> paused = PauseArchiveSinks(none, true);
    const absl::StatusOr<bool> resumed = PauseArchiveSinks(none, false);
    Expect(paused.ok() && !*paused && resumed.ok() && !*resumed, "another element has nothing to pause");
  }
  gst_object_unref(other);
}

// A pipeline that is first taken to PAUSED, as the application takes its own before it starts its main loop
// where its device is no integrated one: it has arrived in the call, with no picture and nothing opened.
// Pictures that come while it stands there open the outputs and are taken once it plays.
void TestAPipelineThatStandsInPaused() {
  Graph graph({kProgram, kStitched});
  if (!graph.made.ok())
    return;
  GstState state = GST_STATE_NULL;
  Expect(
      gst_element_set_state(graph.pipeline, GST_STATE_PAUSED) == GST_STATE_CHANGE_SUCCESS &&
          gst_element_get_state(graph.pipeline, &state, nullptr, 0) == GST_STATE_CHANGE_SUCCESS &&
          state == GST_STATE_PAUSED,
      "the graph has arrived in PAUSED in the call, with no picture");
  Expect(graph.asked->Opened() == 0, "and no output is opened before a picture comes");
  graph.Push(graph.panorama, 0);
  graph.Push(graph.program, 0);
  Expect(Until([&] { return graph.asked->Opened() == 2; }), "both outputs opened while it stood there");
  g_usleep(100000);
  Expect(
      graph.At(kProgram).Taken() == 0 && graph.At(kStitched).Taken() == 0,
      "no output takes a picture before the pipeline plays");
  Expect(gst_element_set_state(graph.pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE, "the graph plays");
  Expect(Until([&] { return graph.asked->Pairs() == 1; }), "and the first pair is out");
  graph.End(graph.panorama);
  graph.End(graph.program);
  Expect(graph.Ended(10000), "the pipeline's end comes");
  Expect(graph.Errors().empty(), "no error was said");
}

// A pipeline of archives alone that is asked to wait in PAUSED while it plays, as the application's pause key
// asks, and as a pause of the process asks first where the scoreboard's layout is asked for. It has arrived
// in the call: with no picture on its way, as while the scoreboard's page is open and the cropper keeps the
// next one, and with pictures standing in the bin. It plays again in the call, and no picture is lost.
void TestAWaitingPipelineOfArchives() {
  Graph graph({kProgram, kCopy});
  if (!graph.made.ok() || !graph.Play())
    return;
  // One change of the pipeline's state on this thread: made in the call, in under a second.
  const auto changed = [&](GstState to) {
    const gint64 begun = g_get_monotonic_time();
    const GstStateChangeReturn answer = gst_element_set_state(graph.pipeline, to);
    const gint64 took = g_get_monotonic_time() - begun;
    GstState state = GST_STATE_NULL;
    return answer == GST_STATE_CHANGE_SUCCESS && took < G_USEC_PER_SEC &&
        gst_element_get_state(graph.pipeline, &state, nullptr, 0) == GST_STATE_CHANGE_SUCCESS && state == to;
  };
  const auto times = [&](guint place) {
    return graph.At(place).Get<std::vector<GstClockTime>>([&] { return graph.At(place).timestamps; });
  };
  graph.Push(graph.program, 0);
  Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out of a pipeline of two archives");
  Expect(
      changed(GST_STATE_PAUSED),
      "asked to wait with no picture on its way, a pipeline of archives alone has arrived in the call");
  Expect(changed(GST_STATE_PLAYING), "and plays again in the call");
  graph.Push(graph.program, kFrame);
  Expect(Until([&] { return graph.asked->Pairs() == 2; }), "the next pair is out");
  // Pictures stand in the bin: neither output takes one for a while, and three more come.
  for (const guint place : {kProgram, kCopy})
    graph.At(place).Set([&] { graph.At(place).hold_pictures = true; });
  for (unsigned picture = 2; picture < 5; ++picture)
    graph.Push(graph.program, picture * kFrame);
  g_usleep(100000);
  Expect(graph.asked->Pairs() == 2, "no pair is out while the outputs take no picture");
  Expect(
      changed(GST_STATE_PAUSED), "asked to wait with pictures standing in it, the pipeline has arrived in the call");
  for (const guint place : {kProgram, kCopy})
    graph.At(place).Set([&] { graph.At(place).hold_pictures = false; });
  // Each output finishes the picture it had in its hands. The two behind it stand at the bin's elements,
  // which hand none over while the pipeline waits.
  Expect(Until([&] { return graph.asked->Pairs() == 3; }), "the picture each output had taken is out");
  g_usleep(100000);
  Expect(graph.asked->Pairs() == 3, "the pictures behind it stay where they stand while the pipeline waits");
  Expect(changed(GST_STATE_PLAYING), "the pipeline plays again in the call");
  Expect(Until([&] { return graph.asked->Pairs() == 5; }), "and every picture that stood there is out");
  graph.End(graph.program);
  Expect(graph.Ended(10000), "the pipeline's end comes");
  const std::vector<GstClockTime> all{0, kFrame, 2 * kFrame, 3 * kFrame, 4 * kFrame};
  Expect(
      graph.asked->Ends() == 1 && graph.Errors().empty() && times(kProgram) == all && times(kCopy) == all,
      "each archive took each picture once, in order, the end is said once and no error");
}

// A bin of one Program archive alone, which is an exported job's launch and a launch into the 4K copy alone:
// its one element is made with `async` off too, and the pipeline's changes of state are made in the call.
// At the start the stream can end with no picture while the pipeline stands in PAUSED: the end stands at the
// sink and is said once when the pipeline plays. In mid-run the pipeline waits with no picture on its way
// and plays again, each in the call.
void TestOneProgramArchiveAlone() {
  const auto to = [](Graph& graph, GstState state) {
    GstState now = GST_STATE_NULL;
    return gst_element_set_state(graph.pipeline, state) == GST_STATE_CHANGE_SUCCESS &&
        gst_element_get_state(graph.pipeline, &now, nullptr, 0) == GST_STATE_CHANGE_SUCCESS && now == state;
  };
  {
    Graph graph({kProgram});
    if (!graph.made.ok())
      return;
    Expect(
        Property<gboolean>(graph.bin->sub_bins[kProgram].sink, "async") == FALSE,
        "the element of a bin of one Program archive alone waits for no picture");
    Expect(to(graph, GST_STATE_PAUSED), "one archive alone has arrived in PAUSED in the call, with no picture");
    graph.End(graph.program);
    Expect(!graph.Ended(500), "the stream's end with no picture is no end of the pipeline while it stands in PAUSED");
    Expect(graph.asked->Ends() == 0, "and is not said out while it stands there");
    Expect(to(graph, GST_STATE_PLAYING), "one archive alone plays in the call");
    Expect(graph.Ended(10000), "the pipeline's end comes once it plays");
    Expect(
        graph.asked->Ends() == 1 && graph.asked->Opened() == 0 && graph.Errors().empty(),
        "the end is said out once, nothing was opened, and no error");
    Expect(!graph.Ended(300), "and no second end comes");
  }
  {
    Graph graph({kCopy});
    if (!graph.made.ok() || !graph.Play())
      return;
    GstState state = GST_STATE_NULL;
    Expect(
        gst_element_get_state(graph.pipeline, &state, nullptr, 0) == GST_STATE_CHANGE_SUCCESS &&
            state == GST_STATE_PLAYING,
        "the 4K copy alone plays before a picture comes");
    graph.Push(graph.program, 0);
    Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a pair is out of a pipeline of the 4K copy alone");
    Expect(to(graph, GST_STATE_PAUSED), "asked to wait with no picture on its way, it has arrived in the call");
    Expect(to(graph, GST_STATE_PLAYING), "and plays again in the call");
    graph.Push(graph.program, kFrame);
    Expect(Until([&] { return graph.asked->Pairs() == 2; }), "the next pair is out");
    graph.End(graph.program);
    Expect(graph.Ended(10000), "the pipeline's end comes");
    Expect(graph.asked->Ends() == 1 && graph.Errors().empty(), "the end is said once and no error");
  }
}

void TestAClosedBin() {
  // The sinks of a graph that is retired for the calibration it prepares (unit 30b): laid out as the open
  // bin, with nothing behind any branch.
  {
    making.closed = true;
    Graph graph({kPreview, kProgram, kStitched, kCopy});
    if (graph.made.ok()) {
      const NvDsSinkBin* bin = graph.bin.get();
      Expect(bin->num_bins == 4, "a closed bin counts its three branches and the stitched archive");
      Expect(
          Name(bin->bin) == "sink_bin" && Name(bin->queue) == "sink_bin_queue" && Name(bin->tee) == "sink_bin_tee",
          "a closed bin has the open bin's names");
      for (const guint place : {kPreview, kProgram, kCopy}) {
        const NvDsSinkBinSubBin& branch = bin->sub_bins[place];
        const std::string number = std::to_string(place);
        Expect(branch.bin && branch.queue && branch.sink, "a closed bin makes the branch at place " + number);
        if (!branch.bin || !branch.queue || !branch.sink)
          continue;
        Expect(
            Name(branch.bin) == "sink_sub_bin" + number && Name(branch.queue) == "sink_sub_bin_queue" + number &&
                Name(branch.sink) == "sink_sub_bin_sink" + number,
            "a closed branch has the open branch's names, at place " + number);
        GstElementFactory* factory = gst_element_get_factory(branch.sink);
        Expect(
            factory && Name(factory) == "fakesink",
            "a closed branch ends in a sink that drops its pictures, at place " + number);
        Expect(
            !Property<gboolean>(branch.sink, "async") && !Property<gboolean>(branch.sink, "sync"),
            "which waits for no picture and keeps no clock, at place " + number);
        Expect(
            GST_OBJECT_PARENT(branch.sink) == GST_OBJECT(branch.bin) &&
                GST_OBJECT_PARENT(branch.bin) == GST_OBJECT(bin->bin),
            "inside the branch's own bin, at place " + number);
      }
      Expect(
          graph.preview_branches == (std::vector<std::pair<guint, std::string>>{{kPreview, "sink_sub_bin1"}}),
          "the render sink's branch of a closed bin is the bin its maker hands over, asked once");
      Expect(
          ArchiveSinksTakeStitchedCanvas(bin),
          "a closed bin takes the stitched canvas where an archive of it is enabled");
      Expect(!graph.CanvasHasTarget(), "and nothing stands behind that pad");

      // The pipeline waits and plays with no picture: no sink of a closed bin waits for one.
      Expect(
          gst_element_set_state(graph.pipeline, GST_STATE_PAUSED) == GST_STATE_CHANGE_SUCCESS,
          "a closed bin's pipeline has arrived in PAUSED when it is asked, with no picture");
      Expect(
          gst_element_set_state(graph.pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_SUCCESS,
          "and in PLAYING");
      // Program's pictures are counted and dropped: a pair is out when every branch has dropped it.
      for (int picture = 0; picture < 3; ++picture)
        graph.Push(graph.program, picture * 40 * GST_MSECOND);
      Expect(Until([&] { return graph.asked->Pairs() == 3; }), "a closed bin says a pair for each picture it drops");
      {
        std::lock_guard<std::mutex> lock(graph.asked->mutex);
        bool in_order = graph.asked->pairs.size() == 3;
        for (size_t at = 0; in_order && at < 3; ++at)
          in_order = graph.asked->pairs[at].first == at && graph.asked->pairs[at].second == at * 40 * GST_MSECOND;
        Expect(in_order, "each pair with its place and its picture's time");
      }
      // The panorama stops at the pad, and the flow goes on.
      graph.Push(graph.panorama, 0);
      Expect(graph.PanoramaStarted(), "the panorama's stream starts at a closed bin's pad");
      Expect(
          graph.PushPictureNow(graph.panorama, 40 * GST_MSECOND) == GST_FLOW_OK,
          "a panorama is dropped at a closed bin's pad and the flow is in order");
      Expect(!graph.CanvasHasTarget(), "no element comes for the panorama");
      Expect(graph.asked->Opened() == 0, "a closed bin asks for no output: neither Program's nor the panorama's");
      // Back to PAUSED in mid-run, as the application takes a graph it retires: arrived at once.
      Expect(
          gst_element_set_state(graph.pipeline, GST_STATE_PAUSED) == GST_STATE_CHANGE_SUCCESS,
          "a closed bin's pipeline arrives in PAUSED in mid-run with no further picture");
      Expect(
          gst_element_set_state(graph.pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_SUCCESS,
          "and plays again");
      // A pause of the process is made with no output to pause, and its resume.
      const auto paused = PauseArchiveSinks(bin->bin, true);
      Expect(paused.ok() && *paused, "a pause of the process is made at a closed bin");
      const auto resumed = PauseArchiveSinks(bin->bin, false);
      Expect(resumed.ok(), "and its resume");
      // The streams end: each branch's end goes on, the run's end is said once, the pipeline's comes.
      graph.End(graph.program);
      graph.End(graph.panorama);
      Expect(graph.Ended(10000), "a closed bin's pipeline ends when its streams do");
      Expect(graph.asked->Ends() == 1, "and the run's end is said once");
      Expect(graph.asked->Pairs() == 3, "no pair more is said");
      Expect(graph.Errors().empty(), "a closed bin says no error");
      Expect(graph.asked->Opened() == 0, "and has asked for no output to its end");
    }
  }
  // A closed bin of one archive: the branch that drops, and a pipeline that goes down without an end.
  {
    making.closed = true;
    Graph graph({kProgram});
    if (graph.made.ok() && graph.Play()) {
      graph.Push(graph.program, 0);
      Expect(Until([&] { return graph.asked->Pairs() == 1; }), "a closed bin of one archive says its pair");
      Expect(
          gst_element_set_state(graph.pipeline, GST_STATE_NULL) == GST_STATE_CHANGE_SUCCESS,
          "a closed bin goes down without an end");
      Expect(graph.asked->Ends() == 0 && graph.asked->Opened() == 0, "and has said no end and opened nothing");
      Expect(graph.Errors().empty(), "with no error");
    }
  }
  // A closed bin needs no opener, and only the channel of its render sink.
  {
    std::vector<NvDsSinkSubBinConfig> sinks = Sinks({kProgram, kStitched});
    auto bin = std::make_unique<NvDsSinkBin>();
    ArchiveSinksOutputs outputs;
    outputs.closed = true;
    const absl::Status made = MakeArchiveSinks(sinks.size(), sinks.data(), bin.get(), 0, std::move(outputs));
    Expect(made.ok(), "a closed bin is made without an opener: " + made.ToString());
    if (made.ok()) {
      Expect(bin->num_bins == 2 && ArchiveSinksTakeStitchedCanvas(bin.get()), "with its branch and the canvas's pad");
      gst_object_unref(gst_object_ref_sink(bin->bin));
    }
  }
  {
    std::vector<NvDsSinkSubBinConfig> sinks = Sinks({kPreview, kProgram});
    auto bin = std::make_unique<NvDsSinkBin>();
    ArchiveSinksOutputs outputs;
    outputs.closed = true;
    const absl::Status made = MakeArchiveSinks(sinks.size(), sinks.data(), bin.get(), 0, std::move(outputs));
    Expect(
        absl::IsInvalidArgument(made) && !bin->bin,
        "a closed bin with a render sink is refused without the channel's bin: " + made.ToString());
  }
  {
    // What an open bin is refused, a closed one is: a second stitched archive.
    std::vector<NvDsSinkSubBinConfig> sinks = Sinks({kProgram, kStitched});
    sinks[4].enable = TRUE;
    sinks[4].type = NV_DS_SINK_ENCODE_STITCHED_FILE;
    auto bin = std::make_unique<NvDsSinkBin>();
    ArchiveSinksOutputs outputs;
    outputs.closed = true;
    const absl::Status made = MakeArchiveSinks(sinks.size(), sinks.data(), bin.get(), 0, std::move(outputs));
    Expect(
        absl::IsUnimplemented(made) && !bin->bin,
        "a closed bin is refused a second stitched archive: " + made.ToString());
  }
}

void TestWhatTheMakerAsksAsTheBinGoesUp() {
  // `going_up` (unit 30b): asked once, as the bin goes from NULL to READY, and never again.
  {
    int asked_up = 0;
    making.going_up = [&asked_up] {
      ++asked_up;
      return absl::OkStatus();
    };
    Graph graph({kProgram});
    if (graph.made.ok()) {
      Expect(asked_up == 0, "the bin's maker is not asked before the bin goes up");
      Expect(
          gst_element_set_state(graph.pipeline, GST_STATE_READY) == GST_STATE_CHANGE_SUCCESS,
          "the pipeline goes to READY");
      Expect(asked_up == 1, "the bin's maker is asked as the bin goes from NULL to READY");
      gst_element_set_state(graph.pipeline, GST_STATE_NULL);
      gst_element_set_state(graph.pipeline, GST_STATE_READY);
      Expect(asked_up == 1, "and once a bin: a bin that goes up again asks no more");
    }
  }
  // A closed bin asks the same.
  {
    int asked_up = 0;
    making.closed = true;
    making.going_up = [&asked_up] {
      ++asked_up;
      return absl::OkStatus();
    };
    Graph graph({kProgram, kStitched});
    if (graph.made.ok()) {
      gst_element_set_state(graph.pipeline, GST_STATE_READY);
      Expect(asked_up == 1, "a closed bin's maker is asked as the bin goes up");
    }
  }
  // What the maker refuses fails the change of state, as the bin's error.
  {
    making.going_up = [] { return absl::FailedPreconditionError("the copy has no converter"); };
    Graph graph({kProgram});
    if (graph.made.ok()) {
      Expect(
          gst_element_set_state(graph.pipeline, GST_STATE_READY) == GST_STATE_CHANGE_FAILURE,
          "what the bin's maker refuses as the bin goes up fails the change of state");
      const std::vector<std::string> errors = graph.Errors();
      Expect(
          errors.size() == 1 && errors[0] == "sink_bin: the copy has no converter",
          "and is the bin's error, in the maker's words");
    }
  }
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  // A GLib critical is a fault of what is tested, said here or by GStreamer on its behalf: it ends the
  // test at once, with its words.
  g_log_set_always_fatal(static_cast<GLogLevelFlags>(G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL));
  TestTheBin();
  TestAStitchedArchiveAlone();
  TestRefused();
  TestElementsThatCannotBeMade();
  TestTwoProgramArchives();
  TestAPreview();
  TestTheWordsOfTheRenderSinksOutput();
  TestASeek();
  TestEndsSaidAgain();
  TestAPauseBetweenTwoEnds();
  TestWithoutSomewhereToSay();
  TestAnOutputThatIsNotWhole();
  TestAnOutputThatCannotBeOpened();
  TestAStopWithoutAnEnd();
  TestAnEndWithoutPictures();
  TestTheStitchedArchive();
  TestTheStitchedArchiveBehindTwoCaps();
  TestAStitchedPictureAlone();
  TestAStitchedArchiveThatCannotBeOpened();
  TestAStitchedElementTheBinCannotTake();
  TestOtherStitchedElements();
  TestAPanoramaWithoutCaps();
  TestEventsBeforeThePanorama();
  TestAnEndThatCannotBeFinished();
  TestWhileTheOutputsAreGivenUp();
  TestWhatAGraphLeaves();
  TestAFailedOpeningAndAPause();
  TestAPausedProcess();
  TestAPipelineThatStandsInPaused();
  TestAWaitingPipelineOfArchives();
  TestOneProgramArchiveAlone();
  TestAClosedBin();
  TestWhatTheMakerAsksAsTheBinGoesUp();
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
