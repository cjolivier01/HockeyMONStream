#include "DecodeBenchmark.h"
#include "DecodeSource.h"

#include <poll.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string_view>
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
  std::vector<fs::path> files;
  std::unique_ptr<Chapter> active;
  size_t next = 0;
  uint64_t frames = 0;
  double elapsed = 0;

  void Open(const YAML::Node& config, size_t index, int limit) {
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
    const auto status = LinkDecodeSource(active->pipeline, active->sink, path, config, index);
    if (!status.ok())
      throw std::runtime_error(path.string() + ": " + status.ToString());
  }
  void Play() {
    if (gst_element_set_state(active->pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE)
      throw std::runtime_error("Cannot start decoder for " + files[next - 1].string());
  }
  bool Finished() {
    auto* msg = gst_bus_pop_filtered(
        active->bus, GstMessageType(GST_MESSAGE_EOS | GST_MESSAGE_ERROR | GST_MESSAGE_APPLICATION));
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

void Run(const fs::path& id, int limit) {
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
    Camera camera{name};
    for (const auto& [number, path] : chapters)
      camera.files.push_back(path);
    camera.Open(settings.values, cameras.size(), limit);
    g_print("Camera %s: %zu chapter(s), starting at %s\n", name.c_str(), chapters.size(), camera.files[0].c_str());
    cameras.push_back(std::move(camera));
  }
  const auto start = Clock::now();
  for (auto& camera : cameras)
    camera.Play();
  auto last = start;
  size_t remaining = cameras.size();
  while (remaining) {
    std::vector<pollfd> polls;
    for (const auto& camera : cameras) {
      GPollFD desc{};
      if (camera.active)
        gst_bus_get_pollfd(camera.active->bus, &desc);
      polls.push_back({camera.active ? desc.fd : -1, POLLIN, 0});
    }
    if (poll(polls.data(), polls.size(), 1000) < 0 && errno != EINTR)
      throw std::runtime_error("Cannot poll decoder buses");
    for (size_t i = 0; i < cameras.size(); ++i) {
      auto& camera = cameras[i];
      if (!polls[i].revents || !camera.Finished())
        continue;
      if (camera.next < camera.files.size() && (!limit || camera.frames < uint64_t(limit))) {
        camera.Open(settings.values, i, limit);
        camera.Play();
      } else {
        camera.elapsed = std::chrono::duration<double>(Clock::now() - start).count();
        --remaining;
      }
    }
    const auto now = Clock::now();
    if (remaining && now - last >= std::chrono::seconds(2)) {
      uint64_t frames = 0;
      for (const auto& camera : cameras)
        frames += camera.frames + (camera.active ? camera.active->frames() : 0);
      g_print(
          "Decoded %" G_GUINT64_FORMAT " frames (%.2f aggregate FPS)\n",
          frames,
          frames / std::chrono::duration<double>(now - start).count());
      last = now;
    }
  }
  double elapsed = 0;
  uint64_t total = 0;
  for (const auto& camera : cameras) {
    g_print(
        "Camera %s: %" G_GUINT64_FORMAT " frames in %.3f s, %.2f FPS\n",
        camera.name.c_str(),
        camera.frames,
        camera.elapsed,
        camera.frames / camera.elapsed);
    elapsed = std::max(elapsed, camera.elapsed);
    total += camera.frames;
  }
  g_print(
      "Total: %zu cameras, %" G_GUINT64_FORMAT " frames in %.3f s, %.2f aggregate FPS\n",
      cameras.size(),
      total,
      elapsed,
      total / elapsed);
}
} // namespace

int Decode(int argc, char** argv) {
  try {
    int limit = 0;
    const std::string_view option = argc == 4 ? argv[3] : "";
    constexpr std::string_view prefix = "--frames=";
    const fs::path id = argc >= 3 ? argv[2] : "";
    if (argc < 3 || argc > 4 || id.empty() || id != id.filename() || id == "." || id == ".." ||
        (argc == 4 && option.substr(0, prefix.size()) != prefix))
      throw std::invalid_argument("Usage: hstream-cli --benchmark-decode GAME_ID [--frames=N]");
    if (argc == 4) {
      const auto value = option.substr(prefix.size());
      const auto parsed = std::from_chars(value.data(), value.data() + value.size(), limit);
      if (parsed.ec != std::errc() || parsed.ptr != value.data() + value.size() || limit < 1)
        throw std::invalid_argument("--frames requires a positive integer per camera");
    }
    gst_init(nullptr, nullptr);
    Run(id, limit);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Decode benchmark: " << error.what() << '\n';
    return 1;
  }
}
} // namespace hm::benchmark
