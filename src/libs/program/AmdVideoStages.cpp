#include "hstream/src/libs/program/AmdVideoStages.h"

#include <gst/video/video-info-dma.h>

#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <utility>

#include "hstream/src/libs/detection/VaDetectorImage.h"
#include "hstream/src/libs/draw_display/Scorebug.h"
#include "hstream/src/libs/gpu/ConvertImage.h"
#include "hstream/src/libs/media/CameraDisplayCaps.h"
#include "hstream/src/libs/program/VaProgramOutput.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/ControlMaskImages.h"
#include "hstream/src/libs/stitching/PanoStitcher.h"

namespace hm::program {
namespace {
class Failure : public std::exception {
 public:
  explicit Failure(absl::Status status) : status(std::move(status)) {}
  absl::Status status;
};
void Require(bool condition, absl::Status status) {
  if (!condition)
    throw Failure(std::move(status));
}
void Status(absl::Status status) {
  if (!status.ok())
    throw Failure(std::move(status));
}
template <class T>
T Take(absl::StatusOr<T> result) {
  Status(result.status());
  return std::move(*result);
}
void Hip(hipError_t status) {
  if (status != hipSuccess)
    throw Failure(absl::InternalError(hipGetErrorString(status)));
}
void Cleanup(hipError_t status) noexcept {
  if (status != hipSuccess)
    std::fprintf(stderr, "AMD Program cleanup: %s\n", hipGetErrorString(status));
}
class DeviceScope {
 public:
  explicit DeviceScope(int device) {
    Hip(hipGetDevice(&previous_));
    Hip(hipSetDevice(device));
  }
  ~DeviceScope() {
    Cleanup(hipSetDevice(previous_));
  }

 private:
  int previous_;
};
GstVideoInfo Info(GstSample* sample) {
  GstVideoInfoDmaDrm info{};
  Require(
      sample && gst_sample_get_buffer(sample) && gst_sample_get_caps(sample),
      absl::InvalidArgumentError("Program requires two video samples"));
  Require(
      gst_video_info_dma_drm_from_caps(&info, gst_sample_get_caps(sample)),
      absl::InvalidArgumentError("Program requires linear DMA-BUF caps"));
  Require(
      info.vinfo.width > 0 && info.vinfo.height > 0 && info.vinfo.fps_n > 0 && info.vinfo.fps_d > 0,
      absl::InvalidArgumentError("Program requires positive input dimensions and frame rate"));
  return info.vinfo;
}
} // namespace

struct AmdPanoramaFrame::Impl {
  int device;
  GstVideoInfo source{};
  std::unique_ptr<CudaMat<half4>> pixels;
  ~Impl() {
    int previous = -1;
    Cleanup(hipGetDevice(&previous));
    Cleanup(hipSetDevice(device));
    pixels.reset();
    if (previous >= 0)
      Cleanup(hipSetDevice(previous));
  }
};
AmdPanoramaFrame::AmdPanoramaFrame(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
AmdPanoramaFrame::~AmdPanoramaFrame() = default;
gpu::Image AmdPanoramaFrame::image() const {
  const auto& pixels = impl_->pixels;
  return {
      pixels->data(),
      nullptr,
      size_t(pixels->pitch()),
      0,
      pixels->width(),
      pixels->height(),
      gpu::PixelFormat::kRgba16Float};
}
const GstVideoInfo& AmdPanoramaFrame::source_info() const {
  return impl_->source;
}
int AmdPanoramaFrame::device() const {
  return impl_->device;
}

struct AmdStitcher::Impl {
  int device, width{}, height{};
  size_t maximum_frames;
  std::array<media::FrameFlip, 2> flips{};
  std::string generation;
  std::optional<stitching::StitchSourceSizes> source_sizes;
  cv::Mat rink_mask;
  hipStream_t stream{};
  std::unique_ptr<stitching::PanoStitcher<half4, half4>> stitcher;
  std::unique_ptr<CudaMat<half4>> left, right;
  std::vector<std::shared_ptr<AmdPanoramaFrame>> frames;
  // Per camera, the two allowed coded formats indexed by whether the chapter transposes.
  GstCaps* camera_caps[2][2]{};
  bool inputs_bound{false}, retired{false};
  Impl(int device, size_t maximum_frames) : device(device), maximum_frames(maximum_frames) {}
  ~Impl() {
    int previous = -1;
    Cleanup(hipGetDevice(&previous));
    Cleanup(hipSetDevice(device));
    if (stream)
      Cleanup(hipStreamSynchronize(stream));
    for (auto& camera : camera_caps)
      for (auto& caps : camera)
        gst_clear_caps(&caps);
    frames.clear();
    right.reset();
    left.reset();
    stitcher.reset();
    if (stream)
      Cleanup(hipStreamDestroy(stream));
    if (previous >= 0)
      Cleanup(hipSetDevice(previous));
  }
};
AmdStitcher::AmdStitcher(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
AmdStitcher::~AmdStitcher() = default;
absl::StatusOr<std::unique_ptr<AmdStitcher>> AmdStitcher::Create(
    const AmdProgramProcessorConfig& config,
    size_t maximum_frames) {
  return Create(
      {config.game_directory,
       config.detector.device,
       config.blend,
       config.compact_workspace,
       config.use_cuda_pano_n,
       config.flips,
       config.calibration},
      maximum_frames,
      true);
}
absl::StatusOr<std::unique_ptr<AmdStitcher>> AmdStitcher::Create(
    const AmdStitcherConfig& config,
    size_t maximum_frames,
    bool load_rink_mask) {
  if (!maximum_frames)
    return absl::InvalidArgumentError("Stitcher requires an explicit panorama frame bound");
  try {
    // Validate/pin the complete saved artifact set before creating GPU state. The lock and the
    // loader are the ones the shared stitcher element uses, so a generation this process
    // rendered itself is taken from the renderer's images here too.
    auto artifacts = Take(stitching::lock_stitching_artifacts_for_stitcher(config.game_directory, config.calibration.max_output_width));
    Require(
        artifacts.artifact_lock && artifacts.load_snapshot,
        absl::FailedPreconditionError("Program requires compatible saved stitching artifacts"));
    Status(ValidateLockedProgramCalibration(
        config.game_directory, config.calibration, *artifacts.artifact_lock, artifacts.generation_id));
    pano::ControlMasks masks;
    // Either call below can end with the masks of a second load, from the files, under a lock
    // of its own, when the renderer's images could not be used or did not verify.
    bool masks_loaded_again = false;
    const absl::Status loaded =
        stitching::LoadControlMasks(&artifacts, config.game_directory, config.calibration.max_output_width, &masks, nullptr, &masks_loaded_again);
    // The hand-over's cross-check reports its own failures: a difference, or a switch value it refuses.
    Require(
        loaded.ok(),
        absl::IsDataLoss(loaded) || absl::IsInvalidArgument(loaded)
            ? loaded
            : absl::FailedPreconditionError("Cannot load pinned Program control masks"));
    // As in the shared element: a load that was handed the images and whose published files then
    // hash wrong is made once more, from the files. A second load holds a lock of its own, so
    // the calibration is checked under it as it was under the first.
    bool loaded_again = false;
    Status(stitching::VerifyLoadedControlMasks(&artifacts, config.game_directory, config.calibration.max_output_width, &masks, &loaded_again));
    if (masks_loaded_again || loaded_again)
      Status(ValidateLockedProgramCalibration(
          config.game_directory, config.calibration, *artifacts.artifact_lock, artifacts.generation_id));
    Require(
        masks.canvas_width() == artifacts.canvas_size.width && masks.canvas_height() == artifacts.canvas_size.height,
        absl::FailedPreconditionError("Loaded Program control masks changed validated geometry"));
    auto generation = Take(
        stitching::stitched_output_generation_id(
            artifacts.generation_id, 0, masks.canvas_width(), masks.canvas_height()));
    const auto loaded_generation = artifacts.generation_id;
    artifacts.artifact_lock.reset();
    artifacts.load_snapshot.reset();
    Require(
        Take(stitching::current_stitched_output_generation_id(config.game_directory)) == generation,
        absl::FailedPreconditionError("AMD Program requires current unrotated saved geometry"));
    cv::Mat mask;
    if (load_rink_mask) {
      const auto& restart = config.calibration.restart;
      Require(
          !restart || !restart->mask_fingerprint.empty(),
          absl::FailedPreconditionError("Program restart requires the rink mask selected by calibration"));
      mask = Take(
          stitching::load_field_mask_for_loaded_generation(
              config.game_directory,
              generation,
              loaded_generation,
              config.calibration.invalidation_id.value_or(""),
              restart ? restart->mask_fingerprint : ""));
    }
    DeviceScope device(config.device);
    auto impl = std::make_unique<Impl>(config.device, maximum_frames);
    impl->flips = config.flips;
    impl->source_sizes = artifacts.source_sizes;
    impl->generation = std::move(generation);
    impl->rink_mask = mask;
    Hip(hipStreamCreateWithFlags(&impl->stream, hipStreamNonBlocking));
    impl->stitcher = std::make_unique<stitching::PanoStitcher<half4, half4>>(
        config.use_cuda_pano_n, 1, config.blend, masks, true, 0, config.compact_workspace);
    Require(impl->stitcher->status().ok(), absl::InternalError(impl->stitcher->status().message()));
    // Which of hm-cupano's stitchers this built, as the shared stitcher element reports its own.
    // The stitching benchmark's runner compares the record with the case it asked for.
    g_print("HSTREAM_STITCHER class=%s cameras=2\n", impl->stitcher->class_name());
    impl->width = impl->stitcher->canvas_width();
    impl->height = impl->stitcher->canvas_height();
    Require(
        !load_rink_mask || (impl->width == mask.cols && impl->height == mask.rows),
        absl::FailedPreconditionError("Program stitcher and rink mask geometry differ"));
    return std::unique_ptr<AmdStitcher>(new AmdStitcher(std::move(impl)));
  } catch (const Failure& error) {
    return error.status;
  } catch (const std::exception& error) {
    return absl::InternalError(std::string("AMD Program preparation: ") + error.what());
  }
}

absl::StatusOr<std::shared_ptr<const AmdPanoramaFrame>> AmdStitcher::Process(
    GstSample* left,
    GstSample* right,
    std::array<media::DisplayTransform, 2> display) {
  auto& impl = *impl_;
  if (impl.retired)
    return absl::FailedPreconditionError("AMD Program retired after processing failure");
  // A failed partial update must not be continued with old camera state or an
  // incomplete panorama. Reset is for healthy timeline discontinuities only.
  impl.retired = true;
  try {
    DeviceScope device(impl.device);
    const auto li = Info(left), ri = Info(right);
    Require(
        li.fps_n == ri.fps_n && li.fps_d == ri.fps_d &&
            gst_video_colorimetry_is_equal(&li.colorimetry, &ri.colorimetry),
        absl::InvalidArgumentError("Program camera frame rate or colorimetry differs"));
    stitching::StitchSourceSizes sizes{{{li.width, li.height}, {ri.width, ri.height}}};
    for (size_t i = 0; i < sizes.size(); ++i) {
      display[i] = display[i].corrected(impl.flips[i]);
      if (display[i].transpose)
        std::swap(sizes[i][0], sizes[i][1]);
    }
    GstCaps* caps[]{gst_sample_get_caps(left), gst_sample_get_caps(right)};
    if (impl.inputs_bound) {
      for (size_t i = 0; i < sizes.size(); ++i)
        Require(
            gst_caps_is_equal(caps[i], impl.camera_caps[i][display[i].transpose]),
            absl::InvalidArgumentError("Program input caps changed; reconstruct its calibrated processor"));
    } else {
      Status(stitching::CheckStitchSourceSizes(impl.source_sizes, sizes));
      impl.left = std::make_unique<CudaMat<half4>>(1, sizes[0][0], sizes[0][1]);
      impl.right = std::make_unique<CudaMat<half4>>(1, sizes[1][0], sizes[1][1]);
      Require(
          impl.left->is_valid() && impl.right->is_valid(),
          absl::ResourceExhaustedError("Cannot allocate Program camera workspace"));
      for (size_t i = 0; i < sizes.size(); ++i) {
        impl.camera_caps[i][display[i].transpose] = gst_caps_ref(caps[i]);
        impl.camera_caps[i][!display[i].transpose] = media::CameraDisplayCaps(caps[i], true);
      }
      impl.inputs_bound = true;
    }
    std::shared_ptr<AmdPanoramaFrame> frame;
    for (const auto& candidate : impl.frames) {
      if (candidate.use_count() == 1) {
        frame = candidate;
        break;
      }
    }
    if (!frame) {
      Require(
          impl.frames.size() < impl.maximum_frames,
          absl::ResourceExhaustedError("Downstream retains every bounded panorama frame"));
      auto storage = std::make_unique<AmdPanoramaFrame::Impl>();
      storage->device = impl.device;
      storage->pixels = std::make_unique<CudaMat<half4>>(1, impl.width, impl.height);
      Require(storage->pixels->is_valid(), absl::ResourceExhaustedError("Cannot allocate Program panorama"));
      frame = std::shared_ptr<AmdPanoramaFrame>(new AmdPanoramaFrame(std::move(storage)));
      impl.frames.push_back(frame);
    }
    frame->impl_->source = li;
    // Imports drain the stream on every exit, including conversion/stitch errors.
    auto a = Take(gpu::VaHipFrame::Import(gst_sample_get_buffer(left), impl.stream, gpu::VaHipFrame::Access::kRead));
    auto b = Take(gpu::VaHipFrame::Import(gst_sample_get_buffer(right), impl.stream, gpu::VaHipFrame::Access::kRead));
    const auto ai = Take(detection::DescribeVaDetectorImage(*a, li));
    const auto bi = Take(detection::DescribeVaDetectorImage(*b, ri));
    Hip(gpu::ConvertToRgba16Float(ai, impl.left->data(), impl.left->pitch(), impl.stream, display[0]));
    Hip(gpu::ConvertToRgba16Float(bi, impl.right->data(), impl.right->pitch(), impl.stream, display[1]));
    auto stitched = impl.stitcher->process(*impl.left, *impl.right, impl.stream, std::move(frame->impl_->pixels));
    Require(stitched.ok(), absl::InternalError(stitched.status().message()));
    frame->impl_->pixels = stitched.ConsumeValueOrDie();
    Status(a->Complete());
    Status(b->Complete());
    impl.retired = false;
    return std::shared_ptr<const AmdPanoramaFrame>(std::move(frame));
  } catch (const Failure& error) {
    return error.status;
  } catch (const std::exception& error) {
    return absl::InternalError(std::string("AMD Program processing: ") + error.what());
  }
}

int AmdStitcher::width() const {
  return impl_->width;
}
int AmdStitcher::height() const {
  return impl_->height;
}
const std::string& AmdStitcher::generation() const {
  return impl_->generation;
}
const cv::Mat& AmdStitcher::rink_mask() const {
  return impl_->rink_mask;
}

struct AmdDetector::Impl {
  int device;
  hipStream_t stream{};
  std::unique_ptr<detection::HipDetector> detector;
  bool retired{false};
  explicit Impl(int device) : device(device) {}
  ~Impl() {
    int previous = -1;
    Cleanup(hipGetDevice(&previous));
    Cleanup(hipSetDevice(device));
    if (stream)
      Cleanup(hipStreamSynchronize(stream));
    detector.reset();
    if (stream)
      Cleanup(hipStreamDestroy(stream));
    if (previous >= 0)
      Cleanup(hipSetDevice(previous));
  }
};
AmdDetector::AmdDetector(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
AmdDetector::~AmdDetector() = default;
const std::string& AmdDetector::program_key() const {
  return impl_->detector->program_key();
}
absl::StatusOr<std::unique_ptr<AmdDetector>> AmdDetector::Create(const detection::DetectorConfig& config) {
  try {
    DeviceScope device(config.device);
    auto impl = std::make_unique<Impl>(config.device);
    Hip(hipStreamCreateWithFlags(&impl->stream, hipStreamNonBlocking));
    impl->detector = Take(detection::HipDetector::Create(config));
    return std::unique_ptr<AmdDetector>(new AmdDetector(std::move(impl)));
  } catch (const Failure& error) {
    return error.status;
  } catch (const std::exception& error) {
    return absl::InternalError(error.what());
  }
}
absl::StatusOr<std::vector<detection::Proposal>> AmdDetector::Process(const AmdPanoramaFrame& frame) {
  return Process(frame.image(), frame.device());
}
absl::StatusOr<std::vector<detection::Proposal>> AmdDetector::Process(const gpu::Image& image, int device_id) {
  auto& impl = *impl_;
  if (impl.retired || device_id != impl.device)
    return absl::FailedPreconditionError("Invalid or retired AMD inference device");
  impl.retired = true;
  try {
    DeviceScope device(impl.device);
    auto detections = impl.detector->Detect(image, impl.stream);
    impl.retired = !detections.ok();
    return detections;
  } catch (const Failure& error) {
    return error.status;
  } catch (const std::exception& error) {
    return absl::InternalError(error.what());
  }
}

struct AmdProgramRenderer::Impl {
  int device;
  hipStream_t stream{};
  std::unique_ptr<draw_display::analytics::Compositor> preview_compositor;
  draw_display::analytics::CommandList scoreboard_commands;
  bool retired{false};
  explicit Impl(int device) : device(device) {}
  ~Impl() {
    int previous = -1;
    Cleanup(hipGetDevice(&previous));
    Cleanup(hipSetDevice(device));
    if (stream)
      Cleanup(hipStreamSynchronize(stream));
    preview_compositor.reset();
    if (stream)
      Cleanup(hipStreamDestroy(stream));
    if (previous >= 0)
      Cleanup(hipSetDevice(previous));
  }
};
AmdProgramRenderer::AmdProgramRenderer(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
AmdProgramRenderer::~AmdProgramRenderer() = default;
bool AmdProgramRenderer::healthy() const {
  return !impl_->retired;
}
absl::StatusOr<std::unique_ptr<AmdProgramRenderer>> AmdProgramRenderer::Create(int device) {
  try {
    DeviceScope scope(device);
    auto impl = std::make_unique<Impl>(device);
    Hip(hipStreamCreateWithFlags(&impl->stream, hipStreamNonBlocking));
    return std::unique_ptr<AmdProgramRenderer>(new AmdProgramRenderer(std::move(impl)));
  } catch (const Failure& error) {
    return error.status;
  } catch (const std::exception& error) {
    return absl::InternalError(error.what());
  }
}
absl::Status AmdProgramRenderer::Render(
    const AmdPanoramaFrame& frame,
    const std::optional<hm::BBox>& crop,
    GstBuffer* output,
    const GstVideoInfo& info,
    const ProgramRenderSettings& settings,
    ProgramPreviewBoxes* preview) {
  auto& impl = *impl_;
  if (impl.retired || frame.device() != impl.device)
    return absl::FailedPreconditionError("AMD Program has no completed frame to render");
  if (!output || GST_VIDEO_INFO_WIDTH(&info) <= 0 || GST_VIDEO_INFO_HEIGHT(&info) <= 0 ||
      !std::isfinite(settings.fixed_edge_rotation_angle_left) ||
      !std::isfinite(settings.fixed_edge_rotation_angle_right) || !std::isfinite(settings.shadow_lift_percent) ||
      settings.shadow_lift_percent < 0 || settings.shadow_lift_percent > 100 || !std::isfinite(settings.exposure) ||
      settings.exposure < 0 || settings.exposure > 1.3f)
    return absl::InvalidArgumentError("Invalid Program output or rendering settings");
  if (info.colorimetry.primaries != frame.source_info().colorimetry.primaries ||
      info.colorimetry.transfer != frame.source_info().colorimetry.transfer)
    return absl::InvalidArgumentError("Program output must preserve source color primaries and transfer");
  impl.retired = true;
  try {
    DeviceScope device(impl.device);
    const auto tracking_box = Take(
        playcropper::ResolveTrackingBox(
            frame.image().width,
            frame.image().height,
            frame.image().width,
            frame.image().height,
            GST_VIDEO_INFO_WIDTH(&info),
            GST_VIDEO_INFO_HEIGHT(&info),
            crop));
    const auto transform = playcropper::CalculateFrameTransformGeometry(
        frame.image().width,
        frame.image().height,
        tracking_box,
        settings.no_crop,
        settings.fixed_edge_rotation_angle_left,
        settings.fixed_edge_rotation_angle_right);
    auto destination = Take(gpu::VaHipFrame::Import(output, impl.stream, gpu::VaHipFrame::Access::kWrite));
    const auto yuv = Take(playcropper::DescribeVaProgramOutput(*destination, info));
    Hip(playcropper::RenderProgramYuv(
        frame.image(),
        yuv,
        transform,
        settings.shadow_lift_percent,
        settings.lift_shadow_black_point,
        settings.exposure,
        impl.stream,
        settings.scoreboard ? &*settings.scoreboard : nullptr,
        settings.scoreboard_source.get()));
    namespace a = draw_display::analytics;
    a::ImageView image{
        yuv.y,
        yuv.y_pitch,
        unsigned(yuv.width),
        unsigned(yuv.height),
        yuv.format == gpu::PixelFormat::kP010 ? a::PixelFormat::kP010 : a::PixelFormat::kNv12};
    image.chroma = yuv.uv;
    image.chroma_pitch = yuv.uv_pitch;
    image.explicit_yuv_encoding = true;
    image.yuv_encoding = yuv.color;
    if (preview) {
      const auto& commands = preview->Build(transform, yuv.width, yuv.height);
      if (!commands.empty()) {
        Require(yuv.format == gpu::PixelFormat::kP010, absl::InvalidArgumentError("Preview boxes require P010 output"));
        if (!impl.preview_compositor)
          impl.preview_compositor = std::make_unique<a::Compositor>();
        const auto drawn = impl.preview_compositor->Render(image, commands, impl.stream);
        if (drawn.status == a::RenderStatus::kCudaError)
          Hip(drawn.cuda_error);
        Require(
            drawn.status != a::RenderStatus::kInvalidArgument,
            absl::InternalError("Invalid Program preview overlay geometry"));
        if (drawn.status != a::RenderStatus::kOk)
          g_printerr(
              "HSTREAM_PREVIEW_OVERLAY_DIAGNOSTIC layer=players status=suppressed reason=%s\n",
              a::ToString(drawn.status));
      }
    }
    if (settings.generated_scoreboard) {
      auto& commands = impl.scoreboard_commands;
      commands.Clear();
      const auto& real = settings.scoreboard;
      Require(
          settings.scoreboard_teams &&
              draw_display::AppendScorebug(
                  &commands,
                  *settings.generated_scoreboard,
                  *settings.scoreboard_teams,
                  yuv.width,
                  yuv.height,
                  settings.scoreboard_position,
                  settings.scoreboard_scale,
                  real ? real->width : 0,
                  real ? real->height : 0),
          absl::FailedPreconditionError(
              "Cannot fit the generated scoreboard. Reduce scoreboard scale or select generated only"));
      if (!impl.preview_compositor)
        impl.preview_compositor = std::make_unique<a::Compositor>();
      auto drawn = impl.preview_compositor->Render(image, commands, impl.stream);
      if (drawn.status == a::RenderStatus::kBusy) {
        Hip(hipStreamSynchronize(impl.stream));
        drawn = impl.preview_compositor->Render(image, commands, impl.stream);
      }
      if (drawn.status == a::RenderStatus::kCudaError)
        Hip(drawn.cuda_error);
      Require(
          drawn.status == a::RenderStatus::kOk,
          absl::FailedPreconditionError(
              std::string("Cannot draw the generated scoreboard: ") + a::ToString(drawn.status)));
    }
    Status(destination->Complete());
    impl.retired = false;
    return absl::OkStatus();
  } catch (const Failure& error) {
    return error.status;
  } catch (const std::exception& error) {
    return absl::InternalError(std::string("AMD Program rendering: ") + error.what());
  }
}

} // namespace hm::program
