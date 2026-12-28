#include "ScoreboardObserver.h"

#include <iostream>
#include <new>

#include "hstream/src/libs/common/GstRegistrationLock.h"
#include "hstream/src/libs/program/ScoreboardReadingProperty.h"

namespace hm::scoreboard {
namespace {
constexpr char kRegistrationLock[] = "hstream-scoreboard-observer-registration-mutex";

struct BoardMeta {
  GstMeta meta;
  BoardFrame frame;
};

const GstMetaInfo* board_meta() {
  static const auto* info = []() -> const GstMetaInfo* {
    GstRegistrationLock lock(kRegistrationLock);
    auto api = g_type_from_name("HmScoreboardFrameAPI");
    if (auto* existing = gst_meta_get_info("HmScoreboardFrame"))
      return existing->api == api && existing->size == sizeof(BoardMeta) ? existing : nullptr;
    if (api || g_type_from_name("HmScoreboardFrame"))
      return nullptr;
    static const char* tags[] = {"memory", nullptr};
    api = gst_meta_api_type_register("HmScoreboardFrameAPI", tags);
    if (!api)
      return nullptr;
    return gst_meta_register(
        api,
        "HmScoreboardFrame",
        sizeof(BoardMeta),
        [](GstMeta* meta, gpointer, GstBuffer*) -> gboolean {
          new (&reinterpret_cast<BoardMeta*>(meta)->frame) BoardFrame{};
          return TRUE;
        },
        nullptr,
        [](GstBuffer* dest, GstMeta* meta, GstBuffer* src, GQuark type, gpointer data) -> gboolean {
          if (!GST_META_TRANSFORM_IS_COPY(type) || static_cast<GstMetaTransformCopy*>(data)->region)
            return FALSE;
          // This is an in-process frame descriptor. Its copy still refers to the source's planes.
          return gst_buffer_add_parent_buffer_meta(dest, src) &&
              AttachBoardFrame(dest, reinterpret_cast<BoardMeta*>(meta)->frame);
        });
  }();
  return info;
}

using HmScoreboardObserver = Observer;
struct HmScoreboardObserverClass {
  GstBaseSinkClass parent;
};
G_DEFINE_TYPE(HmScoreboardObserver, hm_scoreboard_observer, GST_TYPE_BASE_SINK)

GstFlowReturn render(GstBaseSink* sink, GstBuffer* buffer) {
  auto* self = reinterpret_cast<Observer*>(sink);
  const auto* info = board_meta();
  const auto* meta = info ? reinterpret_cast<const BoardMeta*>(gst_buffer_get_meta(buffer, info->api)) : nullptr;
  if (!self->reader || !meta) {
    GST_ELEMENT_ERROR(sink, STREAM, FORMAT, ("Missing scoreboard configuration or GPU frame view"), (nullptr));
    return GST_FLOW_ERROR;
  }
  auto status = self->ObserveOnDevice(meta->frame, GST_BUFFER_PTS(buffer), GST_ELEMENT(sink));
  if (!status.ok()) {
    GST_ELEMENT_ERROR(sink, STREAM, FAILED, ("Scoreboard observation failed"), ("%s", status.ToString().c_str()));
    return GST_FLOW_ERROR;
  }
  return GST_FLOW_OK;
}

void hm_scoreboard_observer_class_init(HmScoreboardObserverClass* klass) {
  auto* sink = GST_BASE_SINK_CLASS(klass);
  sink->start = [](GstBaseSink* sink) -> gboolean {
    if (reinterpret_cast<Observer*>(sink)->reader)
      return TRUE;
    GST_ELEMENT_ERROR(sink, CORE, NEGOTIATION, ("Scoreboard readings must be configured before playback"), (nullptr));
    return FALSE;
  };
  sink->render = render;
  sink->event = [](GstBaseSink* sink, GstEvent* event) -> gboolean {
    if (GST_EVENT_TYPE(event) == GST_EVENT_FLUSH_STOP || GST_EVENT_TYPE(event) == GST_EVENT_SEGMENT)
      reinterpret_cast<Observer*>(sink)->Reset();
    return GST_BASE_SINK_CLASS(hm_scoreboard_observer_parent_class)->event(sink, event);
  };
  sink->stop = [](GstBaseSink* sink) -> gboolean {
    auto* self = reinterpret_cast<Observer*>(sink);
    self->toned_frames = 0;
    if (self->reader) {
      auto status = self->reader->Stop();
      if (!status.ok()) {
        GST_ELEMENT_ERROR(
            sink, RESOURCE, FAILED, ("Cannot release scoreboard GPU workspace"), ("%s", status.ToString().c_str()));
        return FALSE;
      }
    }
    return TRUE;
  };
  auto* object = G_OBJECT_CLASS(klass);
  object->set_property = [](GObject* object, guint id, const GValue* value, GParamSpec* spec) {
    if (id != 1) {
      G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, spec);
      return;
    }
    const char* encoded = g_value_get_string(value);
    if (!encoded)
      return;
    auto settings = program::DecodeReadingProperty(encoded);
    auto status = settings.ok() ? reinterpret_cast<Observer*>(object)->Configure(*settings) : settings.status();
    if (!status.ok())
      GST_ERROR_OBJECT(object, "%s", status.ToString().c_str());
  };
  g_object_class_install_property(
      object,
      1,
      g_param_spec_string(
          "scoreboard-readings",
          "Scoreboard readings",
          "Resolved native scoreboard reading settings",
          nullptr,
          static_cast<GParamFlags>(G_PARAM_WRITABLE | G_PARAM_CONSTRUCT_ONLY | G_PARAM_STATIC_STRINGS)));
  object->finalize = [](GObject* object) {
    delete reinterpret_cast<Observer*>(object)->reader;
    G_OBJECT_CLASS(hm_scoreboard_observer_parent_class)->finalize(object);
  };
  auto* element = GST_ELEMENT_CLASS(klass);
  gst_element_class_set_static_metadata(
      element,
      "Scoreboard observer",
      "Sink/Analyzer",
      "Reads a selected scoreboard from GPU frames at game time",
      "HStream");
  static GstStaticPadTemplate input = GST_STATIC_PAD_TEMPLATE(
      "sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS("application/x-hstream-scoreboard-frame"));
  gst_element_class_add_static_pad_template(element, &input);
}

void hm_scoreboard_observer_init(Observer* self) {
  gst_base_sink_set_sync(&self->parent, FALSE);
  gst_base_sink_set_async_enabled(&self->parent, FALSE);
  gst_base_sink_set_last_sample_enabled(&self->parent, FALSE);
}
} // namespace

bool AttachBoardFrame(GstBuffer* owner, const BoardFrame& frame) {
  // A queue may render on another thread. Per-thread defaults would name the consumer's stream there.
#ifdef HSTREAM_USE_HIP
  const auto thread_default = hipStreamPerThread;
#else
  const auto thread_default = cudaStreamPerThread;
#endif
  if (!frame.stream || frame.stream == thread_default)
    return false;
  const auto* info = board_meta();
  if (!info || !owner || !gst_buffer_is_writable(owner) || gst_buffer_get_meta(owner, info->api))
    return false;
  auto* meta = reinterpret_cast<BoardMeta*>(gst_buffer_add_meta(owner, info, nullptr));
  if (meta)
    meta->frame = frame;
  return meta != nullptr;
}

bool Observer::Register() {
  static const bool registered = [] {
    GstRegistrationLock lock(kRegistrationLock);
    if (auto* factory = gst_element_factory_find("hmscoreboardobserve")) {
      const auto type = gst_element_factory_get_element_type(factory);
      const bool ours = type && g_strcmp0(g_type_name(type), "HmScoreboardObserver") == 0;
      gst_object_unref(factory);
      return ours;
    }
    if (g_type_from_name("HmScoreboardObserver"))
      return false;
    return bool(gst_element_register(nullptr, "hmscoreboardobserve", GST_RANK_NONE, hm_scoreboard_observer_get_type()));
  }();
  return registered;
}

absl::Status Observer::Configure(const ReadingSettings& settings) {
  auto next = settings.CreateReader();
  if (!next.ok())
    return next.status();
  delete reader;
  reader = next->release();
  record = settings.record_timeline;
  return absl::OkStatus();
}

absl::StatusOr<ObserverPtr> Observer::Create(const ReadingSettings& settings) {
  if (!Register())
    return absl::InternalError("Cannot register hmscoreboardobserve");
  ObserverPtr self(reinterpret_cast<Observer*>(gst_element_factory_make("hmscoreboardobserve", nullptr)));
  if (!self)
    return absl::InternalError("Cannot create hmscoreboardobserve");
  gst_object_ref_sink(self.get());
  auto status = self->Configure(settings);
  if (!status.ok())
    return status;
  return self;
}

bool Observer::ApplyEditorLayout(uint64_t pause, ReadingSettings& settings, ObserverPtr& observer) {
  auto next = settings;
  const auto loaded = next.LoadEditorLayout(pause);
  if (loaded.ok() && !*loaded)
    return false;
  auto replacement = loaded.ok() ? Create(next) : absl::StatusOr<ObserverPtr>(loaded.status());
  if (!replacement.ok()) {
    g_printerr("Could not apply the saved scoreboard layout: %s\n", replacement.status().ToString().c_str());
    return false;
  }
  settings.profile = std::move(next.profile);
  settings.layout_key = std::move(next.layout_key);
  settings.alignment = next.alignment;
  observer = std::move(*replacement);
  return true;
}
void Observer::Reset() {
  // A corner change resets the reading while the same run of toned frames continues.
  if (reader)
    reader->Reset();
}

bool Observer::UpdateTone(bool selected, bool toned) {
  if (!selected) {
    toned_frames = 0;
    return false;
  }
  if (toned) {
    reader->Reset();
    if (!toned_frames++)
      std::cout << "Scoreboard readings wait for a frame the stitcher left untoned at their corners\n" << std::flush;
    return false;
  }
  if (toned_frames) {
    std::cout << ("Scoreboard readings resume after " + std::to_string(toned_frames) +
                  (toned_frames == 1 ? " frame" : " frames") + " the stitcher toned at their corners\n")
              << std::flush;
    toned_frames = 0;
  }
  return true;
}

absl::Status Observer::ObserveOnDevice(const BoardFrame& frame, uint64_t time, GstElement* publisher) {
  if (!AcceptPanorama(true, frame.toned))
    return absl::OkStatus();
  int previous;
  auto error = cudaGetDevice(&previous);
  if (error != cudaSuccess)
    return absl::InternalError(cudaGetErrorString(error));
  if (previous != frame.device && (error = cudaSetDevice(frame.device)) != cudaSuccess)
    return absl::InternalError(cudaGetErrorString(error));
  auto status = Observe(frame.image, frame.corners, frame.flip, time, frame.stream, publisher);
  if (previous != frame.device && (error = cudaSetDevice(previous)) != cudaSuccess)
    return absl::InternalError(cudaGetErrorString(error));
  return status;
}

void Observer::Post(const Observation& reading, GstElement* publisher) {
  gst_element_post_message(
      publisher,
      gst_message_new_element(
          GST_OBJECT(publisher),
          gst_structure_new(
              "hstream-scoreboard-reading", "reading", G_TYPE_STRING, reading.JsonLine().c_str(), nullptr)));
}
} // namespace hm::scoreboard
