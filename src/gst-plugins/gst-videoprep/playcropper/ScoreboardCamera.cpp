#include "hstream/src/gst-plugins/gst-videoprep/playcropper/playcropper.h"
#include "hstream/src/libs/program/ProgramGpu.h"
#include "hstream/src/libs/program/ProgramScoreboardConfig.h"

#ifdef HSTREAM_USE_HIP
#include "hstream/src/libs/gpu/vaapi/VaOutputPool.h"
#else
#include "hstream/src/libs/scoreboard/SourceSegmentClock.h"
#endif

#include <cmath>
#include <sstream>

namespace hm::playcropper {
absl::Status PlayCropperPriv::ConfigureScoreboardCamera(const std::string& encoded) {
  gsize size = 0;
  auto padded = encoded;
  while (padded.size() % 4)
    padded.push_back('=');
  auto* bytes = g_base64_decode(padded.c_str(), &size);
  auto* canonical = g_base64_encode(bytes, size);
  const bool valid = canonical && padded == canonical;
  g_free(canonical);
  const std::string text(reinterpret_cast<const char*>(bytes), size);
  g_free(bytes);
  if (!valid)
    return absl::InvalidArgumentError("Invalid encoded scoreboard camera configuration");
  try {
    const auto value = YAML::Load(text);
    if (value["resize_filter"].as<std::string>() != "bilinear" || value["sharpen_amount"].as<double>() != 0)
      return absl::UnimplementedError("Independent scoreboard requires bilinear sampling without sharpening");
#ifdef HSTREAM_USE_HIP
    constexpr auto backend = scoreboard::CameraDecodeBackend::kVa;
#else
    constexpr auto backend = scoreboard::CameraDecodeBackend::kNvidia;
#endif
    auto config = scoreboard::ResolveCameraConfig(
        value["camera"], value["game_directory"].as<std::string>(), backend, m_gpuId, {});
    if (!config.ok())
      return config.status();
#ifdef HSTREAM_USE_HIP
    if (*config) {
      HM_ASSIGN_OR_RETURN((*config)->decoder.render_node, gpu::VaOutputPool::RenderNodeForDevice(m_gpuId));
    }
#endif
    CancelScoreboardCamera();
    {
      std::lock_guard<std::mutex> lock(scoreboard_camera_mutex_);
      scoreboard_camera_session_.reset();
    }
    scoreboard_camera_config_ = std::move(*config);
    layout_camera_failed_ = false;
    if (scoreboard_observer_)
      scoreboard_observer_->Reset();
    scoreboard_camera_enabled_.store(scoreboard_camera_config_.has_value(), std::memory_order_release);
    scoreboard_camera_stopping_.store(false, std::memory_order_release);
    scoreboard_camera_plan_.reset();
    return absl::OkStatus();
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Invalid scoreboard camera configuration: ") + error.what());
  }
}
absl::Status PlayCropperPriv::SetScoreboardCameraTimeline(const std::string& value) {
  if (layout_frame_)
    layout_frame_->Reset();
  layout_camera_failed_ = false;
  const bool raw_only = value == "source-segment";
  int64_t origin = 0;
  int numerator = 0, denominator = 0;
  bool segment_clock = raw_only;
  if (!raw_only) {
    std::istringstream input(value);
    char first, second;
    if (!(input >> origin >> first >> numerator >> second >> denominator) || first != ',' || second != ',' ||
        origin < 0 || numerator <= 0 || denominator <= 0)
      return absl::InvalidArgumentError("Scoreboard timeline requires an origin frame and rational rate");
    if (!(input >> std::ws).eof()) {
      std::string suffix;
      std::getline(input, suffix);
      if (suffix != ",source-segment")
        return absl::InvalidArgumentError("Unknown scoreboard timeline format");
      segment_clock = true;
    }
  }
  CancelScoreboardCamera();
  {
    std::lock_guard<std::mutex> lock(scoreboard_camera_mutex_);
    scoreboard_camera_session_.reset();
  }
  scoreboard_camera_stopping_.store(false, std::memory_order_release);
  if (scoreboard_observer_)
    scoreboard_observer_->Reset();
  scoreboard_source_segment_clock_ = segment_clock;
  scoreboard_camera_origin_frame_ = origin;
  scoreboard_camera_fps_n_ = numerator;
  scoreboard_camera_fps_d_ = denominator;
  return absl::OkStatus();
}
void PlayCropperPriv::CancelScoreboardCamera() {
  std::shared_ptr<scoreboard::CameraSession> session;
  {
    std::lock_guard<std::mutex> lock(scoreboard_camera_mutex_);
    session = scoreboard_camera_session_;
  }
  if (session)
    session->Cancel();
}
bool PlayCropperPriv::HandleEvent(GstEvent* event) {
  if (GST_EVENT_TYPE(event) == GST_EVENT_FLUSH_START) {
    if (layout_frame_)
      layout_frame_->SetFlushing(true);
    scoreboard_camera_stopping_.store(true, std::memory_order_release);
    CancelScoreboardCamera();
  }
  if (GST_EVENT_TYPE(event) == GST_EVENT_FLUSH_STOP && scoreboard_source_segment_clock_)
    scoreboard_camera_stopping_.store(false, std::memory_order_release);
  if (GST_EVENT_TYPE(event) == GST_EVENT_CUSTOM_DOWNSTREAM_OOB) {
    const auto* structure = gst_event_get_structure(event);
    if (structure && gst_structure_has_name(structure, "hstream-scoreboard-timeline")) {
      const auto* value = gst_structure_get_string(structure, "value");
      return value && SetProperty({"scoreboard-camera-timeline", value});
    }
  }
  const bool handled = Super::HandleEvent(event);
  if (GST_EVENT_TYPE(event) == GST_EVENT_FLUSH_STOP && layout_frame_)
    layout_frame_->SetFlushing(false);
  return handled;
}
absl::Status PlayCropperPriv::StartScoreboardCamera(int64_t game_start) {
  auto config = *scoreboard_camera_config_;
  config.game_start_ns = game_start;
  config.epoch = ++scoreboard_camera_epoch_;
  GstClock* clock = nullptr;
  if (config.decoder.live) {
    // Start on the shared clock before the game graph chooses its base time.
    // CameraSession converts running PTS back to absolute clock coordinates.
    clock = gst_system_clock_obtain();
    config.live_clock = clock;
    config.live_base_time = gst_clock_get_time(clock);
  }
  auto started = scoreboard::CameraSession::Start(config);
  if (clock)
    gst_object_unref(clock);
  if (!started.ok())
    return started.status();
  std::shared_ptr<scoreboard::CameraSession> session(std::move(*started));
  {
    std::lock_guard<std::mutex> lock(scoreboard_camera_mutex_);
    scoreboard_camera_session_ = session;
  }
  if (scoreboard_camera_stopping_.load(std::memory_order_acquire))
    session->Cancel();
  return config.decoder.live ? session->WaitReady() : absl::OkStatus();
}
absl::StatusOr<GstClockTime> PlayCropperPriv::ScoreboardGameTime(const NvDsFrameMeta* frame) const {
  if (!frame || !GST_CLOCK_TIME_IS_VALID(frame->buf_pts))
    return absl::DataLossError("Scoreboard readings require a valid game timestamp");
#ifndef HSTREAM_USE_HIP
  if (scoreboard_source_segment_clock_) {
    if (const auto stamp = scoreboard::SourceSegmentGameTime(frame))
      return *stamp;
    if (!scoreboard_camera_fps_n_)
      return absl::DataLossError("Plain file frame lost its scoreboard game clock");
  }
#endif
  // Live camera running time is already relative to the game pipeline.
  if (!scoreboard_camera_fps_n_)
    return frame->buf_pts;
  const scoreboard::PausedLayoutFrame::Timeline timeline{
      0, scoreboard_camera_origin_frame_, scoreboard_camera_fps_n_, scoreboard_camera_fps_d_, false};
  return timeline.Time(frame->buf_pts);
}

absl::Status PlayCropperPriv::RenderScoreboardCamera(
    surface::Surface output,
    const NvDsFrameMeta* frame,
    cudaStream_t stream) {
  if (!frame || !GST_CLOCK_TIME_IS_VALID(frame->buf_pts))
    return absl::DataLossError("Scoreboard overlay requires the output presentation timestamp");
  uint64_t game_time;
  if (scoreboard_camera_config_->decoder.live) {
    auto* actual = gst_element_get_clock(scoreboard_camera_element_);
    auto* expected = gst_system_clock_obtain();
    const bool same_clock = actual == expected;
    if (actual)
      gst_object_unref(actual);
    gst_object_unref(expected);
    const auto base = gst_element_get_base_time(scoreboard_camera_element_);
    if (!same_clock || !GST_CLOCK_TIME_IS_VALID(base) || base > INT64_MAX || frame->buf_pts > INT64_MAX - base)
      return absl::FailedPreconditionError("Live scoreboard and game must share the system clock");
    game_time = base + frame->buf_pts;
  } else {
    if (!scoreboard_camera_fps_n_ && !scoreboard_source_segment_clock_)
      return absl::FailedPreconditionError("Recorded scoreboard has no game-frame timeline");
    HM_ASSIGN_OR_RETURN(game_time, ScoreboardGameTime(frame));
    game_time = scoreboard::PausedLayoutFrame::RecordingTime(scoreboard_camera_element_, frame->buf_pts, game_time);
    if (!GST_CLOCK_TIME_IS_VALID(game_time)) {
      if (layout_frame_)
        layout_frame_->Reset(
            "Waiting for a current scoreboard timestamp.", scoreboard::PausedLayoutFrame::Unavailable::kClock);
      return absl::OkStatus();
    }
  }
  if (game_time > INT64_MAX)
    return absl::OutOfRangeError("Scoreboard game time exceeds signed clock range");
  // A negative UI start offset deliberately leaves the output unobscured
  // until source time zero. This is the only permitted missing-frame interval.
  const auto overlay_time = scoreboard_camera_config_->decoder.live ? frame->buf_pts : game_time;
  if (scoreboard_camera_config_->offset_ns > 0 && overlay_time < uint64_t(scoreboard_camera_config_->offset_ns)) {
    if (layout_frame_)
      layout_frame_->Reset(
          "The scoreboard camera has not reached its configured start.",
          scoreboard::PausedLayoutFrame::Unavailable::kCameraWait);
    if (scoreboard_observer_)
      scoreboard_observer_->Reset();
    return absl::OkStatus();
  }
  std::shared_ptr<scoreboard::CameraSession> session;
  {
    std::lock_guard<std::mutex> lock(scoreboard_camera_mutex_);
    session = scoreboard_camera_session_;
  }
  if (!session) {
    HM_RETURN_IF_ERROR(StartScoreboardCamera(game_time));
    std::lock_guard<std::mutex> lock(scoreboard_camera_mutex_);
    session = scoreboard_camera_session_;
  }
  std::shared_ptr<const gpu::Image> image;
  HM_ASSIGN_OR_RETURN(image, session->Select(game_time));
  // Both the hidden editor crop and a visible overlay enqueue work using this
  // image. The next GenerateOutput releases it after this frame's GPU fence.
  if (layout_frame_ || ShowRealScoreboard())
    scoreboard_camera_images_.push_back(image);
  if (layout_frame_)
    layout_frame_->Observe(
        *image,
        scoreboard_camera_config_->decoder.region.polygon,
        scoreboard_flip_,
        layout_dimension_limit_,
        overlay_time,
        true,
        stream,
        frame->buf_pts);
  // Continue draining the bounded live queue while hidden. A later Show uses
  // the same camera clock and cannot start a connection behind the game frame.
  if (scoreboard_observer_ && !scoreboard_selection_cancelled_)
    HM_RETURN_IF_ERROR(scoreboard_observer_->Observe(
        *image,
        scoreboard_camera_config_->decoder.region.polygon,
        scoreboard_flip_,
        overlay_time,
        stream,
        GST_ELEMENT_CAST(m_element)));
  if (!ShowRealScoreboard())
    return absl::OkStatus();
  const auto position = scoreboard_frame_position_;
  if (!scoreboard_camera_plan_ || scoreboard_camera_plan_->output_width != int(output.width()) ||
      scoreboard_camera_plan_->output_height != int(output.height()) || scoreboard_camera_plan_position_ != position) {
    const auto dimension = [](const std::string& value, int extent, double scale) -> absl::StatusOr<int> {
      if (value.empty())
        return absl::InvalidArgumentError("Scoreboard dimensions must be resolved from the baseline");
      const bool percent = value.front() == '%';
      char* end = nullptr;
      const char* start = value.c_str() + (percent ? 1 : 0);
      const double parsed = std::strtod(start, &end);
      const double pixels = scale * parsed * (percent ? extent / 100.0 : 1.0);
      if (end == start || *end || !std::isfinite(pixels) || pixels < 2 || pixels > extent)
        return absl::InvalidArgumentError("Scoreboard dimensions must fit the output");
      return static_cast<int>(pixels);
    };
    int width;
    HM_ASSIGN_OR_RETURN(width, dimension(scoreboard_projected_width_, output.width(), scoreboard_scale_));
    int height;
    HM_ASSIGN_OR_RETURN(height, dimension(scoreboard_projected_height_, output.height(), scoreboard_scale_));
    const auto& region = scoreboard_camera_config_->decoder.region;
    scoreboard::Plan plan;
    HM_ASSIGN_OR_RETURN(
        plan,
        scoreboard::MakePlan(
            region.polygon,
            region.width,
            region.height,
            output.width(),
            output.height(),
            width,
            height,
            position,
            scoreboard_flip_,
            scoreboard_display_ == scoreboard::DisplayMode::kBoth));
    if (scoreboard_display_ == scoreboard::DisplayMode::kBoth)
      HM_RETURN_IF_ERROR(program::FitCombinedScoreboardPlan(plan, position, scoreboard_scale_, *scoreboard_teams_));
    scoreboard_camera_plan_ = plan;
    scoreboard_camera_plan_position_ = position;
  }
  return to_status(CompositeScoreboard(
      *image,
      {output.dataptr(), output.pitch(), int(output.width()), int(output.height()), gpu::PixelFormat::kRgba8},
      *scoreboard_camera_plan_,
      stream));
}
} // namespace hm::playcropper
