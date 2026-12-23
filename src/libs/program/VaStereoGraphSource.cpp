#include "hstream/src/libs/program/VaStereoGraphSource.h"

#include "hstream/src/libs/common/PacedPlayback.h"

namespace hm::program {
namespace {
bool Flush(GstPad* peer, GstEvent* event, guint32 sequence) {
  gst_event_set_seqnum(event, sequence);
  return gst_pad_send_event(peer, event);
}

// The controller is the only reader of this bus during replacement. Bound
// the drain at a marker so continuing diagnostics cannot starve a seek.
absl::Status ClearRetiredMessages(
    GstElement* pipeline,
    GstElement* retired,
    const VaStereoGraphSource::MessageHandler& dispatch) {
  std::unique_ptr<GstBus, decltype(&gst_object_unref)> bus(gst_element_get_bus(pipeline), gst_object_unref);
  if (!bus)
    return absl::FailedPreconditionError("The stereo pipeline has no message bus");
  using Message = std::unique_ptr<GstMessage, decltype(&gst_message_unref)>;
  Message end(
      gst_message_new_application(GST_OBJECT(pipeline), gst_structure_new_empty("hstream-seek-bus-boundary")),
      gst_message_unref);
  if (!gst_bus_post(bus.get(), gst_message_ref(end.get())))
    return absl::UnavailableError("The stereo pipeline bus is flushing");

  absl::Status status;
  for (;;) {
    Message message(gst_bus_pop(bus.get()), gst_message_unref);
    if (!message) {
      status = absl::UnavailableError("The stereo pipeline bus was interrupted");
      break;
    }
    if (message == end)
      break;
    auto* origin = GST_MESSAGE_SRC(message.get());
    if (origin == GST_OBJECT(retired) || (origin && gst_object_has_as_ancestor(origin, GST_OBJECT(retired))) ||
        GST_MESSAGE_TYPE(message.get()) == GST_MESSAGE_EOS)
      continue;
    if (GST_MESSAGE_TYPE(message.get()) == GST_MESSAGE_ERROR && status.ok()) {
      GError* error = nullptr;
      gst_message_parse_error(message.get(), &error, nullptr);
      status = absl::UnavailableError(error ? error->message : "Downstream stereo pipeline error");
      g_clear_error(&error);
    }
    dispatch(message.get());
  }
  return status;
}
} // namespace

VaStereoGraphSource::VaStereoGraphSource(
    GstElement* pipeline,
    GstPad* sink,
    const VaStereoSourceConfig& config,
    gpu::VaStereoVideo& reader)
    : pipeline_(GST_ELEMENT(gst_object_ref(pipeline))),
      sink_(GST_PAD(gst_object_ref(sink))),
      config_(config),
      reader_(reader) {}

absl::StatusOr<std::unique_ptr<VaStereoGraphSource>> VaStereoGraphSource::Create(
    GstElement* pipeline,
    GstPad* sink,
    const VaStereoSourceConfig& config,
    gpu::VaStereoVideo& reader,
    GstClockTime start) {
  if (!GST_IS_PIPELINE(pipeline) || !GST_IS_PAD(sink) || GST_PAD_DIRECTION(sink) != GST_PAD_SINK ||
      !gst_object_has_as_ancestor(GST_OBJECT(sink), GST_OBJECT(pipeline)) || gst_pad_is_linked(sink))
    return absl::InvalidArgumentError("The stereo source requires an unlinked sink pad in its pipeline");
  auto result = std::unique_ptr<VaStereoGraphSource>(new VaStereoGraphSource(pipeline, sink, config, reader));
  auto status = result->Replace(start, gst_util_seqnum_next(), {});
  if (!status.ok())
    return status;
  return result;
}

VaStereoGraphSource::~VaStereoGraphSource() {
  if (source_) {
    BeginFlush(*source_, gst_util_seqnum_next());
    gst_element_set_state(pipeline_, GST_STATE_NULL);
    Detach(*source_);
    source_.reset();
  }
  gst_object_unref(sink_);
  gst_object_unref(pipeline_);
}

VaStereoGraphSource::FlushResult VaStereoGraphSource::BeginFlush(VaStereoSourceBin& bin, guint32 sequence) {
  bin.pump().Interrupt();
  if (auto paced = gst::PacedPlayback::Find(pipeline_))
    paced->Cancel();
  if (!gst_pad_is_active(sink_))
    return FlushResult::kInactive;
  return Flush(sink_, gst_event_new_flush_start(), sequence) ? FlushResult::kStarted : FlushResult::kRejected;
}

bool VaStereoGraphSource::Detach(VaStereoSourceBin& source) {
  // Preroll can finish on a streaming thread and promote the pipeline to
  // PLAYING while its controller is retiring this bin. Let any parent state
  // transition finish, then exclude this child from subsequent propagation.
  GST_STATE_LOCK(pipeline_);
  gst_element_set_locked_state(source.element(), TRUE);
  const bool stopped = gst_element_set_state(source.element(), GST_STATE_NULL) != GST_STATE_CHANGE_FAILURE;
  const bool removed = stopped && gst_bin_remove(GST_BIN(pipeline_), source.element());
  GST_STATE_UNLOCK(pipeline_);
  return removed;
}

void VaStereoGraphSource::Interrupt() {
  std::lock_guard lock(mutex_);
  ++interrupts_;
  if (source_)
    source_->pump().Interrupt();
}

absl::Status VaStereoGraphSource::End() {
  return failed_.ok() ? source_->pump().End() : failed_;
}

absl::StatusOr<bool> VaStereoGraphSource::PushNext(gpu::StereoPairTiming* accepted) {
  if (!failed_.ok())
    return failed_;
  return source_->pump().PushNext(reader_, accepted);
}

absl::StatusOr<bool> VaStereoGraphSource::AwaitRoom(std::chrono::nanoseconds timeout) {
  if (!failed_.ok())
    return failed_;
  return source_->pump().AwaitRoom(timeout);
}

absl::Status VaStereoGraphSource::Seek(GstClockTime time, guint32 sequence, const MessageHandler& dispatch) {
  if (!failed_.ok())
    return failed_;
  failed_ = Replace(time, sequence, dispatch);
  if (!failed_.ok()) {
    if (source_)
      BeginFlush(*source_, gst_util_seqnum_next());
    gst_element_set_state(pipeline_, GST_STATE_NULL);
  }
  return failed_;
}

absl::Status VaStereoGraphSource::Replace(GstClockTime time, guint32 sequence, const MessageHandler& dispatch) {
  if (!GST_CLOCK_TIME_IS_VALID(time) || sequence == GST_SEQNUM_INVALID)
    return absl::InvalidArgumentError("A source seek requires a video time and flush sequence");

  if (source_ && !dispatch)
    return absl::InvalidArgumentError("A replacement source must dispatch retained pipeline messages");
  uint64_t starting_interrupts;
  std::unique_ptr<VaStereoSourceBin> old;
  {
    std::lock_guard lock(mutex_);
    starting_interrupts = interrupts_;
    old = std::move(source_);
  }
  auto flush = FlushResult::kInactive;
  if (old) {
    flush = BeginFlush(*old, sequence);
    if (!Detach(*old))
      return absl::UnavailableError("Could not retire the stereo camera source bin");
    if (flush == FlushResult::kRejected)
      return absl::UnavailableError("The downstream graph refused the stereo seek flush-start");
    const auto drained = ClearRetiredMessages(pipeline_, old->element(), dispatch);
    if (!drained.ok())
      return drained;
    old.reset(); // Release both converter pools before building the replacements.
  }

  auto status = reader_.Seek(time);
  if (!status.ok())
    return status;
  auto next = VaStereoSourceBin::Create(config_);
  if (!next.ok())
    return next.status();
  auto* bin = (*next)->element();
  if (!gst_bin_add(GST_BIN(pipeline_), bin))
    return absl::InternalError("Could not attach replacement stereo sources");
  std::unique_ptr<GstPad, decltype(&gst_object_unref)> out(gst_element_get_static_pad(bin, "src"), gst_object_unref);
  if (gst_pad_link(out.get(), sink_) != GST_PAD_LINK_OK) {
    Detach(**next);
    return absl::FailedPreconditionError("Could not relink the stereo sources to the downstream graph");
  }
  if (flush == FlushResult::kStarted) {
    auto* stop = gst_event_new_flush_stop(TRUE);
    gst_structure_set(
        gst_event_writable_structure(stop), "hstream-preserve-playtracker", G_TYPE_BOOLEAN, TRUE, nullptr);
    if (!Flush(sink_, stop, sequence)) {
      Detach(**next);
      return absl::UnavailableError("The downstream graph refused the stereo seek flush-stop");
    }
  }
  if (!gst_element_sync_state_with_parent(bin)) {
    Detach(**next);
    return absl::UnavailableError("Could not start the positioned stereo sources");
  }
  std::lock_guard lock(mutex_);
  source_ = std::move(*next);
  if (interrupts_ != starting_interrupts)
    source_->pump().Interrupt();
  return absl::OkStatus();
}
} // namespace hm::program
