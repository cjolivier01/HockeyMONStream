#include "hstream/src/gst-plugins/gst-videoprep/playcropper/playcropper.h"
#include "hstream/src/gst-plugins/testutils/GstPluginTestHarness.h"
#include "hstream/src/libs/media/TestMp4.h"
#include "src/apps/hstream-cli/configurator.h"
#include "src/apps/hstream-cli/deepstream_app.h"

#include <gst/app/gstappsink.h>
#include <gstnvdsmeta.h>

#include <fstream>
#include <memory>

#include "hstream/src/libs/scoreboard/SourceSegmentClock.h"

GST_DEBUG_CATEGORY(NVDS_APP);

namespace hm {
struct ConfiguratorTestAccess {
  static void Stitched(Configurator& value) {
    auto rink = value.config_["rink"];
    rink["stitched_output_generation"] = "test-generation";
    auto board = rink["scoreboard"];
    board["perspective_polygon"] = YAML::Load("[[0,0],[15,0],[15,15],[0,15]]");
    board["flip_horizontal"] = board["flip_vertical"] = false;
    board["camera"]["preview_max_dimension"] = 2048;
    Enable(value, false);
  }
  static void Enable(Configurator& value, bool readings = true) {
    value.config_["rink"]["scoreboard"]["camera"]["enabled"] = false;
    value.scoreboard_readings_enabled_ = readings;
  }
};
} // namespace hm

namespace {
using hm::media::test::Check;

struct Cropper : hm::playcropper::PlayCropperPriv {
  Cropper() : PlayCropperPriv(0, 1) {}
  using PlayCropperPriv::ScoreboardGameTime;
};
void Run(
    hm::Configurator& configurator,
    Cropper& clock,
    const std::filesystem::path& path,
    NvDsSourceType type,
    bool explicit_list,
    GstClockTime target,
    bool stitched_only = false) {
  auto pipeline = std::make_unique<NvDsPipeline>();
  auto config = std::make_unique<NvDsConfig>();
  auto& source = config->multi_source_config[0];
  source.type = type;
  source.enable = TRUE;
  source.uri = g_filename_to_uri(path.c_str(), nullptr, nullptr);
  source.uri_list = explicit_list ? g_strdup(source.uri) : nullptr;
  const bool raw = type == NV_DS_SOURCE_URI && !explicit_list;
  auto& sources = pipeline->multi_src_bin;
  Check(create_multi_source_bin(1, &source, &sources), "Cannot construct the production URI source");
  g_object_set(sources.streammux, "batch-size", 1, nullptr);
  pipeline->pipeline = gst_pipeline_new(nullptr);
  auto* sink = gst_element_factory_make("appsink", nullptr);
  g_object_set(sink, "sync", FALSE, nullptr);
  gst_bin_add_many(GST_BIN(pipeline->pipeline), sources.bin, sink, nullptr);
  Check(gst_element_link(sources.bin, sink), "Cannot link mux to the sink");
  auto* plugin = gst_element_factory_make(stitched_only ? "hmstitcher" : "playcropper", nullptr);
  Check(plugin, "Cannot create playcropper");
  if (stitched_only)
    pipeline->hmstitcher_bin.elem_hmstitcher = plugin;
  else
    pipeline->common_elements.hmplaycropper_bin.playcropper = plugin;
  auto status = configurator.prepare_initial_pipeline_position(*pipeline, *config, target);
  Check(status.ok(), status.ToString());
  std::string timeline = "stitched-only";
  if (!stitched_only) {
    gchar* properties = nullptr;
    g_object_get(plugin, "plugin-private-config", &properties, nullptr);
    const std::string values(properties);
    g_free(properties);
    const std::string key = "scoreboard-camera-timeline=";
    const auto start = values.rfind(key);
    Check(start != std::string::npos, "Missing cropper timeline");
    timeline = values.substr(start + key.size());
    Check((timeline == "source-segment") == raw, "Wrong clock for the constructed URI source");
    Check(clock.SetProperty({"scoreboard-camera-timeline", timeline}), "Cropper rejected configured timeline");
  }
  auto board = hm::scoreboard::PausedLayoutFrame::From(plugin);
  Check(bool(board) == stitched_only, "Missing stitched-only frame owner");
  // Supply a small device surface to the same capture path called by the
  // stitcher, with the timestamps/meta from the actual seeked NVDEC source.
  void* rgba = nullptr;
  if (stitched_only) {
    Check(cudaMallocAsync(&rgba, 16 * 16 * 4, nullptr) == cudaSuccess, "Cannot allocate test GPU surface");
    Check(cudaMemsetAsync(rgba, 100, 16 * 16 * 4, nullptr) == cudaSuccess, "Cannot initialize GPU surface");
  }

  auto read = [&](GstSample* sample) {
    Check(sample, "Timed out waiting for the muxed frame");
    auto* batch = gst_buffer_get_nvds_batch_meta(gst_sample_get_buffer(sample));
    Check(batch && batch->frame_meta_list, "Mux returned no frame metadata");
    const auto* frame = static_cast<NvDsFrameMeta*>(batch->frame_meta_list->data);
    const auto pts = frame->buf_pts;
    uint64_t game_time;
    if (stitched_only) {
      board->ObserveStitched(
          {rgba, nullptr, 64, 0, 16, 16, hm::gpu::PixelFormat::kRgba8},
          "test-generation",
          pts,
          hm::scoreboard::SourceSegmentGameTime(frame),
          nullptr);
      hm::scoreboard::PausedLayoutFrame::Publish(board, 23);
      std::ifstream input(std::filesystem::path(std::getenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR")) / "frame.json");
      const auto receipt = YAML::Load(input);
      game_time = receipt["time_ns"] ? receipt["time_ns"].as<uint64_t>() : GST_CLOCK_TIME_NONE;
    } else {
      const auto time = clock.ScoreboardGameTime(frame);
      Check(time.ok(), time.status().ToString());
      game_time = *time;
    }
    gst_sample_unref(sample);
    return std::pair<GstClockTime, GstClockTime>{pts, game_time};
  };
  GstPad* output = nullptr;
  GstEvent* segment = nullptr;
  if (raw && target) {
    Check(gst_element_set_state(pipeline->pipeline, GST_STATE_PAUSED) != GST_STATE_CHANGE_FAILURE, "Cannot preroll");
    const auto [pts, time] = read(gst_app_sink_try_pull_preroll(GST_APP_SINK(sink), 5 * GST_SECOND));
    Check(pts < target && !GST_CLOCK_TIME_IS_VALID(time), "Old preroll produced a reading");
    // This terminal capture sink must release its PAUSED preroll before
    // seeking the source. nvstreammux does not forward a per-source flush to
    // its shared output pad. Normal processing consumes its own input batches.
    output = gst_element_get_static_pad(sources.streammux, "src");
    segment = gst_pad_get_sticky_event(output, GST_EVENT_SEGMENT, 0);
    Check(segment && gst_pad_push_event(output, gst_event_new_flush_start()), "Cannot flush the capture sink");
  }
  status = configurator.post_config_pipeline(*pipeline, *config, target);
  Check(status.ok(), status.ToString());
  if (output) {
    Check(gst_pad_push_event(output, gst_event_new_flush_stop(TRUE)), "Cannot resume capture");
    Check(gst_pad_push_event(output, segment), "Cannot restore the mux output segment");
    gst_object_unref(output);
  }
  Check(gst_element_set_state(pipeline->pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE, "Cannot play");
  if (!raw && sources.uri_playlist_initial_seek_pending) {
    auto* bus = gst_element_get_bus(pipeline->pipeline);
    auto* message = gst_bus_timed_pop_filtered(bus, 5 * GST_SECOND, GST_MESSAGE_APPLICATION);
    Check(message && gst_message_has_name(message, "hstream-uri-playlist-initial-seek-ready"), "No seek-ready event");
    gst_message_unref(message);
    gst_object_unref(bus);
    Check(seek_uri_playlist_initial_positions(&sources), "Cannot publish the positioned file playlist");
  }
  unsigned valid = 0;
  for (unsigned i = 0; valid < 3 && i < 250; ++i) {
    const auto [pts, time] = read(gst_app_sink_try_pull_sample(GST_APP_SINK(sink), 5 * GST_SECOND));
    if (!GST_CLOCK_TIME_IS_VALID(time))
      continue;
    const GstClockTime first_frame = gst_util_uint64_scale_ceil(target, 30, GST_SECOND);
    const GstClockTime expected = raw ? target + gst_util_uint64_scale(valid, GST_SECOND, 30)
                                      : gst_util_uint64_scale(first_frame + valid, GST_SECOND, 30);
    Check(
        time + 1 >= expected && time <= expected + 1,
        "Wrong game time " + std::to_string(time) + " for target " + std::to_string(target) + " frame " +
            std::to_string(valid) + " with raw PTS " + std::to_string(pts));
    if (!valid)
      std::cout << "URI clock " << timeline << " target=" << target << " pts=" << pts << " game=" << time << '\n';
    ++valid;
  }
  Check(valid == 3, "No positioned game frames");
  gst_element_set_state(pipeline->pipeline, GST_STATE_NULL);
  release_uri_playlist_generation_state(&sources);
  gst_object_unref(pipeline->pipeline);
  gst_object_unref(plugin);
  if (rgba) {
    Check(cudaFreeAsync(rgba, nullptr) == cudaSuccess, "Cannot release test surface");
    Check(cudaStreamSynchronize(nullptr) == cudaSuccess, "Cannot retire test work");
  }
  g_free(source.uri);
  g_free(source.uri_list);
}
} // namespace

int main() {
  g_setenv("USE_NEW_NVSTREAMMUX", "yes", TRUE);
  gst_init(nullptr, nullptr);
  GST_DEBUG_CATEGORY_INIT(NVDS_APP, "NVDS_APP", 0, nullptr);
  try {
    Check(
        hm::gst::test::load_plugin_from_runfiles("src/gst-plugins/gst-videoprep/libnvdsgst_videoprep.so"),
        "Cannot load cropper plugin");
    hm::media::test::Directory directory;
    const auto path = directory.path / "recording.mp4";
    hm::media::test::Ffmpeg(
        {"-f", "lavfi", "-i", "testsrc2=s=384x192:r=30:d=7", "-c:v", "libx264", "-bf", "2", "-g", "30", path.string()});
    hm::Configurator config("scoreboard-uri-clock", "configs", -1);
    // An unclocked synthetic source is still playable. An explicitly requested
    // layout capture reports no timestamp; an ordinary reading still requires one.
    auto synthetic = std::make_unique<NvDsPipeline>();
    auto description = std::make_unique<NvDsConfig>();
    GstElement* target = gst_element_factory_make("playcropper", nullptr);
    Check(target, "Missing synthetic test cropper");
    synthetic->common_elements.hmplaycropper_bin.playcropper = target;
    g_setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", directory.path.c_str(), TRUE);
    hm::ConfiguratorTestAccess::Enable(config, false);
    Check(config.prepare_initial_pipeline_position(*synthetic, *description, 0).ok(), "editor clock blocked playback");
    Check(hm::scoreboard::PausedLayoutFrame::RecordingTime(target, 123, 123) == GST_CLOCK_TIME_NONE,
          "editor supplied a guessed recording time");
    hm::ConfiguratorTestAccess::Enable(config);
    Check(!config.prepare_initial_pipeline_position(*synthetic, *description, 0).ok(), "required reader clock lost");
    g_unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
    gst_object_unref(target);
    Cropper clock;
    Run(config, clock, path, NV_DS_SOURCE_URI, false, 5 * GST_SECOND);
    // A runtime rebuild promotes plain URIs to one-file playlists. A seek back
    // to 1s switches the same cropper from source-segment to rebased timestamps.
    Run(config, clock, path, NV_DS_SOURCE_URI, true, GST_SECOND);
    Run(config, clock, path, NV_DS_SOURCE_URI_MULTIPLE, false, 2 * GST_SECOND);
    Run(config, clock, path, NV_DS_SOURCE_URI, false, 0);
    g_setenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR", directory.path.c_str(), TRUE);
    hm::ConfiguratorTestAccess::Stitched(config);
    Run(config, clock, path, NV_DS_SOURCE_URI, false, 5 * GST_SECOND, true);
    Run(config, clock, path, NV_DS_SOURCE_URI_MULTIPLE, false, 2 * GST_SECOND + GST_MSECOND, true);
    g_unsetenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR");
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
