#include "hstream/src/libs/gpu/vaapi/VaStereoSourcePump.h"

#include <gst/app/gstappsink.h>
#include <gst/app/gstappsrc.h>
#include <hip/hip_runtime_api.h>

#include <future>
#include <optional>
#include <thread>

#include "hstream/src/libs/common/DecodedFrameSequenceMeta.h"
#include "hstream/src/libs/media/TestMp4.h"

namespace {
using hm::media::test::Check;
using namespace std::chrono_literals;

template <typename T>
T Take(absl::StatusOr<T> value) {
  Check(value.ok(), value.status().ToString());
  return std::move(*value);
}

struct Graph {
  GstElement* pipeline = gst_pipeline_new(nullptr);
  std::array<GstElement*, 2> sources{}, sinks{};
  std::array<GstPad*, 2> pads{};
  std::unique_ptr<hm::gpu::VaStereoSourcePump> pump;
  std::atomic<bool> saw_left{false}, right_too_early{false};
  explicit Graph(bool invalid_right = false) {
    for (unsigned i = 0; i < 2; ++i) {
      sources[i] = gst_element_factory_make("appsrc", nullptr);
      sinks[i] = gst_element_factory_make("appsink", nullptr);
      Check(sources[i] && sinks[i], "Missing GStreamer app elements");
      g_object_set(sinks[i], "sync", FALSE, "async", FALSE, "max-buffers", 1u, nullptr);
      gst_bin_add_many(GST_BIN(pipeline), sources[i], sinks[i], nullptr);
      Check(gst_element_link(sources[i], sinks[i]), "Cannot link camera test branch");
      pads[i] = gst_element_get_static_pad(sinks[i], "sink");
    }
    gst_pad_add_probe(
        pads[0],
        GST_PAD_PROBE_TYPE_BUFFER,
        [](GstPad*, GstPadProbeInfo*, gpointer self) {
          static_cast<Graph*>(self)->saw_left = true;
          return GST_PAD_PROBE_OK;
        },
        this,
        nullptr);
    gst_pad_add_probe(
        pads[1],
        GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,
        [](GstPad*, GstPadProbeInfo* info, gpointer self) {
          auto* graph = static_cast<Graph*>(self);
          if (GST_EVENT_TYPE(GST_PAD_PROBE_INFO_EVENT(info)) == GST_EVENT_CAPS && !graph->saw_left.load())
            graph->right_too_early = true;
          return GST_PAD_PROBE_OK;
        },
        this,
        nullptr);
    std::array<hm::gpu::VaCameraSourceInput, 2> inputs{
        hm::gpu::VaCameraSourceInput(0, {}, 384, 192),
        hm::gpu::VaCameraSourceInput(1, {}, invalid_right ? 1 : 384, 192)};
    pump = Take(hm::gpu::VaStereoSourcePump::Create(sources, pads[0], std::move(inputs), 1));
    Check(gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE, "Cannot start graph");
  }
  ~Graph() {
    gst_element_set_state(pipeline, GST_STATE_NULL);
    pump.reset();
    for (auto* pad : pads)
      gst_object_unref(pad);
    gst_object_unref(pipeline);
  }
  void Pair(unsigned sequence, GstClockTime left_pts, GstClockTime right_pts) {
    for (unsigned i = 0; i < 2; ++i) {
      std::unique_ptr<GstSample, decltype(&gst_sample_unref)> sample(
          gst_app_sink_try_pull_sample(GST_APP_SINK(sinks[i]), GST_SECOND), gst_sample_unref);
      Check(bool(sample), "Camera pair timed out");
      auto* buffer = gst_sample_get_buffer(sample.get());
      auto meta = hm::decoded_frame_sequence(buffer);
      Check(
          meta && meta->source_id == i && meta->sequence == sequence && meta->source_uri &&
              meta->source_pts == (i ? right_pts : left_pts),
          "Camera provenance changed");
      Check(
          GST_BUFFER_PTS(buffer) == sequence * 40 * GST_MSECOND && GST_BUFFER_DURATION(buffer) == 40 * GST_MSECOND,
          "Generation did not start on the zero-based pair clock");
    }
    Check(!right_too_early.load(), "Right camera negotiated first");
  }
};

struct Block {
  std::promise<void> arrived;
  GstPad* pad;
  gulong id;
  explicit Block(GstPad* p)
      : pad(p),
        id(gst_pad_add_probe(
            p,
            GstPadProbeType(GST_PAD_PROBE_TYPE_BLOCK | GST_PAD_PROBE_TYPE_BUFFER),
            [](GstPad*, GstPadProbeInfo*, gpointer data) {
              static_cast<Block*>(data)->arrived.set_value();
              return GST_PAD_PROBE_OK;
            },
            this,
            nullptr)) {}
  ~Block() {
    gst_pad_remove_probe(pad, id);
  }
};

void Test() {
  hm::media::test::Directory dir;
  const auto first = dir.path / "first.mp4", shifted = dir.path / "shifted.mp4";
  hm::media::test::Chapter(first, "black", "0");
  hm::media::test::Chapter(shifted, "white", "0.4");
  char pci[32]{};
  Check(hipDeviceGetPCIBusId(pci, sizeof(pci), 0) == hipSuccess, "Cannot identify AMD device");
  hm::gpu::VaVideoReaderConfig config{
      hm::gpu::VaVideoCodec::kH264,
      GST_VIDEO_FORMAT_NV12,
      std::string("/dev/dri/by-path/pci-") + pci + "-render",
      2,
      10 * GST_SECOND,
      10 * GST_MSECOND};
  auto reader = Take(hm::gpu::VaStereoVideo::Create({{config, config}, {{{first}, {shifted, first}}}, {0, 0}}, {}));
  for (unsigned start : {0u, 2u, 0u}) {
    Check(reader->Seek(start * 40 * GST_MSECOND).ok(), "Cannot seek to first pair");
    Graph graph;
    for (unsigned i = start; i < 5; ++i) {
      Check(Take(graph.pump->PushNext(*reader)), "Pair missing before shorter camera end");
      graph.Pair(i - start, i * 40 * GST_MSECOND, (400 + i * 40) * GST_MSECOND);
    }
    Check(!Take(graph.pump->PushNext(*reader)) && !Take(graph.pump->PushNext(*reader)), "Expected stable pair EOS");
    for (auto* sink : graph.sinks) {
      Check(
          !gst_app_sink_try_pull_sample(GST_APP_SINK(sink), GST_SECOND) && gst_app_sink_is_eos(GST_APP_SINK(sink)),
          "One branch ended early or retained an unpaired frame");
    }
  }
  Check(reader->Seek(40 * GST_MSECOND).ok(), "Cannot start finite archive");
  {
    Graph graph;
    const auto* next = Take(reader->Peek());
    Check(next && Take(reader->Peek()) == next, "Repeated peek did not retain the same pair");
    hm::gpu::StereoPairTiming timing{};
    Check(
        Take(graph.pump->PushNext(*reader, &timing)) && timing.time == 40 * GST_MSECOND &&
            timing.duration == 40 * GST_MSECOND,
        "Finite source lost its physical clock");
    Check(graph.pump->End().ok() && graph.pump->End().ok(), "Cannot close finite stereo source");
    // A closed pump sends its owner on to PushNext, which says the source has ended.
    Check(Take(graph.pump->AwaitRoom(0ns)), "A closed pump kept its owner waiting for room");
    graph.Pair(0, 40 * GST_MSECOND, 440 * GST_MSECOND);
    for (auto* sink : graph.sinks)
      Check(
          !gst_app_sink_try_pull_sample(GST_APP_SINK(sink), GST_SECOND) && gst_app_sink_is_eos(GST_APP_SINK(sink)),
          "EOS overtook accepted camera frames");
    Check(
        !Take(graph.pump->PushNext(*reader)) && Take(reader->Peek())->time == 80 * GST_MSECOND,
        "Closed pump consumed another stereo pair");
  }
  Check(reader->Seek(0).ok(), "Cannot reset stereo reader");
  {
    Graph graph(true);
    Check(!graph.pump->PushNext(*reader).ok(), "Wrong right-camera geometry accepted");
    Check(
        !gst_app_sink_try_pull_sample(GST_APP_SINK(graph.sinks[0]), 100 * GST_MSECOND),
        "Left frame escaped before validating the right frame");
  }
  // An owner with other work asks for room first. A branch that is held has
  // none, and the answer comes within the time the owner allows without a pair
  // being read. Room is back as soon as the branch moves.
  Check(reader->Seek(0).ok(), "Cannot start room test");
  {
    Graph graph;
    Check(Take(graph.pump->AwaitRoom(0ns)), "A fresh pump has no room");
    Check(Take(graph.pump->PushNext(*reader)), "Missing startup pair");
    graph.Pair(0, 0, 400 * GST_MSECOND);
    g_object_set(graph.sinks[0], "drop", TRUE, nullptr);
    std::optional<Block> blocked(std::in_place, graph.pads[1]);
    unsigned queued = 0;
    while (queued < 4 && Take(graph.pump->AwaitRoom(200ms))) {
      Check(Take(graph.pump->PushNext(*reader)), "Missing pair for the held branch");
      ++queued;
    }
    // One pair waits at the blocked pad and one in the queue of one.
    Check(queued == 2, "The held branch took " + std::to_string(queued) + " pairs");
    const auto* waiting = Take(reader->Peek());
    const auto began = std::chrono::steady_clock::now();
    Check(!Take(graph.pump->AwaitRoom(100ms)), "A held branch reported room");
    const auto waited = std::chrono::steady_clock::now() - began;
    Check(waited >= 100ms && waited < 2s, "The wait for room did not last the time it was given");
    Check(Take(reader->Peek()) == waiting, "The wait for room read a pair");
    blocked.reset();
    Check(Take(graph.pump->AwaitRoom(2s)), "A branch that moved again has no room");
    // An interrupted pump has no room for good.
    graph.pump->Interrupt();
    Check(absl::IsAborted(graph.pump->AwaitRoom(0ns).status()), "An interrupted pump answered for room");
  }
  for (bool startup : {true, false}) {
    Check(reader->Seek(0).ok(), "Cannot start interruption test");
    Graph graph;
    if (!startup) {
      Check(Take(graph.pump->PushNext(*reader)), "Missing startup pair");
      graph.Pair(0, 0, 400 * GST_MSECOND);
    }
    // The test stalls only the right branch after startup. Keep the left
    // appsink draining so a full left queue cannot stop the reader first.
    g_object_set(graph.sinks[0], "drop", TRUE, nullptr);
    Block blocked(graph.pads[startup ? 0 : 1]);
    auto owner = std::async(std::launch::async, [&] {
      while (true) {
        auto result = graph.pump->PushNext(*reader);
        if (!result.ok() || !*result)
          return result.status();
      }
    });
    const auto arrived = blocked.arrived.get_future().wait_for(2s);
    auto* right = GST_APP_SRC(graph.sources[1]);
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    while (!startup && !gst_app_src_get_current_level_buffers(right) && std::chrono::steady_clock::now() < deadline)
      std::this_thread::sleep_for(1ms);
    const auto pending = owner.wait_for(100ms);
    const auto queued = gst_app_src_get_current_level_buffers(GST_APP_SRC(graph.sources[1]));
    graph.pump->Interrupt();
    // Avoid blocking in the future destructor if the pump fails to interrupt.
    if (owner.wait_for(1s) != std::future_status::ready) {
      std::cerr << "Pump did not interrupt" << std::endl;
      std::abort();
    }
    Check(arrived == std::future_status::ready && absl::IsAborted(owner.get()), "Camera did not reach and exit stall");
    Check(
        pending == std::future_status::timeout && queued == (startup ? 0u : 1u) &&
            absl::IsAborted(graph.pump->PushNext(*reader).status()),
        "Stalled camera escaped its queue or resumed");
  }
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  try {
    Test();
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
