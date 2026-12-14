#include "DecodeBenchmark.h"
#include "DecodeSource.h"
#include "DecodeTiming.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <future>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/ConfigLayers.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/common/UserConfig.h"
#include "hstream/src/libs/stitching/VideoDiscovery.h"

namespace hm::benchmark {
namespace {
using Clock = std::chrono::steady_clock;
namespace fs = std::filesystem;

template <class T>
T Take(absl::StatusOr<T> value) {
  if (!value.ok())
    throw std::runtime_error(value.status().ToString());
  return std::move(*value);
}
struct Chapter {
  GstElement* pipeline = gst_pipeline_new(nullptr);
  GstBus* bus = gst_element_get_bus(pipeline);
  GstElement* sink = nullptr;
  std::atomic<uint64_t> rendered{0};
  uint64_t limit = 0;
  static void Complete(GstElement* sink) {
    gst_element_post_message(
        sink, gst_message_new_application(GST_OBJECT(sink), gst_structure_new_empty("hstream-video-complete")));
  }
  static void Handoff(GstElement* sink, GstBuffer*, GstPad*, gpointer data) {
    auto& self = *static_cast<Chapter*>(data);
    if (self.rendered.fetch_add(1, std::memory_order_relaxed) + 1 == self.limit)
      Complete(sink);
  }
  static GstPadProbeReturn Event(GstPad*, GstPadProbeInfo* info, gpointer data) {
    if (GST_EVENT_TYPE(GST_PAD_PROBE_INFO_EVENT(info)) == GST_EVENT_EOS)
      Complete(GST_ELEMENT(data));
    return GST_PAD_PROBE_OK;
  }
  ~Chapter() {
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(bus);
    gst_object_unref(pipeline);
  }
  uint64_t frames() const {
    return rendered.load(std::memory_order_relaxed);
  }
};

struct Camera {
  std::string name;
  size_t source_index;
  std::vector<fs::path> files;
  std::unique_ptr<Chapter> active;
  size_t next = 0;
  uint64_t frames = 0; // Of the chapters that are complete.
  DecodeWindow window;

  void Open(const YAML::Node& config, int limit) {
    active = std::make_unique<Chapter>();
    active->sink = gst_element_factory_make("fakesink", nullptr);
    if (!active->sink)
      throw std::runtime_error("Missing GStreamer fakesink");
    gst_bin_add(GST_BIN(active->pipeline), active->sink);
    active->limit = limit ? limit - frames : 0;
    // A file's ancillary streams can outlive its video. Count on the video sink
    // and wake the owner at its boundary, even if the pipeline still has audio EOS pending.
    auto* pad = gst_element_get_static_pad(active->sink, "sink");
    gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM, Chapter::Event, active->sink, nullptr);
    gst_object_unref(pad);
    g_signal_connect(active->sink, "handoff", G_CALLBACK(Chapter::Handoff), active.get());
    g_object_set(
        active->sink,
        "signal-handoffs",
        TRUE,
        "sync",
        FALSE,
        "enable-last-sample",
        FALSE,
        "num-buffers",
        limit ? int(limit - frames) : -1,
        nullptr);
    const auto& path = files.at(next++);
    const auto status = LinkDecodeSource(active->pipeline, active->sink, path, config, source_index);
    if (!status.ok())
      throw std::runtime_error(path.string() + ": " + status.ToString());
  }
  void Play() {
    if (gst_element_set_state(active->pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE)
      throw std::runtime_error("Cannot start decoder for " + files[next - 1].string());
  }
  bool Finished(Clock::duration wait) {
    auto* msg = gst_bus_timed_pop_filtered(
        active->bus,
        GstClockTime(std::chrono::duration_cast<std::chrono::nanoseconds>(wait).count()),
        GstMessageType(GST_MESSAGE_EOS | GST_MESSAGE_ERROR | GST_MESSAGE_APPLICATION));
    if (!msg)
      return false;
    if (GST_MESSAGE_TYPE(msg) == GST_MESSAGE_ERROR) {
      GError* error = nullptr;
      gchar* debug = nullptr;
      gst_message_parse_error(msg, &error, &debug);
      const auto detail = files[next - 1].string() + ": " + error->message + (debug ? std::string(" ") + debug : "");
      g_clear_error(&error);
      g_free(debug);
      gst_message_unref(msg);
      throw std::runtime_error(detail);
    }
    const bool complete = GST_MESSAGE_TYPE(msg) == GST_MESSAGE_EOS ||
        (GST_MESSAGE_SRC(msg) == GST_OBJECT(active->sink) && gst_message_has_name(msg, "hstream-video-complete"));
    gst_message_unref(msg);
    if (!complete)
      return false;
    const auto count = active->frames();
    if (!count)
      throw std::runtime_error("No decoded frames in " + files[next - 1].string());
    frames += count;
    active.reset();
    return true;
  }
};

void Run(const DecodeOptions& options) {
  const fs::path id = options.game;
  const int limit = options.frames;
  const auto baseline = Take(baseline_config::load());
  const auto user = Take(user_config::load_snapshot());
  const auto root = Take(user_config::game_root(config::MergeNodes(YAML::Clone(baseline.values), user.values, false)));
  const auto game = fs::absolute(root / id);
  const auto saved = game_storage::StatePath(game, "config.yaml");
  const auto settings = Take(
      config::ResolveProgramConfiguration(
          baseline.values,
          user.values,
          fs::exists(saved) ? YAML::LoadFile(saved.string()) : YAML::Node(YAML::NodeType::Map),
          YAML::LoadFile((baseline.root / "ds_hockey_app_config.yaml").string()),
          {}));
  std::vector<Camera> cameras;
  for (const auto& [name, chapters] : Take(stitching::SelectDecodePlaylists(game.string(), settings.values))) {
    Camera camera{name, cameras.size()};
    if (name == "left")
      camera.source_index = 0;
    if (name == "right")
      camera.source_index = 1;
    if (name == "center")
      camera.source_index = 2;
    for (const auto& [number, path] : chapters)
      camera.files.push_back(path);
    g_print("Camera %s: %zu chapter(s), starting at %s\n", name.c_str(), chapters.size(), camera.files.front().c_str());
    cameras.push_back(std::move(camera));
  }
  // yaml-cpp nodes share mutable book-keeping. Give each worker its own
  // configuration before any streaming/probing starts.
  std::vector<YAML::Node> configs;
  for (size_t i = 0; i < cameras.size(); ++i)
    configs.push_back(YAML::Clone(settings.values));
  if (options.seconds || options.warmup) {
    std::string timing = options.seconds ? std::to_string(options.seconds) + " s per camera"
        : limit                          ? std::to_string(limit) + " frames per camera"
                                         : "complete playlists";
    if (options.warmup)
      timing += ", the first " + std::to_string(options.warmup) + " s not counted (warmup)";
    g_print("Timing: %s\n", timing.c_str());
  }
  std::atomic<bool> stop{false};
  std::vector<std::future<void>> workers;
  const auto start = Clock::now();
  for (auto& camera : cameras)
    camera.window = DecodeWindow(start, options);
  try {
    for (size_t i = 0; i < cameras.size(); ++i) {
      workers.push_back(std::async(std::launch::async, [&, i] {
        auto& camera = cameras[i];
        auto& window = camera.window;
        try {
          auto last = start;
          // Notes where the camera is, reports it every two seconds, and says when the run's time is up.
          const auto look = [&] {
            const auto now = Clock::now();
            const bool counted = window.open();
            if (window.Observe(now, camera.frames + (camera.active ? camera.active->frames() : 0)))
              return true;
            if (window.open() != counted) {
              last = now; // The warmup just ended. Report again one interval into what is counted.
            } else if (now - last >= std::chrono::seconds(2)) {
              g_print(
                  "Camera %s: decoded %" G_GUINT64_FORMAT " frames, %.2f FPS%s\n",
                  camera.name.c_str(),
                  window.frames(),
                  window.fps(),
                  window.open() ? "" : " (warmup)");
              last = now;
            }
            return false;
          };
          bool expired = false;
          while (!stop && !expired && camera.next < camera.files.size() &&
                 (!limit || camera.frames < uint64_t(limit))) {
            camera.Open(configs[i], limit);
            camera.Play();
            // Look after every wait, whether or not it ended a chapter: a short chapter can end inside each one.
            for (bool complete = false; !stop && !expired && !complete;) {
              complete = camera.Finished(window.Wait(Clock::now(), std::chrono::milliseconds(250)));
              expired = look();
            }
          }
          if (expired)
            camera.active.reset(); // The run's time is up: this camera stops where it is.
          // Its video ended inside the warmup, or the run's time ended before its first frame.
          if (!stop && (!window.open() || !window.frames())) {
            const std::string when = options.warmup ? " after the " + std::to_string(options.warmup) + " s warmup"
                : options.seconds                   ? " in " + std::to_string(options.seconds) + " s"
                                                    : "";
            throw std::runtime_error("Camera " + camera.name + ": nothing decoded" + when);
          }
        } catch (...) {
          stop = true;
          throw;
        }
      }));
    }
    for (auto& worker : workers)
      worker.get();
  } catch (...) {
    stop = true;
    throw; // The remaining futures join before the cameras are destroyed.
  }
  double elapsed = 0;
  uint64_t total = 0;
  for (const auto& camera : cameras) {
    g_print(
        "Camera %s: %" G_GUINT64_FORMAT " frames in %.3f s, %.2f FPS\n",
        camera.name.c_str(),
        camera.window.frames(),
        camera.window.seconds(),
        camera.window.fps());
    elapsed = std::max(elapsed, camera.window.seconds());
    total += camera.window.frames();
  }
  g_print("Total: %zu cameras, %" G_GUINT64_FORMAT " frames in %.3f s\n", cameras.size(), total, elapsed);
  const auto slowest = std::min_element(
      cameras.begin(), cameras.end(), [](const Camera& a, const Camera& b) { return a.window.fps() < b.window.fps(); });
  g_print("Simultaneous decode: %.2f FPS (slowest camera: %s)\n", slowest->window.fps(), slowest->name.c_str());
}
} // namespace

int Decode(int argc, char** argv) {
  try {
    const auto options = ParseDecodeOptions(argc, argv);
    gst_init(nullptr, nullptr);
    Run(options);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Decode benchmark: " << error.what() << '\n';
    return 1;
  }
}
} // namespace hm::benchmark
