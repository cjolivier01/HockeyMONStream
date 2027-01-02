// The watch at a stitcher whose output can be turned while its graph plays (TurnedOutput.h).
// docs/gpu-backend-one-application-plan.md, unit 30c; the mask's reader and Unread, unit 30p.
#include "src/apps/hstream-cli/amd_sides/TurnedOutput.h"

#include <gst-nvevent.h>
#include <gstnvdsmeta.h>

#include <mutex>
#include <utility>

#include "hstream/src/libs/stitching/LiveOutputEpoch.h"
#include "hstream/src/libs/stitching/StitchedOutputGenerationPayload.h"
#include "src/apps/hstream-cli/amd_sides/TurnedLaunch.h"

namespace hm::application::amd::turned {

// The AMD launcher's words for the same refusal (program/LiveRotationEpoch.cpp).
const char TurnedOutput::kTurnedUnderAReplay[] =
    "The stitched output is not turned while a recording is replayed: its detections are of the output it was "
    "recorded from";

// What the probes, the notification and the watch's answers share. A probe and the notification each keep
// it for as long as GStreamer and GLib keep them, so one that is still being called when the watch ends
// writes into a state that is still there.
struct TurnedOutput::State {
  Parts parts;
  mutable std::mutex mutex;
  // The epoch the stitcher was given last: its angle and its authorization, and the epoch as it was
  // written.
  bool given = false;
  double degrees = 0;
  std::string authorization;
  std::string text;
  // The watch gave the stitcher back the epoch it had and ended the run for a turn under a replay. No epoch
  // is followed from then on: the notification of the watch's own set says nothing, and another epoch
  // behind it is given back as the first was, with the epoch `back`. `returned` is the epoch the watch gave
  // back for last, until the stitcher is seen to hold `back`: it is not given back for twice in a row.
  bool ended = false;
  std::string back, returned;
  // The output of the last frame that left, and the rotation its name holds.
  bool any_frame = false;
  Output played;
  std::optional<double> played_degrees;
  // An epoch that carried an authorization was given: from then on the batches that will not come count.
  bool armed = false;
  // The count when that epoch was given, or at the last flush's end since.
  uint64_t base = 0;
  // The count at the last frame, or at the last flush's end since: more than this at a frame is batches
  // the stitcher passed over.
  uint64_t seen = 0;
  // A flush has begun and not ended, and the count when it began.
  bool flushing = false;
  uint64_t at_flush = 0;
  // The pairs dropped in the runs of pairs before the last flush.
  uint64_t earlier = 0;
  // The mask's reader: whether the graph has one, the output of the last frame that left it, which is the
  // output it holds the mask of, and whether the stream's end has left it.
  bool reads = false;
  bool any_read = false;
  std::string read;
  bool read_ended = false;

  // The count, asked with no lock held.
  uint64_t Count() const {
    return parts.not_handed_on ? parts.not_handed_on() : 0;
  }

  // With the lock held: what the source's count adds, of a count asked just before.
  uint64_t NotComing(uint64_t count) const {
    // What a flush gives up is not a turn's: while one is under way the count stands where it began.
    const uint64_t now = flushing ? at_flush : count;
    return armed && now > base ? now - base : 0;
  }

  // With the lock held: whether the last frame is of the epoch the stitcher was given.
  bool Names() const {
    return any_frame && played.authorization == authorization && played_degrees && *played_degrees == degrees;
  }
};

namespace {
using Shared = std::shared_ptr<TurnedOutput::State>;

void Forget(gpointer data) {
  delete static_cast<Shared*>(data);
}

// The output a buffer's one frame names, if it names one.
std::optional<Output> Named(GstBuffer* buffer) {
  NvDsBatchMeta* batch = gst_buffer_get_nvds_batch_meta(buffer);
  const NvDsFrameMeta* only = batch && batch->num_frames_in_batch == 1 && batch->frame_meta_list
      ? static_cast<const NvDsFrameMeta*>(batch->frame_meta_list->data)
      : nullptr;
  const auto* payload = only ? hm::stitching::find_stitched_output_generation_meta(only) : nullptr;
  if (!payload)
    return std::nullopt;
  return Output{payload->generation(), payload->authorization_id()};
}

// An error of the element's, said from a thread of GStreamer's own: the notification runs inside the
// application's set of the property, and a message posted there would run the application's synchronous bus
// handler inside that set (ElementError.h has the same rule for a party of the run's pause).
void SayStreamErrorFromAnotherThread(GstElement* element, const char* words) {
  gst_element_call_async(
      element,
      [](GstElement* of, gpointer data) {
        gst_element_message_full(
            of,
            GST_MESSAGE_ERROR,
            GST_STREAM_ERROR,
            GST_STREAM_ERROR_FAILED,
            g_strdup(static_cast<const char*>(data)),
            nullptr,
            __FILE__,
            GST_FUNCTION,
            __LINE__);
      },
      const_cast<char*>(words),
      nullptr);
}

// The stitcher was given an epoch (`notified`, the property's notification), or the watch begins and asks
// what the stitcher has.
void OnEpoch(GObject* stitcher, GParamSpec* notified, gpointer data) {
  TurnedOutput::State& state = **static_cast<Shared*>(data);
  gchar* text = nullptr;
  g_object_get(stitcher, "stitched-output-epoch", &text, nullptr);
  const std::string value = text ? text : "";
  g_free(text);
  if (value.empty())
    return;
  // A value that does not read names no output: the stitcher refuses it itself.
  const auto epoch = hm::stitching::parse_live_output_epoch(value);
  if (!epoch.ok())
    return;
  // What a watch finds at its start under no authorization is the output its graph begins on, and no epoch
  // the stitcher was given. The stitcher's element answers this property at any time: until it is given an
  // epoch, with its typed rotation, which is the launch's angle as a float and not the angle its stitcher
  // applies (apps-common/HmStitcherRotation.h).
  if (!notified && epoch->authorization_id.empty())
    return;
  const uint64_t count = state.Count();
  // The epoch to give the stitcher back, where this one turns a run that replays a recording; and whether
  // the run's end was said for an epoch before it.
  std::optional<std::string> back;
  bool again = false;
  {
    std::lock_guard<std::mutex> lock(state.mutex);
    if (state.ended) {
      // The run was ended for a turn under a replay, and the stitcher given back the epoch it had. The
      // notification of that set comes here: GObject raises a property's notification that is asked for
      // inside its own handler by starting the handlers again once this one has returned (the signal does
      // not recurse). The stitcher has what it was given back: nothing to do.
      if (value == state.back) {
        state.returned.clear();
        return;
      }
      // An element that kept an epoch against the watch is not given the other one without end: the epoch
      // the watch gave back for last is not given back for a second time in a row.
      if (value == state.returned)
        return;
      // Another epoch behind the one that ended the run, a second command inside the run's end: until the
      // pipeline stops the stitcher's worker reads its epoch at every pair, so this one is given back too.
      // The run's end has been said.
      state.returned = value;
      back = state.back;
      again = true;
    } else if (
        state.given && state.degrees == epoch->post_stitch_rotate_degrees &&
        state.authorization == epoch->authorization_id) {
      // The epoch it has, given again: with other corners at most, which make no other output.
      state.text = value;
      return;
    } else if (state.parts.replays_at && *state.parts.replays_at != epoch->post_stitch_rotate_degrees) {
      // A turn in a run that replays: the stitcher is to have, again, the epoch it had before this one, or
      // the launch's angle under no authorization where it had none. What the watch knows of the stitcher's
      // epoch stays as it was: this one is not taken.
      back = state.given ? state.text
                         : hm::stitching::serialize_live_output_epoch({*state.parts.replays_at, std::string(), {}});
      state.back = *back;
      state.returned = value;
      state.ended = true;
    } else {
      state.given = true;
      state.degrees = epoch->post_stitch_rotate_degrees;
      state.authorization = epoch->authorization_id;
      state.text = value;
      if (!state.authorization.empty() && !state.armed) {
        state.armed = true;
        state.base = state.seen = count;
      }
    }
  }
  if (!back)
    return;
  // Given back here, on the thread that set the epoch and before that set returns: the stitcher's worker
  // reads its epoch at each pair, and finds no other output at its next one. Then the run's end, by name.
  g_object_set(stitcher, "stitched-output-epoch", back->c_str(), nullptr);
  if (!again)
    SayStreamErrorFromAnotherThread(GST_ELEMENT(stitcher), TurnedOutput::kTurnedUnderAReplay);
}

// A frame leaves the stitcher.
GstPadProbeReturn OnFrame(GstPad* pad, GstPadProbeInfo* info, gpointer data) {
  TurnedOutput::State& state = **static_cast<Shared*>(data);
  const std::optional<Output> named = Named(GST_PAD_PROBE_INFO_BUFFER(info));
  const uint64_t count = state.Count();
  bool passed = false;
  std::optional<Output> another;
  {
    std::lock_guard<std::mutex> lock(state.mutex);
    if (named && (!state.any_frame || *named != state.played)) {
      state.any_frame = true;
      state.played = *named;
      state.played_degrees = RotationOfOutput(named->generation);
      another = state.played;
    }
    passed = state.armed && count > state.seen;
    state.seen = count;
  }
  // The stitcher passed batches over, which it does under a superseded publication. The tracker takes its
  // frames in sequence, so its stream is ended and started again ahead of this frame, in the stream's own
  // order, as it is at a seek. Its object ids go on counting.
  if (passed &&
      (!gst_pad_push_event(pad, gst_nvevent_new_pad_deleted(0)) ||
       !gst_pad_push_event(pad, gst_nvevent_new_pad_added(0)))) {
    GstElement* element = gst_pad_get_parent_element(pad);
    GST_ELEMENT_ERROR(
        element, STREAM, FAILED, ("The tracker's stream could not be started again after dropped pairs"), (nullptr));
    gst_object_unref(element);
    return GST_PAD_PROBE_DROP;
  }
  if (another && state.parts.played)
    state.parts.played(*another);
  return GST_PAD_PROBE_OK;
}

// A frame, or an event, leaves the mask's reader.
GstPadProbeReturn OnRead(GstPad*, GstPadProbeInfo* info, gpointer data) {
  TurnedOutput::State& state = **static_cast<Shared*>(data);
  if (GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_BUFFER) {
    // The reader holds the mask of the output this frame names from here on: it has read the game for it,
    // or held the mask already.
    if (const std::optional<Output> named = Named(GST_PAD_PROBE_INFO_BUFFER(info))) {
      std::lock_guard<std::mutex> lock(state.mutex);
      state.any_read = true;
      if (state.read != named->generation)
        state.read = named->generation;
    }
    return GST_PAD_PROBE_OK;
  }
  const GstEvent* event = gst_pad_probe_info_get_event(info);
  if (!event)
    return GST_PAD_PROBE_OK;
  // Behind the stream's end nothing reads a mask; a flush's end begins a stream again.
  if (GST_EVENT_TYPE(event) == GST_EVENT_EOS || GST_EVENT_TYPE(event) == GST_EVENT_FLUSH_STOP) {
    std::lock_guard<std::mutex> lock(state.mutex);
    state.read_ended = GST_EVENT_TYPE(event) == GST_EVENT_EOS;
  }
  return GST_PAD_PROBE_OK;
}

// A flush's two events reach the stitcher.
GstPadProbeReturn OnFlush(GstPad*, GstPadProbeInfo* info, gpointer data) {
  TurnedOutput::State& state = **static_cast<Shared*>(data);
  const GstEvent* event = gst_pad_probe_info_get_event(info);
  if (!event || (GST_EVENT_TYPE(event) != GST_EVENT_FLUSH_START && GST_EVENT_TYPE(event) != GST_EVENT_FLUSH_STOP))
    return GST_PAD_PROBE_OK;
  const uint64_t count = state.Count();
  std::lock_guard<std::mutex> lock(state.mutex);
  if (GST_EVENT_TYPE(event) == GST_EVENT_FLUSH_START) {
    // The first of a flush's starts counts: what the stitcher gives up from here on is the flush's.
    if (!state.flushing) {
      state.flushing = true;
      state.at_flush = count;
    }
    return GST_PAD_PROBE_OK;
  }
  // The flush's end: what was dropped before it began stays the run's, and the source's count begins
  // again. At a stop without a start nothing is known to be the flush's: what the count says until then
  // stays the run's.
  state.earlier += state.NotComing(count);
  state.flushing = false;
  state.base = state.seen = count;
  return GST_PAD_PROBE_OK;
}
} // namespace

std::unique_ptr<TurnedOutput> TurnedOutput::Watch(GstElement* stitcher, Parts parts) {
  if (!stitcher)
    return nullptr;
  GParamSpec* epoch = g_object_class_find_property(G_OBJECT_GET_CLASS(stitcher), "stitched-output-epoch");
  if (!epoch || G_PARAM_SPEC_VALUE_TYPE(epoch) != G_TYPE_STRING)
    return nullptr;
  GstPad* sink = gst_element_get_static_pad(stitcher, "sink");
  GstPad* source = gst_element_get_static_pad(stitcher, "src");
  if (!sink || !source) {
    if (sink)
      gst_object_unref(sink);
    if (source)
      gst_object_unref(source);
    return nullptr;
  }
  std::unique_ptr<TurnedOutput> watch(new TurnedOutput());
  watch->state_ = std::make_shared<State>();
  watch->state_->parts = std::move(parts);
  watch->stitcher_ = GST_ELEMENT(gst_object_ref(stitcher));
  watch->sink_ = sink;
  watch->source_ = source;
  const auto shared = [&] { return new Shared(watch->state_); };
  if (GstPad* reader = watch->state_->parts.reader) {
    // Before anything else is added: the reader is read from the graph's first frame on.
    watch->state_->reads = true;
    watch->reader_ = GST_PAD(gst_object_ref(reader));
    watch->reader_probe_ = gst_pad_add_probe(
        reader,
        static_cast<GstPadProbeType>(
            GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM | GST_PAD_PROBE_TYPE_EVENT_FLUSH),
        OnRead,
        shared(),
        Forget);
  }
  watch->sink_probe_ = gst_pad_add_probe(
      sink,
      static_cast<GstPadProbeType>(GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM | GST_PAD_PROBE_TYPE_EVENT_FLUSH),
      OnFlush,
      shared(),
      Forget);
  watch->source_probe_ = gst_pad_add_probe(source, GST_PAD_PROBE_TYPE_BUFFER, OnFrame, shared(), Forget);
  watch->notification_ = g_signal_connect_data(
      stitcher,
      "notify::stitched-output-epoch",
      G_CALLBACK(OnEpoch),
      shared(),
      +[](gpointer data, GClosure*) { Forget(data); },
      static_cast<GConnectFlags>(0));
  // The epoch the stitcher has already, where a graph that was made again was given one before it was
  // watched.
  Shared now(watch->state_);
  OnEpoch(G_OBJECT(stitcher), nullptr, &now);
  return watch;
}

TurnedOutput::~TurnedOutput() {
  // A watch is made with the element, its two pads, their two probes and the notification, or it is not
  // made; one with a reader has the reader's pad and a third probe, below.
  g_signal_handler_disconnect(stitcher_, notification_);
  gst_pad_remove_probe(sink_, sink_probe_);
  gst_object_unref(sink_);
  gst_pad_remove_probe(source_, source_probe_);
  gst_object_unref(source_);
  if (reader_) {
    gst_pad_remove_probe(reader_, reader_probe_);
    gst_object_unref(reader_);
  }
  gst_object_unref(stitcher_);
}

bool TurnedOutput::Pending() const {
  std::lock_guard<std::mutex> lock(state_->mutex);
  return state_->given && !state_->Names();
}

Output TurnedOutput::Played() const {
  std::lock_guard<std::mutex> lock(state_->mutex);
  return state_->played;
}

uint64_t TurnedOutput::NotComing() const {
  const uint64_t count = state_->Count();
  std::lock_guard<std::mutex> lock(state_->mutex);
  return state_->NotComing(count);
}

uint64_t TurnedOutput::Dropped() const {
  const uint64_t count = state_->Count();
  std::lock_guard<std::mutex> lock(state_->mutex);
  return state_->earlier + state_->NotComing(count);
}

std::string TurnedOutput::DroppedRecord() const {
  const uint64_t dropped = Dropped();
  return dropped ? "HSTREAM_AMD_ROTATION status=dropped pairs=" + std::to_string(dropped) : std::string();
}

bool TurnedOutput::Unread() const {
  double given = 0;
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    const State& state = *state_;
    if (!state.reads || state.parts.replays_at || state.read_ended)
      return false;
    // The stitcher is on the output its last frame names: the reader has that output's mask once a frame of
    // it has left the reader, and until then the first frame of that output has it to read.
    if (!state.given || state.Names())
      return !state.any_read || (state.any_frame && state.played.generation != state.read);
    given = state.degrees;
  }
  // The stitcher holds an epoch that no frame names yet. Its first frame is about to leave where the game's
  // saved mask is that output's: the mask is published, or the epoch turned the run back to the saved output.
  // Where the saved mask is another output's, the mask is being made or was superseded, and is not waited
  // for. Asked with no lock held: the game is read under the configuration's own.
  const std::string saved = state_->parts.saved_output ? state_->parts.saved_output() : std::string();
  const std::optional<double> rotation = saved.empty() ? std::nullopt : RotationOfOutput(saved);
  return rotation && *rotation == given;
}

int64_t TurnedOutput::OperationUs() const {
  return state_->parts.operation_us;
}

namespace {
// The run's watch. Asked on the thread that builds or destroys the graph, on the application's main context
// and on a channel's thread; never held across a call into a watch.
std::mutex of_the_run_mutex;
std::shared_ptr<TurnedOutput> of_the_run;
} // namespace

void KeepForTheRun(std::shared_ptr<TurnedOutput> watch) {
  std::shared_ptr<TurnedOutput> before;
  {
    std::lock_guard<std::mutex> lock(of_the_run_mutex);
    before = std::exchange(of_the_run, std::move(watch));
  }
  // A watch this one replaces ends here where this held its last reference, with no lock held.
}

void EndForTheRun(const std::shared_ptr<TurnedOutput>& watch) {
  std::shared_ptr<TurnedOutput> ended;
  {
    std::lock_guard<std::mutex> lock(of_the_run_mutex);
    if (watch && of_the_run == watch)
      ended = std::move(of_the_run);
  }
}

std::shared_ptr<TurnedOutput> OfTheRun() {
  std::lock_guard<std::mutex> lock(of_the_run_mutex);
  return of_the_run;
}

} // namespace hm::application::amd::turned
