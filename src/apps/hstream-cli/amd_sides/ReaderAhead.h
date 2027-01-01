#pragma once

#include <signal.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

#include "hstream/src/libs/common/RunAhead.h"
#include "hstream/src/libs/common/ShutdownWatchdog.h"
#include "hstream/src/libs/program/VaStereoSourceElement.h"
#include "src/apps/hstream-cli/amd_sides/LentReader.h"
#include "yaml-cpp/yaml.h"

// The recording's reader, made ahead of the source that takes it.
//
// A launch's first source opened its two cameras and put them at its start on its own thread, once its
// pipeline was started: every chapter's header, two decoders, and a placing that decodes up to the place.
// That came behind the detector's preparation, which takes seconds, and was most of what stood between the
// start of a launch's pipeline and its first pair. Model preparation stands before any pipeline and is
// handed the launch's document (ModelPreparation.h). So a step of it, for a launch that has a detector to
// make, begins the same work on a thread of the process's own, beside the detector's: the cameras opened
// as a source opens them, and placed where the launch's first source will begin. What the thread makes
// goes to the slot a lent reader stands in (LentReader.h). The first source that is made waits for the
// thread and is given what stands there, and its own thread finds a reader at its start: it places none
// and opens none (program/VaStereoSourceElement.h, VaStereoLentReader::placed).
//
// Nothing of a launch depends on it. A launch for which nothing is begun, a making that fails, a reader
// made from other settings than the source's, one that stands elsewhere and one whose chapter changed
// meanwhile all end in the source opening or placing its cameras itself, as every source did, with the
// refusals and the words it had. So what is begun is narrow (below, `ahead`), and whatever the document
// does not say plainly begins nothing. And nothing is said: no line, no record.
//
// The thread takes no signal: every signal but the faults' is blocked in the thread that begins it for the
// length of that call, so the new thread has that mask from its first instruction, and so has a thread it
// makes itself. The cameras' streaming threads are not made by it: GLib makes the threads of its shared
// pools on a helper thread of its own, which the process's making starts first, with the beginning
// thread's mask (BeginWork), so that they, and every streaming thread the application starts later, take
// the signals they took before. The application's interrupt, its termination and its parent's death are
// answered by the threads that answer them without this, and no thread that has the mask waits for a
// signal.
//
// What ends a making, and who waits for its thread:
//   - model preparation that fails behind the step ends it before it returns (Models.cpp);
//   - the first making of sources waits for it, up to one operation's time of the source's own
//     (`runtime.amd.operation_timeout_ms`), past which it is stopped and waited for, and the source makes
//     its own (GiveLentReaderTo). A making that ends by itself between the wait's return and the stop has
//     put its reader in the slot by then: that reader is whole, and the source is given it;
//   - the release of what model preparation kept ends it, with what it made (EndLentReader): that runs
//     however a preparation pass ends, so a launch whose sources are never made keeps none;
//   - the process's end: the process's object is a function's static with a destructor, which ends the
//     making as any end does, waits for its thread, takes back and ends the reader that was given to a
//     source which never took it, and ends the reader that stands in the slot, in that order and under
//     the watchdog a reader's teardown has (EndWhatStands). A thread of the making or of a reader that
//     still runs in a camera's library while the process's statics and libraries go is what must not be:
//     a reader that is left as it is keeps its cameras' streaming threads, and one that was being placed
//     is decoding. The object is made where the process's first making is begun, or where a reader is
//     first given to a source, and not before: behind the plugins a reader needs, so that it goes ahead of
//     whatever those have registered for the process's end, and no thread of a reader is left when a
//     camera's library is told of it.
// What a making made is the first source's once it is given, and a source that never starts never takes it:
// a pipeline's making that fails behind its sources ends the launch with that source never started and
// nothing that releases it. The giving is noted (LentReader.h, GivenNote), and what was given and not taken
// comes back to an owner that runs: the sources' release where there is one, the process's end otherwise.
// A stop does not reach the opening of the cameras: one that comes while they are opened waits for the
// opening under way to end, and what was opened ends then (ahead::OpenedThenPlaced). An opening that is cut
// cuts the read of a chapter's header, and FFmpeg says of a read that was cut that the file has no header:
// a launch that was only stopped would name a recording that cannot be read. While the reader is being
// placed a stop is the reader's own cancellation, and is waited for to the end of the call under way.
// docs/gpu-backend-one-application-plan.md, unit 24c.
struct NvDsSourceConfig;
struct HmStitcherConfig;

namespace hm::application::amd {

// The stop of a making that runs ahead.
class AheadStop {
 public:
  // Whether the making has been asked to stop: it makes nothing more, and what it has made ends with it.
  bool Asked() const {
    return asked_.load();
  }
  // Runs `call`, which does not ask for the stop itself. A stop that comes while it runs calls `wake`,
  // once, from the thread that stops; one that came before it calls `wake` here, ahead of the call. `wake`
  // has to be safe beside `call`.
  template <typename Call>
  auto During(std::function<void()> wake, Call call) -> decltype(call()) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      wake_ = std::move(wake);
      if (asked_.load() && wake_)
        wake_();
    }
    struct Forget {
      AheadStop* stop;
      ~Forget() {
        std::lock_guard<std::mutex> lock(stop->mutex_);
        stop->wake_ = nullptr;
      }
    } forget{this};
    return call();
  }

  // The stop itself: its owner's to say (Ahead). Said once or again, it wakes the call under way each time.
  void Ask() {
    std::lock_guard<std::mutex> lock(mutex_);
    asked_.store(true);
    if (wake_)
      wake_();
  }

 private:
  std::mutex mutex_;
  std::function<void()> wake_;
  std::atomic<bool> asked_{false};
};

// One making ahead at a time, of anything a slot holds: its test needs no reader, which only a device
// makes.
template <typename Lent>
class Ahead {
 public:
  // The making: what it made, or nothing. It asks `stop` as it goes; once the stop is asked it ends what it
  // has made and returns nothing.
  using Work = std::function<std::optional<Lent>(AheadStop& stop)>;

  // What a making makes is put in `slot`, which outlives this.
  explicit Ahead(LentSlot<Lent>* slot) : slot_(slot) {}
  // The owner's end: a making that stands is stopped and its thread waited for, as End() does.
  ~Ahead() {
    Stop();
  }
  Ahead(const Ahead&) = delete;
  Ahead& operator=(const Ahead&) = delete;

  // Begins `work` on a thread of its own, which takes no signal, and returns at once. A making that stands
  // is ended first. What the work makes is put in the slot by its thread, unless the making was stopped:
  // then it ends on that thread. False, and nothing begun, where no thread could be started or its mask
  // could not be set.
  bool Begin(Work work) {
    Stop();
    auto state = std::make_shared<State>();
    // Every signal but the faults', which are a thread's own: blocked here for the length of the call, so
    // the thread that is made has the mask before it runs anything.
    sigset_t all, before;
    sigfillset(&all);
    for (const int fault : {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGTRAP, SIGABRT, SIGSYS})
      sigdelset(&all, fault);
    if (pthread_sigmask(SIG_BLOCK, &all, &before) != 0)
      return false;
    std::shared_future<void> thread = hm::RunAhead([slot = slot_, state, work = std::move(work)] {
                                        std::optional<Lent> made = work(state->stop);
                                        // What a stopped making returns all the same ends here.
                                        if (made && !state->stop.Asked())
                                          slot->Put(std::move(*made));
                                      }).share();
    pthread_sigmask(SIG_SETMASK, &before, nullptr);
    // Where no thread could be started the future is a deferred one, which would run the work on whoever
    // waits for it: it goes here, and its work is never run.
    if (thread.wait_for(std::chrono::seconds(0)) == std::future_status::deferred)
      return false;
    std::lock_guard<std::mutex> lock(mutex_);
    state_ = std::move(state);
    thread_ = std::move(thread);
    return true;
  }

  // Waits for the making that stands, up to `bound`. True where its thread ended by itself within the
  // bound, and where none stood: what it made is in the slot. Past the bound the making is stopped and its
  // thread waited for: false. What a stopped making made has ended with it; one that ended by itself
  // between the wait's return and the stop has put what it made in the slot, where it stands, whole.
  bool Await(std::chrono::nanoseconds bound) {
    std::shared_future<void> thread;
    std::shared_ptr<State> state;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      thread = thread_;
      state = state_;
      if (thread.valid())
        awaited_ = bound;
    }
    if (!thread.valid())
      return true;
    const bool ended = thread.wait_for(bound) == std::future_status::ready;
    if (!ended) {
      state->stop.Ask();
      thread.wait();
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_ == state) {
      state_.reset();
      thread_ = std::shared_future<void>();
    }
    return ended;
  }

  // Stops the making that stands and waits for its thread. What it had put in the slot before stays there:
  // the slot is its owner's to empty. Nothing where none stands.
  void End() {
    Stop();
  }

  // Whether a making stands: one was begun and has neither been waited for nor ended. Its thread may have
  // finished.
  bool Standing() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return thread_.valid();
  }

  // The bound the last wait for a making that stood was given (Await); nothing where no such wait was made.
  // It is how the owner of a wait's test holds the bound by its value: a clock tells a bound only from one
  // that is many times as long.
  std::optional<std::chrono::nanoseconds> Awaited() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return awaited_;
  }

 private:
  struct State {
    AheadStop stop;
  };

  void Stop() {
    std::shared_future<void> thread;
    std::shared_ptr<State> state;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      thread = std::move(thread_);
      state = std::move(state_);
      thread_ = std::shared_future<void>();
    }
    if (!thread.valid())
      return;
    state->stop.Ask();
    thread.wait();
  }

  LentSlot<Lent>* const slot_;
  // Guards the three below. Not held while a thread is waited for.
  mutable std::mutex mutex_;
  std::shared_future<void> thread_;
  std::shared_ptr<State> state_;
  std::optional<std::chrono::nanoseconds> awaited_;
};

// What a process holds of a reader where it ends, ended in the one order that leaves no thread of a reader
// behind it: the making stopped and waited for, with what it made and had not handed on; then what was
// given to a source that never took it, taken back through its note and ended here; then what stands in
// the slot, ended here. One watchdog stands over all three (common/ShutdownWatchdog.h): `what`, with the
// microseconds `budget` answers, asked once. An end that does not come would keep the process from ending
// with nothing left to say so. Nothing is done where nothing stands: no watchdog is made, `budget` is not
// asked, nobody is asked for a thing back; false then. Of anything a slot holds: its test needs no reader.
template <typename Lent, typename Budget>
bool EndWhatStands(Ahead<Lent>& ahead, GivenNote<Lent>& given, LentSlot<Lent>& slot, const char* what, Budget budget) {
  if (!ahead.Standing() && !given.Noted() && !slot.Holds())
    return false;
  hm::ShutdownWatchdog watchdog(what, budget());
  ahead.End();
  {
    // What comes back ends here, on this thread and inside the watchdog's reach.
    const std::optional<Lent> back = given.TakeBack();
  }
  {
    // What the making had put there, or a source had left: the same.
    const std::optional<Lent> last = slot.Take();
  }
  return true;
}

// The process's making of a reader, over the process's slot of a lent one. It goes with the process: an
// exit that finds a making standing ends it and waits for its thread, takes back and ends the reader that
// was given to a source which never took it, and ends the reader that stands in the process's slot
// (EndWhatStands), under the watchdog a reader's teardown has, with the time of one operation of the reader
// that was begun or given last (BeginWork, ReaderEndsWithTheProcess). The object is made by the first call
// of this, which in a launch is the first making's begin, or by the first giving of a reader.
Ahead<hm::program::VaStereoLentReader>& ReaderAheadOfTheProcess();

// From here on the process's end ends what stands of a reader: the process's object is made where it was
// not, with no making begun (AwaitReaderAhead and EndReaderAhead still wait for nothing). Called where a
// reader is given to a source (GiveLentReaderTo), with one operation's time of that reader in nanoseconds,
// which is the budget of the end's watchdog from then on.
void ReaderEndsWithTheProcess(uint64_t operation_timeout);

// Waits for the process's making, up to `bound` nanoseconds (Ahead::Await). What it made is then in the
// process's slot, or it made none. Past the bound the making is stopped and waited for, and the slot holds
// what it made only where it ended by itself ahead of the stop; the watchdog a reader's teardown has stands
// over the wait and that end, with the bound and one teardown's time. In a process that has begun none this
// waits for nothing, and does not make the process's object.
bool AwaitReaderAhead(uint64_t bound);

// Ends the process's making, if one stands, and waits for its thread, under the watchdog a reader's
// teardown has (EndLentReader). What it had put in the slot stays there. Nothing, and no object made, in a
// process that has begun none.
void EndReaderAhead();

namespace ahead {

// What of a reader the pipeline's document says, before the application has parsed it: the four values a
// reader is made from that a making of sources reads from the parsed configuration.
struct Asked {
  // Each camera's chapters, in order: the two sources' lists.
  std::array<std::vector<std::filesystem::path>, 2> chapters;
  // The stitcher takes ten bits: what the decoders hand on.
  bool ten_bit = false;
  // Each camera's offset in nanoseconds, as the stitcher's section has it.
  std::array<uint64_t, 2> offsets_ns{};
};
bool operator==(const Asked& a, const Asked& b);

// The four values from the pipeline's document. Only what the application's configurator writes is read:
// two enabled sources, `source0` and `source1` in that order and no other, each with a `uri-list` that is a
// sequence of `file://` entries with absolute paths; a stitcher that is on, whose `properties` are a map
// or absent (the depth is its `high-bit-depth` there, read as a making reads it) and whose two offsets are
// whole numbers under `left-frame-offset-ns` and `right-frame-offset-ns`. Nothing for any other document:
// what this does not read as the application's parser does, the source that is given the reader finds,
// value for value, and that reader ends unused.
std::optional<Asked> AskedOfDocument(const YAML::Node& pipeline);

// The same four values from the parsed configuration, as a making of sources reads them: what the
// document's reading is held to. An error where the stitcher's depth is no switch.
absl::StatusOr<Asked> AskedOfConfiguration(const NvDsSourceConfig* sources, const HmStitcherConfig& stitcher);

// Where a Program line says it plays from, as the start-up read it: the start the line names
// (`--start-time`, by the AMD launcher's parser, which reads it as the application does), or none where the
// line names none and the launch plays from `playback.start_seconds` of its configuration.
struct Plays {
  std::optional<uint64_t> start_ns;
};

// Keeps it for the launch, for model preparation's step. The start-up keeps it for Program's playback line
// and a job's where the launch goes on, and keeps nothing for any other line: a stitched playback, a
// benchmark's, a player scan's, a materialization's, and a launch that is refused.
void KeepPlays(std::optional<Plays> plays);
std::optional<Plays> KeptPlays();

// Where the launch's first source will begin, in the synchronized recording: the application's own
// function (hm::pipeline_internal::stitch_frame_initial_position), asked with the start of `plays`, or
// `playback.start_seconds` of the stage's resolved document where the line names none; with the
// document's reference (`stitching.stitch_frame_time`); and with whether the graph calibrates, which is the
// stitcher's private `calibration-run-generation` that the application writes for such a graph alone.
// Nothing, and so no reader: where nothing was kept of the line; for a pass of a mask's preparation and for
// a graph that only retains frames; for a calibrating graph whose reference is counted from the
// recording's end, which the application resolves from the chapters' lengths; and where one of these does
// not read.
std::optional<uint64_t> PlaceAsked(
    const YAML::Node& resolved,
    const YAML::Node& pipeline,
    const std::optional<Plays>& plays);

// What a reader is begun from: a source's settings as far as a reader needs them (each camera's chapters,
// codec, size and rate; the device, the decoded format, the decoders' numbers), the cameras' offsets in
// frames, and the place.
struct Plan {
  hm::program::VaStereoSourceSettings settings{};
  std::array<double, 2> frame_offsets{};
  uint64_t place = 0;
};

// The plan of a launch, from its resolved document and its pipeline's: the document's four values, the
// place, `runtime.amd`, and each camera's first chapter, read by the functions a making of sources reads
// them with. It sets the process's way of importing VA surfaces and requires the plugins a reader needs,
// as a making does. Nothing where a part of it says nothing or fails: the launch's first source then
// opens its cameras itself, and says what is wrong in its own words.
std::optional<Plan> PlanReader(const YAML::Node& resolved, const YAML::Node& pipeline);

// The work of a making from its two parts.
//   `open` makes what is lent, whole, or nothing. It is given no stop and cannot ask for one: a stop that
//   comes while it runs waits for it to end, and what it made ends then, on the making's thread.
//   `place` puts what was opened where it is to stand. The stop reaches it (AheadStop::During), and it says
//   whether what it leaves is to be lent. It is not begun behind a stop.
// Nothing is lent where either says so, and where the stop was asked by the time either has returned.
template <typename Lent>
typename Ahead<Lent>::Work OpenedThenPlaced(
    std::function<std::optional<Lent>()> open,
    std::function<bool(Lent&, AheadStop&)> place) {
  return [open = std::move(open), place = std::move(place)](AheadStop& stop) -> std::optional<Lent> {
    std::optional<Lent> opened = open();
    if (!opened || stop.Asked())
      return std::nullopt;
    if (!place(*opened, stop) || stop.Asked())
      return std::nullopt;
    return opened;
  };
}

// What opens a plan's cameras: the work of the thread. The launch's is the device's (OpenCameras); a test
// gives a stand-in.
using Opener = std::function<Ahead<hm::program::VaStereoLentReader>::Work(const Plan&)>;

// The device's opener: on the plan's device's render node, every chapter's identity, the reader, its
// cameras' rates against the plan's, and the placing (OpenedThenPlaced: the opening whole, the placing
// under the stop). A reader that is whole is lent: placed, or without a place where the place lies past the
// recording. One that failed, or that was stopped, is not. The render node is asked of the GPU's runtime
// where this is called, and the work asks that runtime nothing; no work where the device has no such node.
Ahead<hm::program::VaStereoLentReader>::Work OpenCameras(const Plan& plan);

// Begins `work` as the process's making. `operation_timeout` is one operation's time of the reader it
// makes, in nanoseconds: the bound of its teardown (EndReaderAhead). Whether a thread was begun. The first
// call also starts the helper thread GLib makes its shared pools' threads on, with the calling thread's
// signal mask: a thread of such a pool that the work asks for has that mask, not the work's own.
bool BeginWork(Ahead<hm::program::VaStereoLentReader>::Work work, uint64_t operation_timeout);

// Begins the launch's reader ahead: the plan of the two documents, opened by `opener`, on the process's
// thread. Whether one was begun: none where there is no plan, where `opener` gives no work, where no
// thread could be started, and in a build that captures the configurator's document. It says nothing.
bool Begin(const YAML::Node& resolved, const YAML::Node& pipeline, const Opener& opener);

} // namespace ahead
} // namespace hm::application::amd
