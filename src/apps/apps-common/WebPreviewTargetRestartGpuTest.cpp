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
#include "hstream/src/apps/apps-common/HmGpuPreview.h"
#include "hstream/src/apps/apps-common/PreviewRouteGraph.h"
#include "hstream/src/apps/apps-common/PreviewRouteOwner.h"
#include "hstream/src/apps/apps-common/WebPreviewTarget.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <string>

namespace {
constexpr unsigned kFramesEachStart = 10;
constexpr std::chrono::seconds kPatience{30};

GstPadProbeReturn count(GstPad*, GstPadProbeInfo*, gpointer data) {
  ++*static_cast<std::atomic<unsigned>*>(data);
  return GST_PAD_PROBE_OK;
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
  std::atomic<unsigned> frames{0};
  gst_pad_add_probe(compressed, GST_PAD_PROBE_TYPE_BUFFER, count, &frames, nullptr);
  gst_object_unref(compressed);

  GstBus* bus = gst_element_get_bus(pipeline);
  bool success = owner.select_current("program", 1, {}).status == hm::preview::RouteOwner::Status::kActivated &&
      gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE;
  success = success && encoded(bus, frames, kFramesEachStart);
  const unsigned first = frames;

  // What WebPreviewSession does for a seek: close the route, stop the target,
  // reset it, bring it back to its parent's state, open the route again.
  success = success && owner.select_current("none", 2, {}).status == hm::preview::RouteOwner::Status::kDeactivated &&
      gst_element_set_state(target->bin(), GST_STATE_READY) != GST_STATE_CHANGE_FAILURE;
  take_device_cycles(bus, encoder);
  const auto before_reset = std::chrono::steady_clock::now();
  const bool reset = success && target->ResetMediaEpoch();
  const auto reset_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - before_reset).count();
  const DeviceCycles cycles = take_device_cycles(bus, encoder);
  success = reset && gst_element_sync_state_with_parent(target->bin()) &&
      owner.select_current("program", 3, {}).status == hm::preview::RouteOwner::Status::kActivated;
  const unsigned stopped = frames;
  success = success && encoded(bus, frames, stopped + kFramesEachStart);
  const unsigned second = frames - stopped;

  owner.forget_routes();
  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(bus);
  gst_object_unref(encoder);
  target->RemoveRoute(route);
  gst_object_unref(route);
  target.reset();
  gst_object_unref(pipeline);

  std::cout << "first start encoded=" << first << " reset=" << reset << " reset-ms=" << reset_ms
            << " device closed=" << cycles.closed << " opened=" << cycles.opened << " second start encoded=" << second
            << '\n';
  if (cycles.closed != 1 || cycles.opened != 1) {
    std::cerr << "the target's reset left the encoder's device open: an NVENC context that has encoded was "
                 "started a second time\n";
    success = false;
  }
  return success && first >= kFramesEachStart && second >= kFramesEachStart ? 0 : 1;
}
