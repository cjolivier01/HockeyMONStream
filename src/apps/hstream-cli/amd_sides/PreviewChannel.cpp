// One channel of the preview of the one application on AMD (PreviewChannel.h).
// docs/gpu-backend-one-application-plan.md, units 28, 28b, 29 and 29b.
#include "src/apps/hstream-cli/amd_sides/PreviewChannel.h"

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstring>

#include "hstream/src/apps/apps-common/HStreamBatchDemux.h"
#include "hstream/src/libs/program/ProgramHandoffSink.h"
#include "src/apps/hstream-cli/amd_sides/LaterCaps.h"
#include "src/apps/hstream-cli/amd_sides/RunSeek.h"

namespace hm::application::amd {
namespace {
enum Property { kPlayers = 1, kPlay, kRink, kDrawing };

// The three layers a preview draws over its picture.
struct Layers {
  bool players = false, play = false, rink = false;
};

// What stands behind a channel that has failed: one whose output could not be opened, or whose branch
// failed behind an output that had opened. Nothing reads the channel's branch then: the channel takes its
// pictures and its stream's events off the stream at its entry and answers the stream's end itself
// (AtEntry, Channel::AtEnd), so that the branch holds nobody up and ends with its stream, whatever became
// of the element an output reads. An output's thread that cannot go on ends that element, as the AMD
// launcher's does within its opening and after it, and an ended one refuses every picture and every event
// behind it, the stream's end among them (program/ProgramHandoffSink.h). This shows nothing, and answers
// every question as an output that has failed.
class Failed final : public PreviewOutput {
 public:
  // `lead` stands before the reason in what is refused: the words an output of the launcher's refuses with
  // once it has failed, for a reason that does not say so itself.
  explicit Failed(absl::Status why, std::string lead = {}) : lead_(std::move(lead)), why_(std::move(why)) {}

  // Why, said more exactly: by the error of the element that failed, which can come a moment after a
  // picture's refusal or after another element's error (Channel::ChildFailed).
  void Because(absl::Status why) {
    std::lock_guard<std::mutex> lock(mutex_);
    why_ = std::move(why);
  }

  std::pair<int, int> Size() const override {
    return {0, 0};
  }
  absl::Status SetVisible(bool, GstClockTime) override {
    return Refusal();
  }
  absl::StatusOr<bool> Ready() override {
    return false;
  }
  absl::Status Failure() override {
    std::lock_guard<std::mutex> lock(mutex_);
    return why_;
  }
  // It draws nothing, so it has nothing of the layers to refuse: the channel keeps what it was asked for,
  // and whoever set the layers reads them back. The application sets a selection on every channel's sink or
  // on none (PipelineApp.cpp, apply_preview_overlay_state): a refusal here would take the selection from
  // Program's preview as well.
  absl::Status SetLayers(bool, bool, const PreviewRinkMask*, const std::string&) override {
    return absl::OkStatus();
  }
  absl::StatusOr<hm::program::PreviewFrameCapture> Capture(size_t, std::optional<hm::preview::CaptureMetadata>*)
      override {
    return Refusal();
  }
  absl::Status SetMuted(bool) override {
    return Refusal();
  }
  absl::Status SetWindow(uintptr_t) override {
    return Refusal();
  }
  // It has no clock of its own: there is nothing to pause.
  absl::StatusOr<bool> SetPaused(bool) override {
    return false;
  }
  GstClockTime PausedPicture() override {
    return GST_CLOCK_TIME_NONE;
  }
  absl::StatusOr<PreviewDraws> Drawn() override {
    return PreviewDraws{};
  }
  // It has no work to retire and no timeline: the channel takes the new place's pictures off the stream
  // as it took the old one's.
  absl::Status BeginSeek(uint32_t) override {
    return absl::OkStatus();
  }
  absl::Status SetFirstPair(GstClockTime) override {
    return absl::OkStatus();
  }
  // It makes nothing that has to be whole, and holds nothing that has to be given up.
  absl::Status Finish() override {
    return absl::OkStatus();
  }
  void Cancel() override {}

 private:
  absl::Status Refusal() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return absl::FailedPreconditionError(lead_ + std::string(why_.message()));
  }

  const std::string lead_;
  mutable std::mutex mutex_;
  absl::Status why_;
};

// What a channel keeps besides its element's children.
class Channel {
 public:
  // The state goes with its element, which GStreamer lets go of in its NULL state alone: an element that
  // started has gone down by then (GiveUp, Retire), and one that never started has no output.
  explicit Channel(GstElement* element) : element_(element) {}

  // While the element is made, before anything flows.
  void Set(PreviewChannelParts parts) {
    parts_ = std::move(parts);
    name_ = PreviewChannelText(parts_.channel);
  }
  void SetHandoff(GstElement* handoff) {
    handoff_ = handoff;
  }
  const PreviewChannelParts& parts() const {
    return parts_;
  }
  // Whether the channel's output is the render sink's, which the instance's sinks own and lend: Program's,
  // or on a launch that only stitches the stitched monitor's (unit 29b).
  bool program() const {
    return parts_.channel.picture == PreviewPicture::kProgram || parts_.channel.picture == PreviewPicture::kMonitor;
  }

  // The properties, as the application sets and reads them.
  void SetLayer(Property layer, bool on) {
    std::lock_guard<std::mutex> lock(mutex_);
    (layer == kPlayers ? wanted_.players : layer == kPlay ? wanted_.play : wanted_.rink) = on;
  }
  bool Layer(Property layer) {
    std::lock_guard<std::mutex> lock(mutex_);
    return layer == kPlayers ? wanted_.players : layer == kPlay ? wanted_.play : wanted_.rink;
  }
  void SetDrawing(guint layers) {
    std::lock_guard<std::mutex> lock(mutex_);
    drawing_ = layers;
  }
  guint Drawing() {
    std::lock_guard<std::mutex> lock(mutex_);
    return drawing_;
  }

  // Whether the Rink layer is asked for.
  bool WantsRink() {
    std::lock_guard<std::mutex> lock(mutex_);
    return wanted_.rink;
  }

  // The layers were set: the output draws them from its next picture on. One it refuses them is put back
  // to what the output draws, so that whoever set them reads that they did not take.
  void ApplyLayers() {
    std::lock_guard<std::mutex> calls(calls_);
    Layers layers, before;
    PreviewOutput* output;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      layers = wanted_;
      before = applied_;
      output = output_;
    }
    // A camera's picture has no layers: its flags are kept and read back, and that is all.
    if (parts_.channel.picture == PreviewPicture::kCamera)
      return;
    // The mask is read where the layer is asked for, on the thread that asks: an output that opens later
    // finds it read.
    const PreviewRinkMask mask = layers.rink && parts_.rink_mask ? parts_.rink_mask() : PreviewRinkMask{};
    if (!output)
      return;
    const absl::Status drawn = Draw(output, layers, mask);
    std::lock_guard<std::mutex> lock(mutex_);
    if (drawn.ok())
      applied_ = layers;
    else
      wanted_ = before;
  }

  // The route's callables.
  bool Show(bool visible) {
    std::lock_guard<std::mutex> calls(calls_);
    PreviewOutput* output;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      shown_ = visible;
      if (!visible)
        owed_ = answers_ = false;
      if (failed_)
        return false;
      output = output_;
    }
    // Nothing is open yet: the output that opens is told.
    return !output || output->SetVisible(visible, NextPicture()).ok();
  }
  void Drain(bool open) {
    // Whether the output took it: asked of a channel that is shown (Active).
    const bool done = Show(open);
    std::lock_guard<std::mutex> lock(mutex_);
    shown_took_ = done;
  }
  bool Active() {
    std::lock_guard<std::mutex> calls(calls_);
    PreviewOutput* output;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (failed_ || !shown_ || !shown_took_)
        return false;
      output = output_;
    }
    return !output || output->Failure().ok();
  }
  void Arm(uint64_t request) {
    std::function<void()> tell;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      request_ = request;
      owed_ = true;
      answers_ = true;
      tell = armed_;
    }
    if (tell)
      tell();
  }
  bool Rearm(uint64_t request) {
    if (!Show(true))
      return false;
    Arm(request);
    return true;
  }
  bool Quiesce(uint64_t request) {
    Say("HSTREAM_PREVIEW channel=" + name_ + " status=deactivated generation=" + std::to_string(request) +
        " message=GPU preview hidden and idle\n");
    return true;
  }

  void ShowFromTheStart(uint64_t request) {
    std::lock_guard<std::mutex> calls(calls_);
    PreviewOutput* output;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      shown_ = true;
      request_ = request;
      output = output_;
    }
    if (output && !output->SetVisible(true, NextPicture()).ok()) {
      std::lock_guard<std::mutex> lock(mutex_);
      shown_took_ = false;
    }
  }

  // One look (LookAtPreviewChannel).
  bool Look() {
    std::lock_guard<std::mutex> calls(calls_);
    return LookWithTheCalls();
  }

  absl::StatusOr<PreviewChannelCapture> Capture(size_t maximum_bytes, GstClockTime wait) {
    // Behind a seek the window has nothing of the new place until its output has taken a picture there. A
    // capture that comes first waits for that picture, for as long as its caller gives it, in place of
    // answering that the window presents none; the output's own capture then waits for the picture to be
    // drawn. The wait holds nothing: the picture it waits for comes to the output through calls that take
    // the channel's lock (its first pair's time among them), and the output's thread says the picture
    // without one. So it is a look every few milliseconds: a capture is asked for by a command, one at a
    // time.
    //
    // The wait runs on the thread that takes the command, the application's main context, which is also
    // the thread that lets the seek's held source go (the sources' side, seek_uri_playlist_initial_positions).
    // It cannot hold that letting go back. The application's event timer (PipelineApplication::
    // event_thread_func) calls advance_runtime_seek before it reads a command in the same turn: that
    // publishes the replacement and reaches position_initial_sources_if_ready, which lets the source go;
    // and the timer reads no command while the replacement is not published. So a capture's command is
    // read behind the letting go, and the picture it waits for is on its way. Played on a Radeon by the
    // capture's test (AmdPreviewCaptureTest.py, `capture_behind_seek_ns`): a capture sent with a seek is
    // made, of the new place, within a second of its timeline's start.
    //
    // A channel that has failed takes no picture, of the new place or of any: its capture has none to wait
    // for, and says at once that the preview has failed, whether the capture came behind the failure or
    // was waiting when the branch failed.
    if (Output()) {
      const gint64 until = g_get_monotonic_time() + static_cast<gint64>(wait / GST_USECOND);
      while (awaited_.load() && !Unread() && g_get_monotonic_time() < until)
        g_usleep(2 * G_TIME_SPAN_MILLISECOND);
    }
    std::lock_guard<std::mutex> calls(calls_);
    PreviewOutput* output;
    uint64_t request;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      output = output_;
      request = request_;
    }
    if (!output)
      return absl::NotFoundError("GPU preview has not presented a frame");
    std::optional<hm::preview::CaptureMetadata> metadata;
    auto captured = output->Capture(maximum_bytes, &metadata);
    if (!captured.ok())
      return captured.status();
    PreviewChannelCapture picture;
    picture.rgba = std::move(captured->rgba);
    picture.width = captured->width;
    picture.height = captured->height;
    // A window goes on showing the picture it held until a newer one comes: that older picture has no
    // identity under the request the channel is shown under now.
    if (captured->current && GST_CLOCK_TIME_IS_VALID(captured->time)) {
      picture.identified = true;
      picture.request = request;
      picture.time = captured->time;
      picture.metadata = std::move(metadata);
    }
    return picture;
  }

  GstClockTime Hold(std::optional<uint64_t> request) {
    std::lock_guard<std::mutex> calls(calls_);
    PreviewOutput* output;
    {
      // No request is no channel's request: nothing is asked for it.
      std::lock_guard<std::mutex> lock(mutex_);
      if (!shown_ || request != std::optional<uint64_t>(request_))
        return GST_CLOCK_TIME_NONE;
      output = output_;
    }
    return output ? output->PausedPicture() : GST_CLOCK_TIME_NONE;
  }

  absl::Status Mute(bool muted) {
    std::lock_guard<std::mutex> calls(calls_);
    PreviewOutput* output;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      muted_ = muted;
      output = output_;
    }
    return output ? output->SetMuted(muted) : absl::OkStatus();
  }

  absl::StatusOr<bool> SetWindow(uintptr_t window) {
    std::lock_guard<std::mutex> calls(calls_);
    PreviewOutput* output;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      output = output_;
    }
    if (!output)
      return false;
    const absl::Status given = output->SetWindow(window);
    if (!given.ok())
      return given;
    return true;
  }

  absl::StatusOr<bool> Pause(bool paused) {
    // The output of Program's channel is its lender's to pause.
    if (program())
      return false;
    if (!paused) {
      {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopped_)
          return false;
        process_paused_ = false;
      }
      changed_.notify_all();
      const absl::StatusOr<bool> resumed = HoldOutput(PausedFor::kProcess, false);
      if (!resumed.ok())
        return resumed.status();
      return true;
    }
    {
      // No output opens from here until the resume. An opening that is under way is waited for: it has
      // deadlines of its own. An element that has gone down, or goes down meanwhile, has nothing to pause.
      std::unique_lock<std::mutex> lock(mutex_);
      process_paused_ = true;
      changed_.wait(lock, [this] { return stopped_ || opening_ == 0; });
      if (stopped_)
        return false;
    }
    // An output that cannot be paused has failed the run: its status is the caller's to say. What is
    // paused here is the opening of an output as well, so a resume is owed whatever the output had to pause.
    const absl::StatusOr<bool> held = HoldOutput(PausedFor::kProcess, true);
    if (!held.ok())
      return held.status();
    // An output that had nothing to pause where its sink has handed it the stream's end has read that end:
    // it draws what it holds on its own thread, each picture against a deadline of its own, which a stopped
    // process would run out. It is waited for, as the sinks' bin waits for an output that is being finished
    // when a pause comes (ArchiveSinks.cpp, Pause): nothing of it is left then that a stop could meet.
    if (!*held)
      FinishBehindTheEnd();
    return true;
  }

  // The process's pause of an output that is lent to the channel, asked by its lender.
  absl::StatusOr<bool> PauseLent(bool paused) {
    return HoldOutput(PausedFor::kProcess, paused);
  }

  // The element's pipeline waits in PAUSED after it played, or plays again: the output behind the channel
  // follows it (PreviewChannel.h). An output that could not be paused or resumed is said as the element's
  // error, in the words its lender has for a pause of the process.
  void FollowPipeline(bool paused) {
    const absl::StatusOr<bool> held = HoldOutput(PausedFor::kPipeline, paused);
    if (held.ok())
      return;
    // Program's preview in the sinks' words for it; any other channel, the stitched monitor's among them
    // (unit 29b), by its own name.
    const std::string broken = (parts_.channel.picture == PreviewPicture::kProgram ? std::string("Program's preview")
                                                                                   : "The preview of " + name_) +
        (paused ? " could not be paused: " : " could not be resumed: ") + std::string(held.status().message());
    GST_ELEMENT_ERROR(element_, RESOURCE, FAILED, ("%s", broken.c_str()), (nullptr));
  }

  // A seek begins (RunSeek.h): the output behind the channel, its own or one that is lent to it, begins
  // it. The output's timeline begins again, and so does the channel's count of it, which the next
  // selection counts from; a capture waits for the first picture of the new place; and a channel that was
  // armed owes its answer again, for the window has to draw a picture of that place. A channel without an
  // output has nothing to retire: its output opens at the new place's first picture as at any first.
  // The output's own status where it could not begin: nothing of the channel's changes then.
  absl::Status BeginSeek(uint32_t sequence) {
    {
      // A channel that opens its own output opens none from here until the seek's flush is over at its
      // entry (AtPicture): a picture that comes until then is the old place's, and the flush takes it
      // back. An output it opened would take that picture as the first of its timeline, having begun no
      // seek, and the new place's pictures, which are timed from nought again, would predate it. An
      // opening that is under way is waited for, as the instance's sinks wait for theirs
      // (ArchiveSinks.cpp, BeginSeek, which also says what such a wait lasts and why nobody stands behind
      // it), and the output that opened begins the seek below. An end the channel's sink says from here
      // until the flush is over is not counted (EndSaidBy), whether the channel has an output or none.
      std::unique_lock<std::mutex> lock(mutex_);
      if (handoff_) {
        seek_flushing_ = true;
        changed_.wait(lock, [this] { return stopped_ || opening_ == 0; });
      }
    }
    std::lock_guard<std::mutex> calls(calls_);
    PreviewOutput* output = Output();
    if (!output)
      return absl::OkStatus();
    const absl::Status began = output->BeginSeek(sequence);
    if (!began.ok()) {
      // No seek begins without this output, so no flush of a seek is awaited at the entry.
      std::lock_guard<std::mutex> lock(mutex_);
      seek_flushing_ = false;
      return began;
    }
    // The output has retired its work: it says no picture of the old place any more.
    first_.store(GST_CLOCK_TIME_NONE);
    last_.store(GST_CLOCK_TIME_NONE);
    awaited_.store(true);
    std::function<void()> tell;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      // Nor does it finish by an end of the old place. One its sink has said is void from here: the output
      // reads no end before the seek's flush is over, and the flush takes back what the sink holds. One its
      // sink says until then is not counted (EndSaidBy). Program's channel has no sink: the end of the
      // output that is lent to it is its lender's to see.
      if (handoff_)
        handed_ = false;
      if (shown_ && answers_ && !failed_) {
        owed_ = true;
        tell = armed_;
      }
    }
    if (tell)
      tell();
    return began;
  }

  // The first picture of the place a seek came to is about to reach the output: the first pair's time
  // there, which the sound an output plays starts from.
  absl::Status SetFirstPair(GstClockTime first_pair) {
    std::lock_guard<std::mutex> calls(calls_);
    PreviewOutput* output = Output();
    return output ? output->SetFirstPair(first_pair) : absl::OkStatus();
  }

  std::optional<PreviewDraws> Drawn() {
    std::lock_guard<std::mutex> lock(mutex_);
    return drawn_;
  }
  std::optional<std::pair<int, int>> Size() {
    std::lock_guard<std::mutex> lock(mutex_);
    return size_;
  }
  void TellWhenArmed(std::function<void()> armed) {
    std::lock_guard<std::mutex> lock(mutex_);
    armed_ = std::move(armed);
  }
  bool Owed() {
    std::lock_guard<std::mutex> lock(mutex_);
    return owed_;
  }

  // An output of another's stands behind the channel.
  PreviewPictureTaken Pictures() {
    return Taken();
  }
  void Lend(PreviewOutput* output) {
    std::lock_guard<std::mutex> calls(calls_);
    {
      std::lock_guard<std::mutex> lock(mutex_);
      output_ = output;
    }
    GiveKept(output);
  }
  void TakeBack(PreviewOutput* output, bool ended) {
    std::lock_guard<std::mutex> calls(calls_);
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (output_ != output)
        return;
    }
    KeepTheEnd(output, ended);
    std::lock_guard<std::mutex> lock(mutex_);
    output_ = nullptr;
    // What paused the output still holds; the output that was paused has gone.
    output_paused_ = false;
  }

  // The entry's caps at the size the channel's parts name now, where the entry keeps another
  // (PreviewChannelParts::picture_size, unit 30m). Every caps event that comes to the entry is given that
  // size there (AtEntry), but whether one comes once the size has changed is not the channel's to count on
  // (PreviewChannel.h says when one does). So the picture that opens the output asks once more: where the
  // size the entry keeps is not the one its parts name, the entry is sent its own caps at that size. The
  // pad keeps them, the branch gets them in the stream's order, ahead of the picture, and the opener reads
  // them. It runs on the thread that brings the picture, which holds the pad's stream lock; the event takes
  // that lock again. An entry that does not take the event keeps the caps it has, and the output then
  // answers for a picture of another size as it did. Nothing is asked of a picture behind the one that opens.
  void SizeTheEntry(GstPad* pad) {
    if (!parts_.picture_size)
      return;
    int width = 0, height = 0;
    if (!parts_.picture_size(&width, &height))
      return;
    GstEvent* kept = gst_pad_get_sticky_event(pad, GST_EVENT_CAPS, 0);
    if (!kept)
      return;
    GstEvent* sized = CapsEventAtSize(kept, width, height);
    gst_event_unref(kept);
    if (sized)
      (void)gst_pad_send_event(pad, sized);
  }

  // A picture is at the entry of Stitched's or a camera's channel: the first opens the output before it
  // goes on. Every picture asks; all but the first find it open.
  void AtPicture(GstPad* pad) {
    if (opened_.load(std::memory_order_acquire))
      return;
    {
      // A paused process opens none: the picture waits here, with no clock, until the resume or until the
      // element goes down.
      std::unique_lock<std::mutex> lock(mutex_);
      changed_.wait(lock, [this] { return !process_paused_ || stopped_; });
      // Nor does a channel whose branch failed before its first picture came (ChildFailed).
      if (stopped_ || failed_)
        return;
      // Nor between a seek's beginning and the end of its flush (BeginSeek): the picture that asks is the
      // old place's, and the flush takes it back. It goes on to the sink, where no output reads, and
      // waits there for the flush's start.
      if (seek_flushing_)
        return;
      ++opening_;
    }
    // The size of the channel's pictures, asked once more before the opener reads the entry's caps (unit
    // 30m). No lock of the channel's is held.
    SizeTheEntry(pad);
    absl::StatusOr<std::unique_ptr<PreviewOutput>> opened =
        absl::FailedPreconditionError("the picture came without its caps");
    if (GstCaps* caps = gst_pad_get_current_caps(pad)) {
      opened = parts_.open(caps, handoff_, Taken());
      gst_caps_unref(caps);
      if (opened.ok() && !*opened)
        opened = absl::InternalError("its opener made none");
    }
    std::string failure;
    std::unique_ptr<PreviewOutput> output;
    if (opened.ok()) {
      output = std::move(*opened);
    } else {
      failure = "The preview of " + name_ + " could not be opened: " + std::string(opened.status().message());
      // Nobody reads the branch from here on. Its pictures, this one first, and its stream's events are
      // taken off the stream at the entry (AtEntry), and the channel answers the stream's end itself
      // (AtEnd): nothing more is asked of the sink an output would have read. An opener that
      // failed on a thread of its own has ended that sink, and an ended one answers every picture with
      // its end, which the queue hands up, and a tee that is answered so by one branch stops them all; it
      // takes no event either, so the stream's end would never be said, and a pipeline waits for the end
      // of every sink it has.
      unread_.store(true, std::memory_order_release);
      output = std::make_unique<Failed>(absl::Status(opened.status().code(), failure), "The preview has failed: ");
    }
    // The output that opened, where one did.
    PreviewOutput* const made = failure.empty() ? output.get() : nullptr;
    bool stopped, broken = false;
    std::function<void()> tell;
    {
      std::lock_guard<std::mutex> calls(calls_);
      {
        std::lock_guard<std::mutex> lock(mutex_);
        owned_ = std::move(output);
        output_ = owned_.get();
        failed_ = !failure.empty();
        // An error of the branch that came while the output opened was left to the opening (ChildFailed):
        // an output that opened all the same has failed with it.
        if (made && !during_opening_.ok()) {
          BreakWith(std::move(during_opening_));
          tell = armed_;
          broken = true;
        } else {
          unexplained_ = false;
        }
        during_opening_ = absl::OkStatus();
        stopped = stopped_;
      }
      if (made && !broken && !stopped)
        GiveKept(made);
    }
    // The element went down meanwhile: what was opened is given up at once.
    if (stopped && made)
      made->Cancel();
    opened_.store(true, std::memory_order_release);
    {
      std::lock_guard<std::mutex> lock(mutex_);
      --opening_;
    }
    changed_.notify_all();
    if (!failure.empty())
      GST_ELEMENT_ERROR(element_, RESOURCE, OPEN_WRITE, ("%s", failure.c_str()), (nullptr));
    if (broken) {
      SayOwnEnd();
      if (tell)
        tell();
    }
  }

  // An error of one of the element's children: the channel's branch has failed. An output of the AMD
  // launcher's says so through the sink it reads, which it ends where its own thread cannot go on (caps it
  // cannot take, a frame without its metadata), and that sink says so by itself where it is given more
  // events than it keeps for a reader (program/ProgramHandoffSink.h); an ended sink refuses what comes.
  // The run plays on without the channel, as it does without one whose output could not be opened.
  //
  // On whichever thread said the error, the output's own among them, which a call into the output can be
  // waiting for: nothing is asked of the output here, and the lock of the calls is not taken.
  //
  // Program's channel has no branch of its own: what stands in it is its lender's, and an error there is
  // the run's, as before.
  void ChildFailed(GstMessage* message) {
    if (!handoff_)
      return;
    GError* error = nullptr;
    gchar* detail = nullptr;
    gst_message_parse_error(message, &error, &detail);
    std::string why = error ? error->message : "its branch failed";
    // What the element added to its error stands behind the place the error was raised at, on the lines
    // that follow it.
    const char* added = detail ? std::strstr(detail, ":\n") : nullptr;
    if (added && added[2] != '\0')
      why += std::string(": ") + (added + 2);
    g_clear_error(&error);
    g_free(detail);
    absl::Status failure = absl::InternalError("The preview of " + name_ + " has failed: " + why);
    // The error of the sink the output reads holds the output's own words. A picture's refusal, and the
    // error of another child (the queue's, where a picture is refused behind the stream's end), can come
    // before it: the reason stays open to the sink's error until that has come.
    const bool sinks = GST_MESSAGE_SRC(message) == GST_OBJECT_CAST(handoff_);
    std::function<void()> tell;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (stopped_)
        return;
      if (failed_) {
        if (unexplained_ && broken_) {
          broken_->Because(std::move(failure));
          unexplained_ = !sinks;
        }
        return;
      }
      // An opening is under way and answers for itself. Where it opens an output all the same, that output
      // has failed with this (AtPicture).
      if (opening_ > 0 && !owned_) {
        if (during_opening_.ok() || unexplained_) {
          during_opening_ = std::move(failure);
          unexplained_ = !sinks;
        }
        return;
      }
      BreakWith(std::move(failure));
      unexplained_ = !sinks;
      tell = armed_;
    }
    SayOwnEnd();
    if (tell)
      tell();
  }

  // The branch behind the entry refused a picture by itself (EntryChain): the channel has failed, and
  // whoever pushed the picture is answered that it was taken. The error of the element that refused says
  // why, where one comes (ChildFailed). False where the element is going down: what its children answer
  // then is the pipeline's own stop.
  bool Refused(GstFlowReturn flow) {
    std::function<void()> tell;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (stopped_)
        return false;
      if (failed_)
        return true;
      const std::string refusal = gst_flow_get_name(flow);
      BreakWith(
          absl::InternalError("The preview of " + name_ + " has failed: its branch refused a picture: " + refusal));
      unexplained_ = true;
      tell = armed_;
    }
    SayOwnEnd();
    if (tell)
      tell();
    return true;
  }

  // A message of one of the element's children: the sink the output reads from says that it has handled the
  // stream's end. A sink says so once it has played up to the end, and then hands it to its reader
  // (program/ProgramHandoffSink.h): from here the end is the output's.
  //
  // Not between a seek's beginning and the end of its flush: an end the sink says there is the old place's,
  // which a seek can meet, because the application takes a seek for as long as its pipeline plays and the
  // source ends its stream by itself. The output has begun the seek and reads no end before the flush is
  // over. And the sink says the end before it hands it on: a flush that reaches the sink between the two
  // leaves the end said and not handed on, and an output asked to finish by it, where the pipeline goes
  // down before the flush is over, would be waited for without an end.
  void EndSaidBy(GstObject* source) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (handoff_ && source == GST_OBJECT_CAST(handoff_) && !seek_flushing_)
      handed_ = true;
  }

  // The stream's end is at the entry. Where an output reads the branch the end goes on to the sink, and
  // the channel keeps its number: a branch that fails with the end inside it says that end no more, and
  // the channel then answers it (BreakWith). Where nobody reads, the end goes no further (AtEntry) and is
  // answered here, in the place of the sink an output would have read, which may be one that was ended:
  // said to the element's own bin under that sink's name, so that the element does with it what it does
  // with any end its sink says (EndSaidBy, and GStreamer's bin behind it). The end is kept, and said again
  // each time the element plays again after a wait (SayOwnEnd); a flush at the entry takes it back
  // (Flushed). True where the channel answered the end.
  bool AtEnd(GstEvent* event) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (!Unread()) {
        end_passed_ = gst_event_get_seqnum(event);
        return false;
      }
      own_end_ = gst_event_get_seqnum(event);
    }
    SayOwnEnd();
    return true;
  }

  // Says the end the channel answered itself, where it keeps one: when the end comes, and again when the
  // element plays again, as a sink at its end says it again when its pipeline plays. GStreamer's bin lets
  // go of every end it kept on its way to PAUSED and needs each again before it says its own (unit 26c).
  // Nothing of the channel's is locked while the message is posted.
  void SayOwnEnd() {
    std::optional<guint32> number;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      number = own_end_;
    }
    if (!number || !handoff_)
      return;
    GstMessage* end = gst_message_new_eos(GST_OBJECT_CAST(handoff_));
    gst_message_set_seqnum(end, *number);
    gst_element_post_message(handoff_, end);
  }

  // Whether the sink has handed the output the stream's end, and no flush has taken it back.
  bool EndHanded() {
    std::lock_guard<std::mutex> lock(mutex_);
    return handed_;
  }

  // A flush is at the entry: it takes back what the stream held, an end that was handed on included. Where
  // it is over (`over`: the flush's stop), a seek's flush is: an end the sink says from here is the new
  // place's.
  void Flushed(bool over) {
    flushing_.store(!over, std::memory_order_release);
    std::lock_guard<std::mutex> lock(mutex_);
    handed_ = false;
    own_end_.reset();
    end_passed_.reset();
    if (over)
      seek_flushing_ = false;
  }

  // Whether a flush of the stream's is under way at the entry: its start has passed the entry and its stop
  // has not.
  bool Flushing() const {
    return flushing_.load(std::memory_order_acquire);
  }

  // Going down. No output opens any more, and a picture that waited for the resume of a paused process
  // waits no longer. The channel's own output is let finish where its sink has handed it the stream's end:
  // it then has only what it holds to show, each picture against the output's own deadline. Any other is
  // given up. An end that is still on its way through the channel when the pipeline goes down is such a
  // one: the pipeline's first step down takes the sink out of PLAYING, a sink that does not play keeps an
  // end until it plays again, and an output asked to finish by that end would be waited for without one.
  void GiveUp() {
    bool ended, finish;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      if (stopped_)
        return;
      stopped_ = true;
      changed_.notify_all();
      changed_.wait(lock, [this] { return opening_ == 0; });
      // A paused output reads nothing, its stream's end included: it cannot finish.
      ended = handed_ && !output_paused_;
      // Nor can one whose branch failed behind it: the end it would wait for was the channel's to answer,
      // and never came to it.
      finish = ended && !broken_;
    }
    std::lock_guard<std::mutex> calls(calls_);
    PreviewOutput* output = owned_.get();
    if (!output)
      return;
    // One that a pause of the process waited for has finished already (FinishBehindTheEnd).
    if (finish && !finished_)
      (void)output->Finish();
    KeepTheEnd(output, ended);
    if (!finish)
      output->Cancel();
  }

  // Gone down: the children have stopped, and the channel's own output goes.
  void Retire() {
    std::unique_ptr<PreviewOutput> output;
    std::unique_ptr<Failed> answer;
    {
      std::lock_guard<std::mutex> calls(calls_);
      std::lock_guard<std::mutex> lock(mutex_);
      if (owned_ || broken_)
        output_ = nullptr;
      output = std::move(owned_);
      answer = std::move(broken_);
    }
  }

  bool Stopped() {
    std::lock_guard<std::mutex> lock(mutex_);
    return stopped_;
  }

  // Whether the channel's stream goes no further than its entry: its output could not be opened, or its
  // branch failed behind an output that had opened, and nobody reads the branch in an output's place.
  bool Unread() const {
    return unread_.load(std::memory_order_acquire);
  }

 private:
  // What pauses an output: the process's pause, and the pipeline's wait in PAUSED.
  enum class PausedFor : unsigned { kProcess = 1, kPipeline = 2 };

  // The one place the output behind the channel is paused and resumed (PreviewChannel.h). The output is
  // asked to pause at the first thing that holds it, and to go on when the last has gone. An output that
  // opens while something holds is not asked: it has no picture to pause behind. True: the output is
  // paused, or takes pictures again. False: it had nothing to pause, or nothing was asked of it. The
  // output's own status where it refused.
  absl::StatusOr<bool> HoldOutput(PausedFor why, bool paused) {
    std::lock_guard<std::mutex> calls(calls_);
    PreviewOutput* output;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (paused)
        held_for_ |= static_cast<unsigned>(why);
      else
        held_for_ &= ~static_cast<unsigned>(why);
      output = output_;
      if (paused) {
        // Held already, for the other reason: it is paused.
        if (!output || output_paused_)
          return output_paused_;
      } else {
        if (!output || !output_paused_ || held_for_ != 0)
          return false;
        output_paused_ = false;
      }
    }
    const absl::StatusOr<bool> held = output->SetPaused(paused);
    if (!held.ok())
      return held.status();
    if (!paused)
      return true;
    std::lock_guard<std::mutex> lock(mutex_);
    output_paused_ = *held;
    return *held;
  }

  PreviewOutput* Output() {
    std::lock_guard<std::mutex> lock(mutex_);
    return output_;
  }

  // The channel's own output has been handed the stream's end and is not paused: it is let finish, which
  // lasts as long as it takes to draw what it holds, each picture against the output's own deadline. An
  // element that goes down meanwhile finishes or gives up its output itself (GiveUp).
  void FinishBehindTheEnd() {
    std::lock_guard<std::mutex> calls(calls_);
    PreviewOutput* output;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      output = handed_ && !output_paused_ && !stopped_ && !finished_ && !broken_ ? owned_.get() : nullptr;
    }
    if (!output)
      return;
    (void)output->Finish();
    std::lock_guard<std::mutex> lock(mutex_);
    finished_ = true;
  }

  // The channel's branch has failed behind its entry. With `mutex_` held. From here an answer of the
  // channel's own stands in the output's place. An output that had opened stays the channel's until the
  // element has gone down, where it is given up and not asked to finish: it reads no end. The channel's
  // stream goes no further than its entry, no output opens any more, and an end that passed the entry
  // while an output read is the channel's to answer: the caller says it once the lock is let go (SayOwnEnd).
  void BreakWith(absl::Status why) {
    failed_ = true;
    broken_ = std::make_unique<Failed>(std::move(why));
    output_ = broken_.get();
    opened_.store(true, std::memory_order_release);
    unread_.store(true, std::memory_order_release);
    if (end_passed_)
      own_end_ = std::exchange(end_passed_, std::nullopt);
  }

  void Say(const std::string& record) const {
    if (parts_.say) {
      parts_.say(record);
      return;
    }
    g_print("%s", record.c_str());
    std::fflush(stdout);
  }

  // What the output says for each picture it takes: the channel keeps the first one's time and the last
  // one's. On the output's own thread, which a call into the output can be waiting for: no lock.
  PreviewPictureTaken Taken() {
    return [this](uint64_t sequence, GstClockTime timestamp) {
      if (sequence == 0 || !GST_CLOCK_TIME_IS_VALID(first_.load()))
        first_.store(timestamp);
      last_.store(timestamp);
      // The first picture behind a seek: a capture waits for it no longer.
      if (awaited_.load(std::memory_order_relaxed))
        awaited_.store(false);
    };
  }

  // Where a selection counts from, on the output's timeline, which begins with the first picture it took:
  // the channel's own next picture.
  GstClockTime NextPicture() const {
    const GstClockTime first = first_.load(), last = last_.load();
    if (!GST_CLOCK_TIME_IS_VALID(first) || !GST_CLOCK_TIME_IS_VALID(last) || last < first)
      return 0;
    return last - first + 1;
  }

  absl::Status Draw(PreviewOutput* output, const Layers& layers, const PreviewRinkMask& mask) const {
    const PreviewRinkMask* rink = layers.rink && mask.image ? &mask : nullptr;
    const std::string record =
        rink ? "HSTREAM_PREVIEW_OVERLAY channel=" + name_ + " rink-mask=" + mask.file : std::string();
    return output->SetLayers(layers.players, layers.play, rink, record);
  }

  // An output has opened: it is given what the channel was asked for meanwhile. With the calls held.
  void GiveKept(PreviewOutput* output) {
    bool shown;
    Layers layers;
    std::optional<bool> muted;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      shown = shown_;
      layers = wanted_;
      muted = muted_;
      size_ = output->Size();
    }
    if (!output->SetVisible(shown, NextPicture()).ok() && shown) {
      std::lock_guard<std::mutex> lock(mutex_);
      shown_took_ = false;
    }
    if (parts_.channel.picture != PreviewPicture::kCamera && (layers.players || layers.play || layers.rink)) {
      const PreviewRinkMask mask = layers.rink && parts_.rink_mask ? parts_.rink_mask() : PreviewRinkMask{};
      if (Draw(output, layers, mask).ok()) {
        std::lock_guard<std::mutex> lock(mutex_);
        applied_ = layers;
      }
    }
    if (muted)
      (void)output->SetMuted(*muted);
  }

  // The output is going: what its window had drawn stays with the channel, and where its stream ended in
  // order a selection that waited for one of its last pictures is answered. With the calls held.
  void KeepTheEnd(PreviewOutput* output, bool ended) {
    const absl::StatusOr<PreviewDraws> drawn = output->Drawn();
    if (drawn.ok()) {
      std::lock_guard<std::mutex> lock(mutex_);
      drawn_ = *drawn;
    }
    if (ended)
      (void)LookWithTheCalls();
  }

  bool LookWithTheCalls() {
    PreviewOutput* output;
    bool shown, owed, said;
    uint64_t request;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      output = output_;
      shown = shown_;
      owed = owed_;
      said = failure_said_;
      request = request_;
    }
    if (!output)
      return owed;
    // Stitched's or a camera's output that has failed while its channel is the one shown: said once, under
    // the request the channel is shown under, and nothing more is owed for it.
    if (!program() && shown && !said) {
      const absl::Status failure = output->Failure();
      if (!failure.ok()) {
        {
          std::lock_guard<std::mutex> lock(mutex_);
          failure_said_ = true;
          owed_ = false;
        }
        Say("HSTREAM_PREVIEW channel=" + name_ + " status=failed generation=" + std::to_string(request) +
            " message=" + OneLine(std::string(failure.message())) + "\n");
        return false;
      }
    }
    if (!owed)
      return false;
    const absl::StatusOr<bool> ready = output->Ready();
    if (!ready.ok() || !*ready)
      return true;
    const std::pair<int, int> size = output->Size();
    {
      std::lock_guard<std::mutex> lock(mutex_);
      // A newer request took the channel while the output was asked: its own answer is still owed.
      if (!owed_ || request_ != request)
        return owed_;
      owed_ = false;
    }
    Say("HSTREAM_PREVIEW channel=" + name_ + " status=ready generation=" + std::to_string(request) +
        " message=First GPU frame presented resolution=" + std::to_string(size.first) + "x" +
        std::to_string(size.second) + "\n");
    return false;
  }

  static std::string OneLine(std::string text) {
    for (char& character : text)
      if (character == '\n' || character == '\r')
        character = ' ';
    return text;
  }

  GstElement* const element_;
  // Set while the element is made and not changed after.
  PreviewChannelParts parts_;
  std::string name_;
  // The element the output reads: the element's child, not kept here.
  GstElement* handoff_ = nullptr;

  // Held across every call into the output, and by whoever takes the output away: taken before `mutex_`,
  // never after it.
  std::mutex calls_;
  // Everything below but the two times.
  std::mutex mutex_;
  std::condition_variable changed_;
  // The output that stands behind the channel, and the channel's own where it opened it.
  PreviewOutput* output_ = nullptr;
  std::unique_ptr<PreviewOutput> owned_;
  // Whether the channel is shown, whether the last showing took, the request it is shown under and
  // whether a `ready` is owed for it. Whether the showing answers at all: it does once the application has
  // armed it, and then again for each place a seek comes to.
  bool shown_ = false, shown_took_ = true, owed_ = false, answers_ = false;
  uint64_t request_ = 0;
  // Its output could not be opened, or its branch failed behind an output that had opened; a failure of
  // its output has been said.
  bool failed_ = false, failure_said_ = false;
  // What answers in the place of an output whose branch failed (BreakWith). Whether the reason it has is
  // still open to the error of the sink the output reads (ChildFailed). An error of the branch that came
  // while an opening was under way.
  std::unique_ptr<Failed> broken_;
  bool unexplained_ = false;
  absl::Status during_opening_;
  // The layers as they were set, and as the output last took them.
  Layers wanted_, applied_;
  guint drawing_ = 0;
  std::optional<bool> muted_;
  // A pause of the process: no output opens while it holds.
  bool process_paused_ = false;
  // What holds the output paused (PausedFor), and whether the output answered that it is.
  unsigned held_for_ = 0;
  bool output_paused_ = false;
  // The element has gone down; the sink has handed the output the stream's end; how many openings are
  // under way.
  bool stopped_ = false, handed_ = false;
  // The channel's own output was let finish behind its stream's end, by a pause of the process.
  bool finished_ = false;
  // The output has begun a seek whose flush is not over at the entry.
  bool seek_flushing_ = false;
  // The stream's end has come to the entry of a channel nobody reads behind, and no flush has taken it
  // back: the number its event had, which the channel's own word of it carries. And the number of an end
  // that passed the entry while an output read.
  std::optional<guint32> own_end_, end_passed_;
  // A flush of the stream's is under way at the entry.
  std::atomic<bool> flushing_{false};
  int opening_ = 0;
  std::atomic<bool> opened_{false};
  std::atomic<bool> unread_{false};
  std::optional<PreviewDraws> drawn_;
  std::optional<std::pair<int, int>> size_;
  std::function<void()> armed_;
  // The timestamps of the first picture the output took and of the last: written on the output's thread.
  std::atomic<GstClockTime> first_{GST_CLOCK_TIME_NONE}, last_{GST_CLOCK_TIME_NONE};
  // A seek began and the output has taken no picture of the new place yet.
  std::atomic<bool> awaited_{false};
};

// The element's class: a bin with the four properties the application sets on a channel's sink.
struct HmAmdPreviewChannel {
  GstBin parent;
  Channel* channel;
};
struct HmAmdPreviewChannelClass {
  GstBinClass parent;
};

G_DEFINE_TYPE(HmAmdPreviewChannel, hm_amd_preview_channel, GST_TYPE_BIN)

Channel* Of(gpointer element) {
  return reinterpret_cast<HmAmdPreviewChannel*>(element)->channel;
}

// The channel of an element that is one, or nothing.
Channel* ChannelOf(GstElement* element) {
  return element && G_TYPE_CHECK_INSTANCE_TYPE(element, hm_amd_preview_channel_get_type()) ? Of(element) : nullptr;
}

void SetProperty(GObject* object, guint property, const GValue* value, GParamSpec* spec) {
  switch (property) {
    case kPlayers:
    case kPlay:
    case kRink:
      Of(object)->SetLayer(static_cast<Property>(property), g_value_get_boolean(value) != FALSE);
      break;
    case kDrawing:
      Of(object)->SetDrawing(g_value_get_uint(value));
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID(object, property, spec);
  }
}

void GetProperty(GObject* object, guint property, GValue* value, GParamSpec* spec) {
  switch (property) {
    case kPlayers:
    case kPlay:
    case kRink:
      g_value_set_boolean(value, Of(object)->Layer(static_cast<Property>(property)));
      break;
    case kDrawing:
      g_value_set_uint(value, Of(object)->Drawing());
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID(object, property, spec);
  }
}

// The properties one call set have all been stored: the layers are given to the output once for them all,
// before the call returns.
void DispatchPropertiesChanged(GObject* object, guint count, GParamSpec** specs) {
  // A property's number is its own class's: the bin's and the object's own properties have numbers too.
  bool layers = false;
  for (guint at = 0; at < count; ++at)
    layers = layers ||
        (specs[at]->owner_type == hm_amd_preview_channel_get_type() &&
         (specs[at]->param_id == kPlayers || specs[at]->param_id == kPlay || specs[at]->param_id == kRink));
  if (layers)
    Of(object)->ApplyLayers();
  G_OBJECT_CLASS(hm_amd_preview_channel_parent_class)->dispatch_properties_changed(object, count, specs);
}

// Whether an element that goes from PLAYING to PAUSED pauses the output behind it: where its pipeline is
// asked to wait in PAUSED, as the key `p` asks. A pipeline on its way down passes through PAUSED too, and
// pauses nothing: its next step gives the outputs up. The pipeline is the element's outermost parent, and
// what it was asked for is its target.
//
// A seek pauses nothing either (RunSeek.h). The application takes its pipeline to PAUSED while it replaces
// the sources, after the outputs have begun the seek: an output then waits for the first picture of its
// new timeline against no clock, and goes on reading the element its branch ends in, which the events of
// the new sources pass before the pipeline plays again. Paused, it would read none of them.
bool PausesItsOutput(GstElement* element) {
  if (RunSeek::OfTheRun().UnderWay())
    return false;
  GstObject* pipeline = GST_OBJECT(gst_object_ref(element));
  while (GstObject* parent = gst_object_get_parent(pipeline)) {
    gst_object_unref(pipeline);
    pipeline = parent;
  }
  GST_OBJECT_LOCK(pipeline);
  const bool waits = GST_STATE_TARGET(GST_ELEMENT(pipeline)) == GST_STATE_PAUSED;
  GST_OBJECT_UNLOCK(pipeline);
  gst_object_unref(pipeline);
  return waits;
}

GstStateChangeReturn ChangeState(GstElement* element, GstStateChange transition) {
  Channel* channel = Of(element);
  // An output shows its run once: an element that has gone down is not started again.
  if (transition == GST_STATE_CHANGE_READY_TO_PAUSED && channel->Stopped()) {
    GST_ELEMENT_ERROR(
        element,
        CORE,
        STATE_CHANGE,
        ("This preview channel has run: a pipeline makes its channels again for another run"),
        (nullptr));
    return GST_STATE_CHANGE_FAILURE;
  }
  if (transition == GST_STATE_CHANGE_PAUSED_TO_READY)
    channel->GiveUp();
  // The output follows a pipeline that waits in PAUSED: it is paused before the element's children are, so
  // that its clock stands still from the picture it has, and goes on once they play again.
  if (transition == GST_STATE_CHANGE_PLAYING_TO_PAUSED && PausesItsOutput(element))
    channel->FollowPipeline(true);
  const GstStateChangeReturn result =
      GST_ELEMENT_CLASS(hm_amd_preview_channel_parent_class)->change_state(element, transition);
  if (transition == GST_STATE_CHANGE_PAUSED_TO_PLAYING) {
    channel->FollowPipeline(false);
    channel->SayOwnEnd();
  }
  if (transition == GST_STATE_CHANGE_PAUSED_TO_READY)
    channel->Retire();
  return result;
}

// A child's message on its way to the pipeline. The element reads one: the end-of-stream message of the
// sink its output reads from. Two go no further: the start and the end of an asynchronous change of state.
// No child of a channel has such a change, and the sink says the end of one all the same: GstBaseSink
// commits a state that is pending from its streaming thread, where a picture reaches it in the moment of
// the change, and posts the message whatever `async` is. A bin that is not the pipeline takes that message,
// on the way to PLAYING, for the end of its own change and leaves the rest to its parent: the channel would
// stay in PAUSED under a pipeline that plays until the pipeline continued its own state on another thread,
// and a wait of the pipeline's that came first would be no change from PLAYING for the channel, which
// pauses its output at that change (ChangeState). A child's error goes on to the pipeline as it came, and
// is then the failure of Stitched's or a camera's channel: what the channel says for that, the stream's end
// where it had passed the entry, follows the error. The bin does with every other message what a bin does.
void HandleMessage(GstBin* bin, GstMessage* message) {
  if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_ASYNC_START || GST_MESSAGE_TYPE(message) == GST_MESSAGE_ASYNC_DONE) {
    gst_message_unref(message);
    return;
  }
  if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS)
    Of(bin)->EndSaidBy(GST_MESSAGE_SRC(message));
  if (GST_MESSAGE_TYPE(message) != GST_MESSAGE_ERROR) {
    GST_BIN_CLASS(hm_amd_preview_channel_parent_class)->handle_message(bin, message);
    return;
  }
  gst_message_ref(message);
  GST_BIN_CLASS(hm_amd_preview_channel_parent_class)->handle_message(bin, message);
  Of(bin)->ChildFailed(message);
  gst_message_unref(message);
}

void Finalize(GObject* object) {
  delete Of(object);
  G_OBJECT_CLASS(hm_amd_preview_channel_parent_class)->finalize(object);
}

void hm_amd_preview_channel_class_init(HmAmdPreviewChannelClass* klass) {
  GObjectClass* object = G_OBJECT_CLASS(klass);
  object->set_property = SetProperty;
  object->get_property = GetProperty;
  object->dispatch_properties_changed = DispatchPropertiesChanged;
  object->finalize = Finalize;
  const GParamFlags flags = static_cast<GParamFlags>(G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);
  g_object_class_install_property(
      object,
      kPlayers,
      g_param_spec_boolean("show-player-tracking", "Players", "Draw the tracked players' boxes", FALSE, flags));
  g_object_class_install_property(
      object,
      kPlay,
      g_param_spec_boolean("show-play-tracking", "Play", "Draw the play tracker's own drawing", FALSE, flags));
  g_object_class_install_property(
      object, kRink, g_param_spec_boolean("show-rink-mask", "Rink", "Tint the ice with the saved mask", FALSE, flags));
  g_object_class_install_property(
      object,
      kDrawing,
      g_param_spec_uint(
          "player-drawing-layers",
          "Player drawing layers",
          "The player drawing a command selected, kept and read back",
          0,
          G_MAXUINT,
          0,
          flags));
  gst_element_class_set_static_metadata(
      GST_ELEMENT_CLASS(klass),
      "AMD preview channel",
      "Sink/Video",
      "Hands one preview channel's pictures to its output",
      "HStream");
  GST_ELEMENT_CLASS(klass)->change_state = ChangeState;
  GST_BIN_CLASS(klass)->handle_message = HandleMessage;
}

void hm_amd_preview_channel_init(HmAmdPreviewChannel* element) {
  element->channel = new Channel(GST_ELEMENT(element));
}

GstPadProbeReturn AtEntry(GstPad* pad, GstPadProbeInfo* info, gpointer channel) {
  Channel* const state = static_cast<Channel*>(channel);
  if (!(GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_BUFFER)) {
    GstEvent* event = GST_PAD_PROBE_INFO_EVENT(info);
    // A flush's two events, told by the event's own type. The probe's type does not tell them: GStreamer
    // gives it the flush's type for both where a peer pushes them, and for the start alone where they are
    // sent to the pad (gst_pad_push_event_unchecked, gst_pad_send_event_unchecked), so a stop that was sent
    // would be taken for an event of the stream and the flush would never be over.
    if (GST_EVENT_TYPE(event) == GST_EVENT_FLUSH_START || GST_EVENT_TYPE(event) == GST_EVENT_FLUSH_STOP) {
      state->Flushed(GST_EVENT_TYPE(event) == GST_EVENT_FLUSH_STOP);
      return GST_PAD_PROBE_OK;
    }
    // A caps event is given the size of the channel's pictures where the channel's parts say who names it
    // (PreviewChannelParts::picture_size, unit 30m): the event that takes its place is the one the pad
    // keeps, the one the opener is handed at the first picture and the one that goes on. No lock of the
    // channel's is held here, and the parts are as they were set before the probe was.
    if (GST_EVENT_TYPE(event) == GST_EVENT_CAPS && state->parts().picture_size) {
      int width = 0, height = 0;
      if (state->parts().picture_size(&width, &height))
        if (GstEvent* sized = CapsEventAtSize(event, width, height)) {
          gst_event_unref(event);
          GST_PAD_PROBE_INFO_DATA(info) = event = sized;
        }
    }
    // An event of the stream goes on to the sink, for the output to read. Where nobody reads, it is
    // dropped here, and the pad answers that it was taken: the sink keeps what it is given for a reader
    // only up to its bound, and one that was ended takes nothing. The channel then answers the stream's
    // end itself; it is told of every end, the ones that go on among them (AtEnd). The pad keeps an event
    // that stays with a stream (its start, its segment) as it keeps one it has handed on: GStreamer looks
    // for both when a picture comes.
    if (GST_EVENT_TYPE(event) == GST_EVENT_EOS ? !state->AtEnd(event) : !state->Unread())
      return GST_PAD_PROBE_OK;
    if (GST_EVENT_IS_STICKY(event))
      (void)gst_pad_store_sticky_event(pad, event);
    return GST_PAD_PROBE_DROP;
  }
  state->AtPicture(pad);
  // A picture nobody would read is dropped here: the pad answers that it was taken, so the branch holds
  // nobody up.
  return state->Unread() ? GST_PAD_PROBE_DROP : GST_PAD_PROBE_OK;
}

// What the branch behind the entry answers a picture, on its way to whoever pushed the picture. A branch
// that took it and one that is past its stream's end answer for themselves. Any other answer is a refusal,
// and it is the branch's own unless it is the stream's flush or the pipeline's stop. The branch's own: a
// child has failed, or the sink at its end was ended by the output that reads it. That sink answers the
// picture it was being offered with an error and then makes its own pad flushing, with no flush of the
// stream's and before it says its error (program/ProgramHandoffSink.cpp, Render and EndProgramHandoff), so
// that the queue hands up a flushing answer for a picture that comes next. Handed on, either stops a tee
// for every branch of it: the error under the pusher's name, the flushing answer without a word, for no
// flush's end follows it; and the stream's end then comes to nobody. The channel has failed instead, and
// the pusher is answered that the picture was taken.
//
// A flushing answer is the stream's, and goes up as it is, in two cases:
// - a flush is under way at the entry: its start has passed there and its stop has not (Channel::Flushed).
//   A flush that began while the picture was inside is under way when the picture's answer comes: its stop
//   takes the pad's stream lock before it passes (gst_pad_send_event_unchecked, in GStreamer 1.24.2 and
//   1.28.2 alike), and whoever pushed the picture holds that lock until the answer has gone up. The pad's
//   own flag does not say as much: a stop clears the flag first and waits for the lock after, so the flag
//   can read clear while the answer of that very flush is still on its way;
// - the element is going down (Refused): what its children answer then is the pipeline's stop.
GstFlowReturn EntryChain(GstPad* pad, GstObject* parent, GstBuffer* buffer) {
  const GstFlowReturn flow = gst_proxy_pad_chain_default(pad, parent, buffer);
  if (flow == GST_FLOW_OK || flow == GST_FLOW_EOS)
    return flow;
  Channel* const channel = Of(parent);
  if (flow == GST_FLOW_FLUSHING && channel->Flushing())
    return flow;
  return channel->Refused(flow) ? GST_FLOW_OK : flow;
}

// An element in `parent`, or nothing where it could not be made or the bin did not take it: a bin gives
// up, itself, the new element it does not take.
GstElement* Add(GstElement* parent, GstElement* element) {
  return element && gst_bin_add(GST_BIN(parent), element) ? element : nullptr;
}

// The batch demux with the pad of one frame of its batch.
GstElement* FrameOfTheBatch(const PreviewChannelName& channel, const std::string& name, GstPad** src) {
  if (!register_hstream_batch_demux())
    return nullptr;
  GstElement* frames = gst_element_factory_make("hstreambatchdemux", name.c_str());
  if (!frames)
    return nullptr;
  // The panorama is its batch's one frame; a camera's picture is its own of the pair.
  const std::string pad = "src_" + std::to_string(channel.picture == PreviewPicture::kCamera ? channel.camera : 0u);
  *src = gst_element_request_pad_simple(frames, pad.c_str());
  return frames;
}
} // namespace

GstElement* MakePreviewChannel(PreviewChannelParts parts) {
  // The render sink's channel, Program's or the stitched monitor's (unit 29b), is the sinks' branch.
  if (parts.channel.picture == PreviewPicture::kProgram || parts.channel.picture == PreviewPicture::kMonitor ||
      !parts.open || !parts.pending_events)
    return nullptr;
  const std::string prefix = PreviewChannelText(parts.channel) + "_gpu_preview_";
  GstElement* element =
      GST_ELEMENT(g_object_new(hm_amd_preview_channel_get_type(), "name", (prefix + "sink").c_str(), nullptr));
  Channel* channel = Of(element);
  // The branch is made whole before the element is handed on: a bin counts as a sink, for the end of a
  // stream, by the sinks it holds when it is added.
  GstElement* queue = Add(element, gst_element_factory_make("queue", (prefix + "queue").c_str()));
  GstPad* frame = nullptr;
  const std::string frames_name = prefix + "frames";
  GstElement* frames =
      Add(element, parts.frames ? parts.frames(&frame) : FrameOfTheBatch(parts.channel, frames_name, &frame));
  // Where the channel's stream can say its caps a second time (PreviewChannelParts::later_caps).
  if (frames && parts.later_caps)
    HandOnLaterCaps(frames);
  GstElement* handoff = hm::program::NewProgramHandoffSink(parts.pending_events);
  if (handoff) {
    gst_object_set_name(GST_OBJECT(handoff), (prefix + "handoff").c_str());
    // It changes its state without waiting for a picture (PreviewChannel.h): a channel holds up neither
    // the run nor its pipeline's change of state.
    g_object_set(G_OBJECT(handoff), "async", FALSE, nullptr);
  }
  handoff = Add(element, handoff);
  bool made = queue && frames && handoff && frame;
  if (made) {
    // One picture: the output holds what it works on, and the queue the next.
    g_object_set(G_OBJECT(queue), "max-size-buffers", 1u, "max-size-bytes", 0u, "max-size-time", guint64{0}, nullptr);
    GstPad* taken = gst_element_get_static_pad(handoff, "sink");
    GstPad* entry = gst_element_get_static_pad(queue, "sink");
    made = gst_element_link(queue, frames) && gst_pad_link(frame, taken) == GST_PAD_LINK_OK &&
        gst_element_add_pad(element, gst_ghost_pad_new("sink", entry));
    gst_object_unref(taken);
    gst_object_unref(entry);
  }
  if (frame)
    gst_object_unref(frame);
  if (!made) {
    gst_object_unref(gst_object_ref_sink(element));
    return nullptr;
  }
  channel->SetHandoff(handoff);
  channel->Set(std::move(parts));
  GstPad* entry = gst_element_get_static_pad(element, "sink");
  gst_pad_add_probe(
      entry,
      static_cast<GstPadProbeType>(
          GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM | GST_PAD_PROBE_TYPE_EVENT_FLUSH),
      AtEntry,
      channel,
      nullptr);
  gst_pad_set_chain_function(entry, EntryChain);
  gst_object_unref(entry);
  return element;
}

GstElement* NewProgramPreviewChannel(const char* name, PreviewChannelParts parts) {
  // The render sink's channel: Program's, or on a launch that only stitches the stitched monitor's (unit 29b).
  if (parts.channel.picture != PreviewPicture::kProgram && parts.channel.picture != PreviewPicture::kMonitor)
    return nullptr;
  GstElement* element = GST_ELEMENT(g_object_new(hm_amd_preview_channel_get_type(), "name", name, nullptr));
  Of(element)->Set(std::move(parts));
  return element;
}

std::optional<PreviewChannelName> ChannelOfPreviewElement(GstElement* element) {
  Channel* channel = ChannelOf(element);
  if (!channel)
    return std::nullopt;
  return channel->parts().channel;
}

PreviewPictureTaken PreviewChannelPictures(GstElement* element) {
  Channel* channel = ChannelOf(element);
  return channel ? channel->Pictures() : PreviewPictureTaken();
}

void LendPreviewOutput(GstElement* element, PreviewOutput* output) {
  Channel* channel = ChannelOf(element);
  if (channel && output)
    channel->Lend(output);
}

void TakeBackPreviewOutput(GstElement* element, PreviewOutput* output, bool ended) {
  if (Channel* channel = ChannelOf(element))
    channel->TakeBack(output, ended);
}

hm::preview::RouteOwner::Route PreviewChannelRoute(GstElement* element) {
  Channel* channel = ChannelOf(element);
  if (!channel)
    return {};
  // The callables borrow the channel, which is its element's: each holds the element.
  const std::shared_ptr<GstElement> held(GST_ELEMENT(gst_object_ref(element)), gst_object_unref);
  hm::preview::RouteOwner::Route route;
  // A preview has one gate, whether its window shows its pictures.
  route.ingress = [](bool, std::uint64_t) {};
  route.drain = [held, channel](bool open, std::uint64_t) { channel->Drain(open); };
  route.active = [held, channel] { return channel->Active(); };
  route.prepare = [held, channel](std::uint64_t request) { channel->Arm(request); };
  route.rearm = [held, channel](std::uint64_t request) { return channel->Rearm(request); };
  route.quiesce = [held, channel](std::uint64_t request) { return channel->Quiesce(request); };
  return route;
}

void ShowPreviewChannelFromTheStart(GstElement* element, uint64_t request) {
  if (Channel* channel = ChannelOf(element))
    channel->ShowFromTheStart(request);
}

bool LookAtPreviewChannel(GstElement* element) {
  Channel* channel = ChannelOf(element);
  return channel && channel->Look();
}

absl::StatusOr<PreviewChannelCapture> CapturePreviewChannel(
    GstElement* element,
    size_t maximum_bytes,
    GstClockTime wait) {
  Channel* channel = ChannelOf(element);
  if (!channel)
    return absl::InvalidArgumentError("A presented picture was asked of an element that is no preview channel");
  return channel->Capture(maximum_bytes, wait);
}

absl::Status BeginPreviewChannelSeek(GstElement* element, uint32_t sequence) {
  Channel* channel = ChannelOf(element);
  return channel ? channel->BeginSeek(sequence) : absl::OkStatus();
}

RunSeek::Party PreviewChannelSeekParty(std::shared_ptr<GstElement> element) {
  RunSeek::Party party;
  party.begin = [element](uint32_t sequence) {
    const absl::Status began = BeginPreviewChannelSeek(element.get(), sequence);
    if (began.ok())
      return began;
    const auto channel = ChannelOfPreviewElement(element.get());
    return absl::Status(
        began.code(),
        "The preview of " + (channel ? PreviewChannelText(*channel) : std::string("a channel")) +
            " could not begin a seek: " + std::string(began.message()));
  };
  party.ended = [element] {
    Channel* channel = ChannelOf(element.get());
    return channel && channel->EndHanded();
  };
  return party;
}

absl::Status SetPreviewChannelFirstPair(GstElement* element, GstClockTime first_pair) {
  Channel* channel = ChannelOf(element);
  return channel ? channel->SetFirstPair(first_pair) : absl::OkStatus();
}

GstClockTime HoldPreviewChannelPicture(GstElement* element, std::optional<uint64_t> request) {
  Channel* channel = ChannelOf(element);
  return channel ? channel->Hold(request) : GST_CLOCK_TIME_NONE;
}

namespace {
// An element with one property, `last-sample`, which the application reads of a render sink for a picture
// of a window that has no channels (PreviewChannel.h). It stands in no pipeline.
struct HmAmdPreviewPicture {
  GstElement parent;
  GstElement* channel;
  // How long a capture behind a seek waits for the new place's first picture (CapturePreviewChannel).
  GstClockTime wait;
};
struct HmAmdPreviewPictureClass {
  GstElementClass parent;
};

G_DEFINE_TYPE(HmAmdPreviewPicture, hm_amd_preview_picture, GST_TYPE_ELEMENT)

void GetPicture(GObject* object, guint property, GValue* value, GParamSpec* spec) {
  if (property != 1) {
    G_OBJECT_WARN_INVALID_PROPERTY_ID(object, property, spec);
    return;
  }
  // The picture the channel's window presents, in host memory: rows from the top, four bytes a pixel, red
  // first. No sample where the window presents none.
  GstElement* channel = reinterpret_cast<HmAmdPreviewPicture*>(object)->channel;
  auto captured = CapturePreviewChannel(
      channel, hm::program::kMaximumPreviewFrameCaptureBytes, reinterpret_cast<HmAmdPreviewPicture*>(object)->wait);
  if (!captured.ok() || captured->rgba.empty() || captured->width == 0 || captured->height == 0)
    return;
  GstBuffer* pixels = gst_buffer_new_allocate(nullptr, captured->rgba.size(), nullptr);
  gst_buffer_fill(pixels, 0, captured->rgba.data(), captured->rgba.size());
  GstCaps* caps = gst_caps_new_simple(
      "video/x-raw",
      "format",
      G_TYPE_STRING,
      "RGBA",
      "width",
      G_TYPE_INT,
      static_cast<gint>(captured->width),
      "height",
      G_TYPE_INT,
      static_cast<gint>(captured->height),
      "framerate",
      GST_TYPE_FRACTION,
      0,
      1,
      nullptr);
  gst_value_take_sample(value, gst_sample_new(pixels, caps, nullptr, nullptr));
  gst_caps_unref(caps);
  gst_buffer_unref(pixels);
}

void FinalizePicture(GObject* object) {
  gst_object_unref(reinterpret_cast<HmAmdPreviewPicture*>(object)->channel);
  G_OBJECT_CLASS(hm_amd_preview_picture_parent_class)->finalize(object);
}

void hm_amd_preview_picture_class_init(HmAmdPreviewPictureClass* klass) {
  gst_element_class_set_static_metadata(
      GST_ELEMENT_CLASS(klass),
      "AMD preview picture",
      "Generic",
      "Hands on the picture a preview channel's window presents",
      "HStream");
  G_OBJECT_CLASS(klass)->get_property = GetPicture;
  G_OBJECT_CLASS(klass)->finalize = FinalizePicture;
  g_object_class_install_property(
      G_OBJECT_CLASS(klass),
      1,
      g_param_spec_boxed(
          "last-sample",
          "Last sample",
          "The picture the channel's window presents",
          GST_TYPE_SAMPLE,
          static_cast<GParamFlags>(G_PARAM_READABLE | G_PARAM_STATIC_STRINGS)));
}

void hm_amd_preview_picture_init(HmAmdPreviewPicture*) {}
} // namespace

GstElement* NewPreviewChannelPicture(GstElement* element, GstClockTime wait) {
  if (!ChannelOf(element))
    return nullptr;
  auto* picture = static_cast<HmAmdPreviewPicture*>(g_object_new(hm_amd_preview_picture_get_type(), nullptr));
  picture->channel = GST_ELEMENT(gst_object_ref(element));
  picture->wait = wait;
  return GST_ELEMENT(gst_object_ref_sink(picture));
}

absl::Status MutePreviewChannel(GstElement* element, bool muted) {
  Channel* channel = ChannelOf(element);
  if (!channel)
    return absl::InvalidArgumentError("A mute was asked of an element that is no preview channel");
  return channel->Mute(muted);
}

absl::StatusOr<bool> SetPreviewChannelWindow(GstElement* element, uintptr_t window) {
  Channel* channel = ChannelOf(element);
  if (!channel)
    return absl::InvalidArgumentError("A window was given to an element that is no preview channel");
  return channel->SetWindow(window);
}

absl::StatusOr<bool> PausePreviewChannel(GstElement* element, bool paused) {
  Channel* channel = ChannelOf(element);
  if (!channel)
    return false;
  return channel->Pause(paused);
}

absl::StatusOr<bool> PauseLentPreviewOutput(GstElement* element, bool paused) {
  Channel* channel = ChannelOf(element);
  if (!channel)
    return false;
  return channel->PauseLent(paused);
}

std::optional<PreviewDraws> PreviewChannelDrawn(GstElement* element) {
  Channel* channel = ChannelOf(element);
  return channel ? channel->Drawn() : std::nullopt;
}

std::optional<std::pair<int, int>> PreviewChannelSize(GstElement* element) {
  Channel* channel = ChannelOf(element);
  return channel ? channel->Size() : std::nullopt;
}

void FollowPreviewChannelOutput(GstElement* element) {
  Channel* channel = ChannelOf(element);
  if (!channel || !channel->WantsRink())
    return;
  // The layers are given again as a set of them gives them: the mask is asked for the output that plays
  // now, and the output is handed it. The element is kept until the call has run.
  gst_element_call_async(
      element,
      +[](GstElement* kept, gpointer) {
        if (Channel* following = ChannelOf(kept))
          following->ApplyLayers();
      },
      nullptr,
      nullptr);
}

// What a watch keeps. Its timeout holds it too, so a turn that is under way when the watch goes finds it.
struct PreviewWatch::State {
  std::mutex mutex;
  GMainContext* context = nullptr;
  guint period = 0;
  // The channels the watch looks at, each with a reference of the watch's own.
  std::vector<GstElement*> channels;
  // The timeout while it stands.
  GSource* source = nullptr;
  // Counts the answers that came to be owed: a turn that found none owed ends the timeout only if none
  // came to be owed while it looked.
  uint64_t armed = 0;
  // The watch has gone, or its channels were forgotten since the turn began.
  uint64_t forgotten = 0;

  // An answer is owed: the timeout stands from here until a turn finds none owed.
  void Arm(const std::shared_ptr<State>& self) {
    std::lock_guard<std::mutex> lock(mutex);
    ++armed;
    if (source)
      return;
    source = g_timeout_source_new(period);
    g_source_set_callback(source, &PreviewWatch::Turn, new std::shared_ptr<State>(self), [](gpointer held) {
      delete static_cast<std::shared_ptr<State>*>(held);
    });
    g_source_attach(source, context);
  }
};

PreviewWatch::PreviewWatch(GMainContext* context, guint period) : state_(std::make_shared<State>()) {
  state_->context = context ? g_main_context_ref(context) : nullptr;
  state_->period = period;
}

PreviewWatch::~PreviewWatch() {
  Forget();
  if (state_->context)
    g_main_context_unref(state_->context);
}

void PreviewWatch::Add(GstElement* element) {
  Channel* channel = ChannelOf(element);
  if (!channel)
    return;
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    state_->channels.push_back(GST_ELEMENT(gst_object_ref(element)));
  }
  // The channel holds the watch's state no longer than the watch holds the channel: Forget takes this away.
  const std::weak_ptr<State> watching = state_;
  channel->TellWhenArmed([watching] {
    if (const std::shared_ptr<State> state = watching.lock())
      state->Arm(state);
  });
  // An answer that came to be owed before the watch had the channel.
  if (channel->Owed())
    state_->Arm(state_);
}

void PreviewWatch::Forget() {
  std::vector<GstElement*> channels;
  GSource* source = nullptr;
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    channels.swap(state_->channels);
    source = std::exchange(state_->source, nullptr);
    ++state_->forgotten;
  }
  for (GstElement* element : channels) {
    Of(element)->TellWhenArmed({});
    gst_object_unref(element);
  }
  if (source) {
    g_source_destroy(source);
    g_source_unref(source);
  }
}

bool PreviewWatch::Standing() const {
  std::lock_guard<std::mutex> lock(state_->mutex);
  return state_->source != nullptr;
}

// One turn of the timeout. The channels are copied under the watch's lock and looked at without it: a look
// asks a channel's output whether it has failed and whether its window has drawn, which can take that
// output's time, and whoever arms the watch takes the watch's lock (State::Arm). A seek's beginning arms it
// with the lock of the run's parties held (Channel::BeginSeek, RunSeek.h), so that lock never waits for a
// look. A look writes a record to the standard output where it has an answer to say; it posts no message
// of an element and calls nothing of the application.
gboolean PreviewWatch::Turn(gpointer held) {
  const std::shared_ptr<State> state = *static_cast<std::shared_ptr<State>*>(held);
  std::vector<GstElement*> channels;
  uint64_t armed, forgotten;
  {
    std::lock_guard<std::mutex> lock(state->mutex);
    for (GstElement* element : state->channels)
      channels.push_back(GST_ELEMENT(gst_object_ref(element)));
    armed = state->armed;
    forgotten = state->forgotten;
  }
  bool owed = false;
  for (GstElement* element : channels) {
    owed = LookAtPreviewChannel(element) || owed;
    gst_object_unref(element);
  }
  std::lock_guard<std::mutex> lock(state->mutex);
  // Forgotten meanwhile: the timeout was taken away, and this was its last turn.
  if (state->forgotten != forgotten)
    return G_SOURCE_REMOVE;
  if (owed || state->armed != armed)
    return G_SOURCE_CONTINUE;
  if (state->source) {
    g_source_unref(state->source);
    state->source = nullptr;
  }
  return G_SOURCE_REMOVE;
}

} // namespace hm::application::amd
