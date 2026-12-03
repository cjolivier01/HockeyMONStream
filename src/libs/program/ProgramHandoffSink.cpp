#include "hstream/src/libs/program/ProgramHandoffSink.h"

#include <gst/base/gstbasesink.h>

namespace {
struct ProgramHandoffSink {
  GstBaseSink parent;
  GMutex mutex;
  GCond changed;
  GQueue events;
  guint max_pending_events;
  bool failed;
  GstFlowReturn reader_terminal;
  // Render owns this reference until Take takes its own or unlock parks it.
  GstBuffer* offered;
  guint64 interrupts;
  bool wake_pending;
  bool active;
  bool flushing;
  bool unlocking;
};
struct ProgramHandoffSinkClass {
  GstBaseSinkClass parent;
};

G_DEFINE_TYPE(ProgramHandoffSink, program_handoff_sink, GST_TYPE_BASE_SINK)

void Interrupt(ProgramHandoffSink* sink) {
  ++sink->interrupts;
  sink->wake_pending = true;
  g_cond_broadcast(&sink->changed);
}

void ClearEvents(ProgramHandoffSink* sink) {
  while (auto* event = static_cast<GstEvent*>(g_queue_pop_head(&sink->events)))
    gst_event_unref(event);
}

gboolean Unlock(GstBaseSink* base) {
  auto* sink = reinterpret_cast<ProgramHandoffSink*>(base);
  g_mutex_lock(&sink->mutex);
  sink->unlocking = true;
  Interrupt(sink);
  g_mutex_unlock(&sink->mutex);
  return TRUE;
}

gboolean UnlockStop(GstBaseSink* base) {
  auto* sink = reinterpret_cast<ProgramHandoffSink*>(base);
  g_mutex_lock(&sink->mutex);
  sink->unlocking = false;
  g_cond_broadcast(&sink->changed);
  g_mutex_unlock(&sink->mutex);
  return TRUE;
}

GstFlowReturn Preroll(GstBaseSink* base, GstBuffer*) {
  auto* sink = reinterpret_cast<ProgramHandoffSink*>(base);
  g_mutex_lock(&sink->mutex);
  const auto result = sink->reader_terminal;
  g_mutex_unlock(&sink->mutex);
  return result;
}

GstFlowReturn Render(GstBaseSink* base, GstBuffer* buffer) {
  auto* sink = reinterpret_cast<ProgramHandoffSink*>(base);
  for (;;) {
    g_mutex_lock(&sink->mutex);
    if (sink->failed || sink->reader_terminal != GST_FLOW_OK) {
      const auto end = sink->reader_terminal != GST_FLOW_OK ? sink->reader_terminal : GST_FLOW_ERROR;
      g_mutex_unlock(&sink->mutex);
      return end;
    }
    if (!sink->unlocking) {
      sink->offered = buffer;
      g_cond_broadcast(&sink->changed);
      while (sink->offered && !sink->unlocking && sink->reader_terminal == GST_FLOW_OK)
        g_cond_wait(&sink->changed, &sink->mutex);
      if (!sink->offered) {
        g_mutex_unlock(&sink->mutex);
        return GST_FLOW_OK;
      }
      if (sink->reader_terminal != GST_FLOW_OK) {
        sink->offered = nullptr;
        const auto end = sink->reader_terminal;
        g_mutex_unlock(&sink->mutex);
        return end;
      }
      sink->offered = nullptr;
    }
    g_mutex_unlock(&sink->mutex);
    // The base class waits for this render callback to yield its preroll
    // lock. It decides whether to retry the exact buffer or withdraw it.
    const auto result = gst_base_sink_wait_preroll(base);
    if (result != GST_FLOW_OK)
      return result;
  }
}

gboolean Event(GstBaseSink* base, GstEvent* event) {
  auto* sink = reinterpret_cast<ProgramHandoffSink*>(base);
  const auto type = GST_EVENT_TYPE(event);
  if (type == GST_EVENT_FLUSH_START) {
    g_mutex_lock(&sink->mutex);
    sink->flushing = true;
    g_mutex_unlock(&sink->mutex);
  }
  if (GST_EVENT_IS_SERIALIZED(event) && type != GST_EVENT_FLUSH_STOP) {
    // Serialized events share the pad stream lock and cannot overtake a
    // buffer. Waiting for the reader here would deadlock control callbacks.
    g_mutex_lock(&sink->mutex);
    const bool overflow = !sink->failed && sink->reader_terminal == GST_FLOW_OK && sink->active && !sink->flushing &&
        sink->events.length >= sink->max_pending_events;
    if (overflow) {
      sink->failed = true;
      ClearEvents(sink);
      Interrupt(sink);
    }
    const bool failed = sink->failed || sink->reader_terminal != GST_FLOW_OK;
    g_mutex_unlock(&sink->mutex);
    if (failed) {
      if (overflow)
        GST_ELEMENT_ERROR(
            base,
            STREAM,
            FAILED,
            ("Program handoff exceeded its pending event budget"),
            ("limit %u, event %s", sink->max_pending_events, GST_EVENT_TYPE_NAME(event)));
      gst_event_unref(event);
      return FALSE;
    }
  }
  GstEvent* serialized = GST_EVENT_IS_SERIALIZED(event) ? gst_event_ref(event) : nullptr;
  auto* parent = GST_BASE_SINK_CLASS(program_handoff_sink_parent_class);
  const gboolean accepted = parent->event(base, event);
  if (serialized) {
    g_mutex_lock(&sink->mutex);
    if (type == GST_EVENT_FLUSH_STOP && accepted) {
      ClearEvents(sink);
      sink->flushing = false;
    }
    if (accepted && sink->active && !sink->flushing && !sink->failed && sink->reader_terminal == GST_FLOW_OK) {
      g_queue_push_tail(&sink->events, serialized);
      g_cond_broadcast(&sink->changed);
    } else {
      gst_event_unref(serialized);
    }
    g_mutex_unlock(&sink->mutex);
  }
  return accepted;
}

GstStateChangeReturn ChangeState(GstElement* element, GstStateChange change) {
  auto* sink = reinterpret_cast<ProgramHandoffSink*>(element);
  if (change == GST_STATE_CHANGE_READY_TO_PAUSED || change == GST_STATE_CHANGE_PAUSED_TO_READY) {
    g_mutex_lock(&sink->mutex);
    sink->active = change == GST_STATE_CHANGE_READY_TO_PAUSED;
    sink->flushing = false;
    if (sink->active) {
      sink->failed = false;
      g_cond_broadcast(&sink->changed);
    } else {
      ClearEvents(sink);
      Interrupt(sink);
    }
    g_mutex_unlock(&sink->mutex);
  }
  return GST_ELEMENT_CLASS(program_handoff_sink_parent_class)->change_state(element, change);
}

void Finalize(GObject* object) {
  auto* sink = reinterpret_cast<ProgramHandoffSink*>(object);
  ClearEvents(sink);
  g_cond_clear(&sink->changed);
  g_mutex_clear(&sink->mutex);
  G_OBJECT_CLASS(program_handoff_sink_parent_class)->finalize(object);
}

void program_handoff_sink_class_init(ProgramHandoffSinkClass* klass) {
  auto* element = GST_ELEMENT_CLASS(klass);
  gst_element_class_set_static_metadata(
      element, "Program branch handoff", "Sink/Video", "Pass branch buffers to the VA output owner", "HStream");
  static GstStaticPadTemplate pad = GST_STATIC_PAD_TEMPLATE(
      "sink",
      GST_PAD_SINK,
      GST_PAD_ALWAYS,
      GST_STATIC_CAPS("video/x-raw(memory:NVMM),format=(string){RGBA,RGB10A2_LE,BGR10A2_LE}"));
  gst_element_class_add_static_pad_template(element, &pad);
  element->change_state = ChangeState;
  auto* base = GST_BASE_SINK_CLASS(klass);
  base->preroll = Preroll;
  base->render = Render;
  base->event = Event;
  base->unlock = Unlock;
  base->unlock_stop = UnlockStop;
  G_OBJECT_CLASS(klass)->finalize = Finalize;
}

void program_handoff_sink_init(ProgramHandoffSink* sink) {
  g_mutex_init(&sink->mutex);
  g_cond_init(&sink->changed);
  g_queue_init(&sink->events);
  auto* base = GST_BASE_SINK(sink);
  gst_base_sink_set_last_sample_enabled(base, FALSE);
  gst_base_sink_set_sync(base, FALSE);
  gst_base_sink_set_drop_out_of_segment(base, FALSE);
}
} // namespace

namespace hm::program {
GstElement* NewProgramHandoffSink(guint max_pending_events) {
  g_return_val_if_fail(max_pending_events > 0, nullptr);
  auto* sink = static_cast<ProgramHandoffSink*>(g_object_new(program_handoff_sink_get_type(), nullptr));
  sink->max_pending_events = max_pending_events;
  return GST_ELEMENT(sink);
}

namespace {
GstFlowReturn Read(GstElement* element, bool wait_for_activity, GstMiniObject** item) {
  auto* sink = reinterpret_cast<ProgramHandoffSink*>(element);
  g_mutex_lock(&sink->mutex);
  const auto before = sink->interrupts;
  *item = nullptr;
  while (!sink->failed && sink->reader_terminal == GST_FLOW_OK && before == sink->interrupts && !sink->wake_pending) {
    if (sink->active && !sink->flushing && !sink->unlocking) {
      if (auto* event = static_cast<GstEvent*>(g_queue_pop_head(&sink->events))) {
        *item = GST_MINI_OBJECT_CAST(event);
        break;
      }
      if (sink->offered) {
        *item = GST_MINI_OBJECT_CAST(gst_buffer_ref(sink->offered));
        sink->offered = nullptr;
        g_cond_broadcast(&sink->changed);
        break;
      }
    } else if (!wait_for_activity)
      break;
    g_cond_wait(&sink->changed, &sink->mutex);
  }
  sink->wake_pending = false;
  const auto result = sink->reader_terminal != GST_FLOW_OK ? sink->reader_terminal
      : sink->failed                                       ? GST_FLOW_ERROR
      : *item                                              ? GST_FLOW_OK
                                                           : GST_FLOW_FLUSHING;
  g_mutex_unlock(&sink->mutex);
  return result;
}
} // namespace

GstMiniObject* TakeProgramHandoff(GstElement* element) {
  GstMiniObject* item;
  Read(element, false, &item);
  return item;
}

GstFlowReturn WaitProgramHandoff(GstElement* element, GstMiniObject** item) {
  return Read(element, true, item);
}

void EndProgramHandoff(GstElement* element, GstFlowReturn terminal, const char* error) {
  g_return_if_fail(terminal == GST_FLOW_ERROR || terminal == GST_FLOW_FLUSHING || terminal == GST_FLOW_EOS);
  auto* sink = reinterpret_cast<ProgramHandoffSink*>(element);
  g_mutex_lock(&sink->mutex);
  const bool first = sink->reader_terminal == GST_FLOW_OK;
  if (first) {
    sink->reader_terminal = terminal;
    ClearEvents(sink);
    Interrupt(sink);
  }
  g_mutex_unlock(&sink->mutex);
  // PAUSED may park a producer in GstBaseSink's preroll wait before
  // Render is ever called. A downstream flush wakes the base-class wait,
  // including when terminal state is recorded during the preroll callback.
  // Both event delivery and synchronous bus handlers may re-enter the sink.
  if (first && terminal != GST_FLOW_EOS)
    gst_pad_send_event(GST_BASE_SINK_PAD(sink), gst_event_new_flush_start());
  if (first && terminal == GST_FLOW_ERROR)
    GST_ELEMENT_ERROR(element, STREAM, FAILED, ("Program output branch failed"), ("%s", error ? error : ""));
}

void WakeProgramHandoff(GstElement* element) {
  auto* sink = reinterpret_cast<ProgramHandoffSink*>(element);
  g_mutex_lock(&sink->mutex);
  Interrupt(sink);
  g_mutex_unlock(&sink->mutex);
}
} // namespace hm::program
