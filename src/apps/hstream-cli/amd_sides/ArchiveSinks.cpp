// The sinks' bin of an AMD instance with archives (ArchiveSinks.h).
// docs/gpu-backend-one-application-plan.md, unit 26.
#include "src/apps/hstream-cli/amd_sides/ArchiveSinks.h"

#include <gst/base/gstbasesink.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "hstream/src/apps/apps-common/deepstream_common.h"
#include "hstream/src/apps/apps-common/deepstream_config.h"
#include "hstream/src/libs/program/ProgramHandoffSink.h"
#include "hstream/src/libs/program/SinkSchema.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveRinkMap.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveSettings.h"
#include "src/apps/hstream-cli/amd_sides/ElementError.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"

namespace hm::application::amd {
namespace {
constexpr char kBuilder[] = "create_sink_bin";
constexpr char kStitchedPad[] = "stitched_sink";

enum class BranchKind { kProgram, kStitched, kDiscard, kPreview };

// One branch of a bin: a Program archive's, the stitched archive's, Program's preview's, or one that drops
// Program's pictures: a sink that discards, or the one made where nothing else takes Program's pictures.
struct Branch {
  BranchKind kind = BranchKind::kProgram;
  // The sink's place in the configuration.
  guint place = 0;
  // The child of the bin whose end-of-stream message is this branch's end: the branch's own bin, or the
  // element the stitched archive's output brought. The bin's, not kept here.
  GstElement* end = nullptr;
  // The element a Program archive's output reads. The bin's, not kept here.
  GstElement* handoff = nullptr;
  // The output, from the first picture until the bin goes down.
  std::unique_ptr<ArchiveOutput> output;
  // Its end has been seen and its output is being finished; its end has gone on.
  bool finishing = false, ended = false;
  // It has ended and its first end is still on its way to the bin, behind the run's own end where this
  // branch was the last: an end it says again meanwhile is dropped, because the one on its way stands for it.
  bool handing = false;
  // Its output was paused for a pause of the process, and is to be resumed.
  bool paused = false;
  // The end's message while the output is finished, and the thread that finishes it.
  GstMessage* held = nullptr;
  std::thread finisher;
  // How many pictures it has taken.
  uint64_t taken = 0;
};

void HandOn(GstElement* bin, GstMessage* message);

// What a bin keeps besides its children.
class Sinks {
 public:
  explicit Sinks(GstElement* bin) : bin_(bin) {}
  ~Sinks() {
    GiveUp();
    Retire();
    DropEarly();
  }

  // While the bin is made, before anything flows.
  void Set(ArchiveSinksOutputs outputs) {
    outputs_ = std::move(outputs);
  }

  // The bin goes from NULL to READY: what its maker asks of the pipeline then (`going_up`), once a bin. Why
  // it failed, where it did; nothing where it is done or was not asked for.
  std::string GoUp() {
    if (gone_up_ || !outputs_.going_up)
      return {};
    gone_up_ = true;
    const absl::Status up = outputs_.going_up();
    return up.ok() ? std::string() : std::string(up.message());
  }
  size_t Add(Branch branch) {
    branches_.push_back(std::move(branch));
    return branches_.size() - 1;
  }

  ArchivePictureTaken TakenBy(size_t branch) {
    return [this, branch](uint64_t sequence, GstClockTime timestamp) { Taken(branch, sequence, timestamp); };
  }

  // A branch has taken a picture. A pair is out when every branch has taken its picture: the report that
  // raises the least count is the last output's.
  void Taken(size_t branch, uint64_t sequence, GstClockTime timestamp) {
    std::lock_guard<std::mutex> lock(pairs_mutex_);
    TakenWithTheLock(branch, sequence, timestamp);
  }

  // A branch that drops Program's pictures has dropped one: the bin counts them itself, so that the count
  // begins again with the others' where a seek's flush is over.
  void Discarded(size_t branch, GstClockTime timestamp) {
    std::lock_guard<std::mutex> lock(pairs_mutex_);
    TakenWithTheLock(branch, branches_[branch].taken, timestamp);
  }

  // A seek begins (ArchiveSinks.h): every open output begins it, under the number of the seek's flush.
  absl::Status BeginSeek(uint32_t sequence) {
    std::vector<size_t> open;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      // No output opens from here until the flush is over; one that is being opened is waited for, as a
      // pause waits for it.
      //
      // What that wait lasts. An opening is one call of the launch's opener (ArchiveLaunch.cpp), made on
      // the thread that brought the bin its picture, after the wait for a paused process is over (MayOpen).
      // It waits for no picture, for no party and for nothing of the graph: the launcher's output is made
      // in it (program::VaProgramBridge), whose own pipeline changes its state in the call that asks for
      // it (program::VaProgramSink::Create; a change that does not complete in the call ends the output by
      // name), with the window's display and the sound's device opened inside that change. So the wait
      // here ends when those calls return, or when the bin goes down.
      //
      // Who could stand behind it. The caller holds the lock of the run's parties (RunSeek.h), which
      // EndAtAParty(), Join() and Leave() take. None of them is asked while a seek begins. A seek begins
      // on the application's worker (PipelineApplication::runtime_seek_recreation_worker, through the
      // sources' steps). From before that worker starts (begin_pipeline_recreation in seek_runtime_impl)
      // until its result is published (complete_runtime_seek_recreation, which joins it), the
      // application's event timer reads no command (event_thread_func). So sink_type_admits_seek, the one
      // caller of EndAtAParty(), is not asked: the application asks it where it takes a seek's command
      // (seek_runtime_impl) and for a browser's session, which no AMD launch has. No instance's sinks are
      // made (create_pipeline) and no stage ends, its teardown joining the worker first, so nothing joins
      // or leaves from another thread; and the cameras' channels are published again by the worker itself,
      // behind this step (seek_runtime_sources).
      seeking_ = true;
      changed_.wait(lock, [this] { return stopped_ || opening_ == 0; });
      if (stopped_ || failed_)
        return absl::OkStatus();
      // No seek begins once a branch's end has been seen. The application takes a seek for as long as its
      // pipeline plays, and the source ends its stream by itself: the end can be here first. An output is
      // finished by it and shows nothing more, the element it reads answers every picture with that end
      // from then on, and a stream that is answered so stops, at the new place's first picture; a branch
      // without an output has said its end to the bin, which hears it once. Nothing of the bin changes:
      // the run ends as it was ending.
      if (EndAtABranch()) {
        seeking_ = false;
        return absl::FailedPreconditionError("The stream's end has reached the sinks");
      }
      for (size_t at = 0; at < branches_.size(); ++at)
        if (branches_[at].output)
          open.push_back(at);
      ++asking_;
    }
    absl::Status first;
    for (const size_t at : open) {
      const absl::Status began = branches_[at].output->BeginSeek(sequence);
      if (!began.ok() && first.ok())
        first = absl::Status(
            began.code(),
            std::string(Whose(branches_[at])) + " could not begin a seek: " + std::string(began.message()));
    }
    Asked();
    return first;
  }

  // The seek's flush is over (ArchiveSinks.h): every branch counts from nought again, and outputs open
  // again.
  void SeekFlushed() {
    {
      std::lock_guard<std::mutex> lock(pairs_mutex_);
      pairs_ = 0;
      for (Branch& branch : branches_)
        branch.taken = 0;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    seeking_ = false;
  }

  // The first Program picture is here: the Program archives' outputs open before it goes on. Every
  // picture asks; all but the first find the outputs open. The first picture of the place a seek came to
  // is said to the outputs that are open, before anything else.
  void AtProgramPicture() {
    if (outputs_.first_of_a_place && outputs_.first_of_a_place())
      AtFirstOfAPlace();
    if (program_open_.load(std::memory_order_acquire))
      return;
    if (!MayOpen())
      return;
    Opening opening{this};
    for (size_t at = 0; at < branches_.size(); ++at) {
      Branch& branch = branches_[at];
      if (branch.kind != BranchKind::kProgram && branch.kind != BranchKind::kPreview)
        continue;
      auto output = outputs_.open_program(branch.place, branch.handoff, TakenBy(at));
      if (!output.ok() || !*output) {
        Fail(
            std::string(Whose(branch)) + " could not be opened: " +
                (output.ok() ? std::string("its opener made none") : std::string(output.status().message())),
            &opening);
        return;
      }
      Keep(&branch, std::move(*output));
    }
    program_open_.store(true, std::memory_order_release);
  }

  // A serialized event came to the pad `stitched_sink` before any panorama. The pad has no target yet, so
  // the event is kept, in its order, for the element the first panorama brings. Sticky events stay on the
  // pad as well. Others would go nowhere: the batch layer's own events of a stream's start are of that
  // kind, and the stitched archive's element needs them.
  void KeepEarly(GstEvent* event) {
    bool many = false;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (stopped_ || failed_)
        return;
      // One too many is kept as well: the failure drops them all.
      early_.push_back(gst_event_ref(event));
      many = early_.size() > kEarlyEvents;
    }
    if (many)
      Fail(
          "The stitched archive's output could not be opened: more than " + std::to_string(kEarlyEvents) +
          " events came before the first panorama");
  }

  // The first panorama is at the pad `stitched_sink`: the stitched archive's output opens, and the element
  // it brings takes the pad. False where there is none to take it: the panorama is dropped then.
  bool AtPanorama(GstPad* pad, size_t at) {
    if (!MayOpen())
      return false;
    Opening opening{this};
    Branch& branch = branches_[at];
    std::string why;
    std::unique_ptr<ArchiveOutput> output;
    GstCaps* caps = gst_pad_get_current_caps(pad);
    if (!caps) {
      why = "the panorama came without its caps";
    } else {
      auto opened = outputs_.open_stitched(branch.place, caps, TakenBy(at));
      gst_caps_unref(caps);
      if (!opened.ok())
        why = std::string(opened.status().message());
      else if (!*opened || !(*opened)->Element())
        why = "its opener brought no element for the panorama";
      else
        output = std::move(*opened);
    }
    GstElement* element = output ? output->Element() : nullptr;
    if (element) {
      // The element goes into the bin as it will stay: its sinks set not to preroll, added, brought to
      // the bin's state, handed every event that came before it, in their order, and then given the pad.
      // A sticky event it was handed here is one GStreamer does not hand it again when the pad is linked.
      NoPreroll(element);
      if (!gst_bin_add(GST_BIN(bin_), element)) {
        why = "its element could not be added to the sinks";
      } else {
        GstPad* target = gst_element_get_static_pad(element, "sink");
        if (!gst_element_sync_state_with_parent(element) || !target) {
          why = "its element could not be started";
        } else {
          std::vector<GstEvent*> early;
          {
            std::lock_guard<std::mutex> lock(mutex_);
            early.swap(early_);
          }
          // The stream's caps are the last the pad was sent. A stitcher that started without its maps said
          // the cameras' size first and its canvas's when its first output was sized, and both events were
          // kept. The element's own batch demux makes its source caps once, at the size of the caps it
          // holds where the mux's update-caps event comes, and nothing of a caps event behind that
          // (LaterCaps.h): so the element is handed the last caps event in the first one's place, and no
          // other, which is the stream a stitcher that had its canvas from its start would have sent.
          GstEvent* caps_now = nullptr;
          for (GstEvent* event : early)
            if (GST_EVENT_TYPE(event) == GST_EVENT_CAPS)
              caps_now = event;
          bool caps_handed = false;
          for (GstEvent* event : early) {
            if (!why.empty()) {
              gst_event_unref(event);
              continue;
            }
            if (GST_EVENT_TYPE(event) == GST_EVENT_CAPS) {
              if (caps_handed) {
                gst_event_unref(event);
                continue;
              }
              caps_handed = true;
              if (event != caps_now) {
                gst_event_unref(event);
                event = gst_event_ref(caps_now);
              }
            }
            // An element may turn down an event that is not sticky; one that turns down a sticky one
            // cannot take the stream.
            const bool sticky = GST_EVENT_IS_STICKY(event);
            const std::string name = GST_EVENT_TYPE_NAME(event);
            if (!gst_pad_send_event(target, event) && sticky)
              why = "its element did not take the panorama's " + name + " event";
          }
          if (why.empty() && !gst_ghost_pad_set_target(GST_GHOST_PAD(pad), target))
            why = "its element could not take the panorama's pad";
        }
        if (!why.empty()) {
          gst_element_set_state(element, GST_STATE_NULL);
          gst_bin_remove(GST_BIN(bin_), element);
        }
        if (target)
          gst_object_unref(target);
      }
    }
    if (!why.empty()) {
      if (output)
        output->Cancel();
      Fail("The stitched archive's output could not be opened: " + why, &opening);
      return false;
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      branch.end = element;
    }
    Keep(&branch, std::move(output));
    return true;
  }

  // The panorama's stream ended before a panorama came: nothing was opened and nothing ends behind the pad.
  // Only a pad without its element asks, and an end said again changes nothing: the stream's end is out once.
  void EndedWithoutPanorama(size_t at) {
    bool all = false;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      branches_[at].ended = true;
      all = AllOut();
    }
    if (all && outputs_.end_out)
      outputs_.end_out();
  }

  // An end-of-stream message of a child. True where it is kept back: the branch's output is finished
  // first, on a thread of its own, which hands the message on or says an error in its place.
  bool EndSeen(GstObject* source, GstMessage* message) {
    bool all = false;
    size_t at = 0;
    std::string broken;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      // A branch without an element yet has no end to say, whatever a message names.
      const auto found = std::find_if(branches_.begin(), branches_.end(), [source](const Branch& branch) {
        return branch.end && GST_OBJECT_CAST(branch.end) == source;
      });
      if (found == branches_.end())
        return false;
      at = static_cast<size_t>(found - branches_.begin());
      if (seeking_) {
        // Between a seek's beginning and the end of its flush: the old place's end, which reached the
        // branch behind the seek's beginning. The flush takes back what the branch holds, and the output,
        // which began the seek, reads no end before the flush is over. Nothing is finished by this end
        // and no branch has ended: it goes no further. Finished by it, the branch would stand as ending
        // through the new place.
        gst_message_unref(message);
        return true;
      }
      if (branches_[at].ended) {
        // The branch has ended and says its end again. A sink at its end does when a paused pipeline plays
        // again, and the bin, which let go of every end it kept on its way to PAUSED, needs this one again
        // before it can say its own (GstBaseSink and GstBin, the same in GStreamer 1.24 and 1.28). It goes
        // on: nothing is finished and nothing is said out a second time. Not while the branch's first end
        // is on its way: that one is handed on next and stands for it.
        if (!branches_[at].handing)
          return false;
        gst_message_unref(message);
        return true;
      }
      if (branches_[at].finishing) {
        // The branch's end said again while its output is finished: the message kept back stands for it,
        // and handed on now it would be this branch's end to the bin with the file not whole yet.
        gst_message_unref(message);
        return true;
      }
      Branch& branch = branches_[at];
      if (branch.output && !stopped_) {
        try {
          branch.finisher = std::thread([this, at] { Finish(at); });
          branch.finishing = true;
          branch.held = message;
          return true;
        } catch (const std::system_error& error) {
          failed_ = true;
          broken = std::string("An archive could not be finished: ") + error.what();
        }
      } else {
        // No output: nothing was written here, and nothing is to finish.
        branch.ended = true;
        branch.handing = true;
        all = AllOut();
      }
    }
    if (!broken.empty()) {
      GST_ELEMENT_ERROR(bin_, RESOURCE, WRITE, ("%s", broken.c_str()), (nullptr));
      gst_message_unref(message);
      return true;
    }
    if (all && outputs_.end_out)
      outputs_.end_out();
    Handed(at);
    return false;
  }

  // The branch's first end is about to go on to the bin: from here an end it says again goes on as well.
  void Handed(size_t at) {
    std::lock_guard<std::mutex> lock(mutex_);
    branches_[at].handing = false;
  }

  // Going down. Every output that is not whole is given up; a thread that finishes one then drops the
  // end it kept back.
  void GiveUp() {
    std::vector<ArchiveOutput*> open;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stopped_ = true;
      for (Branch& branch : branches_)
        if (branch.output && !branch.ended)
          open.push_back(branch.output.get());
    }
    // A picture that waits for the resume of a paused process, and a pause that waits for an output, wait
    // no longer.
    changed_.notify_all();
    for (ArchiveOutput* output : open)
      output->Cancel();
  }

  // Gone down: the children have stopped. The threads end, then the outputs go: where this returns, outside
  // the lock, because an output's destructor waits for its own thread.
  void Retire() {
    for (Branch& branch : branches_)
      if (branch.finisher.joinable())
        branch.finisher.join();
    std::vector<std::unique_ptr<ArchiveOutput>> outputs;
    {
      // A pause or a resume that is asking an output has it until it has answered: given up, it answers.
      std::unique_lock<std::mutex> lock(mutex_);
      changed_.wait(lock, [this] { return asking_ == 0; });
      for (Branch& branch : branches_)
        outputs.push_back(std::move(branch.output));
    }
    DropEarly();
  }

  // The process is about to be stopped by its desktop (ArchiveSinks.h). From here no output is opened
  // until the resume. An output that is being opened or finished is waited for; every other open output
  // is paused. True where the pause is made; false for a bin that has gone down.
  absl::StatusOr<bool> Pause() {
    std::vector<size_t> open;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      paused_ = true;
      changed_.wait(lock, [this] { return stopped_ || (opening_ == 0 && !Finishing()); });
      // A bin that goes down gives its outputs up: none of them is asked.
      if (stopped_)
        return false;
      for (size_t at = 0; at < branches_.size(); ++at)
        if (branches_[at].output && !branches_[at].finishing)
          open.push_back(at);
      ++asking_;
    }
    absl::Status failed;
    const char* whose = "An archive's output";
    std::vector<size_t> ending;
    for (const size_t at : open) {
      const absl::StatusOr<bool> paused = branches_[at].output->SetPaused(true);
      std::lock_guard<std::mutex> lock(mutex_);
      if (!paused.ok()) {
        if (failed.ok())
          whose = Whose(branches_[at]);
        failed.Update(paused.status());
      } else if (*paused) {
        branches_[at].paused = true;
      } else {
        ending.push_back(at);
      }
    }
    Asked();
    if (!failed.ok()) {
      // An output that cannot be paused has failed the run. The pause is undone for the others, so that
      // the run can end, and the error is the bin's, once.
      (void)Resume(false);
      // Said from another thread: a pause is asked under the run's pause's lock (ElementError.h).
      SayResourceErrorFromAnotherThread(
          bin_,
          GST_RESOURCE_ERROR_FAILED,
          std::string(whose) + " could not be paused: " + std::string(failed.message()));
      return failed;
    }
    // An output that had nothing to pause has ended, or is ending: its stream's end came while the outputs
    // were asked. One that is being finished runs against its own deadlines, and is waited for as one that
    // was being finished when the pause came.
    std::unique_lock<std::mutex> lock(mutex_);
    changed_.wait(lock, [&] { return stopped_ || failed_ || !Finishing(ending); });
    return !stopped_;
  }

  // The process goes on: outputs open again, and every output the pause paused takes pictures again.
  absl::Status Resume(bool say = true) {
    std::vector<size_t> open;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      paused_ = false;
      // A bin that has gone down has given its outputs up, and has none once it is retired.
      for (size_t at = 0; at < branches_.size(); ++at)
        if (std::exchange(branches_[at].paused, false) && !stopped_)
          open.push_back(at);
      ++asking_;
    }
    absl::Status failed;
    const char* whose = "An archive's output";
    for (const size_t at : open) {
      const absl::Status resumed = branches_[at].output->SetPaused(false).status();
      if (!resumed.ok() && failed.ok())
        whose = Whose(branches_[at]);
      failed.Update(resumed);
    }
    Asked();
    if (!failed.ok() && say)
      SayResourceErrorFromAnotherThread(
          bin_,
          GST_RESOURCE_ERROR_FAILED,
          std::string(whose) + " could not be resumed: " + std::string(failed.message()));
    return failed;
  }

  bool Stopped() {
    std::lock_guard<std::mutex> lock(mutex_);
    return stopped_;
  }

  // Whether the stream's end has reached a branch (ArchiveSinks.h).
  bool EndSeenAtABranch() {
    std::lock_guard<std::mutex> lock(mutex_);
    return EndAtABranch();
  }

 private:
  // Whether a branch's end has been seen: its output is being finished by it or has been, or a branch
  // without an output has ended. With the lock held.
  bool EndAtABranch() const {
    for (const Branch& branch : branches_)
      if (branch.finishing || branch.ended)
        return true;
    return false;
  }

  // Whose output a branch's is, where an error of the bin's names it: the render sink's in the words the
  // bin was given for it with its outputs (unit 29b), which are Program's preview's unless its maker said
  // otherwise. The words are set while the bin is made and stand from then on.
  const char* Whose(const Branch& branch) const {
    return branch.kind == BranchKind::kPreview ? outputs_.preview_words.c_str() : "An archive's output";
  }

  // With the pairs' lock held.
  void TakenWithTheLock(size_t branch, uint64_t sequence, GstClockTime timestamp) {
    branches_[branch].taken = sequence + 1;
    uint64_t least = UINT64_MAX;
    for (const Branch& other : branches_)
      least = std::min(least, other.taken);
    if (least <= pairs_)
      return;
    pairs_ = least;
    // Under the lock: pairs are said one at a time, in order.
    if (outputs_.pair_out)
      outputs_.pair_out(least - 1, timestamp);
  }

  // The picture at the bin is the first of the place a seek came to: every open output is told, before
  // the picture goes on to the branches. An output that cannot take the place up has failed the run: an
  // error of the bin, once, said here on the thread that brings the picture, with no lock held and with
  // no output being asked any more.
  void AtFirstOfAPlace() {
    std::vector<size_t> open;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (stopped_ || failed_)
        return;
      for (size_t at = 0; at < branches_.size(); ++at)
        if (branches_[at].output && !branches_[at].finishing && !branches_[at].ended)
          open.push_back(at);
      ++asking_;
    }
    std::string broken;
    for (const size_t at : open) {
      const absl::Status placed = branches_[at].output->AtFirstPicture();
      if (!placed.ok() && broken.empty())
        broken = std::string(Whose(branches_[at])) +
            " could not take up the place a seek came to: " + std::string(placed.message());
    }
    Asked();
    if (broken.empty())
      return;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (failed_)
        return;
      failed_ = true;
    }
    changed_.notify_all();
    GST_ELEMENT_ERROR(bin_, RESOURCE, SEEK, ("%s", broken.c_str()), (nullptr));
  }

  // Whether every branch's end has gone on, in a run nothing failed in: the stream's end is out, and is
  // said once. With the lock held.
  bool AllOut() {
    if (failed_ || stopped_ || end_said_)
      return false;
    for (const Branch& branch : branches_)
      if (!branch.ended)
        return false;
    end_said_ = true;
    return true;
  }

  // Whether an output may be opened now. A paused process opens none: the picture that would open one
  // waits here, with no clock, until the resume or until the bin goes down. No for a bin that goes down,
  // for one an output could not be opened in: that run is over, and nothing more is opened for it; and
  // while a seek's flush is under way.
  bool MayOpen() {
    std::unique_lock<std::mutex> lock(mutex_);
    changed_.wait(lock, [this] { return !paused_ || stopped_; });
    // None opens between a seek's beginning and the end of its flush either: the picture that asks is the
    // old place's, and the flush takes it back.
    if (stopped_ || failed_ || seeking_)
      return false;
    ++opening_;
    return true;
  }
  // An opening that MayOpen let begin, until it is over: a pause waits for it. It is over once: where its
  // scope ends, or before that where its failure is still to be said (Fail).
  struct Opening {
    Sinks* sinks;
    void Over() {
      if (!sinks)
        return;
      {
        std::lock_guard<std::mutex> lock(sinks->mutex_);
        --sinks->opening_;
      }
      sinks->changed_.notify_all();
      sinks = nullptr;
    }
    ~Opening() {
      Over();
    }
  };
  // Whether an output is being finished, in a run nothing failed in. With the lock held.
  bool Finishing() const {
    if (failed_)
      return false;
    for (const Branch& branch : branches_)
      if (branch.finishing && !branch.ended)
        return true;
    return false;
  }
  // Whether one of these outputs is being finished and is not whole yet. With the lock held.
  bool Finishing(const std::vector<size_t>& outputs) const {
    for (const size_t at : outputs)
      if (branches_[at].finishing && !branches_[at].ended)
        return true;
    return false;
  }
  // A pause or a resume has asked its outputs.
  void Asked() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      --asking_;
    }
    changed_.notify_all();
  }

  // An output that is open from now on. Where the bin went down meanwhile it is given up at once.
  void Keep(Branch* branch, std::unique_ptr<ArchiveOutput> output) {
    bool stopped;
    ArchiveOutput* kept;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      branch->output = std::move(output);
      kept = branch->output.get();
      stopped = stopped_;
    }
    if (stopped)
      kept->Cancel();
  }

  // An output could not be opened. The error goes to the bus, once, and that is all. A pipeline's wait
  // for its sinks fails on an error on its bus, so the application's wait for the first picture ends on
  // it as its main loop does; the application stops the run, and the bin gives up what is open when it
  // goes down. Nothing is ended here, and the pictures go on to the branches.
  // `opening` is the opening the failure came from, where it came from one: it is over before the error
  // is posted. A pause of the process waits for an opening under the run's pause's lock, and a posted
  // message runs the application's synchronous handler on this thread (ElementError.h): posted inside the
  // opening, the handler would run while that pause waits for it.
  void Fail(const std::string& why, Opening* opening = nullptr) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (failed_)
        return;
      failed_ = true;
    }
    changed_.notify_all();
    DropEarly();
    if (opening)
      opening->Over();
    GST_ELEMENT_ERROR(bin_, RESOURCE, OPEN_WRITE, ("%s", why.c_str()), (nullptr));
  }

  // The events kept for an element that will not come.
  void DropEarly() {
    std::vector<GstEvent*> early;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      early.swap(early_);
    }
    for (GstEvent* event : early)
      gst_event_unref(event);
  }

  // On the branch's own thread: its output is finished, and its end goes on or an error takes its place.
  void Finish(size_t at) {
    Branch& branch = branches_[at];
    const absl::Status whole = branch.output->Finish();
    // The end kept back for this thread: there since before the thread could take the lock.
    GstMessage* held = nullptr;
    bool forward = false, all = false, say = false;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      held = std::exchange(branch.held, nullptr);
      if (stopped_) {
        // The pipeline is going down without this end: nobody waits for it.
      } else if (whole.ok()) {
        branch.ended = true;
        branch.handing = true;
        forward = true;
        all = AllOut();
      } else {
        failed_ = true;
        say = true;
      }
    }
    // A pause of the process that waited for this output waits no longer.
    changed_.notify_all();
    if (forward) {
      if (all && outputs_.end_out)
        outputs_.end_out();
      Handed(at);
      HandOn(bin_, held);
      return;
    }
    if (say) {
      // An archive that is not whole; a preview that did not draw what it was given to its end.
      const std::string broken = (branch.kind == BranchKind::kPreview ? std::string(Whose(branch)) + " did not end: "
                                                                      : std::string("An archive is not whole: ")) +
          std::string(whole.message());
      GST_ELEMENT_ERROR(bin_, RESOURCE, WRITE, ("%s", broken.c_str()), (nullptr));
    }
    gst_message_unref(held);
  }

  // Every sink of `element` changes state without waiting for a picture.
  static void NoPreroll(GstElement* element) {
    if (GST_IS_BASE_SINK(element))
      g_object_set(element, "async", FALSE, nullptr);
    if (!GST_IS_BIN(element))
      return;
    GstIterator* children = gst_bin_iterate_recurse(GST_BIN(element));
    GValue item = G_VALUE_INIT;
    for (bool more = true; more;) {
      switch (gst_iterator_next(children, &item)) {
        case GST_ITERATOR_OK:
          if (GST_IS_BASE_SINK(g_value_get_object(&item)))
            g_object_set(g_value_get_object(&item), "async", FALSE, nullptr);
          g_value_reset(&item);
          break;
        case GST_ITERATOR_RESYNC:
          gst_iterator_resync(children);
          break;
        default:
          more = false;
      }
    }
    g_value_unset(&item);
    gst_iterator_free(children);
  }

  GstElement* const bin_;
  ArchiveSinksOutputs outputs_;
  // Made with the bin and not changed after; a branch's flags, its output and its kept message are under
  // `mutex_`, its count of pictures under `pairs_mutex_`.
  std::vector<Branch> branches_;
  std::mutex mutex_;
  bool failed_ = false, stopped_ = false, end_said_ = false;
  // A pause of the process: no output opens while it holds. How many openings are under way, and how many
  // pauses or resumes are asking the outputs; `changed_` says each of these, a finished output and a bin
  // that goes down.
  bool paused_ = false;
  int opening_ = 0, asking_ = 0;
  std::condition_variable changed_;
  // A seek has begun and its flush is not over: no output opens.
  bool seeking_ = false;
  // The serialized events that came to the pad `stitched_sink` before the first panorama, in their order.
  // A stream's start is a handful of them; more than this many is no start.
  static constexpr size_t kEarlyEvents = 64;
  std::vector<GstEvent*> early_;
  // What every Program picture asks first: whether the Program outputs are open.
  std::atomic<bool> program_open_{false};
  // The bin has gone from NULL to READY once: its maker's `going_up` is asked no more. Read and written on
  // the thread that changes the pipeline's state.
  bool gone_up_ = false;
  std::mutex pairs_mutex_;
  uint64_t pairs_ = 0;
};

// The bin's class: a bin that keeps back its branches' ends and gives its outputs up when it goes down.
struct HmAmdArchiveSinks {
  GstBin parent;
  Sinks* sinks;
};
struct HmAmdArchiveSinksClass {
  GstBinClass parent;
};

G_DEFINE_TYPE(HmAmdArchiveSinks, hm_amd_archive_sinks, GST_TYPE_BIN)

Sinks* Of(gpointer bin) {
  return reinterpret_cast<HmAmdArchiveSinks*>(bin)->sinks;
}

void HandOn(GstElement* bin, GstMessage* message) {
  GST_BIN_CLASS(hm_amd_archive_sinks_parent_class)->handle_message(GST_BIN(bin), message);
}

void HandleMessage(GstBin* bin, GstMessage* message) {
  if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS && Of(bin)->EndSeen(GST_MESSAGE_SRC(message), message))
    return;
  HandOn(GST_ELEMENT(bin), message);
}

GstStateChangeReturn ChangeState(GstElement* element, GstStateChange transition) {
  Sinks* sinks = Of(element);
  // The outputs write their files once: a bin that has gone down is not started again.
  if (transition == GST_STATE_CHANGE_READY_TO_PAUSED && sinks->Stopped()) {
    GST_ELEMENT_ERROR(
        element,
        CORE,
        STATE_CHANGE,
        ("These archive sinks have run: a pipeline makes its sinks again for another run"),
        (nullptr));
    return GST_STATE_CHANGE_FAILURE;
  }
  // The rink map's players, where the launch kept its map with this bin: once a bin, as it goes up
  // (ArchiveRinkMap.h, unit 31b).
  if (transition == GST_STATE_CHANGE_NULL_TO_READY && !InstallArchiveRinkMap(element))
    return GST_STATE_CHANGE_FAILURE;
  // And what else the bin's maker asks of the pipeline now that every bin of it stands (`going_up`): once a
  // bin, as the map's players are.
  if (transition == GST_STATE_CHANGE_NULL_TO_READY) {
    if (const std::string why = sinks->GoUp(); !why.empty()) {
      GST_ELEMENT_ERROR(element, CORE, STATE_CHANGE, ("%s", why.c_str()), (nullptr));
      return GST_STATE_CHANGE_FAILURE;
    }
  }
  if (transition == GST_STATE_CHANGE_PAUSED_TO_READY)
    sinks->GiveUp();
  const GstStateChangeReturn result =
      GST_ELEMENT_CLASS(hm_amd_archive_sinks_parent_class)->change_state(element, transition);
  if (transition == GST_STATE_CHANGE_PAUSED_TO_READY)
    sinks->Retire();
  return result;
}

void Finalize(GObject* object) {
  delete Of(object);
  G_OBJECT_CLASS(hm_amd_archive_sinks_parent_class)->finalize(object);
}

void hm_amd_archive_sinks_class_init(HmAmdArchiveSinksClass* klass) {
  gst_element_class_set_static_metadata(
      GST_ELEMENT_CLASS(klass),
      "AMD archive sinks",
      "Sink/Video",
      "Hands Program's pictures and the stitched panorama to the archives' outputs",
      "HStream");
  GST_ELEMENT_CLASS(klass)->change_state = ChangeState;
  GST_BIN_CLASS(klass)->handle_message = HandleMessage;
  G_OBJECT_CLASS(klass)->finalize = Finalize;
}

void hm_amd_archive_sinks_init(HmAmdArchiveSinks* bin) {
  bin->sinks = new Sinks(GST_ELEMENT(bin));
}

GstPadProbeReturn AtEntry(GstPad*, GstPadProbeInfo*, gpointer sinks) {
  static_cast<Sinks*>(sinks)->AtProgramPicture();
  return GST_PAD_PROBE_OK;
}

// What the probes of one branch are handed.
struct At {
  Sinks* sinks;
  size_t branch;
};

GstPadProbeReturn AtStitchedPad(GstPad* pad, GstPadProbeInfo* info, gpointer data) {
  At* at = static_cast<At*>(data);
  if (GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM) {
    // The pad has no target yet. An end that comes before any panorama has nothing behind the pad to end,
    // and stops here. Every other serialized event is kept for the element the first panorama brings. A
    // sticky one goes on to the pad as well, which holds it; any other has nowhere to go, and stops here.
    GstEvent* event = GST_PAD_PROBE_INFO_EVENT(info);
    if (GST_EVENT_TYPE(event) == GST_EVENT_EOS) {
      at->sinks->EndedWithoutPanorama(at->branch);
      return GST_PAD_PROBE_DROP;
    }
    if (GST_EVENT_IS_SERIALIZED(event))
      at->sinks->KeepEarly(event);
    return GST_EVENT_IS_STICKY(event) ? GST_PAD_PROBE_OK : GST_PAD_PROBE_DROP;
  }
  // With the element behind the pad, the pad is the element's from here on.
  return at->sinks->AtPanorama(pad, at->branch) ? GST_PAD_PROBE_REMOVE : GST_PAD_PROBE_DROP;
}

// The pad `stitched_sink` of a closed bin, which never gets a target: the panorama stops here, and so does
// every event that would go on behind the pad. A sticky event goes on to the pad, which holds it, as before
// an open bin's first panorama; the stream's end has nothing behind the pad to end.
GstPadProbeReturn AtClosedStitchedPad(GstPad*, GstPadProbeInfo* info, gpointer) {
  if (GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM) {
    GstEvent* event = GST_PAD_PROBE_INFO_EVENT(info);
    return GST_EVENT_IS_STICKY(event) && GST_EVENT_TYPE(event) != GST_EVENT_EOS ? GST_PAD_PROBE_OK
                                                                              : GST_PAD_PROBE_DROP;
  }
  return GST_PAD_PROBE_DROP;
}

GstPadProbeReturn AtDiscard(GstPad*, GstPadProbeInfo* info, gpointer data) {
  At* at = static_cast<At*>(data);
  at->sinks->Discarded(at->branch, GST_BUFFER_PTS(GST_PAD_PROBE_INFO_BUFFER(info)));
  return GST_PAD_PROBE_OK;
}

void FreeAt(gpointer data) {
  delete static_cast<At*>(data);
}

// An element in `parent`, or nothing where it could not be made or the bin did not take it: a bin gives
// up, itself, the new element it does not take.
GstElement* Add(GstElement* parent, GstElement* element) {
  return element && gst_bin_add(GST_BIN(parent), element) ? element : nullptr;
}

// The bin's pad `sink`, which is its queue's.
bool Ghost(GstElement* bin, GstElement* queue) {
  GstPad* pad = gst_element_get_static_pad(queue, "sink");
  const bool added = gst_element_add_pad(bin, gst_ghost_pad_new("sink", pad));
  gst_object_unref(pad);
  return added;
}

// What one branch of the bin is made of.
struct Made {
  GstElement* bin = nullptr;
  GstElement* queue = nullptr;
  GstElement* sink = nullptr;
};

// A branch behind the tee: a queue of one picture and `sink`, in a bin of their own, named for the sink's
// place. The branch is made whole before the bin takes it: a bin counts as a sink, for the end of a
// stream, by the sinks it holds when it is added. `bin` makes the branch's bin by its name where it is not
// a plain one, and what it hands over is the branch's from then on. Nothing where it could not be made.
Made MakeBranch(
    GstElement* parent,
    GstElement* tee,
    guint place,
    GstElement* sink,
    const std::function<GstElement*(const char* name)>& bin = {}) {
  const std::string number = std::to_string(place);
  const std::string name = "sink_sub_bin" + number;
  Made made;
  if (sink)
    gst_object_set_name(GST_OBJECT(sink), ("sink_sub_bin_sink" + number).c_str());
  GstElement* branch = bin ? bin(name.c_str()) : gst_bin_new(name.c_str());
  if (!branch || !GST_IS_BIN(branch)) {
    // Nothing takes the branch's sink: it is let go of here, and what was handed over that is no bin too.
    if (sink)
      gst_object_unref(gst_object_ref_sink(sink));
    if (branch)
      gst_object_unref(gst_object_ref_sink(branch));
    return Made{};
  }
  made.queue = Add(branch, gst_element_factory_make(NVDS_ELEM_QUEUE, ("sink_sub_bin_queue" + number).c_str()));
  made.sink = Add(branch, sink);
  bool whole = made.queue && made.sink;
  if (whole) {
    // One picture: the branch's output holds what it works on, and the queue the next.
    g_object_set(
        G_OBJECT(made.queue), "max-size-buffers", 1u, "max-size-bytes", 0u, "max-size-time", guint64{0}, nullptr);
    whole = gst_element_link(made.queue, made.sink) && Ghost(branch, made.queue);
  }
  made.bin = Add(parent, branch);
  if (!whole || !made.bin || !link_element_to_tee_src_pad(tee, made.bin))
    return Made{};
  return made;
}
} // namespace

absl::Status MakeArchiveSinks(
    guint count,
    NvDsSinkSubBinConfig* configs,
    NvDsSinkBin* bin,
    guint index,
    ArchiveSinksOutputs outputs) {
  if (!configs || !bin)
    return absl::InvalidArgumentError("The archive sinks were asked for without their configuration or their place");
  // What takes Program's pictures, by the sink's place and in the configuration's order: a Program
  // archive, the render sink, which is Program's preview, or a sink that discards.
  std::vector<std::pair<guint, BranchKind>> program;
  int stitched = -1, preview = -1;
  for (guint at = 0; at < count && at < MAX_SINK_BINS; ++at) {
    const NvDsSinkSubBinConfig& config = configs[at];
    if (!config.enable || config.source_id != index || config.link_to_demux)
      continue;
    const int type = static_cast<int>(config.type);
    const auto route = ArchiveRouteOf(config.type);
    if (route && *route == ArchiveRoute::kStitched) {
      if (stitched >= 0)
        return Unsupported(kBuilder, "more than one stitched archive for a source");
      stitched = static_cast<int>(at);
    } else if (route) {
      program.emplace_back(at, BranchKind::kProgram);
    } else if (type == hm::sink_schema::kRender) {
      if (preview >= 0)
        return Unsupported(kBuilder, "more than one render sink for a source");
      preview = static_cast<int>(at);
      program.emplace_back(at, BranchKind::kPreview);
    } else if (type == hm::sink_schema::kFake) {
      program.emplace_back(at, BranchKind::kDiscard);
    } else {
      return Unsupported(kBuilder, ("a sink of type " + std::to_string(type)).c_str());
    }
  }
  // A sink that discards is this bin's beside a render sink alone: the launch that has one plays a preview
  // with a discard beside it. Anywhere else it is refused by its type, as every type the bin does not make.
  const bool discards = std::any_of(
      program.begin(), program.end(), [](const auto& branch) { return branch.second == BranchKind::kDiscard; });
  if (discards && preview < 0)
    return Unsupported(kBuilder, ("a sink of type " + std::to_string(hm::sink_schema::kFake)).c_str());
  // From here an output takes Program's pictures wherever a sink does.
  if (program.empty() && stitched < 0)
    return Unsupported(kBuilder, "a source without a sink");
  // A closed bin opens no output and needs no opener: only the channel of its render sink.
  if ((!outputs.closed &&
       ((!program.empty() && (!outputs.open_program || !outputs.pending_events)) ||
        (stitched >= 0 && !outputs.open_stitched))) ||
      (preview >= 0 && !outputs.preview_branch))
    return absl::InvalidArgumentError(
        "The archive sinks were asked for without the outputs of the archives the configuration enables");

  GstElement* parent = GST_ELEMENT(g_object_new(hm_amd_archive_sinks_get_type(), "name", "sink_bin", nullptr));
  Sinks* sinks = Of(parent);
  GstElement* queue = Add(parent, gst_element_factory_make(NVDS_ELEM_QUEUE, "sink_bin_queue"));
  GstElement* tee = Add(parent, gst_element_factory_make(NVDS_ELEM_TEE, "sink_bin_tee"));
  bool made = queue && tee;
  if (made) {
    g_object_set(G_OBJECT(tee), "allow-not-linked", TRUE, nullptr);
    made = gst_element_link(queue, tee) && Ghost(parent, queue);
  }
  // A branch whose sink drops Program's pictures: every picture is still said, so that a pair is out when
  // it has been dropped here and every output has taken it.
  // `bin` makes the branch's bin where it is not a plain one: a closed bin's render sink is dropped inside
  // its channel's bin.
  std::vector<std::pair<guint, Made>> branches;
  const auto discard_at = [&](guint place, const std::function<GstElement*(const char* name)>& bin = {}) {
    GstElement* discard = gst_element_factory_make(NVDS_ELEM_SINK_FAKESINK, nullptr);
    if (discard)
      g_object_set(
          G_OBJECT(discard), "enable-last-sample", FALSE, "sync", FALSE, "async", FALSE, "qos", FALSE, nullptr);
    const Made branch = MakeBranch(parent, tee, place, discard, bin);
    if (!branch.bin)
      return false;
    branches.emplace_back(place, branch);
    const size_t at = sinks->Add(Branch{BranchKind::kDiscard, place, branch.bin, nullptr});
    GstPad* input = gst_element_get_static_pad(branch.sink, "sink");
    gst_pad_add_probe(input, GST_PAD_PROBE_TYPE_BUFFER, AtDiscard, new At{sinks, at}, FreeAt);
    gst_object_unref(input);
    return true;
  };
  // Each branch that takes Program's pictures, in the order of the configuration.
  for (size_t at = 0; made && at < program.size(); ++at) {
    const auto [place, kind] = program[at];
    if (kind == BranchKind::kDiscard) {
      made = discard_at(place);
      continue;
    }
    // A closed bin drops Program's pictures at every branch: an archive's as a sink that discards does, and
    // the render sink's inside the bin its channel is, with no output behind either.
    if (outputs.closed) {
      made = kind == BranchKind::kPreview
          ? discard_at(
                place,
                [&outputs, place = place](const char* name) { return outputs.preview_branch(place, name); })
          : discard_at(place);
      continue;
    }
    GstElement* handoff = program::NewProgramHandoffSink(outputs.pending_events);
    // An archive's `sync`, as NVIDIA's file sink takes it: whether the branch keeps the pipeline's clock.
    // The preview's branch never does: its output keeps the run's pace itself.
    // Beside a render sink no branch's sink waits for a picture at a change of state (ArchiveSinks.h): a
    // preview that keeps the source's pace holds the graph to that pace, and a pipeline that is asked for
    // PAUSED would wait at every other branch for a picture that stands behind the preview's.
    g_object_set(
        G_OBJECT(handoff),
        "sync",
        kind == BranchKind::kProgram && configs[place].sync != 0,
        "async",
        preview < 0,
        nullptr);
    const Made branch = kind == BranchKind::kPreview
        ? MakeBranch(
              parent,
              tee,
              place,
              handoff,
              [&outputs, place = place](const char* name) { return outputs.preview_branch(place, name); })
        : MakeBranch(parent, tee, place, handoff);
    made = branch.bin != nullptr;
    if (!made)
      break;
    branches.emplace_back(place, branch);
    sinks->Add(Branch{kind, place, branch.bin, branch.sink});
  }
  // Where nothing takes Program's pictures they are dropped at a sink of their own, in the first place no
  // sink of this source has.
  if (made && program.empty())
    made = discard_at(stitched == 0 ? 1 : 0);
  // The stitched archive's pad, without a target until the first panorama brings its element.
  if (made && stitched >= 0) {
    GstPad* pad = gst_ghost_pad_new_no_target(kStitchedPad, GST_PAD_SINK);
    gst_element_add_pad(parent, pad);
    if (outputs.closed) {
      // A closed bin has the pad, because the application links the panorama to it, and no branch behind
      // it: nothing of the panorama is counted, opened or ended.
      gst_pad_add_probe(
          pad,
          GstPadProbeType(GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM),
          AtClosedStitchedPad,
          nullptr,
          nullptr);
    } else {
      const size_t at = sinks->Add(Branch{BranchKind::kStitched, static_cast<guint>(stitched), nullptr, nullptr});
      gst_pad_add_probe(
          pad,
          GstPadProbeType(GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM),
          AtStitchedPad,
          new At{sinks, at},
          FreeAt);
    }
  }
  if (!made) {
    gst_object_unref(gst_object_ref_sink(parent));
    return absl::InternalError("Could not make the sinks' bin for the archives");
  }
  // Every Program picture asks at the entry whether the Program archives' outputs are open: without a
  // Program archive the first finds none to open.
  GstPad* entry = gst_element_get_static_pad(parent, "sink");
  gst_pad_add_probe(entry, GST_PAD_PROBE_TYPE_BUFFER, AtEntry, sinks, nullptr);
  gst_object_unref(entry);
  sinks->Set(std::move(outputs));

  bin->bin = parent;
  bin->queue = queue;
  bin->tee = tee;
  bin->num_bins = static_cast<gint>(branches.size()) + (stitched >= 0 ? 1 : 0);
  for (const auto& [place, branch] : branches) {
    bin->sub_bins[place].bin = branch.bin;
    bin->sub_bins[place].queue = branch.queue;
    bin->sub_bins[place].sink = branch.sink;
  }
  for (const auto& [place, kind] : program)
    if (kind == BranchKind::kProgram)
      configs[place].encoder_config.sync = configs[place].sync;
  if (stitched >= 0)
    configs[stitched].encoder_config.sync = configs[stitched].sync;
  return absl::OkStatus();
}

absl::StatusOr<bool> PauseArchiveSinks(GstElement* sinks, bool paused) {
  if (!sinks || !G_TYPE_CHECK_INSTANCE_TYPE(sinks, hm_amd_archive_sinks_get_type()))
    return false;
  if (paused)
    return Of(sinks)->Pause();
  const absl::Status resumed = Of(sinks)->Resume();
  if (!resumed.ok())
    return resumed;
  return true;
}

absl::Status BeginArchiveSinksSeek(GstElement* sinks, uint32_t sequence) {
  if (!sinks || !G_TYPE_CHECK_INSTANCE_TYPE(sinks, hm_amd_archive_sinks_get_type()))
    return absl::OkStatus();
  return Of(sinks)->BeginSeek(sequence);
}

void ArchiveSinksSeekFlushed(GstElement* sinks) {
  if (sinks && G_TYPE_CHECK_INSTANCE_TYPE(sinks, hm_amd_archive_sinks_get_type()))
    Of(sinks)->SeekFlushed();
}

bool ArchiveSinksEndSeen(GstElement* sinks) {
  if (!sinks || !G_TYPE_CHECK_INSTANCE_TYPE(sinks, hm_amd_archive_sinks_get_type()))
    return false;
  return Of(sinks)->EndSeenAtABranch();
}

bool ArchiveSinksTakeStitchedCanvas(const NvDsSinkBin* bin) {
  if (!bin || !bin->bin)
    return false;
  GstPad* pad = gst_element_get_static_pad(bin->bin, kStitchedPad);
  if (!pad)
    return false;
  gst_object_unref(pad);
  return true;
}

} // namespace hm::application::amd
