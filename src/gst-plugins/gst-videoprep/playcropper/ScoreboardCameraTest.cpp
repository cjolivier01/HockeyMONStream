#include <gst/rtsp-server/rtsp-server.h>
#include <thread>
#include "hstream/src/gst-plugins/gst-videoprep/playcropper/playcropper.h"
#include "hstream/src/gst-plugins/gst-videoprep/stitcher/stitcher.h"
#include "hstream/src/gst-plugins/testutils/GstPluginTestHarness.h"
#include "hstream/src/libs/media/Mp4VideoTrack.h"
#include "hstream/src/libs/media/TestMp4.h"
#include "hstream/src/libs/program/ProgramGpu.h"
#include "hstream/src/libs/program/ScoreboardReadingProperty.h"

#ifdef HSTREAM_USE_HIP
#include "hstream/src/libs/gpu/vaapi/VaDecodeConversion.h"
#include "hstream/src/libs/gpu/vaapi/VaHipFrame.h"
#include "hstream/src/libs/gpu/vaapi/VaOutputPool.h"
#endif

#include <iostream>

namespace hm::stitcher {
struct StitcherOutputFailureTestPeer {
  static bool Prepare(StitcherPriv& stitcher, cudaStream_t stream, int width, int height) {
    pano::ControlMasks masks;
    masks.img1_col.create(height, width, CV_16U);
    masks.img1_row.create(height, width, CV_16U);
    for (int y = 0; y < height; ++y)
      for (int x = 0; x < width; ++x) {
        masks.img1_col.at<uint16_t>(y, x) = x;
        masks.img1_row.at<uint16_t>(y, x) = y;
      }
    masks.img2_col = masks.img1_col.clone();
    masks.img2_row = masks.img1_row.clone();
    masks.positions = {{0.f, 0.f}, {0.f, 0.f}};
    masks.whole_seam_mask_image = cv::Mat(height, width, CV_8U, cv::Scalar(0));
    masks.whole_seam_mask_image.colRange(0, width / 2).setTo(1);
    stitcher.cuda_stream_ = stream;
    stitcher.process_pass_ = 1;
    stitcher.hugin_generation_id_ = "scoreboard-camera-fixture";
    stitcher.stitcher_fp32_ = std::make_unique<StitcherPriv::STITCHER_FP32>(false, 1, 3, masks, true, 0, false);
    return stitcher.stitcher_fp32_->status().ok();
  }
};
} // namespace hm::stitcher
namespace {
using hm::media::test::Check;
void Cuda(cudaError_t value) {
  Check(value == cudaSuccess, cudaGetErrorString(value));
}
template <typename T>
T Take(absl::StatusOr<T> result) {
  Check(result.ok(), result.status().ToString());
  return std::move(*result);
}
auto ReferenceConfig(const YAML::Node& camera, const std::filesystem::path& directory) {
#ifdef HSTREAM_USE_HIP
  return *Take(
      hm::scoreboard::ResolveCameraConfig(
          camera,
          directory,
          hm::scoreboard::CameraDecodeBackend::kVa,
          0,
          Take(hm::gpu::VaOutputPool::RenderNodeForDevice(0))));
#else
  return *Take(
      hm::scoreboard::ResolveCameraConfig(camera, directory, hm::scoreboard::CameraDecodeBackend::kNvidia, 0, {}));
#endif
}
class Surface {
 public:
  Surface(unsigned width, unsigned height, unsigned count = 1) : width(width), height(height) {
    NvBufSurfaceCreateParams params{};
    params.width = width;
    params.height = height;
    params.gpuId = 0;
    params.layout = NVBUF_LAYOUT_PITCH;
    params.colorFormat = NVBUF_COLOR_FORMAT_RGBA;
#if defined(__aarch64__) && !defined(HSTREAM_USE_HIP)
    params.memType = NVBUF_MEM_SURFACE_ARRAY;
#else
    params.memType = NVBUF_MEM_CUDA_DEVICE;
#endif
    Check(NvBufSurfaceCreate(&value, count, &params) == 0, "NvBufSurface fixture allocation failed");
    value->numFilled = count;
  }
  ~Surface() {
    NvBufSurfaceDestroy(value);
  }
  std::vector<unsigned char> Pixels(const std::vector<unsigned char>* upload = nullptr, unsigned index = 0) {
#if defined(__aarch64__) && !defined(HSTREAM_USE_HIP)
    hm::surface::EglSurfaceMapper mapper(value, index, upload == nullptr);
    Cuda(mapper.status());
    auto view = mapper.get_surface();
#else
    hm::surface::Surface view(&value->surfaceList[index]);
#endif
    std::vector<unsigned char> pixels(width * height * 4);
    if (upload) {
      Check(upload->size() == pixels.size(), "invalid upload size");
      Cuda(cudaMemcpy2D(
          view.dataptr(), view.pitch(), upload->data(), width * 4, width * 4, height, cudaMemcpyHostToDevice));
    } else {
      Cuda(cudaMemcpy2D(
          pixels.data(), width * 4, view.dataptr(), view.pitch(), width * 4, height, cudaMemcpyDeviceToHost));
    }
    Cuda(cudaDeviceSynchronize()); // Fixture imports retire after upload/readback.
    return pixels;
  }
  NvBufSurface* value{nullptr};
  unsigned width, height;
};

class Cropper : public hm::playcropper::PlayCropperPriv {
 public:
  void SetRecordingOrigin(GstElement* element, uint64_t time) {
    scoreboard_camera_element_ = element;
    hm::scoreboard::PausedLayoutFrame::SetRecordingOrigin(element, time);
  }

  // `keep`: the run keeps its readings, and the cropper posts each one through `Element`.
  void ReadScore(
      hm::scoreboard::DisplayMode mode = hm::scoreboard::DisplayMode::kReal,
      std::string home = "JETS",
      bool keep = false) {
    const std::string profile = R"({"schema":"hstream-scoreboard-layout-v1","name":"test","size":[128,64],
        "fields":{"home_score":{"number":{"digits":[[88,8,24,44]]}}}})";
    hm::scoreboard::ReadingSettings settings{mode, profile, 10, false, std::nullopt};
    settings.record_timeline = keep;
    if (mode == hm::scoreboard::DisplayMode::kGenerated || mode == hm::scoreboard::DisplayMode::kBoth)
      settings.teams = hm::scoreboard::Teams{{std::move(home), 0x30ff20}, {"Oaks", 0xfbdb20}};
    const auto value = hm::program::EncodeReadingProperty(settings);
    Check(SetProperty({"scoreboard-readings", value}), "Scoreboard reader rejected its layout");
  }
  const hm::scoreboard::Observation* Latest() const {
    return scoreboard_observer_->latest();
  }
  void Element(GstElement* element) {
    m_element = GST_BASE_TRANSFORM(element);
  }

  std::pair<int, int> RealExtent() const {
    return {scoreboard_->getWidth(), scoreboard_->getHeight()};
  }
  explicit Cropper(cudaStream_t stream) : PlayCropperPriv(0, 1) {
    cuda_stream_ = stream;
    m_buffer_pool_config.max_buffers = 1;
    Check(SetProperty({"no-crop", "1"}), "no-crop rejected");
    Check(SetProperty({"show-scoreboard", "1"}), "scoreboard enable rejected");
    Check(SetProperty({"scoreboard-projected-width", "80"}), "width rejected");
    Check(SetProperty({"scoreboard-projected-height", "40"}), "height rejected");
    Check(SetProperty({"scoreboard-scale", "1"}), "scale rejected");
  }
};
void CheckFullPanoramaInset(cudaStream_t stream) {
  Surface source(320, 192), output(320, 192);
  // Keep the original red board away from the top edge so the two overlays
  // can be located independently in the rendered pixels.
  std::vector<unsigned char> arena(320 * 192 * 4, 120);
  for (int y = 0; y < 192; ++y) {
    for (int x = 0; x < 320; ++x) {
      const int i = (y * 320 + x) * 4;
      arena[i + 3] = 255;
      if (y >= 110 && x >= 10 && x <= 134) {
        arena[i] = 255;
        arena[i + 1] = arena[i + 2] = 0;
      }
    }
  }
  source.Pixels(&arena);
  source.value->numFilled = 1;
  Cropper cropper(stream);
  cropper.ReadScore(hm::scoreboard::DisplayMode::kBoth, "International Ice Hockey");
  Check(cropper.SetProperty({"scoreboard-perspective-polygon", "12,112,132,112,132,184,12,184"}), "Polygon rejected");
  unsigned index = 0;
  for (const bool full : {true, false}) {
    Check(
        cropper.SetProperty({"scoreboard-projected-width", full ? "320" : "48"}) &&
            cropper.SetProperty({"scoreboard-projected-height", full ? "192" : "29"}),
        "Inset dimensions rejected");
    for (const std::string anchor : {"upper-left", "upper-center", "upper-right", "upper-right"}) {
      Check(cropper.SetProperty({"scoreboard-position", anchor}), "Position rejected");
      auto* batch = nvds_create_batch_meta(1);
      auto* frame = nvds_acquire_frame_meta_from_pool(batch);
      frame->batch_id = frame->source_id = frame->pad_index = 0;
      frame->buf_pts = index * 100 * GST_MSECOND;
      frame->frame_num = index++;
      frame->num_surfaces_per_frame = 1;
      frame->source_frame_width = 320;
      frame->source_frame_height = 192;
      nvds_add_frame_meta_to_batch(batch, frame);
      const auto status = cropper.GenerateOutput(batch, source.value, output.value);
      nvds_destroy_batch_meta(batch);
      Check(status.ok(), status.ToString());
      const auto [width, height] = cropper.RealExtent();
      Check(width > 1 && width < 320 && height > 1 && height < 192, "Both mode failed to size the real inset");
      const auto pixels = output.Pixels();
      int real_left = 320, real_end = 0, graphic_left = 320, graphic_end = 0;
      for (int x = 0; x < 320; ++x) {
        const int i = x * 4;
        if (pixels[i] > 200 && pixels[i + 2] < 30) {
          real_left = std::min(real_left, x);
          real_end = x + 1;
        } else if (pixels[i + 2] > pixels[i] + 12) {
          graphic_left = std::min(graphic_left, x);
          graphic_end = x + 1;
        }
      }
      Check(
          real_end - real_left == width && graphic_end > graphic_left,
          "Real and generated boards must share the top row");
      bool label_green = false;
      for (int y = 0; y < 40; ++y)
        for (int x = graphic_left; x < graphic_end; ++x) {
          const auto* pixel = pixels.data() + (y * 320 + x) * 4;
          label_green |= pixel[1] > pixel[0] + 60 && pixel[1] > pixel[2] + 60;
        }
      Check(label_green, "The cropper did not draw the configured team ink");
      const int gap = anchor == "upper-right" ? real_left - graphic_end : graphic_left - real_end;
      Check(gap >= 1 && gap <= 7, "Wrong gap between rendered boards");
      if (anchor == "upper-right")
        Check(real_end == 320, "Pair lost right anchor");
      else if (anchor == "upper-center")
        Check(std::abs(real_left + graphic_end - 320) <= 1, "Rendered pair lost center anchor");
      else
        Check(real_left == 0, "Pair lost left anchor");
    }
  }
}
std::string Encoded(const YAML::Node& node) {
  const auto text = YAML::Dump(node);
  auto* encoded = g_base64_encode(reinterpret_cast<const guchar*>(text.data()), text.size());
  std::string result(encoded);
  g_free(encoded);
  while (!result.empty() && result.back() == '=')
    result.pop_back();
  return result;
}
void Benchmark(
    const std::filesystem::path& recording,
    const std::filesystem::path& scoreboard_recording,
    const std::filesystem::path& baseline,
    cudaStream_t stream,
    bool benchmark_readings) {
  const auto track = Take(hm::media::ReadMp4VideoTrack(recording, 5 * GST_SECOND, {}));
  const auto scoreboard_track = Take(hm::media::ReadMp4VideoTrack(scoreboard_recording, 5 * GST_SECOND, {}));
  YAML::Node prepared;
  prepared["camera"] = YAML::Clone(YAML::LoadFile(baseline.string())["rink"]["scoreboard"]["camera"]);
  prepared["camera"]["enabled"] = true;
  prepared["camera"]["files"].push_back(scoreboard_recording.string());
  prepared["camera"]["source_dimensions"].push_back(scoreboard_track.width);
  prepared["camera"]["source_dimensions"].push_back(scoreboard_track.height);
  prepared["camera"]["polygon"] = YAML::Load("[[96,40],[223,40],[223,103],[96,103]]");
  prepared["game_directory"] = recording.parent_path().string();
  prepared["resize_filter"] = "bilinear";
  prepared["sharpen_amount"] = 0;
  auto settings = ReferenceConfig(prepared["camera"], recording.parent_path());
  auto main_config = settings.decoder;
  main_config.source_width = track.width;
  main_config.source_height = track.height;
  main_config.codec = track.codec == hm::media::VideoCodec::kHevc ? hm::scoreboard::CameraCodec::kHevc
                                                                  : hm::scoreboard::CameraCodec::kH264;
  main_config.region = {0, 0, track.width, track.height, {}};
  // Keep the existing camera benchmark's two cases. The observation benchmark adds a
  // hidden reader between the disabled run and the visible board with readings.
  const int cases = benchmark_readings ? 3 : 2;
  const unsigned warmup = benchmark_readings ? 40 : 20;
  const unsigned measured = benchmark_readings ? 600 : 100;
  for (int trial = 0; trial < cases; ++trial) {
    const bool enabled = trial == cases - 1;
    const bool read = benchmark_readings && trial > 0;
    Surface stitched(track.width, track.height), output(3840, 2160);
    hm::stitcher::StitcherPriv stitcher(0, 2);
    Check(
        hm::stitcher::StitcherOutputFailureTestPeer::Prepare(stitcher, stream, track.width, track.height),
        "Benchmark stitcher setup failed");
    Cropper cropper(stream);
    if (read)
      cropper.ReadScore();
    Check(cropper.SetProperty({"scoreboard-camera", Encoded(prepared)}), "Benchmark camera config failed");
    Check(
        cropper.SetProperty(
            {"scoreboard-camera-timeline", "0," + std::to_string(track.fps_n) + "," + std::to_string(track.fps_d)}),
        "Benchmark timeline failed");
    Check(cropper.SetProperty({"show-scoreboard", enabled ? "1" : "0"}), "Benchmark enable failed");
    Check(cropper.SetProperty({"scoreboard-projected-width", "320"}), "Benchmark overlay width failed");
    Check(cropper.SetProperty({"scoreboard-projected-height", "160"}), "Benchmark overlay height failed");
    auto left = Take(hm::scoreboard::CameraDecoder::Create(main_config));
    auto right = Take(hm::scoreboard::CameraDecoder::Create(main_config));
    Check(left->OpenFile(recording, 0).ok() && right->OpenFile(recording, 0).ok(), "Benchmark main source open failed");
#ifdef HSTREAM_USE_HIP
    Surface left_rgb(track.width, track.height), right_rgb(track.width, track.height);
#endif
    auto begin = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < warmup + measured; ++i) {
      if (i == warmup)
        begin = std::chrono::steady_clock::now();
      auto l = Take(left->Read()), r = Take(right->Read());
      Check(l && r && l->time == r->time, "Benchmark main inputs lost frame alignment");
      Check(
          track.start_ns >= 0 && GST_CLOCK_TIME_IS_VALID(l->time) && l->time >= uint64_t(track.start_ns),
          "Benchmark frame precedes the main track origin");
      // CameraSession maps each track's PTS to game time by subtracting its own MP4 origin.
      const auto expected_time = l->time - uint64_t(track.start_ns);
#ifdef HSTREAM_USE_HIP
      auto* ls = left_rgb.value;
      auto* rs = right_rgb.value;
      const auto convert = [stream](GstSample* sample, NvBufSurface* rgb) {
        const auto conversion = Take(hm::gpu::VaDecodeConversion::FromCaps(gst_sample_get_caps(sample)));
        const auto status = conversion.Convert(gst_sample_get_buffer(sample), *rgb, stream);
        Check(status.ok(), status.ToString());
      };
      convert(l->sample.get(), ls);
      convert(r->sample.get(), rs);
#else
      auto* lb = gst_sample_get_buffer(l->sample.get());
      auto* rb = gst_sample_get_buffer(r->sample.get());
      GstMapInfo lm{}, rm{};
      Check(
          gst_buffer_map(lb, &lm, GST_MAP_READ) && gst_buffer_map(rb, &rm, GST_MAP_READ),
          "Benchmark NVMM descriptor unavailable");
      auto* ls = reinterpret_cast<NvBufSurface*>(lm.data);
      auto* rs = reinterpret_cast<NvBufSurface*>(rm.data);
#endif
      NvBufSurfaceParams surfaces[2]{ls->surfaceList[0], rs->surfaceList[0]};
      NvBufSurface inputs{};
      inputs.batchSize = inputs.numFilled = 2;
      inputs.gpuId = 0;
      inputs.memType = ls->memType;
      inputs.surfaceList = surfaces;
      auto* batch = nvds_create_batch_meta(2);
      for (unsigned camera = 0; camera < 2; ++camera) {
        auto* frame = nvds_acquire_frame_meta_from_pool(batch);
        frame->batch_id = frame->source_id = frame->pad_index = camera;
        frame->frame_num = i;
        frame->buf_pts = expected_time;
        frame->num_surfaces_per_frame = 1;
        frame->source_frame_width = track.width;
        frame->source_frame_height = track.height;
        nvds_add_frame_meta_to_batch(batch, frame);
      }
      const auto joined = stitcher.GenerateOutput(batch, &inputs, stitched.value);
#ifndef HSTREAM_USE_HIP
      gst_buffer_unmap(lb, &lm);
      gst_buffer_unmap(rb, &rm);
#endif
      Check(joined.ok(), joined.ToString());
      const auto rendered = cropper.GenerateOutput(batch, stitched.value, output.value);
      Check(rendered.ok(), rendered.ToString());
      auto* final = static_cast<NvDsFrameMeta*>(batch->frame_meta_list->data);
      Check(
          batch->num_frames_in_batch == 1 && final->buf_pts == expected_time && final->frame_num == int(i),
          "Benchmark output lost a frame or changed its timestamp");
      nvds_destroy_batch_meta(batch);
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
    if (read)
      Check(cropper.Latest() != nullptr, "Reading benchmark did not observe the board");
    std::cout << "SCOREBOARD_BENCH enabled=" << enabled;
    if (benchmark_readings)
      std::cout << " readings=" << read;
    std::cout << " frames=" << measured << " width=" << track.width << " height=" << track.height
              << " seconds=" << seconds << " fps=" << measured / seconds << std::endl;
  }
}
void CheckBenchmarkWithTrackOrigin(const std::filesystem::path& baseline, cudaStream_t stream) {
  hm::media::test::Directory directory;
  const auto path = directory.path / "offset.mp4";
  hm::media::test::Ffmpeg(
      {"-f",
       "lavfi",
       "-i",
       "color=red:s=384x216:r=60",
       "-frames:v",
       "640",
       "-c:v",
       "libx264",
       "-threads",
       "1",
       "-preset",
       "ultrafast",
       "-x264-params",
       "colorprim=bt709:transfer=bt709:colormatrix=bt709:fullrange=off:chromaloc=0",
       "-output_ts_offset",
       "0.032",
       path.string()});
  const auto track = Take(hm::media::ReadMp4VideoTrack(path, 5 * GST_SECOND, {}));
  Check(track.start_ns > 0 && track.frames == 640, "Expected a nonzero origin and exactly 640 frames");
  Benchmark(path, path, baseline, stream, true);
}

void CheckLiveOverlay(const std::filesystem::path& baseline, cudaStream_t stream) {
#ifdef HSTREAM_USE_HIP
  constexpr auto plugin = "src/gst-plugins/gst-videoprep/libgsthstreamvideoprep.so";
#else
  constexpr auto plugin = "src/gst-plugins/gst-videoprep/libnvdsgst_videoprep.so";
#endif
  Check(hm::gst::test::load_plugin_from_runfiles(plugin), "Cannot load live cropper element");
  hm::media::test::Directory directory;
  const auto recording = directory.path / "live.mp4";
  hm::media::test::Ffmpeg(
      {"-f",
       "lavfi",
       "-i",
       "color=red:s=384x216:r=30:d=3",
       "-vf",
       "drawbox=x=202:y=53:w=4:h=15:color=white:t=fill,drawbox=x=202:y=72:w=4:h=16:color=white:t=fill",
       "-c:v",
       "libx264",
       "-preset",
       "ultrafast",
       recording.string()});
  auto* context = g_main_context_new();
  auto* loop = g_main_loop_new(context, FALSE);
  auto* server = gst_rtsp_server_new();
  gst_rtsp_server_set_address(server, "127.0.0.1");
  gst_rtsp_server_set_service(server, "0");
  auto* mounts = gst_rtsp_server_get_mount_points(server);
  auto* factory = gst_rtsp_media_factory_new();
  auto* escaped = g_strescape(recording.c_str(), nullptr);
  const auto launch = std::string("( filesrc location=\"") + escaped +
      "\" ! qtdemux name=d d.video_0 ! queue ! h264parse ! identity sync=true ! rtph264pay name=pay0 pt=96 )";
  g_free(escaped);
  gst_rtsp_media_factory_set_launch(factory, launch.c_str());
  g_signal_connect(
      factory,
      "media-configure",
      G_CALLBACK(+[](GstRTSPMediaFactory*, GstRTSPMedia*, gpointer) {
        g_usleep(300000); // Deliberately slow handshake; startup must await actual coverage.
      }),
      nullptr);
  gst_rtsp_mount_points_add_factory(mounts, "/scoreboard", factory);
  gst_object_unref(mounts);
  auto* source = gst_rtsp_server_create_source(server, nullptr, nullptr);
  Check(source, "Cannot start live scoreboard fixture");
  g_source_attach(source, context);
  std::thread serving([&] { g_main_loop_run(loop); });
  const auto cleanup = [&] {
    g_main_loop_quit(loop);
    serving.join();
    g_source_destroy(source);
    g_source_unref(source);
    gst_object_unref(server);
    g_main_loop_unref(loop);
    g_main_context_unref(context);
  };
  try {
    auto prepared = YAML::LoadFile(baseline.string());
    prepared["camera"] = YAML::Clone(prepared["rink"]["scoreboard"]["camera"]);
    prepared["camera"]["enabled"] = true;
    prepared["camera"]["uri"] =
        "rtsp://127.0.0.1:" + std::to_string(gst_rtsp_server_get_bound_port(server)) + "/scoreboard";
    prepared["camera"]["codec"] = "h264";
    prepared["camera"]["source_dimensions"] = YAML::Load("[384,216]");
    prepared["camera"]["polygon"] = YAML::Load("[[96,40],[223,40],[223,103],[96,103]]");
    prepared["game_directory"] = directory.path.string();
    prepared["resize_filter"] = "bilinear";
    prepared["sharpen_amount"] = 0;
    for (const bool initially_visible : {false, true}) {
      Surface input(320, 192, 2), stitched(320, 192), output(320, 192);
      std::vector<unsigned char> background(320 * 192 * 4, 32);
      for (size_t i = 3; i < background.size(); i += 4)
        background[i] = 255;
      input.Pixels(&background);
      input.Pixels(&background, 1);
      hm::stitcher::StitcherPriv stitcher(0, 2);
      Check(
          hm::stitcher::StitcherOutputFailureTestPeer::Prepare(stitcher, stream, 320, 192),
          "Live stitcher setup failed");
      auto* element = gst_element_factory_make("playcropper", nullptr);
      auto* clock = gst_system_clock_obtain();
      gst_element_set_clock(element, clock);
      {
        Cropper cropper(stream);
        const auto display =
            initially_visible ? hm::scoreboard::DisplayMode::kGenerated : hm::scoreboard::DisplayMode::kBoth;
        cropper.ReadScore(display);
        Check(cropper.SetProperty({"scoreboard-camera", Encoded(prepared)}), "Live camera config rejected");
        Check(cropper.SetProperty({"show-scoreboard", initially_visible ? "1" : "0"}), "Initial visibility rejected");
        hm::DSCustom_CreateParams params{};
        params.m_element = GST_BASE_TRANSFORM(element);
        const auto ready = cropper.PreCapsInit(&params);
        Check(ready.ok(), ready.ToString());
        gst_element_set_base_time(element, gst_clock_get_time(clock));
        for (unsigned index = 0; index < 24; ++index) {
          if (index == 12)
            Check(cropper.SetProperty({"show-scoreboard", "1"}), "Show rejected");
          auto* batch = nvds_create_batch_meta(2);
          for (unsigned camera = 0; camera < 2; ++camera) {
            auto* frame = nvds_acquire_frame_meta_from_pool(batch);
            frame->batch_id = frame->source_id = frame->pad_index = camera;
            frame->buf_pts = gst_util_uint64_scale(index, GST_SECOND, 60);
            frame->frame_num = index;
            frame->num_surfaces_per_frame = 1;
            frame->source_frame_width = 320;
            frame->source_frame_height = 192;
            nvds_add_frame_meta_to_batch(batch, frame);
          }
          auto status = stitcher.GenerateOutput(batch, input.value, stitched.value);
          Check(status.ok(), status.ToString());
          status = cropper.GenerateOutput(batch, stitched.value, output.value);
          Check(status.ok(), status.ToString());
          const auto* frame = static_cast<NvDsFrameMeta*>(batch->frame_meta_list->data);
          Check(
              batch->num_frames_in_batch == 1 && frame->frame_num == int(index) &&
                  frame->buf_pts == gst_util_uint64_scale(index, GST_SECOND, 60),
              "Live scoreboard changed game clock");
          const auto* reading = cropper.Latest();
          Check(
              reading && reading->time_ns <= frame->buf_pts && frame->buf_pts - reading->time_ns < 100 * GST_MSECOND &&
                  reading->fields.at("home_score") == std::optional<std::string>("1"),
              "Hidden and visible live boards must read the same one on the game clock");
          const auto pixels = output.Pixels();
          bool red_overlay = false;
          for (size_t y = 10; y < 30; ++y)
            for (size_t x = 20; x < 60; ++x) {
              const auto pixel = (y * 320 + x) * 4;
              red_overlay |= int(pixels[pixel]) > int(pixels[pixel + 2]) + 80;
            }
          Check(
              red_overlay == (!initially_visible && index >= 12),
              "Live overlay visibility changed output incorrectly at frame " + std::to_string(index));
          // Sample the HOME row next to the real camera and at its usual
          // indented position for the standalone graphic.
          const size_t panel_pixel = (12 * 320 + (initially_visible ? 85 : 175)) * 4;
          const bool navy = pixels[panel_pixel] + 15 < pixels[panel_pixel + 2];
          Check(navy == (initially_visible || index >= 12), "Generated scoreboard missing or drawn while hidden");
          nvds_destroy_batch_meta(batch);
        }
      }
      gst_object_unref(clock);
      gst_object_unref(element);
    }
  } catch (...) {
    cleanup();
    throw;
  }
  cleanup();
}
void CheckMixedOverlay(
    const std::filesystem::path& baseline,
    unsigned scoreboard_fps,
    unsigned game_fps,
    bool ten_bit,
    cudaStream_t stream) {
  hm::media::test::Directory directory;
  const auto path = directory.path / "scoreboard.mp4";
  hm::media::test::Ffmpeg(
      {"-f",
       "lavfi",
       "-i",
       "testsrc2=s=384x192:r=" + std::to_string(scoreboard_fps) + ":d=1",
       "-c:v",
       ten_bit ? "libx265" : "libx264",
       "-pix_fmt",
       ten_bit ? "yuv420p10le" : "yuv420p",
       "-preset",
       "ultrafast",
       "-bf",
       "2",
       ten_bit ? "-x265-params" : "-x264-params",
       ten_bit
           ? "pools=1:frame-threads=1:log-level=error:colorprim=bt709:transfer=bt709:colormatrix=bt709:range=limited"
           : "colorprim=bt709:transfer=bt709:colormatrix=bt709:fullrange=off",
       path.string()});
  YAML::Node prepared;
  prepared["resize_filter"] = "bilinear";
  prepared["sharpen_amount"] = 0;
  prepared["camera"] = YAML::Clone(YAML::LoadFile(baseline.string())["rink"]["scoreboard"]["camera"]);
  auto camera = prepared["camera"];
  camera["enabled"] = true;
  camera["files"].push_back(path.string());
  camera["source_dimensions"] = YAML::Load("[384,192]");
  camera["polygon"] = YAML::Load("[[96,40],[223,40],[223,103],[96,103]]");
  prepared["game_directory"] = directory.path.string();
  const auto config = ReferenceConfig(camera, directory.path);
  auto decoder = Take(hm::scoreboard::CameraDecoder::Create(config.decoder));
  Check(decoder->OpenFile(path, 0).ok(), "Reference reader failed");
  auto images = Take(hm::scoreboard::CameraImages::Create(0, 128, 64, scoreboard_fps));
  std::vector<std::shared_ptr<const hm::gpu::Image>> reference;
  for (unsigned i = 0; i < scoreboard_fps; ++i) {
    auto frame = Take(decoder->Read());
    Check(frame.has_value(), "Reference ended early");
    reference.push_back(Take(images->Copy(*frame, config.decoder.region)));
  }
  decoder.reset();
  {
    Surface input(320, 192, 2), stitched(320, 192), output(320, 192), expected(320, 192);
    std::vector<unsigned char> background(320 * 192 * 4, 32);
    for (size_t i = 3; i < background.size(); i += 4)
      background[i] = 255;
    input.Pixels(&background);
    input.Pixels(&background, 1);
    hm::stitcher::StitcherPriv stitcher(0, 2);
    Check(hm::stitcher::StitcherOutputFailureTestPeer::Prepare(stitcher, stream, 320, 192), "Stitcher setup failed");
    std::unique_ptr<GstElement, decltype(&gst_object_unref)> clock_element(gst_pipeline_new(nullptr), gst_object_unref);
    Cropper cropper(stream);
    // The run keeps its readings: the board's own camera is read on another path than the panorama, and posts
    // each reading it publishes like that one.
    std::unique_ptr<GstElement, decltype(&gst_object_unref)> poster(
        gst_element_factory_make("identity", nullptr), gst_object_unref);
    Check(poster != nullptr, "Could not make an element to post through");
    std::unique_ptr<GstBus, decltype(&gst_object_unref)> posted(gst_bus_new(), gst_object_unref);
    gst_element_set_bus(poster.get(), posted.get());
    cropper.Element(poster.get());
    cropper.ReadScore(hm::scoreboard::DisplayMode::kReal, "JETS", true);
    Check(cropper.SetProperty({"scoreboard-camera", Encoded(prepared)}), "Camera property rejected");
    const auto plan = Take(
        hm::scoreboard::MakePlan(
            config.decoder.region.polygon, 128, 64, 320, 192, 80, 40, hm::scoreboard::Position::kUpperLeft));
    for (int offset_frames : {0, int(game_fps / 10), -int(game_fps / 10)}) {
      prepared["camera"]["start_offset"] = offset_frames > 0 ? "00:00:00.1000"
          : offset_frames < 0                                ? "-00:00:00.1000"
                                                             : "00:00:00.0000";
      Check(cropper.SetProperty({"scoreboard-camera", Encoded(prepared)}), "Offset config rejected");
      for (unsigned origin : {0u, game_fps / 5, game_fps * 2 / 5}) {
        auto* flushing = gst_event_new_flush_start();
        Check(cropper.HandleEvent(flushing), "Cropper flush failed");
        gst_event_unref(flushing);
        auto* resumed = gst_event_new_flush_stop(TRUE);
        Check(stitcher.HandleEvent(resumed), "Stitcher seek reset failed");
        Check(cropper.HandleEvent(resumed), "Cropper seek reset failed");
        gst_event_unref(resumed);
        Check(
            cropper.SetProperty(
                {"scoreboard-camera-timeline", std::to_string(origin) + "," + std::to_string(game_fps) + ",1"}),
            "Game seek timeline rejected");
        // The shared AMD source rebases actual first-pair time, which can
        // fall between nominal game frames. A faster scoreboard distinguishes
        // the selected camera frame by its pixels.
        const bool fractional = scoreboard_fps == 120 && game_fps == 60;
        const auto phase = fractional ? 3 * GST_SECOND / (4 * game_fps) : 0;
        if (fractional)
          cropper.SetRecordingOrigin(clock_element.get(), gst_util_uint64_scale(origin, GST_SECOND, game_fps) + phase);
        Check(!cropper.Latest(), "Seek must clear the previous scoreboard observation");
        for (unsigned i = 0; i < game_fps - origin - std::max(0, offset_frames); ++i) {
          auto* batch = nvds_create_batch_meta(2);
          for (unsigned camera_index = 0; camera_index < 2; ++camera_index) {
            auto* frame = nvds_acquire_frame_meta_from_pool(batch);
            frame->batch_id = frame->source_id = frame->pad_index = camera_index;
            frame->buf_pts = gst_util_uint64_scale(i, GST_SECOND, game_fps);
            frame->frame_num = i;
            frame->num_surfaces_per_frame = 1;
            frame->source_frame_width = 320;
            frame->source_frame_height = 192;
            nvds_add_frame_meta_to_batch(batch, frame);
          }
          const auto stitched_status = stitcher.GenerateOutput(batch, input.value, stitched.value);
          Check(stitched_status.ok(), stitched_status.ToString());
          Check(
              batch->num_frames_in_batch == 1 && stitched.value->numFilled == 1,
              "Scoreboard camera changed the two-input stitch batch");
          const auto status = cropper.GenerateOutput(batch, stitched.value, output.value);
          auto* final = static_cast<NvDsFrameMeta*>(batch->frame_meta_list->data);
          Check(
              batch->num_frames_in_batch == 1 && final->frame_num == int(i) &&
                  final->buf_pts == gst_util_uint64_scale(i, GST_SECOND, game_fps),
              "Scoreboard rate changed the main frame count or presentation clock");
          nvds_destroy_batch_meta(batch);
          Check(status.ok(), status.ToString());
          Check(cudaStreamQuery(stream) == cudaSuccess, "Cropper released scoreboard before GPU completion");
          expected.Pixels(&background);
          const int source_frame = int(origin + i) + offset_frames;
          const auto* reading = cropper.Latest();
          const auto game_time = gst_util_uint64_scale(origin + i, GST_SECOND, game_fps) + phase;
          if (source_frame < 0)
            Check(!reading, "Negative camera offset must leave the reading empty");
          else
            Check(
                reading && reading->time_ns <= game_time && game_time - reading->time_ns <= 100 * GST_MSECOND,
                "Recorded scoreboard reading lost the game timeline after a seek");
          {
#if defined(__aarch64__) && !defined(HSTREAM_USE_HIP)
            hm::surface::EglSurfaceMapper mapper(expected.value, 0, false);
            Cuda(mapper.status());
            auto view = mapper.get_surface();
#else
            hm::surface::Surface view(&expected.value->surfaceList[0]);
#endif
            if (source_frame >= 0)
              Cuda(
                  hm::playcropper::CompositeScoreboard(
                      *reference[source_frame * scoreboard_fps / game_fps + (fractional ? 1 : 0)],
                      {view.dataptr(), view.pitch(), 320, 192, hm::gpu::PixelFormat::kRgba8},
                      plan,
                      stream));
            Cuda(cudaStreamSynchronize(stream));
          } // Release the Jetson EGL write mapping before Pixels() acquires its read mapping.
          const auto actual = output.Pixels(), wanted = expected.Pixels();
          int max_difference = 0;
          size_t different = 0;
          for (int y = plan.top; y < plan.top + plan.height; ++y)
            for (int x = plan.left; x < plan.left + plan.width; ++x)
              for (int c = 0; c < 4; ++c) {
                const auto pixel = (y * 320 + x) * 4 + c;
                const int difference = std::abs(int(actual[pixel]) - int(wanted[pixel]));
                max_difference = std::max(max_difference, difference);
                different += difference != 0;
              }
          Check(
              max_difference == 0,
              "Wrong scoreboard pixels: source_fps=" + std::to_string(scoreboard_fps) +
                  " game_fps=" + std::to_string(game_fps) + " ten_bit=" + std::to_string(ten_bit) + " origin=" +
                  std::to_string(origin) + " frame=" + std::to_string(i) + " offset=" + std::to_string(offset_frames) +
                  " source=" + std::to_string(source_frame) + " max_difference=" + std::to_string(max_difference) +
                  " different_channels=" + std::to_string(different));
        }
      }
    }
    size_t readings = 0;
    while (GstMessage* message = gst_bus_pop_filtered(posted.get(), GST_MESSAGE_ELEMENT)) {
      const GstStructure* structure = gst_message_get_structure(message);
      readings += structure && gst_structure_has_name(structure, "hstream-scoreboard-reading");
      gst_message_unref(message);
    }
    Check(readings > 0, "The scoreboard camera's reader posted none of the readings a run keeps");
    gst_element_set_bus(poster.get(), nullptr);
  }
}
} // namespace
int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  cudaStream_t stream = nullptr;
  try {
    Check(
        argc == 2 ||
            ((argc == 4 || argc == 5) &&
             (std::string(argv[2]) == "--benchmark" || std::string(argv[2]) == "--benchmark-readings")),
        "Expected baseline [--benchmark|--benchmark-readings recording [scoreboard]]");
#ifdef HSTREAM_USE_HIP
    const auto mode =
        hm::gpu::ParseVaImportMode(YAML::LoadFile(argv[1])["runtime"]["amd"]["va_import"].as<std::string>());
    Check(mode.has_value() && hm::gpu::SetVaImportMode(*mode).ok(), "Invalid scoreboard VA import policy");
#endif
    Cuda(cudaSetDevice(0));
    Cuda(cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking));
    if (argc >= 4) {
      Benchmark(
          argv[3], argc == 5 ? argv[4] : argv[3], argv[1], stream, std::string(argv[2]) == "--benchmark-readings");
      Cuda(cudaStreamDestroy(stream));
      return 0;
    }
    CheckBenchmarkWithTrackOrigin(argv[1], stream);
    CheckFullPanoramaInset(stream);
    CheckLiveOverlay(argv[1], stream);
    CheckMixedOverlay(argv[1], 25, 50, false, stream);
    CheckMixedOverlay(argv[1], 30, 60, true, stream);
    CheckMixedOverlay(argv[1], 120, 60, true, stream);
    CheckMixedOverlay(argv[1], 24, 60, false, stream);
    Cuda(cudaStreamDestroy(stream));
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    if (stream)
      cudaStreamDestroy(stream);
    return 1;
  }
}
