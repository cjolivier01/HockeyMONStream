#include "BatchRepeat.h"

#include <set>

#include "gst-nvevent.h"
#include "gstnvdsmeta.h"
#include "hstream/src/libs/common/DecodedFrameSequenceMeta.h"

namespace {

struct BatchRepeat {
  GstElement element;
  GstPad* src;
  GstBufferPool* headers;
  guint sources;
  gint fps_n, fps_d;
  // Written by the sink before starting the task, released only after joining
  // it. No streaming lock is held on the upstream pad while generating frames.
  GstBuffer* seed;
  guint64 emitted;
};
using BatchRepeatClass = GstElementClass;
G_DEFINE_TYPE(BatchRepeat, batch_repeat, GST_TYPE_ELEMENT)

GstStaticPadTemplate sink_template =
    GST_STATIC_PAD_TEMPLATE("sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS("video/x-raw(ANY)"));
GstStaticPadTemplate src_template =
    GST_STATIC_PAD_TEMPLATE("src", GST_PAD_SRC, GST_PAD_ALWAYS, GST_STATIC_CAPS("video/x-raw(ANY)"));

bool complete(GstBuffer* input, guint expected) {
  auto* batch = gst_buffer_get_nvds_batch_meta(input);
  if (!batch || batch->num_frames_in_batch != expected || batch->max_frames_in_batch < expected ||
      !gst_buffer_n_memory(input))
    return false;
  std::set<guint> sources;
  for (auto* link = batch->frame_meta_list; link; link = link->next) {
    auto* frame = static_cast<NvDsFrameMeta*>(link->data);
    if (!frame || frame->frame_num < 0 || !sources.insert(frame->source_id).second)
      return false;
  }
  return sources.size() == expected;
}

bool fill(BatchRepeat* self, GstBuffer* output) {
  GstBuffer* input = self->seed;
  // COPY_MEMORY can silently copy an allocation. Reference its blocks directly
  // and pin the pool buffer until even the last downstream copy is finished.
  for (guint i = 0; i < gst_buffer_n_memory(input); ++i) {
    GstMemory* memory = gst_buffer_peek_memory(input, i);
    if (!gst_memory_lock(memory, GST_LOCK_FLAG_EXCLUSIVE))
      return false;
    gst_buffer_append_memory(output, gst_memory_ref(memory));
    gst_memory_unlock(memory, GST_LOCK_FLAG_EXCLUSIVE);
  }
  if (!gst_buffer_copy_into(output, input, GST_BUFFER_COPY_METADATA, 0, -1) ||
      !gst_buffer_add_parent_buffer_meta(output, input))
    return false;
  auto* batch = gst_buffer_get_nvds_batch_meta(output);
  if (!batch || batch == gst_buffer_get_nvds_batch_meta(input) || batch->num_frames_in_batch != self->sources)
    return false;

  const guint64 index = self->emitted;
  const auto time_at = [self](guint64 i) { return gst_util_uint64_scale(i, GST_SECOND * self->fps_d, self->fps_n); };
  const auto elapsed = time_at(index);
  for (auto* link = batch->frame_meta_list; link; link = link->next) {
    auto* frame = static_cast<NvDsFrameMeta*>(link->data);
    if (index > static_cast<guint64>(G_MAXINT - frame->frame_num) || !hm::advance_decoded_frame_sequence(frame, index))
      return false;
    frame->frame_num += index;
    frame->buf_pts = GST_CLOCK_TIME_IS_VALID(frame->buf_pts) ? frame->buf_pts + elapsed : elapsed;
  }
  GST_BUFFER_PTS(output) = GST_BUFFER_PTS_IS_VALID(input) ? GST_BUFFER_PTS(input) + elapsed : elapsed;
  GST_BUFFER_DTS(output) = GST_CLOCK_TIME_NONE;
  GST_BUFFER_DURATION(output) = time_at(index + 1) - elapsed;
  GST_BUFFER_OFFSET(output) = index;
  GST_BUFFER_OFFSET_END(output) = index + 1;
  if (index)
    GST_BUFFER_FLAG_UNSET(output, GST_BUFFER_FLAG_DISCONT);
  return true;
}

void repeat(gpointer data) {
  auto* self = static_cast<BatchRepeat*>(data);
  GstBuffer* buffer = nullptr;
  auto flow = gst_buffer_pool_acquire_buffer(self->headers, &buffer, nullptr);
  if (flow == GST_FLOW_OK) {
    if (fill(self, buffer)) {
      flow = gst_pad_push(self->src, buffer);
    } else {
      gst_buffer_unref(buffer);
      flow = GST_FLOW_ERROR;
    }
  }
  if (flow == GST_FLOW_OK) {
    ++self->emitted;
    return;
  }
  gst_pad_pause_task(self->src);
  if (flow == GST_FLOW_EOS)
    gst_pad_push_event(self->src, gst_event_new_eos());
  else if (flow != GST_FLOW_FLUSHING)
    GST_ELEMENT_ERROR(self, STREAM, FAILED, ("Cannot repeat batch"), ("%s", gst_flow_get_name(flow)));
}

GstFlowReturn chain(GstPad*, GstObject* parent, GstBuffer* input) {
  auto* self = reinterpret_cast<BatchRepeat*>(parent);
  if (self->seed || !complete(input, self->sources)) {
    gst_buffer_unref(input);
    GST_ELEMENT_ERROR(self, STREAM, FAILED, ("Expected one complete input batch per segment"), (nullptr));
    return GST_FLOW_ERROR;
  }
  self->seed = input;
  self->emitted = 0;
  if (!gst_pad_start_task(self->src, repeat, self, nullptr)) {
    gst_clear_buffer(&self->seed);
    return GST_FLOW_ERROR;
  }
  return GST_FLOW_OK;
}

void stop(BatchRepeat* self) {
  gst_buffer_pool_set_flushing(self->headers, TRUE);
  gst_pad_stop_task(self->src);
  gst_clear_buffer(&self->seed);
}

gboolean event(GstPad* pad, GstObject* parent, GstEvent* event) {
  auto* self = reinterpret_cast<BatchRepeat*>(parent);
  // FLUSH_START must reach a blocked downstream push before we join it.
  // FLUSH_STOP and EOS are serialized with chain, so no new task can race
  // the join. Forward EOS only after the last push has returned.
  const auto type = GST_EVENT_TYPE(event);
  if (type == GST_EVENT_FLUSH_START) {
    gst_buffer_pool_set_flushing(self->headers, TRUE);
  } else if (type == GST_EVENT_FLUSH_STOP || type == GST_EVENT_SEGMENT) {
    stop(self);
    gst_buffer_pool_set_flushing(self->headers, FALSE);
  } else if (type == GST_EVENT_EOS || static_cast<GstNvEventType>(type) == GST_NVEVENT_STREAM_EOS) {
    // The demux can close its output at a stream's end before the mux
    // sends global EOS. A full batch cannot follow even the first such end.
    if (self->seed) {
      stop(self);
      g_print("HSTREAM_BATCH_REPEAT inputs=1 sources=%u outputs=%" G_GUINT64_FORMAT "\n", self->sources, self->emitted);
    }
  }
  return gst_pad_event_default(pad, parent, event);
}

GstStateChangeReturn change_state(GstElement* element, GstStateChange transition) {
  auto* self = reinterpret_cast<BatchRepeat*>(element);
  if (transition == GST_STATE_CHANGE_READY_TO_PAUSED && !gst_buffer_pool_set_active(self->headers, TRUE))
    return GST_STATE_CHANGE_FAILURE;
  if (transition == GST_STATE_CHANGE_PAUSED_TO_READY)
    gst_buffer_pool_set_active(self->headers, FALSE);
  const auto result = GST_ELEMENT_CLASS(batch_repeat_parent_class)->change_state(element, transition);
  if (transition == GST_STATE_CHANGE_PAUSED_TO_READY)
    stop(self);
  return result;
}

void finalize(GObject* object) {
  gst_object_unref(reinterpret_cast<BatchRepeat*>(object)->headers);
  G_OBJECT_CLASS(batch_repeat_parent_class)->finalize(object);
}

void batch_repeat_class_init(BatchRepeatClass* klass) {
  G_OBJECT_CLASS(klass)->finalize = finalize;
  gst_element_class_set_static_metadata(
      klass, "Batch repeater", "Filter/Video", "Repeat a single batch on a new frame clock", "HockeyMON");
  gst_element_class_add_static_pad_template(klass, &sink_template);
  gst_element_class_add_static_pad_template(klass, &src_template);
  klass->change_state = change_state;
}

void batch_repeat_init(BatchRepeat* self) {
  GstPad* sink = gst_pad_new_from_static_template(&sink_template, "sink");
  self->src = gst_pad_new_from_static_template(&src_template, "src");
  GST_PAD_SET_PROXY_CAPS(sink);
  GST_PAD_SET_PROXY_CAPS(self->src);
  GST_PAD_SET_PROXY_ALLOCATION(sink);
  gst_pad_set_chain_function(sink, chain);
  gst_pad_set_event_function(sink, event);
  gst_element_add_pad(GST_ELEMENT(self), sink);
  gst_element_add_pad(GST_ELEMENT(self), self->src);
}

} // namespace

GstElement* hm::gst::CreateBatchRepeat(const char* name, guint sources, gint fps_n, gint fps_d) {
  if (!sources || fps_n <= 0 || fps_d <= 0)
    return nullptr;
  auto* self = static_cast<BatchRepeat*>(g_object_new(batch_repeat_get_type(), "name", name, nullptr));
  // An async consumer can accept a push before it finishes the previous
  // batch. Bound that queue even though all headers share one allocation:
  // one being processed, one ready for the consumer.
  self->headers = gst_buffer_pool_new();
  GstStructure* config = gst_buffer_pool_get_config(self->headers);
  gst_buffer_pool_config_set_params(config, nullptr, 0, 0, 2);
  if (!gst_buffer_pool_set_config(self->headers, config)) {
    gst_object_unref(self);
    return nullptr;
  }
  self->sources = sources;
  self->fps_n = fps_n;
  self->fps_d = fps_d;
  return GST_ELEMENT(self);
}
