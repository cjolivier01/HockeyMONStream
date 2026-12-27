// A browser preview's seek stops its target and starts it again while the
// sources are replaced. This runs that sequence on the hardware encoder: the
// program route encodes, is closed, the target goes to READY, is reset, comes
// back and encodes again.
//
// What it guards: while an nvv4l2h264enc's device stays open, libcuvidv4l2.so
// (DeepStream 9.2.0) goes on with the same NVENC context for it. After every
// start the library's per-stream thread calls cuvidv4l2_reconfig_enc() once,
// and from then on that context's encodeConfig points into that thread's
// stack. The thread ends with the stream, and the next start of the device
// writes through the pointer. The target's reset has to close the device.
//
// Without that, the write lands wherever the ended thread's stack was. glibc
// keeps such stacks mapped in a cache, which hides the write. The test's rule
// in BUILD.bazel turns the cache off (GLIBC_TUNABLES), so that the stack is
// unmapped when the thread is joined and the write is a SIGSEGV. The check of
// the encoder's own state changes fails the test where it is run without the
// tunable, or where something else was mapped at that address in between.
//
// It also measures what the target relies on at a start: an encoder that has
// just been opened keys its first access unit whatever it is asked, so the
// target sets no property for that frame, and each start makes one IDR, the
// first access unit, not two. A property set with the first submission is
// taken behind its IDR and keys the second as well, in most runs and not in
// every one (docs/web-preview.md), so a pass here does not show by itself that
// none was set. So is a request the encoder had not taken when it was closed:
// its property outlives the device. A receiver's picture-loss report makes one
// here between the route's closing and the reset, when no access unit leaves
// to take it, and the reset has to withdraw it for the second start to make
// one IDR.
#include "hstream/src/apps/apps-common/HmGpuPreview.h"
#include "hstream/src/apps/apps-common/PreviewRouteGraph.h"
#include "hstream/src/apps/apps-common/PreviewRouteOwner.h"
#include "hstream/src/apps/apps-common/WebPreviewTarget.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {
constexpr unsigned kFramesEachStart = 10;
constexpr std::chrono::seconds kPatience{30};

// The encoder's access units, counted as they leave it, and which of them hold an IDR slice.
struct Units {
  std::atomic<unsigned> all{0};
  std::mutex mutex;
  std::vector<unsigned> keyed;
};
GstPadProbeReturn count(GstPad*, GstPadProbeInfo* info, gpointer data) {
  auto& units = *static_cast<Units*>(data);
  GstBuffer* buffer = GST_PAD_PROBE_INFO_BUFFER(info);
  GstMapInfo map{};
  bool idr = false;
  if (buffer && gst_buffer_map(buffer, &map, GST_MAP_READ)) {
    for (gsize index = 0; index + 3 < map.size && !idr; ++index)
      idr = !map.data[index] && !map.data[index + 1] && map.data[index + 2] == 1 && (map.data[index + 3] & 0x1f) == 5;
    gst_buffer_unmap(buffer, &map);
  }
  {
    std::lock_guard<std::mutex> lock(units.mutex);
    if (idr)
      units.keyed.push_back(units.all);
  }
  ++units.all;
  return GST_PAD_PROBE_OK;
}
// How many of the units from `begin` up to `end` are keyed, and whether the one at `begin` is.
struct Keyed {
  unsigned count{0};
  bool first{false};
};
Keyed keyed(Units& units, unsigned begin, unsigned end) {
  Keyed result;
  std::lock_guard<std::mutex> lock(units.mutex);
  for (const unsigned index : units.keyed)
    if (index >= begin && index < end) {
      ++result.count;
      result.first = result.first || index == begin;
    }
  return result;
}

// Waits for `frames` to reach `wanted`. An error on the bus ends the wait.
bool encoded(GstBus* bus, const std::atomic<unsigned>& frames, unsigned wanted) {
  const auto deadline = std::chrono::steady_clock::now() + kPatience;
  while (frames < wanted && std::chrono::steady_clock::now() < deadline) {
    GstMessage* message = gst_bus_timed_pop_filtered(bus, 10 * GST_MSECOND, GST_MESSAGE_ERROR);
    if (!message)
      continue;
    GError* error = nullptr;
    gchar* debug = nullptr;
    gst_message_parse_error(message, &error, &debug);
    std::cerr << "restart fixture: " << error->message << ' ' << (debug ? debug : "") << '\n';
    g_clear_error(&error);
    g_free(debug);
    gst_message_unref(message);
    return false;
  }
  return frames >= wanted;
}

// What the bus holds of `element`'s own state changes: how often it went from
// READY to NULL and from NULL to READY. Everything else queued is discarded.
struct DeviceCycles {
  unsigned closed{0}, opened{0};
};
// Whether the encoder's request reads back: made and not taken.
bool request_reads(GstElement* encoder) {
  gboolean pending = FALSE;
  g_object_get(encoder, "force-idr", &pending, nullptr);
  return pending != FALSE;
}
DeviceCycles take_device_cycles(GstBus* bus, GstElement* element) {
  DeviceCycles cycles;
  while (GstMessage* message = gst_bus_pop_filtered(bus, GST_MESSAGE_STATE_CHANGED)) {
    GstState from = GST_STATE_VOID_PENDING, to = GST_STATE_VOID_PENDING;
    gst_message_parse_state_changed(message, &from, &to, nullptr);
    if (GST_MESSAGE_SRC(message) == GST_OBJECT_CAST(element)) {
      cycles.closed += from == GST_STATE_READY && to == GST_STATE_NULL;
      cycles.opened += from == GST_STATE_NULL && to == GST_STATE_READY;
    }
    gst_message_unref(message);
  }
  return cycles;
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  if (!hm::gpu_preview::register_elements())
    return 1;
  hm::preview::WebPreviewConfig config;
  config.name = "web-preview";
  config.stream_id = "restart-fixture";
  config.eof_channel = "program";
  config.surface = {640, 360, 30, 1, 8, 0, 3};
  config.conversion_pool_frames = 8;
  config.bitrate = 1000000;
  config.idr_interval = 600;
  config.h264_profile = 0;
  config.encoder_tuning = 3;
  config.rtp_payload = 96;
  config.pending_frames = 64;
  config.pending_events = 4;
  config.presentation_history = 32;
  config.stun_server = "";
  std::string failure;
  GstElement* pipeline = gst_pipeline_new("preview-restart-fixture");
  auto target = hm::preview::WebPreviewTarget::Create(
      config, [](GstBuffer*, const hm::preview::OwnedSurfaceView&) { return true; }, &failure);
  if (!pipeline || !target) {
    std::cerr << "GPU target construction failed: " << failure << '\n';
    return 1;
  }
  if (!gst_bin_add(GST_BIN(pipeline), target->bin()) || !target->DetachPeer(1))
    return 1;

  // One live camera stand-in that runs for the whole test, as the processing
  // graph does across a seek: its preview tap is closed, never stopped.
  GError* error = nullptr;
  GstElement* source = gst_parse_bin_from_description(
      "videotestsrc is-live=true pattern=smpte ! video/x-raw,format=RGBA,width=64,height=64,framerate=30/1 ! "
      "nvvideoconvert gpu-id=0 nvbuf-memory-type=2 output-buffers=8 ! video/x-raw(memory:NVMM),format=RGBA ! "
      "tee name=tap ! queue ! fakesink sync=false async=false",
      FALSE,
      &error);
  if (!source || error) {
    std::cerr << "GPU source fixture failed: " << (error ? error->message : "missing element") << '\n';
    return 1;
  }
  gst_bin_add(GST_BIN(pipeline), source);
  GstPad* route = target->AddRoute("program");
  GstElement* tee = gst_bin_get_by_name(GST_BIN(source), "tap");
  GstElement* ingress = gst_element_factory_make("hmpreviewisolation", "ingress");
  GstElement* drain = gst_element_factory_make("hmpreviewisolation", "drain");
  GstElement* queue = gst_element_factory_make("queue", "preview-queue");
  auto attachment = hm::preview::RouteAttachment::Create(
      {hm::preview::RouteTap::Kind::kExistingTee, source, tee}, {ingress, queue, drain}, route, &failure);
  if (!route || !attachment) {
    std::cerr << "GPU preview tap failed: " << failure << '\n';
    return 1;
  }
  g_object_set(queue, "max-size-buffers", 1u, "max-size-bytes", 0u, "max-size-time", guint64{0}, "leaky", 2, nullptr);
  hm::gpu_preview::set_isolation_failure_peer(drain, ingress);
  hm::preview::RouteOwner owner;
  owner.initialize_selection("none", 0);
  std::uint64_t generation = 0;
  if (!attachment->Commit([&] {
        return owner.register_route(
            "program",
            {
                [ingress](bool active, std::uint64_t operation) {
                  hm::gpu_preview::set_isolation_active(ingress, active, operation);
                },
                [drain](bool active, std::uint64_t operation) {
                  hm::gpu_preview::set_isolation_active(drain, active, operation);
                },
                [&, ingress, drain] {
                  return hm::gpu_preview::isolation_active(ingress) && hm::gpu_preview::isolation_active(drain) &&
                      target->Active(route, generation);
                },
                [&](std::uint64_t operation) {
                  generation = operation;
                  target->Select(route, operation);
                },
                [&](std::uint64_t operation) {
                  generation = operation;
                  return target->Select(route, operation);
                },
                [&](std::uint64_t operation) { return target->Select(nullptr, operation); },
            });
      }))
    return 1;
  gst_object_unref(tee);

  GstElement* encoder = gst_bin_get_by_name(GST_BIN(target->bin()), "encoder");
  GstPad* compressed = encoder ? gst_element_get_static_pad(encoder, "src") : nullptr;
  if (!compressed)
    return 1;
  Units units;
  const std::atomic<unsigned>& frames = units.all;
  gst_pad_add_probe(compressed, GST_PAD_PROBE_TYPE_BUFFER, count, &units, nullptr);
  gst_object_unref(compressed);

  GstBus* bus = gst_element_get_bus(pipeline);
  bool success = owner.select_current("program", 1, {}).status == hm::preview::RouteOwner::Status::kActivated &&
      gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE;
  success = success && encoded(bus, frames, kFramesEachStart);
  const unsigned first = frames;

  // What WebPreviewSession does for a seek: close the route, stop the target,
  // reset it, bring it back to its parent's state, open the route again.
  success = success && owner.select_current("none", 2, {}).status == hm::preview::RouteOwner::Status::kDeactivated;
  // With the route closed the encoder comes to rest: no access unit for 200 ms.
  const auto closed = std::chrono::steady_clock::now();
  unsigned resting = frames;
  for (auto quiet = closed; success && std::chrono::steady_clock::now() - quiet < std::chrono::milliseconds(200);) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    if (frames != resting) {
      resting = frames;
      quiet = std::chrono::steady_clock::now();
    }
    success = std::chrono::steady_clock::now() - closed < kPatience;
  }
  // A receiver reports a lost picture now. The target answers by setting the
  // encoder's property, and the encoder, which takes a request when an access
  // unit leaves it, keeps this one: it reads back until the reset.
  const auto requests_at_rest = target->counters().keyframe_requests;
  const bool reported =
      success &&
      gst_element_send_event(
          target->endpoint(),
          gst_event_new_custom(
              GST_EVENT_CUSTOM_UPSTREAM,
              gst_structure_new(
                  "GstForceKeyUnit", "ssrc", G_TYPE_UINT, 1u, "all-headers", G_TYPE_BOOLEAN, FALSE, nullptr)));
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  const bool request_kept = reported && target->counters().keyframe_requests == requests_at_rest + 1 &&
      request_reads(encoder) && frames == resting;
  success = success && gst_element_set_state(target->bin(), GST_STATE_READY) != GST_STATE_CHANGE_FAILURE;
  const bool request_at_ready = request_reads(encoder);
  take_device_cycles(bus, encoder);
  const auto before_reset = std::chrono::steady_clock::now();
  const bool reset = success && target->ResetMediaEpoch();
  const auto reset_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - before_reset).count();
  const bool request_after_reset = request_reads(encoder);
  const DeviceCycles cycles = take_device_cycles(bus, encoder);
  // Where the second start begins is read before the route is opened: a
  // thread held up after that could count the start's first access unit as
  // the first start's.
  const unsigned stopped = frames;
  success = reset && gst_element_sync_state_with_parent(target->bin()) &&
      owner.select_current("program", 3, {}).status == hm::preview::RouteOwner::Status::kActivated;
  success = success && encoded(bus, frames, stopped + kFramesEachStart);
  const unsigned second = frames - stopped;
  // Each start's first ten access units.
  const Keyed first_start = keyed(units, 0, kFramesEachStart);
  const Keyed second_start = keyed(units, stopped, stopped + kFramesEachStart);
  const auto counters = target->counters();

  owner.forget_routes();
  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(bus);
  gst_object_unref(encoder);
  target->RemoveRoute(route);
  gst_object_unref(route);
  target.reset();
  gst_object_unref(pipeline);

  std::cout << "first start encoded=" << first << " first-unit-idr=" << first_start.first
            << " idr=" << first_start.count << " reset=" << reset << " reset-ms=" << reset_ms
            << " request-at-rest=" << request_kept << " at-ready=" << request_at_ready
            << " after-reset=" << request_after_reset << " device closed=" << cycles.closed
            << " opened=" << cycles.opened << " second start encoded=" << second
            << " first-unit-idr=" << second_start.first << " idr=" << second_start.count
            << " IDR-requests=" << counters.keyframe_requests << " carrier-frames=" << counters.carrier_frames << '\n';
  if (cycles.closed != 1 || cycles.opened != 1) {
    std::cerr << "the target's reset left the encoder's device open: an NVENC context that has encoded was "
                 "started a second time\n";
    success = false;
  }
  if (!first_start.first || !second_start.first) {
    std::cerr << "an opened encoder's first access unit was not an IDR: the target sets no property for a start's "
                 "first frame on that premise\n";
    success = false;
  }
  if (!request_kept || !request_at_ready) {
    // An access unit that left between the report and READY would have taken
    // the request, and the reset would have had nothing to withdraw.
    std::cerr << "a picture-loss report with the route closed did not leave the encoder one request that reads "
                 "back until the target was at READY: the second start is then no test of the reset's withdrawal\n";
    success = false;
  }
  if (request_after_reset) {
    std::cerr << "the encoder's request still reads back after the reset: its property outlives the device, and "
                 "the reset did not withdraw it\n";
    success = false;
  }
  if (first_start.count != 1 || second_start.count != 1) {
    std::cerr << "a start did not make one IDR among its first access units: a property set with the encoder's "
                 "first submission, or a request that outlived the reset, keys the second as well\n";
    success = false;
  }
  return success && first >= kFramesEachStart && second >= kFramesEachStart ? 0 : 1;
}
