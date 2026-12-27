#include "hstream/src/gst-plugins/gst-videoprep/playcropper/playcropper.h"
#include <assert.h>
#include "hstream/src/libs/gpu/Runtime.h"
#ifndef HSTREAM_USE_HIP
#include <cuda.h>
#include <cuda_runtime.h>
#include <npp.h>
#else
#include "hstream/src/libs/gpu/vaapi/PackedHipSurface.h"
#endif
#include <gst/base/gstbasetransform.h>
#include <gst/gst.h>
#include <gst/video/video.h>
#include <opencv4/opencv2/core/types.hpp>
#include <string.h>
#include <unistd.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <sstream>
#include <tuple>
#include <vector>
#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_split.h"
#include "cupano/pano/cudaMat.h"
#include "hstream/src/gst-plugins/gst-playtracker/PlayTrackerCtx.h"
#include "hstream/src/gst-plugins/gst-videoprep/algorithm-base/preputils.h"
#include "hstream/src/gst-plugins/gst-videoprep/playcropper/ShadowToneCurve.h"
#include "hstream/src/gst-plugins/gst-videoprep/playcropper/cudaPlayCropper.h"
#include "hstream/src/gst-plugins/gst-videoprep/playtracker/playtracker_payload.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/common/PersonRoles.h"
#include "hstream/src/libs/common/PreviewOverlayMeta.h"
#include "hstream/src/libs/common/Status.h"
#include "hstream/src/libs/common/utils.h"
#include "hstream/src/libs/draw_display/DrawDisplayMeta.h"
#include "hstream/src/libs/draw_display/Fonts.h"
#include "hstream/src/libs/draw_display/Scorebug.h"
#include "hstream/src/libs/draw_display/Watermark.h"
#include "hstream/src/libs/program/ProgramScoreboardConfig.h"
#include "hstream/src/libs/program/ScoreboardReadingProperty.h"
#include "hstream/src/libs/scoreboard/ScoreboardPolygon.h"
#include "hstream/src/libs/stitching/ConfigureStitching.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/StitchedOutputGenerationPayload.h"
#include "nvdsmeta.h"
#include "yaml-cpp/yaml.h"

#if defined(__aarch64__) && !defined(HSTREAM_USE_HIP)
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include "cudaEGL.h"
#endif

// #define SCRATCH_USE_ALIGNED_PITCH

#define PLAYCROPPER_USE_ONE_KERNEL

namespace hm {
namespace playcropper {

// using PlayTrackerPayload = hm::playtracker::PlayTrackerPayload;

namespace {

bool parse_finite_float(const std::string& value, float* out) {
  if (!out || value.empty()) {
    return false;
  }
  char* end = nullptr;
  errno = 0;
  const float parsed = std::strtof(value.c_str(), &end);
  if (value.c_str() == end || errno == ERANGE || !std::isfinite(parsed)) {
    return false;
  }
  while (end && *end && std::isspace(static_cast<unsigned char>(*end))) {
    ++end;
  }
  if (!end || *end != '\0') {
    return false;
  }
  *out = parsed;
  return true;
}

bool parse_boolean(const std::string& value, bool* out) {
  if (!out) {
    return false;
  }
  const size_t begin = value.find_first_not_of(" \t\r\n");
  if (begin == std::string::npos) {
    return false;
  }
  const size_t end = value.find_last_not_of(" \t\r\n");
  std::string normalized = value.substr(begin, end - begin + 1);
  std::transform(normalized.begin(), normalized.end(), normalized.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  if (normalized == "1" || normalized == "true") {
    *out = true;
    return true;
  }
  if (normalized == "0" || normalized == "false") {
    *out = false;
    return true;
  }
  return false;
}

size_t round_down_even(size_t value) {
  if (value <= 2) {
    return 2;
  }
  return (value / 2) * 2;
}

Point rotate_point(const Point& point, const Point& anchor_point, float angle_degrees) {
  const float radians = angle_degrees * (M_PI / 180.0f);
  const float sin_theta = std::sin(radians);
  const float cos_theta = std::cos(radians);
  const float dx = point.x - anchor_point.x;
  const float dy = point.y - anchor_point.y;
  return Point{
      .x = anchor_point.x + (dx * cos_theta - dy * sin_theta), .y = anchor_point.y + (dx * sin_theta + dy * cos_theta)};
}

Point input_point_to_output(
    const Point& input_point,
    const BBox& src_rect,
    float angle,
    const Point& anchor_point,
    const BBox& crop_box,
    const BBox& output_rect) {
  const Point cropped_point{.x = input_point.x - src_rect.left, .y = input_point.y - src_rect.top};
  const Point crop_space_point = rotate_point(cropped_point, anchor_point, angle);
  return Point{
      .x = output_rect.left + ((crop_space_point.x - crop_box.left) / crop_box.width()) * output_rect.width(),
      .y = output_rect.top + ((crop_space_point.y - crop_box.top) / crop_box.height()) * output_rect.height()};
}

bool transform_box_to_output(
    const BBox& source_box,
    float scale_w,
    float scale_h,
    const BBox& src_rect,
    float angle,
    const Point& anchor_point,
    const BBox& crop_box,
    const BBox& output_rect,
    BBox* transformed_box) {
  const BBox input_box = source_box.make_canvas_scaled(scale_w, scale_h);
  const std::array<Point, 4> points = {
      Point{.x = input_box.left, .y = input_box.top},
      Point{.x = input_box.right, .y = input_box.top},
      Point{.x = input_box.right, .y = input_box.bottom},
      Point{.x = input_box.left, .y = input_box.bottom},
  };

  float left = std::numeric_limits<float>::max();
  float top = std::numeric_limits<float>::max();
  float right = std::numeric_limits<float>::lowest();
  float bottom = std::numeric_limits<float>::lowest();
  for (const Point& point : points) {
    const Point output_point = input_point_to_output(point, src_rect, angle, anchor_point, crop_box, output_rect);
    left = std::min(left, output_point.x);
    top = std::min(top, output_point.y);
    right = std::max(right, output_point.x);
    bottom = std::max(bottom, output_point.y);
  }

  transformed_box->left = std::max(left, output_rect.left);
  transformed_box->top = std::max(top, output_rect.top);
  transformed_box->right = std::min(right, output_rect.right);
  transformed_box->bottom = std::min(bottom, output_rect.bottom);
  return transformed_box->right > transformed_box->left && transformed_box->bottom > transformed_box->top;
}

void set_bbox_coords(NvBbox_Coords& coords, const BBox& box) {
  coords.left = box.left;
  coords.top = box.top;
  coords.width = box.width();
  coords.height = box.height();
}

void clear_bbox_coords(NvBbox_Coords& coords) {
  coords.left = 0;
  coords.top = 0;
  coords.width = 0;
  coords.height = 0;
}

bool bbox_coords_are_valid(const NvBbox_Coords& coords) {
  return coords.width > 0 && coords.height > 0;
}

} // namespace

absl::Status PlayCropperPriv::PreCapsInit(DSCustom_CreateParams* params) {
  // Not an in-place transform
  m_inVideoFmt = GST_VIDEO_FORMAT_RGBA;
  m_outVideoFmt = GST_VIDEO_FORMAT_RGBA;
  if (params && params->config_file) {
    config_file_ = params->config_file;
  }
  guint output_width = 0;
  guint output_height = 0;
  g_object_get(G_OBJECT(params->m_element), "output-width", &output_width, "output-height", &output_height, NULL);
  runtime_output_size_ = !(output_width && output_height);
  scoreboard_camera_element_ = GST_ELEMENT(params->m_element);
  scoreboard::PausedLayoutFrame::Attach(scoreboard_camera_element_, layout_frame_);
  HM_RETURN_IF_ERROR(Super::PreCapsInit(params));
  if (scoreboard_camera_config_ && scoreboard_camera_config_->decoder.live)
    HM_RETURN_IF_ERROR(StartScoreboardCamera(0));
  return absl::OkStatus();
};

absl::Status PlayCropperPriv::PostCapsInit(DSCustom_CreateParams* params) {
  m_transformMode = true;

  return Super::PostCapsInit(params);
}

bool PlayCropperPriv::UsesRuntimeOutputSize() const {
  return runtime_output_size_;
}

absl::StatusOr<videoprep::RuntimeOutputSize> PlayCropperPriv::PrepareRuntimeOutputSize(
    NvDsBatchMeta* /*batch_meta*/,
    NvBufSurface* in_surface) {
  if (!in_surface || !in_surface->surfaceList || !in_surface->batchSize || !in_surface->numFilled) {
    return absl::InvalidArgumentError("Cannot determine playcropper output size without input surface");
  }
  if (in_surface->numFilled > in_surface->batchSize) {
    return absl::InvalidArgumentError("Playcropper input contains more filled surfaces than its batch capacity");
  }

  constexpr double kOutputAspectRatio = 16.0 / 9.0;
  const size_t input_width = in_surface->surfaceList[0].width;
  const size_t input_height = in_surface->surfaceList[0].height;
  size_t output_height = round_down_even(input_height);
  size_t output_width = no_crop_ ? round_down_even(input_width)
                                 : round_down_even(static_cast<size_t>(kOutputAspectRatio * output_height));

  if (runtime_output_max_width_ && runtime_output_max_height_) {
    std::tie(output_width, output_height) =
        resize_to_fit(output_width, output_height, runtime_output_max_width_, runtime_output_max_height_);
    output_width = round_down_even(output_width);
    output_height = round_down_even(output_height);
  }

  // Size the persistent pool from allocation capacity, not this buffer's occupancy. numFilled can be smaller than a
  // later buffer without requiring caps renegotiation or pool growth.
  return videoprep::RuntimeOutputSize{output_width, output_height, in_surface->batchSize};
}

gint PlayCropperPriv::AllocateScratchBuffers(videoprep::GstVideoPrep* videoprep) {
#ifndef PLAYCROPPER_USE_ONE_KERNEL
  cudaError_t cudaErr;

  assert(videoprep->input_width && videoprep->input_height);

  cudaErr = cudaSetDevice(m_gpuId);
  if (cudaErr != cudaSuccess) {
    printf("\n *** Unable to set device in %s Line %d\n", __func__, __LINE__);
    return cudaErr;
  }

#if 1
  static bool ranthis = false;
  (void)ranthis;
  assert(!ranthis);
  ranthis = true;

  hm::WHDims src_size{.width = (FloatValue)videoprep->input_width, .height = (FloatValue)videoprep->input_height};
  constexpr FloatValue out_ar = 16.0 / 9.0;
  FloatValue virt_out_width = ((FloatValue)videoprep->input_height) * out_ar;
  hm::WHDims output_size{.width = virt_out_width, .height = (FloatValue)videoprep->input_height};

  videoprep->pre_rotate_size = get_box_size_necessary_for_rotations(src_size, output_size);

#endif

  constexpr size_t kBytesPerPixel = 4;
#ifdef SCRATCH_USE_ALIGNED_PITCH
  size_t pitch = NVBUF_PLATFORM_ALIGNED_PITCH((size_t)videoprep->pre_rotate_size.width * kBytesPerPixel);
#else
  // No alignment for simpler functions that cant handle aligned pitch
  size_t pitch = (size_t)videoprep->pre_rotate_size.width * kBytesPerPixel;
#endif
  constexpr size_t kNumScratchBuffers = 2;
  for (size_t i = 0; i < kNumScratchBuffers; ++i) {
    void* surface_ptr = nullptr;
    cuda_ck(hm::gpu::AllocateDeviceReady(&surface_ptr, pitch * (size_t)videoprep->pre_rotate_size.height));
    // cuda_ck(cudaMallocHost(&surface_ptr, pitch * (size_t)videoprep->pre_rotate_size.height));

    videoprep->priv->scratch_buffers.add_surface(
        surface_ptr,
        videoprep->pre_rotate_size.width,
        videoprep->pre_rotate_size.height,
        pitch,
        kBytesPerPixel,
        /*owns=*/true);
  }
#endif
  return 0;
}

std::optional<std::pair<float, float>> PlayCropperPriv::FixedEdgeRotationAngles() {
  std::lock_guard<std::mutex> lock(rotation_readback_mutex_);
  return rotation_readback_;
}

void PlayCropperPriv::UpdateRotationReadback() {
  std::lock_guard<std::mutex> lock(rotation_readback_mutex_);
  rotation_readback_ = {fixed_edge_rotation_angle_left_, fixed_edge_rotation_angle_right_};
}

bool PlayCropperPriv::SetProperty(const Property& prop) {
  // These requests may arrive while the video worker is waiting in the selector.
  if (prop.key == "scoreboard-position") {
    const auto position = hm::scoreboard::ParsePosition(prop.value);
    if (!position)
      return false;
    scoreboard_position_.store(*position, std::memory_order_relaxed);
    return true;
  }
  if (prop.key == "scoreboard-reselect") {
    if (scoreboard_camera_enabled_.load(std::memory_order_acquire))
      return false;
    if (prop.value != "1")
      return false;
    if (!scoreboard_selection_active_.load(std::memory_order_acquire)) {
      if (layout_frame_)
        layout_frame_->Reset(
            "Waiting for the new scoreboard selection.", scoreboard::PausedLayoutFrame::Unavailable::kCorners);
      scoreboard_reselect_requested_.store(true, std::memory_order_release);
    }
    return true;
  }
  // The selector runs with mu_process_ held. Cancellation must not wait for it.
  if (prop.key == "cancel-pending-work") {
    if (layout_frame_)
      layout_frame_->Reset();
    scoreboard_selection_cancelled_.store(true, std::memory_order_release);
    CancelScoreboardCamera();
    return true;
  }
  absl::WriterMutexLock lk(&mu_process_);
  // std::cerr << "SetProperty(" << prop.key << "=" << prop.value << ")" << std::endl;
  std::string key = prop.key;
  std::replace(key.begin(), key.end(), '_', '-');
  if (key == "scoreboard-readings") {
    const auto settings = program::DecodeReadingProperty(prop.value);
    if (!settings.ok()) {
      g_printerr("Scoreboard readings: %s\n", settings.status().ToString().c_str());
      return false;
    }
    std::unique_ptr<scoreboard::Reader> reader;
    if (!settings->profile.empty()) {
      auto created = settings->CreateReader();
      if (!created.ok()) {
        g_printerr("Scoreboard readings: %s\n", created.status().ToString().c_str());
        return false;
      }
      reader = std::move(*created);
    }
    scoreboard_.reset();
    scoreboard_camera_plan_.reset();
    scoreboard_display_ = settings->display;
    scoreboard_teams_ = settings->teams;
    scoreboard_reading_settings_ = *settings;
    scoreboard_reader_ = std::move(reader);
    scoreboard_record_timeline_ = settings->record_timeline;
    return true;
  } else if (key == "scoreboard-camera") {
    const auto status = ConfigureScoreboardCamera(prop.value);
    if (!status.ok())
      g_printerr("Scoreboard camera configuration failed: %s\n", status.ToString().c_str());
    return status.ok();
  } else if (key == "scoreboard-layout-preview-size") {
    layout_dimension_limit_ = std::atoi(prop.value.c_str());
    return true;
  } else if (key == "scoreboard-camera-timeline") {
    const auto status = SetScoreboardCameraTimeline(prop.value);
    if (!status.ok())
      g_printerr("Scoreboard camera timeline failed: %s\n", status.ToString().c_str());
    return status.ok();
  } else if (key == "show") {
    show_ = !!std::atol(prop.value.c_str());
  } else if (key == "render-scale") {
    render_scale_ = std::atof(prop.value.c_str());
    if (render_scale_ == 0) {
      std::cerr << "Invalid render scale: " << render_scale_ << std::endl;
      return false;
    }
  } else if (key == "scoreboard-perspective-polygon") {
    if (!SetScoreboardPerspectiveValue(prop.value))
      return false;
    scoreboard_output_generation_.clear();
    scoreboard_output_authorization_id_.clear();
    scoreboard_output_property_value_.clear();
  } else if (key == "show-scoreboard") {
    show_scoreboard_ = !!std::atoi(prop.value.c_str());
  } else if (key == "scoreboard-projected-width") {
    scoreboard_projected_width_ = prop.value;
    scoreboard_.reset();
    scoreboard_camera_plan_.reset();
  } else if (key == "scoreboard-projected-height") {
    scoreboard_projected_height_ = prop.value;
    scoreboard_.reset();
    scoreboard_camera_plan_.reset();
  } else if (key == "scoreboard-flip-horizontal" || key == "scoreboard-flip-vertical") {
    if (prop.value != "0" && prop.value != "1")
      return false;
    if (key == "scoreboard-flip-horizontal")
      scoreboard_flip_.horizontal = prop.value == "1";
    else
      scoreboard_flip_.vertical = prop.value == "1";
    scoreboard_.reset();
    scoreboard_camera_plan_.reset();
  } else if (key == "scoreboard-scale") {
    double scale = 0;
    std::istringstream input(prop.value);
    if (!(input >> scale) || !(input >> std::ws).eof() || !std::isfinite(scale) || scale <= 0)
      return false;
    scoreboard_scale_ = scale;
    scoreboard_.reset();
    scoreboard_camera_plan_.reset();
  } else if (key == "plot-play-tracking") {
    plot_play_tracking_ = !!std::atoi(prop.value.c_str());
  } else if (key == "plot-player-tracking") {
    plot_player_tracking_ = !!std::atoi(prop.value.c_str());
  } else if (key == "player-overlay-layers") {
    const int value = std::atoi(prop.value.c_str());
    player_overlay_layers_ = static_cast<uint32_t>(value) &
        (player_analytics::kDrawPose | player_analytics::kDrawJerseys | player_analytics::kDrawActions |
         player_analytics::kDrawTeams);
  } else if (key == "player-drawing-layers") {
    // The desktop's live selection, boxes included. Once it arrives it is the
    // whole answer: the launch-time keys below it cannot put a layer back that
    // the operator has just switched off.
    const int value = std::atoi(prop.value.c_str());
    live_player_layers_ = static_cast<uint32_t>(value) &
        (player_analytics::kDrawPlayerBoxes | player_analytics::kDrawPose | player_analytics::kDrawJerseys |
         player_analytics::kDrawActions | player_analytics::kDrawTeams);
    live_player_layers_set_ = true;
  } else if (key == "player-joint-confidence") {
    float value = 0;
    if (!parse_finite_float(prop.value, &value) || value < 0 || value > 1)
      return false;
    player_joint_confidence_ = value;
  } else if (key == "transform-object-meta") {
    transform_object_meta_ = !!std::atoi(prop.value.c_str());
  } else if (key == "runtime-output-max-width") {
    runtime_output_max_width_ = std::atol(prop.value.c_str());
  } else if (key == "runtime-output-max-height") {
    runtime_output_max_height_ = std::atol(prop.value.c_str());
  } else if (key == "fixed-edge-rotation-angle") {
    float angle = 0.0f;
    if (!parse_finite_float(prop.value, &angle)) {
      return false;
    }
    fixed_edge_rotation_angle_left_ = angle;
    fixed_edge_rotation_angle_right_ = angle;
    UpdateRotationReadback();
  } else if (key == "fixed-edge-rotation-angle-left") {
    if (!parse_finite_float(prop.value, &fixed_edge_rotation_angle_left_)) {
      return false;
    }
    UpdateRotationReadback();
  } else if (key == "fixed-edge-rotation-angle-right") {
    if (!parse_finite_float(prop.value, &fixed_edge_rotation_angle_right_)) {
      return false;
    }
    UpdateRotationReadback();
  } else if (key == "shadow-lift") {
    float shadow_lift_percent = 0.0f;
    if (!parse_finite_float(prop.value, &shadow_lift_percent) || shadow_lift_percent < 0.0f ||
        shadow_lift_percent > 100.0f) {
      std::cerr << "Invalid shadow lift percentage: " << prop.value << std::endl;
      return false;
    }
    shadow_lift_percent_.store(shadow_lift_percent, std::memory_order_relaxed);
  } else if (key == "shadow-lift-black-point") {
    bool lift_shadow_black_point = false;
    if (!parse_boolean(prop.value, &lift_shadow_black_point)) {
      std::cerr << "Invalid shadow black-point toggle: " << prop.value << std::endl;
      return false;
    }
    lift_shadow_black_point_.store(lift_shadow_black_point, std::memory_order_relaxed);
  } else if (key == "exposure") {
    float exposure = 0.0f;
    if (!parse_finite_float(prop.value, &exposure) || exposure < hm::playcropper::kExposureMinimumSetting ||
        exposure > hm::playcropper::kExposureMaximumSetting) {
      std::cerr << "Invalid exposure setting: " << prop.value << std::endl;
      return false;
    }
    exposure_.store(exposure, std::memory_order_relaxed);
  } else if (key == "no-crop") {
    // TODO: implement, needs to change caps too
    no_crop_ = !!std::atoi(prop.value.c_str());
  }
  return true;
}

bool PlayCropperPriv::SetScoreboardPerspectiveValue(std::string_view value) {
  if (layout_frame_)
    layout_frame_->Reset("Waiting for a frame with the selected scoreboard corners.");
  const auto corners = scoreboard::ParsePolygon(value);
  if (!corners)
    return false;
  std::vector<cv::Point2f> parsed_polygon;
  parsed_polygon.reserve(corners->size());
  for (const auto& corner : *corners)
    parsed_polygon.emplace_back(corner[0], corner[1]);
  if (scoreboard_reader_)
    scoreboard_reader_->Reset();
  scoreboard_perspective_polygion_ = std::move(parsed_polygon);
  scoreboard_.reset();
  scoreboard_camera_plan_.reset();
  scoreboard_disabled_ = std::all_of(
      scoreboard_perspective_polygion_.begin(), scoreboard_perspective_polygion_.end(), [](const cv::Point2f& point) {
        return point.x == 0.0f && point.y == 0.0f;
      });
  if (scoreboard_disabled_)
    scoreboard_perspective_polygion_.clear();
  scoreboard_configure_attempted_ = scoreboard_disabled_;
  std::cout << (scoreboard_disabled_ ? "Scoreboard overlay disabled by configured sentinel"
                                     : "Loaded scoreboard perspective polygon")
            << std::endl;
  return true;
}

absl::Status PlayCropperPriv::ApplyScoreboardOutputEpoch(const NvDsFrameMeta* frame_meta) {
  const auto* epoch = stitching::find_stitched_output_generation_meta(frame_meta);
  if (!epoch || epoch->scoreboard_property_value().empty())
    return absl::OkStatus();
  if (scoreboard_output_generation_ == epoch->generation() &&
      scoreboard_output_authorization_id_ == epoch->authorization_id() &&
      scoreboard_output_property_value_ == epoch->scoreboard_property_value()) {
    return absl::OkStatus();
  }
  if (!SetScoreboardPerspectiveValue(epoch->scoreboard_property_value()))
    return absl::InvalidArgumentError("Invalid scoreboard geometry in stitched-output frame epoch");
  scoreboard_output_generation_ = epoch->generation();
  scoreboard_output_authorization_id_ = epoch->authorization_id();
  scoreboard_output_property_value_ = epoch->scoreboard_property_value();
  return absl::OkStatus();
}

BufferResult PlayCropperPriv::ProcessBuffer(GstBuffer* inbuf) {
  return Super::ProcessBuffer(inbuf);
}

void PlayCropperPriv::TransformObjectMetaForOutput(
    NvDsFrameMeta* frame_meta,
    float scale_w,
    float scale_h,
    const BBox& src_rect,
    float angle,
    const Point& anchor_point,
    const BBox& crop_box,
    const BBox& output_rect) {
  for (NvDsMetaList* l_obj = frame_meta->obj_meta_list; l_obj != NULL; l_obj = l_obj->next) {
    NvDsObjectMeta* obj_meta = (NvDsObjectMeta*)(l_obj->data);
    const NvOSD_RectParams original_rect_params = obj_meta->rect_params;
    const BBox source_box(
        original_rect_params.left,
        original_rect_params.top,
        original_rect_params.left + original_rect_params.width,
        original_rect_params.top + original_rect_params.height);

    BBox transformed_box;
    if (transform_box_to_output(
            source_box, scale_w, scale_h, src_rect, angle, anchor_point, crop_box, output_rect, &transformed_box)) {
      obj_meta->rect_params.left = transformed_box.left;
      obj_meta->rect_params.top = transformed_box.top;
      obj_meta->rect_params.width = transformed_box.width();
      obj_meta->rect_params.height = transformed_box.height();
      obj_meta->text_params.x_offset = transformed_box.left;
      obj_meta->text_params.y_offset = std::max(0.0f, transformed_box.top - 10.0f);
    } else {
      obj_meta->rect_params.left = 0;
      obj_meta->rect_params.top = 0;
      obj_meta->rect_params.width = 0;
      obj_meta->rect_params.height = 0;
      obj_meta->rect_params.border_width = 0;
      obj_meta->text_params.x_offset = 0;
      obj_meta->text_params.y_offset = 0;
    }

    NvBbox_Coords& detector_bbox_coords = obj_meta->detector_bbox_info.org_bbox_coords;
    if (bbox_coords_are_valid(detector_bbox_coords)) {
      const BBox detector_box(
          detector_bbox_coords.left,
          detector_bbox_coords.top,
          detector_bbox_coords.left + detector_bbox_coords.width,
          detector_bbox_coords.top + detector_bbox_coords.height);
      if (transform_box_to_output(
              detector_box, scale_w, scale_h, src_rect, angle, anchor_point, crop_box, output_rect, &transformed_box)) {
        set_bbox_coords(detector_bbox_coords, transformed_box);
      } else {
        clear_bbox_coords(detector_bbox_coords);
      }
    }

    NvBbox_Coords& tracker_bbox_coords = obj_meta->tracker_bbox_info.org_bbox_coords;
    if (bbox_coords_are_valid(tracker_bbox_coords)) {
      const BBox tracker_box(
          tracker_bbox_coords.left,
          tracker_bbox_coords.top,
          tracker_bbox_coords.left + tracker_bbox_coords.width,
          tracker_bbox_coords.top + tracker_bbox_coords.height);
      if (transform_box_to_output(
              tracker_box, scale_w, scale_h, src_rect, angle, anchor_point, crop_box, output_rect, &transformed_box)) {
        set_bbox_coords(tracker_bbox_coords, transformed_box);
      } else {
        clear_bbox_coords(tracker_bbox_coords);
      }
    }
  }

  frame_meta->source_frame_width = static_cast<guint>(output_rect.width());
  frame_meta->source_frame_height = static_cast<guint>(output_rect.height());
  frame_meta->pipeline_width = static_cast<guint>(output_rect.width());
  frame_meta->pipeline_height = static_cast<guint>(output_rect.height());
}

PlayCropperPriv::~PlayCropperPriv() {
  Shutdown();
}

void PlayCropperPriv::Shutdown() {
  scoreboard_camera_stopping_.store(true, std::memory_order_release);
  CancelScoreboardCamera();
  Super::Shutdown();
  absl::WriterMutexLock lk(&mu_process_);
  cudaSetDevice(m_gpuId);
  if (cuda_stream_)
    cudaStreamSynchronize(cuda_stream_);
  if (layout_frame_) {
    layout_frame_->Reset();
    scoreboard::PausedLayoutFrame::Attach(scoreboard_camera_element_, {});
    scoreboard_camera_element_ = nullptr;
  }
  scoreboard_camera_images_.clear();
  {
    std::lock_guard<std::mutex> lock(scoreboard_camera_mutex_);
    scoreboard_camera_session_.reset();
  }
  if (player_overlay_compositor_) {
    // GenerateOutput fences successful and failed submissions; retain explicit
    // shutdown ownership before the base class releases its stream.
    cudaSetDevice(m_gpuId);
    if (cuda_stream_)
      cudaStreamSynchronize(cuda_stream_);
    const auto& counters = player_overlay_compositor_->counters();
    g_printerr(
        "HSTREAM_PLAYER_OVERLAY renders=%llu launches=%llu upload-bytes=%llu device-bytes=%llu "
        "suppressed=%llu rejected-commands=%llu\n",
        static_cast<unsigned long long>(counters.renders),
        static_cast<unsigned long long>(counters.raster_launches),
        static_cast<unsigned long long>(counters.h2d_bytes),
        static_cast<unsigned long long>(counters.device_bytes),
        static_cast<unsigned long long>(player_overlay_suppressions_),
        static_cast<unsigned long long>(player_overlay_rejections_));
    player_overlay_compositor_.reset();
    player_overlay_suppressions_ = 0;
    player_overlay_rejections_ = 0;
    player_overlay_commands_.Clear();
  }
  // gst_videoprep_stop destroys the stream before finalization calls this again.
  cuda_stream_ = nullptr;
}

absl::Status PlayCropperPriv::GenerateOutput(
    NvDsBatchMeta* batch_meta,
    NvBufSurface* in_surface,
    NvBufSurface* out_surface) {
  absl::WriterMutexLock lk(&mu_process_);

  scoreboard_camera_images_.clear(); // Previous GenerateOutput completed its GPU fence.

#ifdef HSTREAM_USE_HIP
  if (out_surface && out_surface != in_surface)
    out_surface->numFilled = 0;
  if (!in_surface || !out_surface || in_surface == out_surface || !batch_meta || !in_surface->surfaceList ||
      !out_surface->surfaceList || in_surface->gpuId != static_cast<unsigned>(m_gpuId) ||
      out_surface->gpuId != in_surface->gpuId || dsbase::SdkEnumCode(in_surface->memType) != NVBUF_MEM_CUDA_DEVICE ||
      dsbase::SdkEnumCode(out_surface->memType) != NVBUF_MEM_CUDA_DEVICE)
    return absl::InvalidArgumentError("Program crop requires HIP device input and output on the configured GPU");
#endif
  // Setup and initialization
  if (!in_surface->numFilled) {
    return absl::CancelledError("No surfaces were filled");
  }
  if (!in_surface->batchSize || in_surface->numFilled > in_surface->batchSize) {
    return absl::FailedPreconditionError("Playcropper input fill count exceeds its surface capacity");
  }
  if (in_surface->numFilled > out_surface->batchSize) {
    return absl::FailedPreconditionError("Playcropper output surface capacity is smaller than the filled input batch");
  }
#ifdef HSTREAM_USE_HIP
  // Inspect every filled slot before clearing or drawing into an output. The
  // Program worker negotiates RGBA8; the high-bit stitched archive branches upstream.
  const auto overlaps = [](const NvBufSurfaceParams& a, const NvBufSurfaceParams& b) {
    const auto first = reinterpret_cast<uintptr_t>(a.dataPtr), second = reinterpret_cast<uintptr_t>(b.dataPtr);
    return first <= second ? second - first < a.dataSize : first - second < b.dataSize;
  };
  if (batch_meta->num_frames_in_batch != in_surface->numFilled ||
      (batch_meta->max_frames_in_batch && in_surface->numFilled > batch_meta->max_frames_in_batch))
    return absl::InvalidArgumentError("Program crop frame count disagrees with filled device slots");
  std::vector<bool> visited(in_surface->numFilled > 1 ? in_surface->numFilled : 0);
  auto* frame_node = batch_meta->frame_meta_list;
  for (unsigned i = 0; i < in_surface->numFilled; ++i) {
    auto* frame = frame_node ? static_cast<NvDsFrameMeta*>(frame_node->data) : nullptr;
    if (!frame || frame->base_meta.batch_meta != batch_meta || frame->batch_id >= in_surface->numFilled ||
        !frame->source_frame_width || !frame->source_frame_height || (!visited.empty() && visited[frame->batch_id]))
      return absl::InvalidArgumentError("Missing, duplicate or foreign Program frame slot");
    if (!visited.empty())
      visited[frame->batch_id] = true;
    frame_node = frame_node->next;
    const auto& source = in_surface->surfaceList[i];
    const auto input = gpu::DescribePackedHipEntry(source);
    const auto& dest = out_surface->surfaceList[i];
    const auto output = gpu::DescribePackedHipEntry(dest);
    if (!input.ok() || !output.ok() || input->format != gpu::PixelFormat::kRgba8 ||
        output->format != gpu::PixelFormat::kRgba8 || reinterpret_cast<uintptr_t>(input->data) % 4 ||
        reinterpret_cast<uintptr_t>(output->data) % 4 || input->pitch % 4 || output->pitch % 4 ||
        uint64_t(dest.pitch) * dest.height > dest.planeParams.psize[0])
      return absl::InvalidArgumentError("Program crop requires aligned, pitched RGBA device images");
    HM_RETURN_IF_ERROR(gpu::ValidatePackedHipStorage(source, in_surface->gpuId));
    HM_RETURN_IF_ERROR(gpu::ValidatePackedHipStorage(dest, in_surface->gpuId));
    for (unsigned j = 0; j < in_surface->numFilled; ++j) {
      if (overlaps(dest, in_surface->surfaceList[j]) || (j < i && overlaps(dest, out_surface->surfaceList[j])))
        return absl::InvalidArgumentError("Program crop output must have independent device storage");
    }
  }
  if (frame_node)
    return absl::InvalidArgumentError("Program crop frame count disagrees with filled device slots");
#endif
  assert(cuda_stream_);

  // NppStreamContext nppStreamContext;
  // memset(&nppStreamContext, 0, sizeof(nppStreamContext));
  // nppStreamContext.hStream = cuda_stream_;
  // nppStreamContext.nStreamFlags = 0;
  // nppStreamContext.nCudaDeviceId = m_gpuId;

  HM_RETURN_IF_ERROR(hm::to_status(cudaSetDevice(m_gpuId)));
#if !defined(__aarch64__) || defined(HSTREAM_USE_HIP)
  CudaStreamCompletionFence completion_fence(cuda_stream_);
#endif

  const std::vector<std::optional<BBox>> tracking_boxes = get_object_boxes_by_frame(
      batch_meta, DsPlayTrackerInitParams::kPlayBoxClassIdBase, DsPlayTrackerInitParams::kPlayBoxClassIdBase);
  if (tracking_boxes.size() != batch_meta->num_frames_in_batch || tracking_boxes.size() != in_surface->numFilled) {
    return absl::FailedPreconditionError("Playcropper metadata does not match the filled input batch");
  }

  out_surface->numFilled = 0;

  const size_t nr_surfaces_to_process = in_surface->numFilled;

  NvDsFrameMetaList* frame_meta_list = batch_meta->frame_meta_list;

  std::unique_ptr<surface::Surface> display_surface;

  // Process each surface in the batch
  for (size_t i = 0; i < nr_surfaces_to_process; ++i, frame_meta_list = frame_meta_list->next) {
    assert(frame_meta_list);
    NvDsFrameMeta* frame_meta = (NvDsFrameMeta*)frame_meta_list->data;
#ifdef HSTREAM_USE_HIP
    const auto batch_nr = frame_meta->batch_id;
#else
    const auto batch_nr = i;
#endif
    HM_RETURN_IF_ERROR(ApplyScoreboardOutputEpoch(frame_meta));

    // Get input and output surfaces
#if defined(__aarch64__) && !defined(HSTREAM_USE_HIP)
    hm::surface::EglSurfaceMapper incoming_elg_surface_mapper(in_surface, batch_nr, /*read_only=*/true);
    HM_RETURN_IF_ERROR(hm::to_status(incoming_elg_surface_mapper.status()));
    hm::surface::Surface incoming_surface = incoming_elg_surface_mapper.get_surface();

    hm::surface::EglSurfaceMapper outgoing_elg_surface_mapper(out_surface, batch_nr, /*read_only=*/false);
    HM_RETURN_IF_ERROR(hm::to_status(outgoing_elg_surface_mapper.status()));
    hm::surface::Surface outgoing_surface = outgoing_elg_surface_mapper.get_surface();
    // Fence before either borrowed EGL mapping is released, including errors.
    CudaStreamCompletionFence completion_fence(cuda_stream_);
#else
    hm::surface::Surface incoming_surface(&in_surface->surfaceList[batch_nr]);
    hm::surface::Surface outgoing_surface(&out_surface->surfaceList[batch_nr]);
#endif

    const size_t input_width = incoming_surface.width();
    const size_t input_height = incoming_surface.height();
    const float metadata_width = static_cast<float>(frame_meta->source_frame_width);
    const float metadata_height = static_cast<float>(frame_meta->source_frame_height);
    // ack this may vary on jetson I think
    const size_t output_width = outgoing_surface.width();
    const size_t output_height = outgoing_surface.height();
    // const size_t output_width = videoprep->output_width;
    // const size_t output_height = videoprep->output_width;

    const auto tracking_box = ResolveTrackingBox(
        input_width,
        input_height,
        frame_meta->source_frame_width,
        frame_meta->source_frame_height,
        output_width,
        output_height,
        tracking_boxes[i]);
    HM_RETURN_IF_ERROR(tracking_box.status());
    const BBox& tbox = *tracking_box;
    const FloatValue scale_w = FloatValue(input_width) / frame_meta->source_frame_width;
    const FloatValue scale_h = FloatValue(input_height) / frame_meta->source_frame_height;

    const FrameTransformGeometry transform = CalculateFrameTransformGeometry(
        input_width, input_height, tbox, no_crop_, fixed_edge_rotation_angle_left_, fixed_edge_rotation_angle_right_);

    // Calculate crop regions
#ifndef NDEBUG
    size_t tb_w = tbox.width();
    size_t tb_h = tbox.height();
    assert(tb_w <= input_width);
    assert(tb_h <= input_height);
#endif

#ifndef PLAYCROPPER_USE_ONE_KERNEL
    goto fallback;
#else
    const BBox output_rect(0, 0, (FloatValue)output_width, (FloatValue)output_height);

    // One exact transform is shared by direct Program drawing and preview
    // metadata. Publish after rendering so baked bits describe actual pixels.
    preview_overlay::PlayCropperTransform preview_transform{
        static_cast<float>(input_width),
        static_cast<float>(input_height),
        metadata_width,
        metadata_height,
        transform.source_rect.left,
        transform.source_rect.top,
        transform.anchor_point.x,
        transform.anchor_point.y,
        transform.crop_box.left,
        transform.crop_box.top,
        transform.crop_box.width(),
        transform.crop_box.height(),
        static_cast<float>(output_width),
        static_cast<float>(output_height),
        transform.angle,
        transform_object_meta_};
    // GenerateOutput and SetProperty hold the same process lock. Retain the
    // settings that produced this exact transform, rather than reading a newer
    // control selection from the preview's encoder thread.
    preview_transform.fixed_edge_rotation_left = fixed_edge_rotation_angle_left_;
    preview_transform.fixed_edge_rotation_right = fixed_edge_rotation_angle_right_;
    preview_transform.rotation_controls_valid = true;

    // Check if we can use our optimized path
    NvBufSurfaceColorFormat color_format = incoming_surface->colorFormat;
#endif // PLAYCROPPER_USE_ONE_KERNEL
    if (color_format == NVBUF_COLOR_FORMAT_RGBA || color_format == NVBUF_COLOR_FORMAT_RGB ||
        color_format == NVBUF_COLOR_FORMAT_GRAY8) {
      XCUDA_RETURN_IF_ERROR(cudaMemsetAsync(
          outgoing_surface.dataptr(), 0, outgoing_surface.height() * outgoing_surface.pitch(), cuda_stream_));
      completion_fence.MarkSubmitted();
      // Use the combined transform - no scratch surfaces needed!
      XCUDA_RETURN_IF_ERROR(combinedTransform(
          incoming_surface.get(),
          transform.source_rect,
          transform.angle,
          transform.anchor_point,
          transform.crop_box,
          outgoing_surface.get_mutable(),
          output_rect,
          shadow_lift_percent_.load(std::memory_order_relaxed),
          lift_shadow_black_point_.load(std::memory_order_relaxed),
          exposure_.load(std::memory_order_relaxed),
          cuda_stream_));
      completion_fence.MarkSubmitted();
    } else {
      // assert(false);
      // Fall back to original implementation for unsupported formats
      // fallback:
      std::cout << "playcropper no fallback" << std::endl;
      // TODO: Make the fallback work again
#if 0
      // Use the original three-step approach with minimal scratch surfaces
      hm::surface::SurfaceList::round_robin_iterator scratch_surface_iter = videoprep->priv->scratch_buffers.begin();

      // Step 1: Crop
      HM_RETURN_IF_ERROR(
          to_status(cropSurface(incoming_surface, transform.source_rect, *scratch_surface_iter, nppStreamContext)));
      // Step 2: Rotate
      auto in_surf_iter = scratch_surface_iter++;
      HM_RETURN_IF_ERROR(to_status(rotateNvBufSurfaceWithNPP(
          *in_surf_iter,
          BBox(0, 0, transform.source_rect.width(), transform.source_rect.height()),
          *scratch_surface_iter,
          BBox(0, 0, transform.source_rect.width(), transform.source_rect.height()),
          transform.angle,
          transform.anchor_point,
          nppStreamContext)));

      // Step 3: Final crop and resize
      HM_RETURN_IF_ERROR(to_status(cropAndResizeNvBufSurface(
          *scratch_surface_iter++, transform.crop_box, outgoing_surface, output_rect, nppStreamContext)));
#endif
    }

    // Freeze the live placement for both graphics on this output frame.
    scoreboard_frame_position_ = scoreboard_position_.load(std::memory_order_relaxed);
    if (scoreboard_reselect_requested_.exchange(false, std::memory_order_acq_rel) && !scoreboard_camera_config_)
      HM_RETURN_IF_ERROR(EnsureScoreboardPerspectiveConfigured(incoming_surface, frame_meta, true));
    if (layout_frame_ && !scoreboard_camera_config_) {
      completion_fence.MarkSubmitted();
      ObserveLayoutPanorama(incoming_surface, frame_meta);
    }
    if (ShowRealScoreboard() || scoreboard_reader_ ||
        (scoreboard_camera_config_ && scoreboard_camera_config_->decoder.live)) {
      completion_fence.MarkSubmitted();
      HM_RETURN_IF_ERROR(RenderScoreboard(incoming_surface, outgoing_surface, frame_meta, cuda_stream_));
    } else if (layout_frame_ && scoreboard_camera_config_ && !layout_camera_failed_) {
      // The recorded camera may be hidden and its reader disabled. Select its
      // synchronized frame once for the layout; a failed optional input must
      // not end Program playback or retry a failing decoder on every frame.
      completion_fence.MarkSubmitted();
      const auto status = RenderScoreboardCamera(outgoing_surface, frame_meta, cuda_stream_);
      if (!status.ok()) {
        layout_camera_failed_ = true;
        layout_frame_->Reset(
            std::string(status.message()), scoreboard::PausedLayoutFrame::Unavailable::kCameraUnavailable);
      }
    }
    const uint32_t player_layers = live_player_layers_set_
        ? live_player_layers_
        : (player_overlay_layers_ | (plot_player_tracking_ ? player_analytics::kDrawPlayerBoxes : 0U));
    {
      using namespace draw_display::analytics;
      player_overlay_commands_.Clear();
      // Reserve the first commands for the mandatory mark. Player analytics
      // may fill the bounded list, but must not stop Program output.
      const auto append_required = [&]() -> absl::Status {
        HM_RETURN_IF_ERROR(AppendScorebug(output_width, output_height));
        if (!draw_display::AppendWatermark(&player_overlay_commands_, output_width, output_height))
          return absl::ResourceExhaustedError("Program watermark command capacity exhausted");
        return absl::OkStatus();
      };
      HM_RETURN_IF_ERROR(append_required());
      const size_t required_commands = player_overlay_commands_.size();
      if (player_layers)
        BuildPlayerOverlays(
            frame_meta,
            player_layers,
            player_joint_confidence_,
            &preview_transform,
            static_cast<float>(output_width),
            static_cast<float>(output_height),
            &player_overlay_commands_);
      bool player_commands_rendered = player_overlay_commands_.size() > required_commands;
      if (!player_overlay_commands_.MovePrefixToEnd(required_commands))
        return absl::InternalError("Program watermark command order failed");
      player_overlay_rejections_ += player_overlay_commands_.rejected();
      if (!player_overlay_commands_.empty()) {
        if (!player_overlay_compositor_)
          player_overlay_compositor_ = std::make_unique<Compositor>();
        if (outgoing_surface->colorFormat != NVBUF_COLOR_FORMAT_RGBA)
          return absl::FailedPreconditionError("Player overlays require the Program cropper's RGBA output");
        // Owned output only; no write to the shared stitched tee input.
        completion_fence.MarkSubmitted();
        const ImageView image{
            outgoing_surface.dataptr(),
            outgoing_surface.pitch(),
            static_cast<uint32_t>(output_width),
            static_cast<uint32_t>(output_height),
            PixelFormat::kRgba8};
        auto rendered = player_overlay_compositor_->Render(image, player_overlay_commands_, cuda_stream_);
        if (rendered.status == RenderStatus::kBusy) {
          XCUDA_RETURN_IF_ERROR(cudaStreamSynchronize(cuda_stream_));
          rendered = player_overlay_compositor_->Render(image, player_overlay_commands_, cuda_stream_);
        }
        if (rendered.status == RenderStatus::kCapacity && player_commands_rendered) {
          // Capacity is checked before any raster work. Keep the watermark
          // and drop this frame's optional analytics when the tile budget fills.
          player_overlay_commands_.Clear();
          HM_RETURN_IF_ERROR(append_required());
          player_commands_rendered = false;
          if (++player_overlay_suppressions_ == 1)
            g_printerr("HSTREAM_PLAYER_OVERLAY status=suppressed reason=capacity\n");
          rendered = player_overlay_compositor_->Render(image, player_overlay_commands_, cuda_stream_);
          if (rendered.status == RenderStatus::kBusy) {
            XCUDA_RETURN_IF_ERROR(cudaStreamSynchronize(cuda_stream_));
            rendered = player_overlay_compositor_->Render(image, player_overlay_commands_, cuda_stream_);
          }
        }
        if (rendered.status == RenderStatus::kCudaError)
          return hm::to_status(rendered.cuda_error);
        if (rendered.status == RenderStatus::kInvalidArgument)
          return absl::InternalError("Invalid Program player-overlay image or stream");
        if (rendered.status == RenderStatus::kOk) {
          if (player_commands_rendered)
            preview_transform.baked_player_layers = player_layers;
        } else {
          // Refusing to emit unmarked Program output is deliberate, so the
          // message has to say which condition stopped the mark: a missing
          // font is fixed by installing one, a full tile budget is not.
          return absl::InternalError(
              absl::StrCat(
                  "Program watermark could not be rendered: ", ToString(rendered.status), Remedy(rendered.status)));
        }
      }
    }
    // Rotation admission needs the exact applied crop even when every optional
    // overlay is off. Keep this on each owned Program frame, never the tee input.
    if (!preview_overlay::add_playcropper_transform_meta(frame_meta, preview_transform) &&
        !preview_transform_failure_reported_) {
      g_printerr("HSTREAM_PREVIEW_OVERLAY status=transform-meta-unavailable\n");
      preview_transform_failure_reported_ = true;
    }
    if (show_ && !batch_nr) {
      // Render it inside the loop, but we'll display it after our cudaSynchronize
      display_surface = std::make_unique<surface::Surface>(incoming_surface);
      completion_fence.MarkSubmitted();
      HM_RETURN_IF_ERROR(RenderDisplayMeta(*display_surface, frame_meta, cuda_stream_));
    }
    if (transform_object_meta_) {
      TransformObjectMetaForOutput(
          frame_meta,
          scale_w,
          scale_h,
          transform.source_rect,
          transform.angle,
          transform.anchor_point,
          transform.crop_box,
          output_rect);
    }
#if defined(__aarch64__) && !defined(HSTREAM_USE_HIP)
    HM_RETURN_IF_ERROR(hm::to_status(completion_fence.Synchronize()));
#endif
    ++frame_count_;
  }

#if !defined(__aarch64__) || defined(HSTREAM_USE_HIP)
  HM_RETURN_IF_ERROR(hm::to_status(completion_fence.Synchronize()));
#endif

  if (show_ && display_surface) {
    // If rendering, only render opne per batch and do it after the main cuda synchronize
    // if (batch_meta->)
    // render("Play Cropper", &out_surface->surfaceList[batch_nr], cuda_stream_);
    // cudaStreamSynchronize(cuda_stream_);
    render("Play Tracking", &display_dest_params_, cuda_stream_);
  }

  out_surface->numFilled = nr_surfaces_to_process;

  return absl::OkStatus();
}

absl::Status PlayCropperPriv::LoadScoreboardPerspectiveFromConfig() {
  if (config_file_.empty()) {
    return absl::NotFoundError("No playcropper config-file is available for scoreboard reload");
  }
  std::filesystem::path config_path(config_file_);
  if (std::filesystem::is_directory(config_path)) {
    config_path = hm::game_storage::StatePath(config_path, "config.yaml");
  }
  auto loaded_config = stitching::load_game_config_file(config_path);
  if (!loaded_config.ok()) {
    return loaded_config.status();
  }
  if (!loaded_config->has_value()) {
    return absl::NotFoundError(TO_STRING("Scoreboard config file does not exist: " << config_path.string()));
  }

  try {
    YAML::Node cfg = **loaded_config;
    if (scoreboard_reader_) {
      auto settings = scoreboard_reading_settings_;
      HM_RETURN_IF_ERROR(settings.ReadAlignment(cfg["rink"]["scoreboard"]["layout_alignment"]));
      if (settings.alignment != scoreboard_reading_settings_.alignment) {
        HM_ASSIGN_OR_RETURN(scoreboard_reader_, settings.CreateReader());
        scoreboard_reading_settings_ = std::move(settings);
      }
    }
    YAML::Node polygon = cfg["rink"]["scoreboard"]["perspective_polygon"];
    if (!polygon || !polygon.IsSequence() || polygon.size() != 4) {
      return absl::NotFoundError("Scoreboard perspective_polygon is not configured yet");
    }

    std::stringstream ss;
    for (size_t i = 0; i < polygon.size(); ++i) {
      YAML::Node point = polygon[i];
      if (!point || !point.IsSequence() || point.size() != 2) {
        return absl::InvalidArgumentError("Scoreboard perspective_polygon must contain four x,y points");
      }
      if (i) {
        ss << ',';
      }
      ss << point[0].as<float>() << ',' << point[1].as<float>();
    }
    scoreboard_perspective_polygion_.clear();
    std::vector<std::string> points = absl::StrSplit(ss.str(), ',');
    if (points.size() != 8) {
      return absl::InternalError("Scoreboard perspective_polygon reload produced an invalid point list");
    }
    for (size_t i = 0, n = points.size() >> 1; i < n; ++i) {
      const size_t index = i << 1;
      scoreboard_perspective_polygion_.emplace_back(
          cv::Point2f(std::atof(points[index].c_str()), std::atof(points.at(index + 1).c_str())));
    }
    scoreboard_disabled_ = std::all_of(
        scoreboard_perspective_polygion_.begin(), scoreboard_perspective_polygion_.end(), [](const cv::Point2f& p) {
          return p.x == 0.0f && p.y == 0.0f;
        });
    if (scoreboard_disabled_)
      scoreboard_perspective_polygion_.clear();
    scoreboard_.reset();
    scoreboard_camera_plan_.reset();
    if (scoreboard_reader_)
      scoreboard_reader_->Reset();
    std::cout << (scoreboard_disabled_ ? "Scoreboard overlay disabled by config reload"
                                       : "Loaded scoreboard perspective polygon from config reload")
              << std::endl;
    return absl::OkStatus();
  } catch (const YAML::Exception& ex) {
    return absl::InternalError(
        TO_STRING("Failed to load scoreboard perspective from \"" << config_path.string() << "\": " << ex.what()));
  }
}

absl::Status PlayCropperPriv::EnsureScoreboardPerspectiveConfigured(
    surface::Surface stitched_surface,
    const NvDsFrameMeta* frame_meta,
    bool reselect) {
  const auto is_cancelled = [this] {
    return scoreboard_selection_cancelled_.load(std::memory_order_acquire) ||
        shutdown_requested_.load(std::memory_order_acquire);
  };
  if (is_cancelled() || (!reselect && (scoreboard_disabled_ || !scoreboard_perspective_polygion_.empty()))) {
    return absl::OkStatus();
  }
  // Re-reading the game config is how a polygon published after startup could
  // reach a running pipeline, so it has to keep happening; it just must not
  // happen per frame. load_game_config_file takes the game config lock, blocks
  // on the rink transaction lock, runs transaction recovery, and parses the
  // game YAML, all on the videoprep output worker. What is bounded here is
  // blocking I/O, not work proportional to frames, so bound it against elapsed
  // time.
  if (!reselect) {
    constexpr std::chrono::seconds kScoreboardConfigPollInterval{1};
    if (std::chrono::steady_clock::now() < scoreboard_config_poll_after_) {
      return absl::OkStatus();
    }

    absl::Status reload_status = LoadScoreboardPerspectiveFromConfig();
    // Arm after the re-read so the interval measures the gap from one re-read
    // finishing to the next starting, not from one start to the next: a
    // contended lock can hold this call for longer than the interval.
    scoreboard_config_poll_after_ = std::chrono::steady_clock::now() + kScoreboardConfigPollInterval;
    if (reload_status.ok()) {
      return absl::OkStatus();
    }
    if (reload_status.code() != absl::StatusCode::kNotFound) {
      return reload_status;
    }
    const bool detached = g_strcmp0(g_getenv("HSTREAM_PROGRAM_BATCH"), "1") == 0;
    const bool prompts_disabled = g_strcmp0(g_getenv("HM_NO_SCOREBOARD"), "1") == 0;
    if (scoreboard_reader_ && (detached || prompts_disabled))
      return absl::FailedPreconditionError(
          "Scoreboard readings require saved scoreboard corners. Select the board before running with prompts disabled.");
    if (scoreboard_configure_attempted_ || detached)
      return absl::OkStatus();
    scoreboard_configure_attempted_ = true;
  }

  if (config_file_.empty()) {
    return absl::NotFoundError("No playcropper config-file is available for scoreboard configuration");
  }

  std::filesystem::path game_dir(config_file_);
  std::error_code ec;
  if (!std::filesystem::is_directory(game_dir, ec) &&
      (game_dir.extension() == ".yaml" || game_dir.extension() == ".yml")) {
    if (game_dir.parent_path().filename() != "_hockeymon" || game_dir.filename() != "config.yaml")
      return absl::InvalidArgumentError("Game configuration must be _hockeymon/config.yaml");
    game_dir = game_dir.parent_path().parent_path();
  }
  if (game_dir.empty()) {
    return absl::InvalidArgumentError("Could not determine game directory from playcropper config-file");
  }

  const std::filesystem::path stitched_image = hm::game_storage::StatePath(game_dir, "s.png");
  if (!std::filesystem::exists(stitched_image, ec) || ec || std::filesystem::file_size(stitched_image, ec) == 0 || ec) {
    std::string producer_output_generation;
    if (const auto* payload = stitching::find_stitched_output_generation_meta(frame_meta)) {
      producer_output_generation = payload->generation();
    }
    if (producer_output_generation.empty())
      return absl::FailedPreconditionError("Stitched frame has no stitched-output generation metadata");
    HM_RETURN_IF_ERROR(stitching::save_stitched_image(game_dir.string(), stitched_surface, producer_output_generation));
  }

  struct SelectionActivity {
    std::atomic<bool>& active;
    GstElement* owner;
    SelectionActivity(std::atomic<bool>& active, GstElement* owner) : active(active), owner(owner) {
      active.store(true, std::memory_order_release);
      post_phase(TRUE);
    }
    ~SelectionActivity() {
      post_phase(FALSE);
      active.store(false, std::memory_order_release);
    }
    void post_phase(gboolean selecting) {
      if (!owner)
        return;
      // The synchronous bus handler suspends source waits before selection
      // blocks, even when the main loop has not started dispatching messages.
      gst_element_post_message(
          owner,
          gst_message_new_element(
              GST_OBJECT(owner),
              gst_structure_new("hstream-operator-selection-phase", "active", G_TYPE_BOOLEAN, selecting, nullptr)));
    }
  } activity(scoreboard_selection_active_, GST_ELEMENT(m_element));
  const stitching::ScoreboardLayoutSource layout{
      scoreboard_reading_settings_.layout_key,
      scoreboard_reading_settings_.profile,
      scoreboard_flip_.horizontal,
      scoreboard_flip_.vertical};
  const auto selection = stitching::configure_scoreboard(game_dir.string(), is_cancelled, reselect, &layout);
  if (absl::IsCancelled(selection) && !is_cancelled()) {
    // Cancelling an initial selection is also a valid choice: retain the
    // empty polygon and let playback continue. A worker error here strands
    // preroll instead of delivering another output frame.
    std::cout << "Scoreboard selection cancelled; keeping previous selection" << std::endl;
    return absl::OkStatus();
  }
  if (absl::IsCancelled(selection) && is_cancelled())
    return absl::OkStatus(); // Keep draining queued output for EOS finalization.
  HM_RETURN_IF_ERROR(selection);
  HM_RETURN_IF_ERROR(LoadScoreboardPerspectiveFromConfig());
  // The corners in force from this frame on, with the stitched output this frame is of: the
  // selection the application asked for, and the first one, which the cropper opens by itself.
  if (m_element) {
    const auto* epoch = stitching::find_stitched_output_generation_meta(frame_meta);
    std::string polygon;
    for (size_t i = 0; i < 4; ++i) {
      const auto point = scoreboard_disabled_ ? cv::Point2f{} : scoreboard_perspective_polygion_[i];
      if (i)
        polygon += ',';
      polygon += std::to_string(point.x) + ',' + std::to_string(point.y);
    }
    gst_element_post_message(
        GST_ELEMENT(m_element),
        gst_message_new_element(
            GST_OBJECT(m_element),
            gst_structure_new(
                "hstream-scoreboard-selected",
                "polygon",
                G_TYPE_STRING,
                polygon.c_str(),
                "output-generation",
                G_TYPE_STRING,
                epoch ? epoch->generation().c_str() : "",
                "authorization-id",
                G_TYPE_STRING,
                epoch ? epoch->authorization_id().c_str() : "",
                nullptr)));
  }
  return absl::OkStatus();
}

absl::Status PlayCropperPriv::RenderDisplayMeta(
    surface::Surface surface,
    const NvDsFrameMeta* frame_meta,
    cudaStream_t stream) {
  // Building the cache forks fc-list, so acquire it once, and only when we draw.
  // Keep this next to each use so the two cannot drift apart.
  const auto ensure_font_cache = [this] {
    if (!font_cache_) {
      font_cache_ = draw_display::get_or_create_font_cache();
    }
  };
  if (!display_surface_) {
    if (surface.get_image_format() != imageFormat::IMAGE_RGBA8) {
      return absl::FailedPreconditionError("Unsupported image format for RenderDisplayMeta");
    }
    const size_t ww = static_cast<size_t>(render_scale_ * surface.width());
    const size_t hh = static_cast<size_t>(render_scale_ * surface.height());
    display_surface_ = std::make_unique<CudaMat<uchar4>>(/*B=*/1, ww, hh);
    memset(&display_dest_params_, 0, sizeof(display_dest_params_));
    display_dest_params_.width = display_surface_->width();
    display_dest_params_.height = display_surface_->height();
    display_dest_params_.pitch = display_surface_->pitch();
#ifdef HSTREAM_USE_HIP
    const auto size = uint64_t(display_dest_params_.pitch) * display_dest_params_.height;
    if (size > UINT32_MAX) {
      display_surface_.reset();
      return absl::OutOfRangeError("Play tracking display surface exceeds descriptor capacity");
    }
    display_dest_params_.dataSize = size;
    display_dest_params_.layout = NVBUF_LAYOUT_PITCH;
#endif
    display_dest_params_.colorFormat = surface->colorFormat;
    display_dest_params_.dataPtr = display_surface_->data();
  }

  const auto resize_context = MakeCropResizeContext(stream, m_gpuId);
  HM_RETURN_IF_ERROR(to_status(cropAndResizeNvBufSurface(
      surface,
      hm::BBox(0, 0, surface.width(), surface.height()),
      &display_dest_params_,
      hm::BBox(0, 0, display_dest_params_.width, display_dest_params_.height),
      resize_context)));

  if (plot_play_tracking_) {
    ensure_font_cache();
    NvDisplayMetaList* dm_list = frame_meta->display_meta_list;
    while (dm_list) {
      NvDsDisplayMeta* display_meta = (NvDsDisplayMeta*)dm_list->data;
      HM_RETURN_IF_ERROR(draw_display_meta(&display_dest_params_, display_meta, font_cache_, render_scale_, stream));
      dm_list = dm_list->next;
    }
  }

  if (plot_player_tracking_) {
    std::vector<NvDsObjectMeta*> tracked_player_metas;
    tracked_player_metas.reserve(frame_meta->num_obj_meta);
    for (NvDsMetaList* l_obj = frame_meta->obj_meta_list; l_obj != NULL; l_obj = l_obj->next) {
      NvDsObjectMeta* obj_meta = (NvDsObjectMeta*)(l_obj->data);
      if (obj_meta->object_id == UNTRACKED_OBJECT_ID || !hm::IsPerson(obj_meta->class_id, obj_meta->obj_label)) {
        continue;
      }
      tracked_player_metas.push_back(obj_meta);
    }
    if (!tracked_player_metas.empty()) {
      ensure_font_cache();
      HM_RETURN_IF_ERROR(
          draw_object_meta(&display_dest_params_, tracked_player_metas, font_cache_, render_scale_, stream));
    }
  }

  // const PlayTrackerPayload* playtracker_payload = PlayTrackerPayload::get_payload<PlayTrackerPayload>(frame_meta);
  // if (playtracker_payload) {
  //   usleep(0);
  // }

  return absl::OkStatus();
}

bool PlayCropperPriv::ShowRealScoreboard() const {
  return show_scoreboard_ &&
      (scoreboard_display_ == scoreboard::DisplayMode::kReal || scoreboard_display_ == scoreboard::DisplayMode::kBoth);
}

absl::Status PlayCropperPriv::AppendScorebug(int width, int height) {
  if (!show_scoreboard_ || !scoreboard_reader_ || !scoreboard_reader_->latest() || !scoreboard_teams_)
    return absl::OkStatus();
  int real_width = 0, real_height = 0;
  if (ShowRealScoreboard()) {
    if (scoreboard_camera_config_ && scoreboard_camera_plan_) {
      real_width = scoreboard_camera_plan_->width;
      real_height = scoreboard_camera_plan_->height;
    } else if (scoreboard_) {
      real_width = scoreboard_->getWidth();
      real_height = scoreboard_->getHeight();
    }
  }
  if (!draw_display::AppendScorebug(
          &player_overlay_commands_,
          *scoreboard_reader_->latest(),
          *scoreboard_teams_,
          width,
          height,
          scoreboard_frame_position_,
          scoreboard_scale_,
          real_width,
          real_height))
    return absl::FailedPreconditionError(
        "Cannot fit the generated scoreboard. Reduce scoreboard scale or select generated only");
  return absl::OkStatus();
}

bool PlayCropperPriv::ScoreboardUntoned(const NvDsFrameMeta* frame_meta) const {
  if (scoreboard_perspective_polygion_.size() != 4)
    return false;
  const auto* stitched = stitching::find_stitched_output_generation_meta(frame_meta);
  if (!stitched)
    return true;
  stitching::StitchedScoreboardTone::Corners corners;
  for (size_t i = 0; i < corners.size(); ++i)
    corners[i] = {scoreboard_perspective_polygion_[i].x, scoreboard_perspective_polygion_[i].y};
  return stitched->scoreboard_tone().Leaves(corners);
}

void PlayCropperPriv::ObserveLayoutPanorama(surface::Surface input, const NvDsFrameMeta* frame) {
  if (scoreboard_perspective_polygion_.size() != 4 || scoreboard_selection_cancelled_)
    return layout_frame_->Reset(
        "Select the four scoreboard corners first.", scoreboard::PausedLayoutFrame::Unavailable::kCorners);
  const auto time = ScoreboardGameTime(frame);
  if (!time.ok() || !GST_CLOCK_TIME_IS_VALID(*time))
    return layout_frame_->Reset(
        "Waiting for a current scoreboard timestamp.", scoreboard::PausedLayoutFrame::Unavailable::kClock);
  scoreboard::PausedLayoutFrame::Polygon polygon;
  for (size_t i = 0; i < polygon.size(); ++i)
    polygon[i] = {scoreboard_perspective_polygion_[i].x, scoreboard_perspective_polygion_[i].y};
  gpu::Image image{input.dataptr(), nullptr, input.pitch(), 0, int(input.width()), int(input.height())};
  switch (input->colorFormat) {
    case NVBUF_COLOR_FORMAT_RGBA:
      image.format = gpu::PixelFormat::kRgba8;
      break;
    case NVBUF_COLOR_FORMAT_RGB:
      image.format = gpu::PixelFormat::kRgb8;
      break;
    case NVBUF_COLOR_FORMAT_GRAY8:
      image.format = gpu::PixelFormat::kGray8;
      break;
    default:
      return layout_frame_->Reset(
          "Unsupported stitched scoreboard pixel format.", scoreboard::PausedLayoutFrame::Unavailable::kCapture);
  }
  const auto game_time =
      scoreboard::PausedLayoutFrame::RecordingTime(scoreboard_camera_element_, frame->buf_pts, *time);
  layout_frame_->Observe(
      image, polygon, scoreboard_flip_, layout_dimension_limit_, game_time, false, cuda_stream_, frame->buf_pts);
}

absl::Status PlayCropperPriv::ObserveScoreboard(
    const gpu::Image& image,
    const std::array<std::array<float, 2>, 4>& polygon,
    uint64_t game_time_ns,
    cudaStream_t stream) {
  if (!scoreboard_record_timeline_ || !m_element)
    return scoreboard_reader_->Observe(image, polygon, scoreboard_flip_, game_time_ns, stream);
  const auto published = scoreboard_reader_->published();
  HM_RETURN_IF_ERROR(scoreboard_reader_->Observe(image, polygon, scoreboard_flip_, game_time_ns, stream));
  // The application keeps the run's timeline: a seek can replace this element, and the file is written once.
  if (scoreboard_reader_->published() != published)
    gst_element_post_message(
        GST_ELEMENT(m_element),
        gst_message_new_element(
            GST_OBJECT(m_element),
            gst_structure_new(
                "hstream-scoreboard-reading",
                "reading",
                G_TYPE_STRING,
                scoreboard_reader_->latest()->JsonLine().c_str(),
                nullptr)));
  return absl::OkStatus();
}

absl::Status PlayCropperPriv::RenderScoreboard(
    surface::Surface in_surface,
    surface::Surface out_surface,
    const NvDsFrameMeta* frame_meta,
    cudaStream_t stream) {
  if (scoreboard_camera_config_)
    return RenderScoreboardCamera(out_surface, frame_meta, stream);
  if (scoreboard_perspective_polygion_.empty()) {
    HM_RETURN_IF_ERROR(EnsureScoreboardPerspectiveConfigured(in_surface, frame_meta));
  }
  const bool reads =
      scoreboard_reader_ && !scoreboard_selection_cancelled_ && scoreboard_perspective_polygion_.size() == 4;
  // A high-bit stitcher tones the panorama and leaves the board as the cameras gave it only inside the
  // corners it has, which each of its frames names. It is given a selection's corners, and on NVIDIA a
  // command's, after the frames it stitched meanwhile, and one that is never given them tones every frame
  // there. A frame toned where the reader would sample it is not read, and the reader forgets what it had:
  // the first frame it reads publishes what it read, from an untoned board. Until then nothing is published.
  const bool toned = reads && !ScoreboardUntoned(frame_meta);
  // Each line is written whole: other threads print between this thread's writes.
  if (toned) {
    scoreboard_reader_->Reset();
    if (!scoreboard_frames_toned_++)
      std::cout << "Scoreboard readings wait for a frame the stitcher left untoned at their corners\n" << std::flush;
  } else {
    if (reads && scoreboard_frames_toned_)
      std::cout << absl::StrCat(
                       "Scoreboard readings resume after ",
                       scoreboard_frames_toned_,
                       scoreboard_frames_toned_ == 1 ? " frame" : " frames",
                       " the stitcher toned at their corners\n")
                << std::flush;
    scoreboard_frames_toned_ = 0;
  }
  if (reads && !toned) {
    std::array<std::array<float, 2>, 4> polygon;
    for (size_t i = 0; i < polygon.size(); ++i)
      polygon[i] = {scoreboard_perspective_polygion_[i].x, scoreboard_perspective_polygion_[i].y};
    gpu::Image image{};
    image.plane0 = in_surface.dataptr();
    image.pitch0 = in_surface.pitch();
    image.width = in_surface.width();
    image.height = in_surface.height();
    switch (in_surface->colorFormat) {
      case NVBUF_COLOR_FORMAT_RGBA:
        image.format = gpu::PixelFormat::kRgba8;
        break;
      case NVBUF_COLOR_FORMAT_RGB:
        image.format = gpu::PixelFormat::kRgb8;
        break;
      case NVBUF_COLOR_FORMAT_GRAY8:
        image.format = gpu::PixelFormat::kGray8;
        break;
      default:
        return absl::InvalidArgumentError("Unsupported scoreboard input format");
    }
    auto time = ScoreboardGameTime(frame_meta);
    if (!time.ok())
      return time.status();
    if (GST_CLOCK_TIME_IS_VALID(*time))
      HM_RETURN_IF_ERROR(ObserveScoreboard(image, polygon, *time, stream));
  }
  if (!ShowRealScoreboard())
    return absl::OkStatus();
  if (scoreboard_display_ == scoreboard::DisplayMode::kBoth &&
      (!scoreboard_pair_plan_ || scoreboard_plan_position_ != scoreboard_frame_position_ ||
       scoreboard_pair_plan_->output_width != int(out_surface.width()) ||
       scoreboard_pair_plan_->output_height != int(out_surface.height())))
    scoreboard_.reset();
  if (!scoreboard_ && !scoreboard_perspective_polygion_.empty()) {
    const auto resolve_dimension = [](const std::string& value, float fallback, guint extent) -> absl::StatusOr<int> {
      if (value.empty()) {
        return std::max(1, static_cast<int>(fallback));
      }
      const bool is_percent = value[0] == '%';
      const char* start = value.c_str() + (is_percent ? 1 : 0);
      char* end = nullptr;
      errno = 0;
      const float parsed = std::strtof(start, &end);
      if (start == end || errno != 0 || end == nullptr || *end != '\0' || parsed <= 0) {
        return absl::InvalidArgumentError(TO_STRING("Invalid scoreboard dimension: " << value));
      }
      const float pixels = is_percent ? (parsed / 100.0f) * extent : parsed;
      if (!std::isfinite(pixels) || pixels < 1 || double(pixels) > INT32_MAX) {
        return absl::InvalidArgumentError(TO_STRING("Invalid scoreboard dimension: " << value));
      }
      return std::max(1, static_cast<int>(pixels));
    };
    auto scoreboard_width_or = resolve_dimension(
        scoreboard_projected_width_, out_surface.width() * scoreboard_width_ratio_, out_surface.width());
    if (!scoreboard_width_or.ok()) {
      return scoreboard_width_or.status();
    }
    auto scoreboard_height_or = resolve_dimension(
        scoreboard_projected_height_, out_surface.height() * scoreboard_height_ratio_, out_surface.height());
    if (!scoreboard_height_or.ok()) {
      return scoreboard_height_or.status();
    }
    const double scaled_width = scoreboard_scale_ * scoreboard_width_or.value();
    const double scaled_height = scoreboard_scale_ * scoreboard_height_or.value();
    if (!std::isfinite(scaled_width) || !std::isfinite(scaled_height) || scaled_width < 2 || scaled_height < 2 ||
        scaled_width > out_surface.width() || scaled_height > out_surface.height())
      return absl::InvalidArgumentError("Scaled scoreboard dimensions must fit within the output");
    const int scoreboard_width = static_cast<int>(scaled_width);
    const int scoreboard_height = static_cast<int>(scaled_height);
    // The polygon is runtime-settable and only validated as eight finite floats,
    // so a degenerate one reaches the perspective transform. Scoreboard reports
    // that by throwing, and this runs on a bare worker thread.
    try {
      int width = scoreboard_width, height = scoreboard_height;
      const bool both = scoreboard_display_ == scoreboard::DisplayMode::kBoth;
      if (both) {
        std::array<std::array<float, 2>, 4> polygon;
        for (size_t i = 0; i < polygon.size(); ++i)
          polygon[i] = {scoreboard_perspective_polygion_[i].x, scoreboard_perspective_polygion_[i].y};
        auto plan = scoreboard::MakePlan(
            polygon,
            in_surface.width(),
            in_surface.height(),
            out_surface.width(),
            out_surface.height(),
            width,
            height,
            scoreboard_frame_position_,
            scoreboard_flip_,
            true);
        if (!plan.ok())
          return plan.status();
        HM_RETURN_IF_ERROR(
            program::FitCombinedScoreboardPlan(
                *plan, scoreboard_frame_position_, scoreboard_scale_, *scoreboard_teams_));
        width = plan->width;
        height = plan->height;
        scoreboard_pair_plan_ = *plan;
        scoreboard_plan_position_ = scoreboard_frame_position_;
      }
      scoreboard_ = std::make_unique<hm::scoreboard::Scoreboard<uchar4>>(
          scoreboard_perspective_polygion_, width, height, !both, nullptr, scoreboard_flip_);
      if (size_t(scoreboard_->getWidth()) > out_surface.width() ||
          size_t(scoreboard_->getHeight()) > out_surface.height()) {
        scoreboard_.reset();
        scoreboard_camera_plan_.reset();
        return absl::InvalidArgumentError("Aspect-adjusted scoreboard must fit within the output");
      }
    } catch (const std::exception& e) {
      return absl::InvalidArgumentError(TO_STRING("Cannot build the scoreboard perspective transform: " << e.what()));
    }
  }
  if (scoreboard_) {
    const bool rewarp = frame_count_ % scoreboard_warp_interval_ == 0;
    const int left = scoreboard_display_ == scoreboard::DisplayMode::kBoth
        ? scoreboard_pair_plan_->left
        : scoreboard::HorizontalOffset(scoreboard_frame_position_, out_surface.width(), scoreboard_->getWidth());
    HM_RETURN_IF_ERROR(scoreboard_->forward_prod_at(in_surface, out_surface, rewarp, cuda_stream_, left));
  }
  return absl::OkStatus();
}

} // namespace playcropper
} // namespace hm
