#include "ScoreboardObserver.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>

#include "hstream/src/libs/program/ScoreboardReadingProperty.h"

namespace {
using hm::scoreboard::Observer;
void Check(bool ok, const char* message) {
  if (!ok) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}

uint64_t DevicePoolBytes() {
  uint64_t bytes = 0;
#ifdef HSTREAM_USE_HIP
  hipMemPool_t pool;
  Check(
      hipDeviceGetMemPool(&pool, 0) == hipSuccess &&
          hipMemPoolGetAttribute(pool, hipMemPoolAttrUsedMemCurrent, &bytes) == hipSuccess,
      "Cannot measure HIP allocations");
#else
  cudaMemPool_t pool;
  Check(
      cudaDeviceGetMemPool(&pool, 0) == cudaSuccess &&
          cudaMemPoolGetAttribute(pool, cudaMemPoolAttrUsedMemCurrent, &bytes) == cudaSuccess,
      "Cannot measure CUDA allocations");
#endif
  return bytes;
}

void StopWhileAnotherStreamIsBusy(GstElement* pipeline) {
  struct Work {
    std::promise<void> started, resume;
    std::promise<bool> stopped_first;
  } work;
  cudaStream_t other;
  Check(cudaStreamCreateWithFlags(&other, cudaStreamNonBlocking) == cudaSuccess, "Cannot create independent stream");
  Check(
      cudaLaunchHostFunc(
          other,
          [](void* data) {
            auto& work = *static_cast<Work*>(data);
            work.started.set_value();
            work.stopped_first.set_value(
                work.resume.get_future().wait_for(std::chrono::seconds(5)) == std::future_status::ready);
          },
          &work) == cudaSuccess,
      "Cannot queue independent work");
  work.started.get_future().wait();
  const auto stopped = gst_element_set_state(pipeline, GST_STATE_NULL);
  work.resume.set_value();
  Check(work.stopped_first.get_future().get(), "Stopping the observer waited for an unrelated GPU stream");
  Check(stopped != GST_STATE_CHANGE_FAILURE, "Cannot stop observer");
  Check(
      cudaStreamSynchronize(other) == cudaSuccess && cudaStreamDestroy(other) == cudaSuccess,
      "Cannot finish independent work");
}

void ObserveStream(bool record) {
  constexpr int width = 24, height = 48;
  const std::string layout = R"({"schema":"hstream-scoreboard-layout-v1","name":"fixture","size":[24,48],
    "fields":{"period":{"number":{"digits":[[0,0,24,48]]}}}})";
  hm::scoreboard::ReadingSettings settings{hm::scoreboard::DisplayMode::kNone, layout, 10};
  settings.record_timeline = record;
  hm::scoreboard::ObserverPtr observer;
  if (record) {
    const auto encoded = hm::program::EncodeReadingProperty(settings);
    auto* element =
        gst_element_factory_make_full("hmscoreboardobserve", "scoreboard-readings", encoded.c_str(), nullptr);
    Check(element != nullptr, "Cannot construct observer by factory name");
    observer.reset(reinterpret_cast<Observer*>(gst_object_ref_sink(element)));
  } else {
    auto created = Observer::Create(settings);
    Check(created.ok(), "Cannot configure observer");
    observer = std::move(*created);
  }
  auto* element = GST_ELEMENT(observer.get());
  auto* pipeline = gst_pipeline_new(nullptr);
  Check(gst_bin_add(GST_BIN(pipeline), element), "Cannot add observer");
  auto* bus = gst_element_get_bus(pipeline);
  auto* pad = gst_element_get_static_pad(element, "sink");
  Check(gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE, "Cannot start observer");
  Check(gst_pad_send_event(pad, gst_event_new_stream_start("board")), "Stream rejected");
  auto* caps = gst_caps_from_string("application/x-hstream-scoreboard-frame");
  Check(gst_pad_send_event(pad, gst_event_new_caps(caps)), "Caps rejected");
  gst_caps_unref(caps);
  GstSegment segment;
  gst_segment_init(&segment, GST_FORMAT_TIME);
  Check(gst_pad_send_event(pad, gst_event_new_segment(&segment)), "Segment rejected");

  cudaStream_t stream{};
  void* pixels{};
  Check(cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking) == cudaSuccess, "Cannot create GPU stream");
  Check(cudaMallocAsync(&pixels, width * height * 4, stream) == cudaSuccess, "Cannot allocate board");
  Check(cudaMemsetAsync(pixels, 0, width * height * 4, stream) == cudaSuccess, "Cannot fill board");
  hm::scoreboard::BoardFrame frame{
      {pixels, nullptr, width * 4, 0, width, height, hm::gpu::PixelFormat::kRgba8},
      {{{0, 0}, {23, 0}, {23, 47}, {0, 47}}},
      {},
      stream,
      0};
  {
    bool released = false;
    auto* buffer = gst_buffer_new();
    gst_mini_object_weak_ref(
        GST_MINI_OBJECT(buffer), [](gpointer data, GstMiniObject*) { *static_cast<bool*>(data) = true; }, &released);
    auto ambiguous = frame;
    ambiguous.stream = nullptr;
    Check(!hm::scoreboard::AttachBoardFrame(buffer, ambiguous), "Accepted an implicit pad stream");
#ifdef HSTREAM_USE_HIP
    ambiguous.stream = hipStreamPerThread;
#else
    ambiguous.stream = cudaStreamPerThread;
#endif
    Check(!hm::scoreboard::AttachBoardFrame(buffer, ambiguous), "Accepted a thread-local pad stream");
    Check(hm::scoreboard::AttachBoardFrame(buffer, frame), "Cannot attach frame owner");
    auto* copy = gst_buffer_copy(buffer);
    gst_buffer_unref(buffer);
    Check(copy && !released, "Copied view lost its source owner");
    gst_buffer_unref(copy);
    Check(released, "Copied view leaked its source owner");
  }
  auto send = [&](GstClockTime time, bool toned, bool publishes) {
    auto* buffer = gst_buffer_new();
    GST_BUFFER_PTS(buffer) = time;
    frame.toned = toned;
    Check(hm::scoreboard::AttachBoardFrame(buffer, frame), "Cannot attach GPU frame");
    auto* copy = gst_buffer_copy(buffer);
    gst_buffer_unref(buffer);
    Check(copy && gst_pad_chain(pad, copy) == GST_FLOW_OK, "Cannot consume copied board view");
    auto* msg = gst_bus_pop_filtered(bus, GST_MESSAGE_ELEMENT);
    Check(bool(msg) == (record && publishes), "Unexpected reading message count");
    if (msg) {
      auto* s = gst_message_get_structure(msg);
      Check(
          gst_structure_has_name(s, "hstream-scoreboard-reading") && observer->latest() &&
              observer->latest()->JsonLine() == gst_structure_get_string(s, "reading"),
          "Wrong reading on bus");
      gst_message_unref(msg);
    }
  };
  Check(cudaStreamSynchronize(stream) == cudaSuccess, "Cannot finish preparing the board");
  const auto producer_bytes = DevicePoolBytes();
  send(GST_SECOND, false, true);
  if (record) {
    auto* temporary = g_dir_make_tmp("scoreboard-observer-XXXXXX", nullptr);
    Check(temporary != nullptr, "Cannot create private layout directory");
    const std::filesystem::path dir(temporary);
    g_free(temporary);
    const auto path = dir / "selected-layout.json";
    const auto renamed = std::string(layout).replace(layout.find("period"), 6, "home_score");
    std::ofstream(path) << R"({"generation":"7","key":"managed:new","alignment":{},"profile":)" << renamed << '}';
    g_setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", dir.c_str(), TRUE);
    hm::scoreboard::ObserverPtr live;
    Check(!Observer::ApplyEditorLayout(6, settings, live) && !live, "A different pause adopted the layout");
    Check(Observer::ApplyEditorLayout(7, settings, live), "Could not enable the reader during playback");
    Check(
        live->ObserveOnDevice(frame, GST_SECOND, nullptr).ok() && live->latest()->fields.count("home_score") &&
            settings.layout_key == "managed:new",
        "The resumed GPU reader did not use the saved boxes");
    std::ofstream(path) << "invalid";
    Check(
        !Observer::ApplyEditorLayout(7, settings, live) && live->latest()->fields.count("home_score"),
        "A rejected save discarded the running reader");
    std::filesystem::remove(path);
    std::filesystem::remove(dir);
    g_unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
  }
  Check(DevicePoolBytes() > producer_bytes, "Reader did not use the measured device pool");
  send(GST_SECOND + GST_MSECOND, false, false);
  Check(observer->reads() == 1 && observer->latest()->time_ns == GST_SECOND, "Repeated a read between due frames");
  send(2 * GST_SECOND, true, false);
  Check(!observer->latest() && observer->reads() == 1, "Kept a score from a toned frame");
  send(3 * GST_SECOND, false, true);
  Check(
      gst_pad_send_event(pad, gst_event_new_flush_start()) && gst_pad_send_event(pad, gst_event_new_flush_stop(TRUE)),
      "Could not flush");
  Check(!observer->latest(), "Flush kept the previous score");
  Check(gst_pad_send_event(pad, gst_event_new_segment(&segment)), "Seek segment rejected");
  send(0, false, true);
  Check(observer->reads() == 3 && observer->latest()->time_ns == 0, "Seek did not publish the first eligible frame");
  StopWhileAnotherStreamIsBusy(pipeline);
  Check(!observer->latest(), "Stop kept the previous score");
  Check(DevicePoolBytes() == producer_bytes, "Stopped observer kept its device workspace");
  // Reuse the very same sink on a new stream. Use a second device when available.
  Check(
      cudaFreeAsync(pixels, stream) == cudaSuccess && cudaStreamDestroy(stream) == cudaSuccess,
      "Cannot release first board");
  int devices;
  Check(cudaGetDeviceCount(&devices) == cudaSuccess, "Cannot enumerate GPUs");
  frame.device = devices > 1 ? 1 : 0;
  Check(
      cudaSetDevice(frame.device) == cudaSuccess &&
          cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking) == cudaSuccess,
      "Cannot start the replacement stream");
  Check(
      cudaMallocAsync(&pixels, width * height * 4, stream) == cudaSuccess &&
          cudaMemsetAsync(pixels, 0, width * height * 4, stream) == cudaSuccess,
      "Cannot allocate replacement board");
  frame.image.plane0 = pixels;
  frame.stream = stream;
  Check(cudaSetDevice(0) == cudaSuccess, "Cannot select consumer device");
  Check(gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE, "Cannot restart observer");
  Check(gst_pad_send_event(pad, gst_event_new_stream_start("second-board")), "Restart stream rejected");
  caps = gst_caps_from_string("application/x-hstream-scoreboard-frame");
  Check(gst_pad_send_event(pad, gst_event_new_caps(caps)), "Restart caps rejected");
  gst_caps_unref(caps);
  Check(gst_pad_send_event(pad, gst_event_new_segment(&segment)), "Restart segment rejected");
  send(0, false, true);
  int current;
  Check(cudaGetDevice(&current) == cudaSuccess && current == 0, "Observer changed the consumer's device");
  Check(gst_element_set_state(pipeline, GST_STATE_NULL) != GST_STATE_CHANGE_FAILURE, "Cannot stop restarted sink");
  gst_object_unref(pad);
  gst_object_unref(bus);
  gst_object_unref(pipeline);
  Check(cudaSetDevice(frame.device) == cudaSuccess, "Cannot retire replacement board");
  Check(
      cudaFreeAsync(pixels, stream) == cudaSuccess && cudaStreamDestroy(stream) == cudaSuccess, "Cannot release board");
  Check(cudaSetDevice(0) == cudaSuccess, "Cannot restore test device");
}
} // namespace
int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  ObserveStream(false);
  ObserveStream(true);
}
