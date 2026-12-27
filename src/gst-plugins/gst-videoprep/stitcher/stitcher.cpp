#ifndef HSTREAM_USE_HIP
#include "hstream/src/libs/scoreboard/SourceSegmentClock.h"
#endif
#include "hstream/src/gst-plugins/gst-videoprep/stitcher/stitcher.h"
#include "hstream/src/libs/common/ForcePipelineEos.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/gpu/Runtime.h"
#include "hstream/src/libs/stitching/CalibrationReferenceFrames.h"

#include "absl/status/status.h"
#include "absl/strings/str_format.h"
#include "cupano/cuda/cudaStatus.h"
#include "cupano/pano/cudaMat.h"
#include "hstream/src/gst-plugins/gst-videoprep/algorithm-base/CudaStreamCompletionFence.h"
#include "hstream/src/gst-plugins/gst-videoprep/stitcher/cudaHighBitStitch.h"
#include "hstream/src/libs/common/DecodedFrameSequenceMeta.h"
#include "hstream/src/libs/common/Status.h"
#include "hstream/src/libs/common/StepTiming.h"
#include "hstream/src/libs/common/StitchingFramePairMeta.h"
#include "hstream/src/libs/common/utils.h"
#include "hstream/src/libs/stitching/CalibrationCompletion.h"
#include "hstream/src/libs/stitching/CalibrationMatches.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/ConfigureStitching.h"
#include "hstream/src/libs/stitching/ControlMaskImages.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/PlayerFrameInputStore.h"
#include "hstream/src/libs/stitching/RinkMaskInputStore.h"
#include "hstream/src/libs/stitching/StitchedOutputGenerationPayload.h"
#include "hstream/src/libs/stitching/StitchingReframe.h"

// #include "deepstream/sources/includes/nvbufsurface.h"
#include "nvbufsurface.h"

#ifdef HSTREAM_USE_HIP
#include "hstream/src/libs/gpu/Resample.h"
#else
#include <cuda.h>
#include <cuda_runtime.h>
#include <npp.h>
#include "hstream/src/gst-plugins/gst-videoprep/algorithm-base/preputils.h"
#endif
#include <gst/base/gstbasetransform.h>
#include <gst/gst.h>
#include <gst/video/video.h>
#include <gstreamer-1.0/gst/gstinfo.h>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include "nvdsmeta.h"

#include <assert.h>
#include <unistd.h>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#if defined(__aarch64__) && !defined(HSTREAM_USE_HIP)
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include "cudaEGL.h"
#endif

#include <algorithm>

namespace hm {
namespace stitcher {

namespace {

OnePassCalibrationCompletionLatch process_calibration_completion_latch;
std::mutex process_calibration_artifact_mu;

std::string calibration_message(std::string message) {
  std::replace(message.begin(), message.end(), '\n', ' ');
  std::replace(message.begin(), message.end(), '\r', ' ');
  return message;
}

void report_calibration_progress(const char* stage, const char* status, const std::string& message = {}) {
  const std::string single_line_message = calibration_message(message);
  g_print(
      "HSTREAM_CALIBRATION stage=%s status=%s%s%s\n",
      stage,
      status,
      single_line_message.empty() ? "" : " message=",
      single_line_message.c_str());
  std::fflush(stdout);
}

absl::Status report_calibration_failure(const absl::Status& status) {
  report_calibration_progress("calibration", "failed", status.ToString());
  return status;
}

// The status of a result that is one or holds one.
const absl::Status& result_status(const absl::Status& status) {
  return status;
}
template <typename T>
const absl::Status& result_status(const absl::StatusOr<T>& result) {
  return result.status();
}

bool calibration_starts_from_control_points() {
  return g_strcmp0(g_getenv("HSTREAM_CALIBRATION_START_STAGE"), "features") == 0;
}

void log_canvas_hint(const std::string& prefix, size_t width, size_t height) {
  if (!width || !height) {
    return;
  }
  g_print("%s canvas hint: %zu x %zu\n", prefix.c_str(), width, height);
}

bool log_batches_enabled() {
  static const bool enabled = [] {
    const char* value = g_getenv("HMSTITCHER_LOG_BATCHES");
    return value && value[0] != '\0' && g_strcmp0(value, "0") != 0;
  }();
  return enabled;
}

bool parse_finite_double(const std::string& value, double& parsed) {
  if (value.empty()) {
    return false;
  }
  errno = 0;
  char* end = nullptr;
  parsed = std::strtod(value.c_str(), &end);
  if (value.c_str() == end || errno == ERANGE || !std::isfinite(parsed)) {
    return false;
  }
  while (end && *end && std::isspace(static_cast<unsigned char>(*end))) {
    ++end;
  }
  return end && *end == '\0';
}

std::string normalized_property_value(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
    if (c == '_') {
      return '-';
    }
    return static_cast<char>(std::tolower(c));
  });
  return value;
}

bool parse_strict_bool(const std::string& value, bool& parsed) {
  const std::string normalized = normalized_property_value(value);
  if (normalized == "1" || normalized == "true") {
    parsed = true;
    return true;
  }
  if (normalized == "0" || normalized == "false") {
    parsed = false;
    return true;
  }
  return false;
}

template <typename Pixel>
NvBufSurfaceParams cuda_mat_surface_params(hm::CudaMat<Pixel>& mat, NvBufSurfaceColorFormat format) {
  NvBufSurfaceParams params{};
  params.width = mat.width();
  params.height = mat.height();
  params.pitch = mat.pitch();
  params.colorFormat = format;
  params.layout = NVBUF_LAYOUT_PITCH;
  params.dataPtr = mat.data_raw();
  params.dataSize = params.pitch * params.height;
  params.planeParams.num_planes = 1;
  params.planeParams.width[0] = params.width;
  params.planeParams.height[0] = params.height;
  params.planeParams.pitch[0] = params.pitch;
  params.planeParams.psize[0] = params.dataSize;
  params.planeParams.bytesPerPix[0] = sizeof(Pixel);
  return params;
}

// A smaller angle leaves the stitched output as it is, and needs no scratch.
bool rotates_stitched_output(double degrees) {
  return !(std::abs(degrees) < 1e-6);
}

} // namespace

static constexpr int kNumStitcherLaplacianLevels = 11;

OnePassCalibrationProgressPlan one_pass_calibration_progress_plan(
    bool configured_during_run,
    bool mask_configured,
    bool report_latched,
    bool process_completion_latched) {
  const bool create_mask = !mask_configured;
  // The app grants calibration-run-generation only to the initial calibration
  // instance. HSTREAM_CALIBRATION_PENDING survives playback reconstruction,
  // so consulting it here would announce another completion with an empty
  // run generation, which the app must reject as stale.
  const bool report = report_latched || (!process_completion_latched && (configured_during_run || create_mask));
  return {
      .report = report,
      .create_mask = create_mask,
      .complete = report && mask_configured,
  };
}

bool should_attempt_one_pass_field_mask(
    bool already_attempted,
    const std::string& attempted_generation,
    const std::string& current_generation) {
  return !already_attempted || attempted_generation != current_generation;
}

bool should_defer_validated_artifact_load_failure(bool one_pass_mode, bool retry_already_failed) {
  return one_pass_mode && !retry_already_failed;
}

std::optional<scoreboard::Polygon> select_ungraded_scoreboard_polygon(
    const std::optional<LaunchScoreboardPolygon>& given,
    const stitching::LiveOutputEpoch& epoch) {
  if (!given)
    return std::nullopt;
  std::optional<scoreboard::Polygon> corners;
  if (!epoch.scoreboard_property_value.empty())
    corners = scoreboard::ParsePolygon(epoch.scoreboard_property_value);
  else if (epoch.post_stitch_rotate_degrees == given->post_stitch_rotate_degrees)
    corners = given->polygon;
  // Eight zeros, the scoreboard switched off, make no quad either.
  if (!corners || !isConvexQuad(*corners))
    return std::nullopt;
  return corners;
}

bool OnePassCalibrationCompletionLatch::delivered(const std::string& calibration_scope) const {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto state = state_by_scope_.find(calibration_scope);
  return state != state_by_scope_.end() && state->second == 2;
}

bool OnePassCalibrationCompletionLatch::try_begin_delivery(const std::string& calibration_scope) {
  std::lock_guard<std::mutex> lock(mutex_);
  unsigned& state = state_by_scope_[calibration_scope];
  if (state != 0)
    return false;
  state = 1;
  return true;
}

void OnePassCalibrationCompletionLatch::finish_delivery(const std::string& calibration_scope, bool delivered) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (delivered) {
    state_by_scope_[calibration_scope] = 2;
  } else {
    state_by_scope_.erase(calibration_scope);
  }
}

StitcherPriv::StitcherPriv(int gpu_id, size_t batch_size) : STITCH_PRIV_BASE(gpu_id, batch_size) {}

StitcherPriv::~StitcherPriv() {
  Shutdown();
}

void StitcherPriv::update_live_output_epoch(
    std::optional<double> post_stitch_rotate_degrees,
    std::optional<std::string> authorization_id,
    std::optional<std::string> scoreboard_property_value) {
  std::lock_guard<std::mutex> lock(live_output_epoch_update_mu_);
  const std::shared_ptr<const stitching::LiveOutputEpoch> current =
      std::atomic_load_explicit(&live_output_epoch_, std::memory_order_acquire);
  auto updated = std::make_shared<stitching::LiveOutputEpoch>(current ? *current : stitching::LiveOutputEpoch{});
  if (post_stitch_rotate_degrees.has_value())
    updated->post_stitch_rotate_degrees = *post_stitch_rotate_degrees;
  if (authorization_id.has_value())
    updated->authorization_id = std::move(*authorization_id);
  if (scoreboard_property_value.has_value())
    updated->scoreboard_property_value = std::move(*scoreboard_property_value);
  std::shared_ptr<const stitching::LiveOutputEpoch> published = std::move(updated);
  std::atomic_store_explicit(&live_output_epoch_, std::move(published), std::memory_order_release);
}

const scoreboard::Polygon* StitcherPriv::ungraded_scoreboard_polygon(
    const std::shared_ptr<const stitching::LiveOutputEpoch>& epoch) {
  const std::shared_ptr<const LaunchScoreboardPolygon> given =
      std::atomic_load_explicit(&given_scoreboard_, std::memory_order_acquire);
  // An epoch and the given corners are each replaced, never changed, so one answer serves every
  // frame that has the same two. Corners given while frames are converted make a new answer here.
  if (epoch != ungraded_epoch_ || given != ungraded_given_) {
    ungraded_epoch_ = epoch;
    ungraded_given_ = given;
    ungraded_polygon_ = epoch && given
        ? select_ungraded_scoreboard_polygon(std::optional<LaunchScoreboardPolygon>(*given), *epoch)
        : std::nullopt;
  }
  return ungraded_polygon_ ? &*ungraded_polygon_ : nullptr;
}

void StitcherPriv::Shutdown() {
  Super::Shutdown();
  if (layout_frame_)
    layout_frame_->Reset();
  {
    std::lock_guard<std::mutex> lock(eos_mu_);
    eos_snapshot_by_surface_.clear();
  }
  {
    absl::MutexLock lk(&stitcher_mu_);
    stitcher_fp32_.reset();
    stitcher_fp16_.reset();
    stitcher_rgb10_fp16_.reset();
    hugin_generation_id_.clear();
    validated_artifact_load_failed_ = false;
  }
  high_bit_left_.reset();
  high_bit_right_.reset();
  high_bit_canvas_.reset();
  release_captured_calibration_surfaces();
  release_high_bit_field_mask_canvas();
  calibration_invalidation_id_.clear();
  calibration_run_generation_.clear();
  mask_preparation_ = false;
  emit_calibration_mask_fingerprint_ = false;
  published_mask_fingerprint_.clear();
  mask_frame_ = {};
  mask_input_limits_.reset();
  field_mask_authority_monitor_.reset();
  update_live_output_epoch(std::nullopt, std::string(), std::string());
  if (rotation_scratch_data_) {
    release_rotation_scratch();
    cudaStreamSynchronize(cuda_stream_);
  }
}

bool StitcherPriv::HandleEvent(GstEvent* event) {
  if (!event) {
    return true;
  }
  if (layout_frame_ && GST_EVENT_TYPE(event) == GST_EVENT_FLUSH_START)
    layout_frame_->SetFlushing(true);
  if (GST_EVENT_TYPE(event) == GST_EVENT_FLUSH_STOP) {
    // Wait for old work to retire before accepting the replacement decoders'
    // sequence zero. Calibration and the GPU workspace remain valid.
    const bool handled = Super::HandleEvent(event);
    if (layout_frame_)
      layout_frame_->SetFlushing(false);
    last_stitched_frame_num_.reset();
    std::lock_guard<std::mutex> lock(eos_mu_);
    eos_source_ids_.clear();
    eos_snapshot_by_surface_.clear();
    pipeline_eos_seen_ = false;
    return handled;
  }
  if ((GstNvEventType)GST_EVENT_TYPE(event) == GST_NVEVENT_STREAM_EOS) {
    guint source_id = 0;
    gst_nvevent_parse_stream_eos(event, &source_id);
    {
      std::lock_guard<std::mutex> lock(eos_mu_);
      eos_source_ids_.insert(source_id);
    }
    return Super::HandleEvent(event);
  }
  if ((GstNvEventType)GST_EVENT_TYPE(event) == GST_NVEVENT_STREAM_START) {
    guint source_id = 0;
    gchar* stream_id = nullptr;
    gst_nvevent_parse_stream_start(event, &source_id, &stream_id);
    {
      std::lock_guard<std::mutex> lock(eos_mu_);
      eos_source_ids_.erase(source_id);
      eos_snapshot_by_surface_.clear();
      pipeline_eos_seen_ = false;
    }
    return Super::HandleEvent(event);
  }
  if ((GstNvEventType)GST_EVENT_TYPE(event) == GST_NVEVENT_STREAM_RESET) {
    guint source_id = 0;
    gst_nvevent_parse_stream_reset(event, &source_id);
    {
      std::lock_guard<std::mutex> lock(eos_mu_);
      eos_source_ids_.erase(source_id);
      eos_snapshot_by_surface_.clear();
    }
    return Super::HandleEvent(event);
  }
  if ((GstNvEventType)GST_EVENT_TYPE(event) == GST_NVEVENT_PAD_ADDED) {
    guint source_id = 0;
    gst_nvevent_parse_pad_added(event, &source_id);
    {
      std::lock_guard<std::mutex> lock(eos_mu_);
      eos_source_ids_.erase(source_id);
      eos_snapshot_by_surface_.clear();
      pipeline_eos_seen_ = false;
    }
    return Super::HandleEvent(event);
  }
  if (GST_EVENT_TYPE(event) == GST_EVENT_STREAM_START) {
    {
      std::lock_guard<std::mutex> lock(eos_mu_);
      eos_source_ids_.clear();
      eos_snapshot_by_surface_.clear();
      pipeline_eos_seen_ = false;
    }
    return Super::HandleEvent(event);
  }
  if (GST_EVENT_TYPE(event) == GST_EVENT_EOS) {
    {
      std::lock_guard<std::mutex> lock(eos_mu_);
      pipeline_eos_seen_ = true;
    }
    const bool handled = Super::HandleEvent(event);
    // The base handler drains and joins the output worker. Earlier checks could
    // reject a selected pair that is still waiting in its lossless queue.
    if (calibration_frame_selector_ && !calibration_cancelled_.load(std::memory_order_acquire)) {
      const absl::Status complete = calibration_frame_selector_->Finish();
      if (!complete.ok()) {
        (void)report_fatal_calibration_failure(complete);
        return false;
      }
    }
    return handled;
  }
  return Super::HandleEvent(event);
}

StitcherPriv::EosSnapshot StitcherPriv::snapshot_eos_for_buffer(GstBuffer* inbuf) {
  EosSnapshot snapshot;
  GstMapInfo in_map_info = GST_MAP_INFO_INIT;
  if (!inbuf || !gst_buffer_map(inbuf, &in_map_info, GST_MAP_READ)) {
    std::lock_guard<std::mutex> lock(eos_mu_);
    snapshot.pipeline_eos_seen = pipeline_eos_seen_;
    snapshot.source_ids = eos_source_ids_;
    return snapshot;
  }

  auto* in_surface = reinterpret_cast<NvBufSurface*>(in_map_info.data);
  {
    std::lock_guard<std::mutex> lock(eos_mu_);
    snapshot.pipeline_eos_seen = pipeline_eos_seen_;
    snapshot.source_ids = eos_source_ids_;
    if (in_surface) {
      eos_snapshot_by_surface_[in_surface] = snapshot;
    }
  }
  gst_buffer_unmap(inbuf, &in_map_info);
  return snapshot;
}

StitcherPriv::EosSnapshot StitcherPriv::snapshot_eos_for_surface(NvBufSurface* in_surface) {
  std::lock_guard<std::mutex> lock(eos_mu_);
  auto snapshot = EosSnapshot{
      .pipeline_eos_seen = pipeline_eos_seen_,
      .source_ids = eos_source_ids_,
  };
  auto iter = eos_snapshot_by_surface_.find(in_surface);
  if (iter != eos_snapshot_by_surface_.end()) {
    // Sink-pad buffers and serialized EOS/stream events have a defined order. Preserve the state from the moment this
    // buffer was enqueued: retroactively merging a later global EOS can turn an earlier partial into a terminal
    // cancellation, causing OutputThread to discard other valid buffers that were already queued ahead of EOS.
    snapshot = iter->second;
    eos_snapshot_by_surface_.erase(iter);
  }
  return snapshot;
}

BufferResult StitcherPriv::ProcessBuffer(GstBuffer* inbuf) {
  snapshot_eos_for_buffer(inbuf);
  const BufferResult result = Super::ProcessBuffer(inbuf);
  if (result != BufferResult::Buffer_Async) {
    GstMapInfo in_map_info = GST_MAP_INFO_INIT;
    if (inbuf && gst_buffer_map(inbuf, &in_map_info, GST_MAP_READ)) {
      auto* in_surface = reinterpret_cast<NvBufSurface*>(in_map_info.data);
      {
        std::lock_guard<std::mutex> lock(eos_mu_);
        eos_snapshot_by_surface_.erase(in_surface);
      }
      gst_buffer_unmap(inbuf, &in_map_info);
    }
  }
  return result;
}

namespace {

std::string format_source_ids(const std::set<guint>& source_ids) {
  std::stringstream out;
  out << "{";
  bool first = true;
  for (guint source_id : source_ids) {
    if (!first) {
      out << ",";
    }
    out << source_id;
    first = false;
  }
  out << "}";
  return out.str();
}

absl::Status frame_sequence_mismatch_status(
    const std::string& reason,
    size_t frame_groups,
    size_t num_filled,
    size_t frame_meta_count,
    size_t duplicate_frame_sources,
    size_t incomplete_frame_groups,
    size_t inconsistent_source_groups,
    size_t invalid_surfaces_per_frame,
    const std::set<guint>& observed_source_ids,
    const std::set<guint>& missing_eos_source_ids,
    const std::set<guint>& eos_source_ids,
    bool pipeline_eos_explains_mismatch,
    bool pipeline_eos_seen) {
  std::stringstream message;
  message << "Stitcher did not receive the expected source/frame sequence"
          << " (reason=" << reason << ", frame_groups=" << frame_groups << ", num_filled=" << num_filled
          << ", frame_meta_count=" << frame_meta_count << ", duplicate_frame_sources=" << duplicate_frame_sources
          << ", incomplete_frame_groups=" << incomplete_frame_groups
          << ", inconsistent_source_groups=" << inconsistent_source_groups
          << ", invalid_surfaces_per_frame=" << invalid_surfaces_per_frame
          << ", observed_sources=" << format_source_ids(observed_source_ids)
          << ", source_eos_seen=" << eos_source_ids.size()
          << ", missing_eos_sources=" << format_source_ids(missing_eos_source_ids)
          << ", pipeline_eos_seen=" << pipeline_eos_seen << ")";

  if (pipeline_eos_explains_mismatch) {
    return absl::CancelledError(message.str());
  }
  return absl::FailedPreconditionError(message.str());
}

} // namespace

absl::StatusOr<std::pair<size_t, size_t>> select_runtime_stitch_pair(
    const std::vector<RuntimeFrameKey>& frames,
    const std::set<guint>& eos_source_ids,
    bool pipeline_eos_seen,
    bool require_initial_continuity) {
  if (frames.empty()) {
    return absl::FailedPreconditionError("Runtime stitching requires at least one input frame");
  }

  std::map<guint, std::vector<size_t>> source_indices;
  std::map<gint, std::map<guint, size_t>> frame_indices;
  std::set<std::pair<gint, guint>> unique_frame_keys;
  for (size_t index = 0; index < frames.size(); ++index) {
    if (!unique_frame_keys.emplace(frames[index].frame_num, frames[index].source_id).second) {
      return absl::FailedPreconditionError("Runtime stitching received a duplicate frame/source pair");
    }
    source_indices[frames[index].source_id].push_back(index);
    frame_indices[frames[index].frame_num].emplace(frames[index].source_id, index);
  }
  if (source_indices.size() > 2) {
    return absl::FailedPreconditionError("Runtime stitching received frames from more than two sources");
  }

  if (source_indices.size() == 2 && frames.size() % 2 == 0 && frame_indices.size() * 2 == frames.size()) {
    const std::set<guint> expected_source_ids{source_indices.begin()->first, std::next(source_indices.begin())->first};
    bool every_frame_has_both_sources = true;
    for (const auto& [frame_num, by_source] : frame_indices) {
      (void)frame_num;
      std::set<guint> source_ids;
      for (const auto& [source_id, index] : by_source) {
        (void)index;
        source_ids.insert(source_id);
      }
      every_frame_has_both_sources = every_frame_has_both_sources && source_ids == expected_source_ids;
    }
    if (every_frame_has_both_sources) {
      if (require_initial_continuity) {
        std::vector<gint> complete_frame_numbers;
        complete_frame_numbers.reserve(frame_indices.size());
        for (const auto& [frame_num, by_source] : frame_indices) {
          (void)by_source;
          complete_frame_numbers.push_back(frame_num);
        }
        const auto continuity = validate_stitch_frame_continuity(complete_frame_numbers);
        if (!continuity.ok()) {
          return continuity.status();
        }
      }
      const auto& first_pair = frame_indices.begin()->second;
      return std::make_pair(first_pair.begin()->second, first_pair.rbegin()->second);
    }
  }

  std::set<guint> observed_source_ids;
  for (const auto& [source_id, indices] : source_indices) {
    (void)indices;
    observed_source_ids.insert(source_id);
  }
  std::set<guint> observed_or_eos_source_ids = observed_source_ids;
  observed_or_eos_source_ids.insert(eos_source_ids.begin(), eos_source_ids.end());
  const bool source_eos_explains_unpairable_batch = !eos_source_ids.empty() && observed_or_eos_source_ids.size() <= 2;
  const bool structurally_valid_partial = frames.size() % 2 != 0 &&
      ((source_indices.size() == 1 && frames.size() == 1) ||
       (source_indices.size() == 2 &&
        std::abs(
            static_cast<std::ptrdiff_t>(source_indices.begin()->second.size()) -
            static_cast<std::ptrdiff_t>(std::next(source_indices.begin())->second.size())) == 1));
  if (pipeline_eos_seen || source_eos_explains_unpairable_batch) {
    return absl::CancelledError("Runtime stitching input ended before a complete source pair arrived");
  }

  if (structurally_valid_partial) {
    return absl::FailedPreconditionError(
        "nvstreammux emitted an incomplete batch before either camera permanently ended");
  }

  return absl::FailedPreconditionError("Could not find a balanced left/right frame pair for runtime stitching");
}

absl::Status validate_decoder_mux_sequence(const NvDsFrameMeta* frame_meta, bool* decoder_sequence_present) {
  const std::optional<DecodedFrameSequence> decoded_sequence = hm::decoded_frame_sequence(frame_meta);
  *decoder_sequence_present = decoded_sequence.has_value();
  if (!decoded_sequence.has_value()) {
    return absl::OkStatus();
  }
  if (decoded_sequence->source_id != frame_meta->source_id ||
      decoded_sequence->sequence != static_cast<uint64_t>(frame_meta->frame_num)) {
    return absl::FailedPreconditionError(
        absl::StrFormat(
            "Lossless stitching decode/mux invariant failed: source %u decoder frame %llu became mux source %u frame %d",
            decoded_sequence->source_id,
            static_cast<unsigned long long>(decoded_sequence->sequence),
            frame_meta->source_id,
            frame_meta->frame_num));
  }
  return absl::OkStatus();
}

absl::StatusOr<gint> validate_stitch_frame_continuity(
    const std::vector<gint>& frame_numbers,
    std::optional<gint> previous_frame_num) {
  if (frame_numbers.empty()) {
    return absl::FailedPreconditionError("Stitching received no complete frame numbers");
  }

  gint expected = 0;
  if (previous_frame_num.has_value()) {
    if (*previous_frame_num == std::numeric_limits<gint>::max()) {
      return absl::FailedPreconditionError("Stitching frame counter overflowed");
    }
    expected = *previous_frame_num + 1;
  }

  for (size_t index = 0; index < frame_numbers.size(); ++index) {
    const gint frame_num = frame_numbers[index];
    if (frame_num != expected) {
      return absl::FailedPreconditionError(
          absl::StrFormat(
              "Lossless stitching frame invariant failed: expected both cameras at frame %d, received frame %d",
              expected,
              frame_num));
    }
    if (index + 1 < frame_numbers.size()) {
      if (expected == std::numeric_limits<gint>::max()) {
        return absl::FailedPreconditionError("Stitching frame counter overflowed");
      }
      ++expected;
    }
  }
  return frame_numbers.back();
}

absl::Status prepare_stitch_output_surface(NvBufSurface* output_surface, size_t planned_frames) {
  if (!output_surface || !output_surface->batchSize) {
    return absl::FailedPreconditionError("Stitching output surface has no allocation capacity");
  }
  if (planned_frames > output_surface->batchSize) {
    return absl::FailedPreconditionError(
        absl::StrFormat(
            "Stitching planned %zu output frames but the surface capacity is %u",
            planned_frames,
            output_surface->batchSize));
  }
  output_surface->numFilled = 0;
  return absl::OkStatus();
}

bool should_select_calibration_pair(
    uint64_t pair_pts_ns,
    size_t selected_pair_count,
    size_t required_pair_count,
    uint64_t sample_span_ns,
    std::optional<uint64_t> first_pair_pts_ns) {
  if (selected_pair_count >= required_pair_count) {
    return false;
  }
  if (selected_pair_count == 0) {
    return true;
  }
  if (pair_pts_ns != GST_CLOCK_TIME_NONE && first_pair_pts_ns.has_value() && pair_pts_ns <= *first_pair_pts_ns) {
    return false;
  }
  if (sample_span_ns == 0 || pair_pts_ns == GST_CLOCK_TIME_NONE || !first_pair_pts_ns.has_value() ||
      required_pair_count <= 1) {
    return true;
  }

  constexpr long double kUsableStartFraction = 0.05L;
  constexpr long double kUsableEndFraction = 0.95L;
  const long double usable_start = static_cast<long double>(sample_span_ns) * kUsableStartFraction;
  const long double usable_end = static_cast<long double>(sample_span_ns) * kUsableEndFraction;
  const long double segment_width = (usable_end - usable_start) / static_cast<long double>(required_pair_count);
  const long double target_offset =
      usable_start + segment_width * (static_cast<long double>(selected_pair_count) + 0.5L);
  const long double elapsed = static_cast<long double>(pair_pts_ns - *first_pair_pts_ns);
  return elapsed >= target_offset;
}

// Builds the stitcher for loaded control masks: the class use_cuda_pano_n_ names, in the
// precision and with the blend the properties chose.
void StitcherPriv::build_stitcher(const hm::pano::ControlMasks& control_masks) {
  // Resolved once so all three pixel-type branches agree. Laplacian keeps the level count the
  // stitcher has always used; alpha and hard seam ignore it.
  hm::pano::BlendSettings blend_settings(kNumStitcherLaplacianLevels);
  switch (blend_mode_) {
    case hm::stitching::BlendMode::kLaplacian:
      break;
    case hm::stitching::BlendMode::kAlpha:
      blend_settings = hm::pano::BlendSettings::Alpha(blend_feather_fraction_);
      break;
    case hm::stitching::BlendMode::kHardSeam:
      blend_settings = hm::pano::BlendSettings::HardSeam();
      break;
  }
  if (blend_mode_ != hm::stitching::BlendMode::kLaplacian) {
    g_print("hmstitcher: blend mode %s\n", hm::stitching::BlendModeName(blend_mode_));
  }
  hm::ScopedStepTimer build_timer("stitcher", "load-gpu");
  if (high_bit_depth_) {
    g_print(
        "hmstitcher: using RGB10A2 input with fp16 stitch compute (%s)\n",
        fused_rgb10_remap_ ? "fused unpack/remap" : "staged unpack/remap");
    stitcher_rgb10_fp16_ = std::make_unique<STITCHER_RGB10_FP16>(
        use_cuda_pano_n_,
        /*batch_size=*/1,
        /*blend=*/blend_settings,
        control_masks,
        /*quiet=*/false,
        /*max_output_width=*/max_output_width_,
        /*compact_workspace=*/compact_workspace_);
  } else if (stitch_compute_precision_ == StitchComputePrecision::kFp16) {
    g_print("hmstitcher: using fp16 stitch compute\n");
    stitcher_fp16_ = std::make_unique<STITCHER_FP16>(
        use_cuda_pano_n_,
        /*batch_size=*/1,
        /*blend=*/blend_settings,
        control_masks,
        /*quiet=*/false,
        /*max_output_width=*/max_output_width_,
        /*compact_workspace=*/compact_workspace_);
  } else {
    g_print("hmstitcher: using fp32 stitch compute\n");
    stitcher_fp32_ = std::make_unique<STITCHER_FP32>(
        use_cuda_pano_n_,
        /*batch_size=*/1,
        /*blend=*/blend_settings,
        control_masks,
        /*quiet=*/false,
        /*max_output_width=*/max_output_width_,
        /*compact_workspace=*/compact_workspace_);
  }
  // Which of hm-cupano's stitchers was built, from the stitcher itself, once it is usable: one
  // that could not be built prints nothing, as on AMD. The stitching benchmark's runner compares
  // this record with the case it asked for.
  const auto record = [](const auto& stitcher) {
    if (stitcher.status().ok())
      g_print("HSTREAM_STITCHER class=%s cameras=2\n", stitcher.class_name());
  };
  if (stitcher_rgb10_fp16_)
    record(*stitcher_rgb10_fp16_);
  else if (stitcher_fp16_)
    record(*stitcher_fp16_);
  else
    record(*stitcher_fp32_);
}

absl::Status StitcherPriv::ensure_stitcher() {
  if (configure_only_ && !one_pass_mode_) {
    return absl::OkStatus();
  }
  if (config_file_.empty()) {
    return absl::NotFoundError("No control masks to load");
  }

  // Validate artifacts and normalize the seam in one pass before hm-cupano
  // loading so stale native-over-cap maps are regenerated instead of resized here.
  // The call reports its own parts as timing records. After an in-process render
  // it hands over the renderer's images instead of a snapshot of the files.
  auto artifacts = hm::stitching::lock_stitching_artifacts_for_stitcher(config_file_, max_output_width_);
  if (!artifacts.ok()) {
    return artifacts.status();
  }
  if (!expected_artifact_revision_.empty()) {
    gchar* digest = g_compute_checksum_for_string(
        G_CHECKSUM_SHA256, artifacts->artifact_revision.data(), artifacts->artifact_revision.size());
    const bool matches = artifacts->artifact_lock && expected_artifact_revision_ == digest;
    g_free(digest);
    if (!matches)
      return absl::FailedPreconditionError(
          "Stitching maps changed since experiment preparation; select the recorded geometry and prepare again");
  }
  if (!artifacts->artifact_lock) {
    if (!expected_hugin_generation_sha256_.empty())
      return absl::AbortedError("The selected calibration maps are unavailable");
    if (mask_preparation_ && mask_frame_.recording_time_ns)
      return absl::FailedPreconditionError("Timed rink mask preparation requires existing calibrated stitching maps");
    const absl::Status repair_bounds = hm::stitching::validate_stitch_seam_repair_artifact_bounds(config_file_);
    if (!repair_bounds.ok() && !absl::IsNotFound(repair_bounds)) {
      return repair_bounds;
    }
    bool try_seam_repair = true;
    if (max_output_width_ > 0) {
      const auto native_canvas = hm::stitching::stitching_canvas_size(config_file_);
      try_seam_repair = native_canvas.ok() && native_canvas->width <= static_cast<size_t>(max_output_width_);
    }
    if (try_seam_repair) {
      const auto exceeds_live_limit =
          hm::stitching::stitching_artifacts_exceed_live_canvas_limit(config_file_, max_output_width_);
      try_seam_repair = exceeds_live_limit.ok() && !exceeds_live_limit.value();
    }
    if (try_seam_repair) {
      const absl::Status seam_status = hm::stitching::maybe_create_default_seam_file(config_file_, max_output_width_);
      if (seam_status.ok()) {
        artifacts = hm::stitching::lock_stitching_artifacts_for_stitcher(config_file_, max_output_width_);
        if (!artifacts.ok()) {
          return artifacts.status();
        }
      }
    }
    if (!artifacts->artifact_lock) {
      {
        absl::MutexLock lk(&stitcher_mu_);
        validated_artifact_load_failed_ = false;
      }
      if (!logged_missing_masks_) {
        g_print("hmstitcher: control masks in %s are missing or need regeneration\n", config_file_.c_str());
        logged_missing_masks_ = true;
      }
      if (one_pass_mode_ && !calibration_run_generation_.empty()) {
        return absl::OkStatus();
      } else {
        if (!one_pass_mode_)
          config_file_.clear();
        return absl::NotFoundError("Stitching control masks are missing or need regeneration");
      }
    }
  }

  absl::MutexLock lk(&stitcher_mu_);
  if (!has_stitcher()) {
    hm::pano::ControlMasks control_masks;
    // From the renderer's images when the lock handed them over, else from the snapshot's files.
    hm::ScopedStepTimer masks_timer("stitcher", "load-masks", artifacts->rendered ? "rendered images" : "");
    bool cross_checked = false;
    bool masks_loaded_again = false;
    const absl::Status masks_status = hm::stitching::LoadControlMasks(
        &*artifacts, config_file_, max_output_width_, &control_masks, &cross_checked, &masks_loaded_again);
    // The record says when the images were also held to a decode of the published files, and
    // when they could not fill the masks and the generation was loaded once more, from its
    // files: `artifacts` is then that load's, whose own records are printed inside this one.
    if (cross_checked)
      masks_timer.set_detail("rendered images and files");
    else if (masks_loaded_again)
      masks_timer.set_detail("files, after the rendered images could not fill the masks");
    masks_timer.Stop();
    // The cross-check of handed-over images against the published files fails these ways: the two
    // differ, or its switch has a value that is neither 0 nor 1. Any other status, the second
    // load's own among them where the images could not fill the masks, takes the path below,
    // which says that the masks could not be loaded and not why.
    if (absl::IsDataLoss(masks_status) || absl::IsInvalidArgument(masks_status))
      return masks_status;
    const bool loaded = masks_status.ok();
    if (loaded && artifacts->load_snapshot) {
      hm::ScopedStepTimer verify_timer("stitcher", "load-verify");
      // A load that was handed the images has read the published files once, here. When their
      // hash does not match, the generation is loaded once more, from the files, before anything
      // is concluded: `artifacts` and the masks are then that load's, whose own records are
      // printed inside this one.
      bool loaded_again = false;
      const absl::Status snapshot_status = hm::stitching::VerifyLoadedControlMasks(
          &*artifacts, config_file_, max_output_width_, &control_masks, &loaded_again);
      if (loaded_again)
        verify_timer.set_detail("loaded again from the files");
      if (!snapshot_status.ok())
        return snapshot_status;
    }
    if (!loaded) {
      std::string config_file_dir = config_file_;
      artifacts->artifact_lock.reset();
      if (one_pass_mode_) {
        const bool retry_failed = validated_artifact_load_failed_;
        validated_artifact_load_failed_ = true;
        if (!logged_missing_masks_) {
          g_print("hmstitcher: validated control masks could not be loaded from %s\n", config_file_dir.c_str());
          logged_missing_masks_ = true;
        }
        if (!calibration_run_generation_.empty() &&
            should_defer_validated_artifact_load_failure(one_pass_mode_, retry_failed))
          return absl::OkStatus();
        return absl::FailedPreconditionError(
            TO_STRING("Validated control masks could not be loaded after retry from " << config_file_dir));
      } else {
        // Don't try again unless one-pass mode wants to re-attempt after configure.
        config_file_.clear();
        return absl::NotFoundError(TO_STRING("Could not load control masks from " << config_file_dir));
      }
    }
    validated_artifact_load_failed_ = false;
    if (control_masks.canvas_width() != artifacts->canvas_size.width ||
        control_masks.canvas_height() != artifacts->canvas_size.height) {
      return absl::FailedPreconditionError("Control-mask loading changed the validated stitched canvas dimensions");
    }
    source_sizes_ = artifacts->source_sizes;
    hugin_generation_id_ = std::move(artifacts->generation_id);
    update_canvas_hints(control_masks.canvas_width(), control_masks.canvas_height());
    artifacts->artifact_lock.reset();
    build_stitcher(control_masks);
  }
  if (stitcher_fp16_ && !stitcher_fp16_->status().ok()) {
    return to_status(stitcher_fp16_->status());
  }
  if (stitcher_rgb10_fp16_ && !stitcher_rgb10_fp16_->status().ok()) {
    return to_status(stitcher_rgb10_fp16_->status());
  }
  if (stitcher_fp32_ && !stitcher_fp32_->status().ok()) {
    return to_status(stitcher_fp32_->status());
  }
  return absl::OkStatus();
}

absl::Status StitcherPriv::ensure_stitcher_with_artifact_lock() {
  std::lock_guard<std::mutex> artifact_lock(process_calibration_artifact_mu);
  return ensure_stitcher();
}

absl::Status StitcherPriv::reload_stitcher() {
  HM_RETURN_IF_ERROR(ensure_stitcher());
  absl::MutexLock lk(&stitcher_mu_);
  if (stitcher_rgb10_fp16_) {
    update_canvas_hints(stitcher_rgb10_fp16_->canvas_width(), stitcher_rgb10_fp16_->canvas_height());
    log_canvas_hint("hmstitcher", canvas_width_hint_, canvas_height_hint_);
  } else if (stitcher_fp16_) {
    update_canvas_hints(stitcher_fp16_->canvas_width(), stitcher_fp16_->canvas_height());
    log_canvas_hint("hmstitcher", canvas_width_hint_, canvas_height_hint_);
  } else if (stitcher_fp32_) {
    update_canvas_hints(stitcher_fp32_->canvas_width(), stitcher_fp32_->canvas_height());
    log_canvas_hint("hmstitcher", canvas_width_hint_, canvas_height_hint_);
  }
  return absl::OkStatus();
}

absl::Status StitcherPriv::reload_stitcher_with_artifact_lock() {
  // A validated-artifact retry can wait behind another context's calibration.
  // Hold this context's clock too, even when no outer configuration is active.
  CalibrationWatchdogSuspension watchdog_suspension(owner_element_);
  std::lock_guard<std::mutex> artifact_lock(process_calibration_artifact_mu);
  return reload_stitcher();
}

absl::Status StitcherPriv::PreCapsInit(DSCustom_CreateParams* params) {
  caps_initialized_ = true;
  owner_element_ = params && params->m_element ? GST_ELEMENT(params->m_element) : nullptr;
  layout_frame_ = scoreboard::PausedLayoutFrame::From(owner_element_);
  if (params->config_file) {
    config_file_ = params->config_file;
  }
  const char* calibration_invalidation_id = g_getenv("HSTREAM_CALIBRATION_INVALIDATION_ID");
  calibration_invalidation_id_ = calibration_invalidation_id ? calibration_invalidation_id : "";
  std::optional<YAML::Node> saved_config;
  if (!config_file_.empty())
    HM_ASSIGN_OR_RETURN(
        saved_config, stitching::load_game_config_file(hm::game_storage::StatePath(config_file_, "config.yaml")));
  reframe_pending_ = saved_config && stitching::HasStitchingReframeIntent(*saved_config);
  if (materialize_selected_frames_only_) {
    if (!one_pass_mode_ || configure_only_ || reframe_pending_ || !saved_config || calibration_invalidation_id_.empty())
      return absl::FailedPreconditionError("Selected-frame materialization requires a pending one-pass selection");
    HM_RETURN_IF_ERROR(stitching::validate_pending_stitching_invalidation(*saved_config, calibration_invalidation_id_));
    std::string fingerprint;
    HM_ASSIGN_OR_RETURN(fingerprint, stitching::player_frame_selection_fingerprint(*saved_config));
    if (fingerprint.empty())
      return absl::FailedPreconditionError("Selected-frame materialization requires a frozen frame plan");
  }
  if (reframe_pending_ && !one_pass_mode_ && !configure_only_)
    return absl::FailedPreconditionError("The saved view edit requires calibration before loading stitch maps");
  // The old generation remains published for rollback. Loading it under the
  // requested view could repair its seam or incorrectly skip the pending edit.
  absl::Status status =
      (reframe_pending_ || materialize_selected_frames_only_) ? absl::OkStatus() : ensure_stitcher_with_artifact_lock();
  if (!status.ok()) {
    if (one_pass_mode_ && !calibration_run_generation_.empty() && absl::IsNotFound(status)) {
      if (!logged_missing_masks_) {
        g_print(
            "hmstitcher: control masks not found in %s; enabling one-pass configure on first batch\n",
            config_file_.c_str());
        logged_missing_masks_ = true;
      }
    } else {
      std::cerr << status << std::endl;
      return status;
    }
  }

  bool needs_calibration_frames = configure_only_;
  {
    absl::MutexLock lk(&stitcher_mu_);
    needs_calibration_frames = needs_calibration_frames || (one_pass_mode_ && !has_stitcher());
    // Compare the maps actually loaded, including a fallback from renderer images to disk.
    // Once loaded, mask publication already rechecks this generation under the Hugin lock.
    if (!expected_hugin_generation_sha256_.empty()) {
      auto* digest =
          g_compute_checksum_for_string(G_CHECKSUM_SHA256, hugin_generation_id_.data(), hugin_generation_id_.size());
      const bool matches = has_stitcher() && !reframe_pending_ && !needs_calibration_frames &&
          !materialize_selected_frames_only_ && expected_hugin_generation_sha256_ == digest;
      g_free(digest);
      if (!matches)
        return absl::AbortedError("Stitching maps changed after the alignment was selected");
    }
  }
  // Both backends seek to the mask frame separately from the alignment
  // reference. If the maps disappeared or failed to load, solving or
  // reframing here would use a camera pair selected only for the mask.
  if (mask_preparation_ && mask_frame_.recording_time_ns &&
      (needs_calibration_frames || reframe_pending_ || materialize_selected_frames_only_))
    return absl::FailedPreconditionError("Timed rink mask preparation requires loaded calibrated stitching maps");
  if (needs_calibration_frames && !reframe_pending_)
    HM_RETURN_IF_ERROR(initialize_calibration_frame_selection());

  // Not an in-place transform
  m_transformMode = true;

  m_inVideoFmt = high_bit_depth_ ? GST_VIDEO_FORMAT_RGB10A2_LE : GST_VIDEO_FORMAT_RGBA;
  m_outVideoFmt = high_bit_depth_output_ ? GST_VIDEO_FORMAT_BGR10A2_LE : GST_VIDEO_FORMAT_RGBA;

  {
    absl::MutexLock lk(&stitcher_mu_);
    if (stitcher_rgb10_fp16_) {
      params->output_width_height[0] = stitcher_rgb10_fp16_->canvas_width();
      params->output_width_height[1] = stitcher_rgb10_fp16_->canvas_height();
      g_print(
          "Stitched canvas size: %d x %d\n",
          (int)stitcher_rgb10_fp16_->canvas_width(),
          (int)stitcher_rgb10_fp16_->canvas_height());
      update_canvas_hints(stitcher_rgb10_fp16_->canvas_width(), stitcher_rgb10_fp16_->canvas_height());
    } else if (stitcher_fp16_) {
      // TODO: handle this through caps
      params->output_width_height[0] = stitcher_fp16_->canvas_width();
      params->output_width_height[1] = stitcher_fp16_->canvas_height();
      g_print(
          "Stitched canvas size: %d x %d\n", (int)stitcher_fp16_->canvas_width(), (int)stitcher_fp16_->canvas_height());
      update_canvas_hints(stitcher_fp16_->canvas_width(), stitcher_fp16_->canvas_height());
    } else if (stitcher_fp32_) {
      // TODO: handle this through caps
      params->output_width_height[0] = stitcher_fp32_->canvas_width();
      params->output_width_height[1] = stitcher_fp32_->canvas_height();
      g_print(
          "Stitched canvas size: %d x %d\n", (int)stitcher_fp32_->canvas_width(), (int)stitcher_fp32_->canvas_height());
      update_canvas_hints(stitcher_fp32_->canvas_width(), stitcher_fp32_->canvas_height());
    } else if (one_pass_mode_) {
      g_print("hmstitcher: deferring stitched canvas sizing until the first input batch\n");
    }
  }
  return Super::PreCapsInit(params);
}

absl::Status StitcherPriv::PostCapsInit(DSCustom_CreateParams* params) {
  return Super::PostCapsInit(params);
}

bool StitcherPriv::UsesRuntimeOutputSize() const {
  return materialize_selected_frames_only_ || reframe_pending_ ||
      (one_pass_mode_ && (!canvas_width_hint_ || !canvas_height_hint_));
}

guint StitcherPriv::GetOutputBatchSize(guint input_batch_size, guint configured_batch_size) const {
  if (input_batch_size >= 2) {
    return std::max<guint>(1, input_batch_size / 2);
  }
  if (configured_batch_size >= 2) {
    return std::max<guint>(1, configured_batch_size / 2);
  }
  return 1;
}

absl::Status StitcherPriv::prepare_high_bit_inputs(
    hm::surface::Surface incoming_surface_left,
    hm::surface::Surface incoming_surface_right) {
  if (!high_bit_depth_) {
    return absl::FailedPreconditionError("RGB10 input preparation requires high-bit-depth mode");
  }
  if (!isRgb10A2ColorFormat(incoming_surface_left->colorFormat) ||
      !isRgb10A2ColorFormat(incoming_surface_right->colorFormat)) {
    return absl::FailedPreconditionError(
        absl::StrFormat(
            "High-bit-depth stitching requires RGB10A2 surfaces (received color formats %d and %d)",
            static_cast<int>(incoming_surface_left->colorFormat),
            static_cast<int>(incoming_surface_right->colorFormat)));
  }
  auto ensure_input = [](std::unique_ptr<hm::CudaMat<half4>>& input, hm::surface::Surface surface) {
    const int width = static_cast<int>(surface.width());
    const int height = static_cast<int>(surface.height());
    if (!input || input->width() != width || input->height() != height) {
      input = std::make_unique<hm::CudaMat<half4>>(/*batch_size=*/1, width, height, /*pixel_channels=*/1);
    }
    return input && input->is_valid();
  };
  if (!ensure_input(high_bit_left_, incoming_surface_left) || !ensure_input(high_bit_right_, incoming_surface_right)) {
    return absl::ResourceExhaustedError("Could not allocate FP16 RGB stitch inputs");
  }

  HM_RETURN_IF_ERROR(to_status(unpackRgb10A2ToHalf4(
      incoming_surface_left.get(), high_bit_left_->data(), high_bit_left_->pitch(), cuda_stream_)));
  HM_RETURN_IF_ERROR(to_status(unpackRgb10A2ToHalf4(
      incoming_surface_right.get(), high_bit_right_->data(), high_bit_right_->pitch(), cuda_stream_)));
  return absl::OkStatus();
}

absl::StatusOr<StitcherPriv::CalibrationSurfaceSnapshot> StitcherPriv::capture_calibration_surface(
    hm::surface::Surface surface) {
  if (surface.width() == 0 || surface.height() == 0 || surface.pitch() == 0 || !surface.dataptr()) {
    return absl::FailedPreconditionError("Cannot capture an empty stitching calibration surface");
  }
  auto storage = std::make_unique<hm::CudaMat<uchar4>>(
      /*batch_size=*/1,
      static_cast<int>(surface.width()),
      static_cast<int>(surface.height()),
      /*pixel_channels=*/1);
  if (!storage || !storage->is_valid()) {
    return absl::ResourceExhaustedError("Could not allocate stitching calibration frame snapshot");
  }
  HM_RETURN_IF_ERROR(to_status(cudaMemcpy2DAsync(
      storage->data_raw(),
      storage->pitch(),
      surface.dataptr(),
      surface.pitch(),
      static_cast<size_t>(surface.width()) * surface.bytes_per_pixel(),
      surface.height(),
      cudaMemcpyDeviceToDevice,
      cuda_stream_)));

  CalibrationSurfaceSnapshot snapshot;
  snapshot.storage = std::move(storage);
  snapshot.params = cuda_mat_surface_params(*snapshot.storage, surface->colorFormat);
  HM_RETURN_IF_ERROR(to_status(cudaStreamSynchronize(cuda_stream_)));
  return snapshot;
}

namespace {
hm::stitching::CalibrationFrameSource calibration_frame_source(const NvDsFrameMeta* meta) {
  const auto sequence = hm::decoded_frame_sequence(meta);
  if (!sequence || !sequence->source_uri || !GST_CLOCK_TIME_IS_VALID(sequence->source_pts))
    return {};
  // Restrict source-file metadata reads to local recordings. g_filename_from_uri
  // also decodes escaped spaces and non-ASCII pathnames.
  gchar* host = nullptr;
  gchar* path = g_filename_from_uri(g_quark_to_string(sequence->source_uri), &host, nullptr);
  hm::stitching::CalibrationFrameSource source;
  if (path && (!host || !*host || g_strcmp0(host, "localhost") == 0))
    source = {path, static_cast<double>(sequence->source_pts) / GST_SECOND};
  g_free(host);
  g_free(path);
  return source;
}
} // namespace

absl::Status StitcherPriv::capture_calibration_pair(
    hm::surface::Surface left,
    hm::surface::Surface right,
    const NvDsFrameMeta* left_meta,
    const NvDsFrameMeta* right_meta,
    uint64_t pair_pts_ns) {
  const size_t required_frame_count = end_relative_calibration_ ? 1 : calibration_frame_count_;
  if (captured_calibration_frame_pairs_.size() >= required_frame_count) {
    return absl::OkStatus();
  }
  CalibrationFramePairSnapshot snapshot;
  snapshot.left_source = calibration_frame_source(left_meta);
  snapshot.right_source = calibration_frame_source(right_meta);
  HM_ASSIGN_OR_RETURN(snapshot.left, capture_calibration_surface(left));
  HM_ASSIGN_OR_RETURN(snapshot.right, capture_calibration_surface(right));
  captured_calibration_frame_pairs_.push_back(std::move(snapshot));
  if (captured_calibration_frame_pairs_.size() == 1 && pair_pts_ns != GST_CLOCK_TIME_NONE) {
    first_calibration_pair_pts_ns_ = pair_pts_ns;
  }
  g_print(
      "hmstitcher: captured stitching calibration frame pair %zu/%zu\n",
      captured_calibration_frame_pairs_.size(),
      required_frame_count);
  return absl::OkStatus();
}

std::vector<hm::stitching::StitchingCalibrationFramePair> StitcherPriv::captured_calibration_frame_pairs() {
  std::vector<hm::stitching::StitchingCalibrationFramePair> frame_pairs;
  frame_pairs.reserve(captured_calibration_frame_pairs_.size());
  for (CalibrationFramePairSnapshot& snapshot : captured_calibration_frame_pairs_) {
    frame_pairs.push_back(
        {hm::surface::Surface(&snapshot.left.params),
         hm::surface::Surface(&snapshot.right.params),
         snapshot.left_source,
         snapshot.right_source});
  }
  return frame_pairs;
}

absl::Status StitcherPriv::initialize_calibration_frame_selection() {
  end_relative_calibration_ = false;
  calibration_frame_selector_.reset();
  cached_calibration_frame_pairs_.clear();
  captured_frame_selection_fingerprint_.clear();
  if (config_file_.empty())
    return absl::OkStatus();
  std::optional<YAML::Node> config;
  HM_ASSIGN_OR_RETURN(
      config, stitching::load_game_config_file(hm::game_storage::StatePath(config_file_, "config.yaml")));
  if (!config)
    return absl::OkStatus();
  const YAML::Node stitching_config = (*config)["stitching"];
  if (!stitching_config || !stitching_config.IsMap())
    return absl::OkStatus();
  std::string manual_fingerprint;
  HM_ASSIGN_OR_RETURN(manual_fingerprint, stitching::manual_control_point_fingerprint(*config));
  if (!manual_fingerprint.empty()) {
    stitching::CalibrationMatchSet saved;
    HM_ASSIGN_OR_RETURN(saved, stitching::LoadCalibrationMatches(config_file_, manual_fingerprint));
    if (!saved.manual)
      return absl::FailedPreconditionError("Manual match reference identifies an automatic snapshot");
    HM_RETURN_IF_ERROR(
        stitching::ValidateCalibrationMatchInputs(saved, *config, config_file_, calibration_frame_count_));
    HM_ASSIGN_OR_RETURN(captured_frame_selection_fingerprint_, stitching::player_frame_selection_fingerprint(*config));
    if (saved.selection_fingerprint != captured_frame_selection_fingerprint_)
      return absl::FailedPreconditionError("Edited matches belong to a different selected frame plan");
    for (const auto& frame : saved.frames) {
      cached_calibration_frame_pairs_.push_back({
          .left = surface::Surface(&cached_calibration_surface_placeholder_),
          .right = surface::Surface(&cached_calibration_surface_placeholder_),
          .left_source = {frame.source_paths[0], frame.source_seconds[0]},
          .right_source = {frame.source_paths[1], frame.source_seconds[1]},
          .left_image = frame.images[0],
          .right_image = frame.images[1],
      });
    }
    g_print(
        "hmstitcher: reusing %zu retained frame pairs with manual matches; automatic matching is bypassed\n",
        saved.frames.size());
    return absl::OkStatus();
  }
  const YAML::Node cached_marker = stitching_config["calibration_frame_inputs_fingerprint"];
  if (cached_marker && !cached_marker.IsNull() && !cached_marker.IsScalar())
    return absl::InvalidArgumentError("Selected-frame input cache reference must be a fingerprint");
  const std::string required_cache = cached_marker && !cached_marker.IsNull() ? cached_marker.as<std::string>() : "";
  const YAML::Node selection = stitching_config["calibration_frame_selection"];
  try {
    const auto anchor = stitching_config["stitch_frame_time"];
    const auto reference =
        anchor ? std::make_optional(anchor.as<std::string>()) : stitching::bound_stitch_frame_time(*config);
    if (reference && hm::stitch_frame_time_to_nanoseconds(*reference) < 0 && (!selection || selection.IsNull()))
      end_relative_calibration_ = true;
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError("Invalid first calibration frame: " + std::string(error.what()));
  }

  if (!selection || selection.IsNull()) {
    if (!required_cache.empty())
      return absl::FailedPreconditionError("Selected-frame input cache reference has no matching frame plan");
    return absl::OkStatus();
  }
  stitching::PlayerFrameSelectionPlan plan;
  HM_ASSIGN_OR_RETURN(plan, stitching::ParsePlayerFrameSelectionPlan(selection));
  HM_RETURN_IF_ERROR(stitching::validate_player_frame_selection_sources(*config));
  if (plan.selected.size() != calibration_frame_count_)
    return absl::FailedPreconditionError("Selected-frame plan count differs from requested calibration-frame-count");
  if (!required_cache.empty() && required_cache != plan.fingerprint)
    return absl::FailedPreconditionError("Selected-frame input cache reference differs from the frame plan");
  std::optional<stitching::PlayerFrameInputSet> cached;
  hm::ScopedStepTimer retained_timer("calibration", "retained-frames");
  HM_ASSIGN_OR_RETURN(cached, stitching::LoadPlayerFrameInputs(config_file_, plan));
  retained_timer.Stop();
  if (!cached && !required_cache.empty())
    return absl::FailedPreconditionError("The selected frame inputs were previously retained but are now missing");
  captured_frame_selection_fingerprint_ = plan.fingerprint;
  if (cached) {
    if (cached->images.size() != plan.selected.size())
      return absl::FailedPreconditionError("Selected-frame input cache has an incomplete pair set");
    for (size_t index = 0; index < plan.selected.size(); ++index) {
      const auto& cameras = plan.selected[index].pair.cameras;
      cached_calibration_frame_pairs_.push_back({
          .left = surface::Surface(&cached_calibration_surface_placeholder_),
          .right = surface::Surface(&cached_calibration_surface_placeholder_),
          .left_source = {cameras[0].path, static_cast<double>(cameras[0].source_pts_ns) / GST_SECOND},
          .right_source = {cameras[1].path, static_cast<double>(cameras[1].source_pts_ns) / GST_SECOND},
          .left_image = cached->images[index][0],
          .right_image = cached->images[index][1],
      });
    }
    // Full cached inputs satisfy capture before the first ordinary input batch.
    // In particular, EOS must not finalize an unused exact-replay selector.
    g_print(
        "hmstitcher: reusing %zu retained calibration frame pairs (selection %s) without recapture\n",
        cached_calibration_frame_pairs_.size(),
        captured_frame_selection_fingerprint_.c_str());
    return absl::OkStatus();
  }
  if (const auto clock = plan.context.find("scan_clock"); clock != plan.context.end()) {
    if (clock->second != "wrapped-elapsed-v1")
      return absl::FailedPreconditionError("Unsupported selected-frame scan clock");
    end_relative_calibration_ = true; // Lazy exact-source extraction, including the wrap.
    return absl::OkStatus();
  }
  HM_ASSIGN_OR_RETURN(calibration_frame_selector_, stitching::PlayerFrameReplaySelector::Create(plan));
  return absl::OkStatus();
}

absl::StatusOr<bool> StitcherPriv::should_capture_calibration_pair(
    uint64_t pair_pts_ns,
    const NvDsFrameMeta* left_meta,
    const NvDsFrameMeta* right_meta) {
  if (!cached_calibration_frame_pairs_.empty())
    return false;
  if (calibration_frame_selector_) {
    if (calibration_frame_selector_->complete())
      return false;
    const std::array<std::optional<DecodedFrameSequence>, 2> inputs{
        decoded_frame_sequence(left_meta), decoded_frame_sequence(right_meta)};
    stitching::PlayerFramePairIdentity actual;
    actual.timeline_pts_ns = pair_pts_ns;
    for (size_t index = 0; index < inputs.size(); ++index) {
      const auto& input = inputs[index];
      if (!input || !input->source_uri || !GST_CLOCK_TIME_IS_VALID(input->source_pts))
        return absl::FailedPreconditionError("Selected-frame replay requires both physical decoded source identities");
      gchar* hostname = nullptr;
      gchar* filename = g_filename_from_uri(g_quark_to_string(input->source_uri), &hostname, nullptr);
      const bool local = filename && (!hostname || !*hostname || g_strcmp0(hostname, "localhost") == 0);
      if (local)
        actual.cameras[index] = {filename, input->source_pts, input->source_id, input->sequence};
      g_free(filename);
      g_free(hostname);
      if (!local)
        return absl::InvalidArgumentError("Selected-frame replay requires local physical camera recordings");
    }
    HM_RETURN_IF_ERROR(stitching::CanonicalizePlayerFramePair(&actual));
    return calibration_frame_selector_->Observe(actual);
  }
  return should_select_calibration_pair(
      pair_pts_ns,
      captured_calibration_frame_pairs_.size(),
      calibration_frame_count_,
      calibration_sample_span_ns_,
      first_calibration_pair_pts_ns_);
}

bool StitcherPriv::calibration_input_exhausted(const EosSnapshot& eos_snapshot) {
  // Exact replay is finalized after EOS drains the queue in HandleEvent().
  if (calibration_frame_selector_)
    return false;
  if (eos_snapshot.pipeline_eos_seen || !eos_snapshot.source_ids.empty()) {
    return true;
  }
  std::lock_guard<std::mutex> lock(eos_mu_);
  return pipeline_eos_seen_ || !eos_source_ids_.empty();
}

namespace {
// The barrier lives in apps-common, linked into the application; this plugin is
// dlopened separately, so the two cannot share a symbol. Element messages are
// the established channel between them, as with the calibration-complete
// message below.
void post_calibration_phase(GstElement* owner, gboolean active) {
  if (!owner) {
    return;
  }
  gst_element_post_message(
      owner,
      gst_message_new_element(
          GST_OBJECT(owner),
          gst_structure_new("hstream-stitching-calibration-phase", "active", G_TYPE_BOOLEAN, active, nullptr)));
}
} // namespace

StitcherPriv::CalibrationWatchdogSuspension::CalibrationWatchdogSuspension(GstElement* owner) : owner_(owner) {
  post_calibration_phase(owner_, TRUE);
}

StitcherPriv::CalibrationWatchdogSuspension::~CalibrationWatchdogSuspension() {
  post_calibration_phase(owner_, FALSE);
}

absl::Status StitcherPriv::report_fatal_calibration_failure(const absl::Status& status) {
  (void)report_calibration_failure(status);
  if (owner_element_) {
    GError* error = g_error_new_literal(GST_CORE_ERROR, GST_CORE_ERROR_FAILED, status.ToString().c_str());
    gst_element_post_message(owner_element_, gst_message_new_error(GST_OBJECT(owner_element_), error, nullptr));
  }
  return status;
}

void StitcherPriv::release_captured_calibration_surfaces() {
  captured_calibration_frame_pairs_.clear();
  cached_calibration_frame_pairs_.clear();
  first_calibration_pair_pts_ns_.reset();
}

void StitcherPriv::release_high_bit_field_mask_canvas() {
  high_bit_field_mask_canvas_.reset();
  std::memset(&high_bit_field_mask_canvas_params_, 0, sizeof(high_bit_field_mask_canvas_params_));
}

absl::Status StitcherPriv::configure_one_pass_from_surfaces(
    hm::surface::Surface incoming_surface_left,
    hm::surface::Surface incoming_surface_right) {
  return configure_one_pass_from_frame_pairs({hm::stitching::StitchingCalibrationFramePair{
      .left = incoming_surface_left,
      .right = incoming_surface_right,
  }});
}

absl::Status StitcherPriv::solve_calibration(
    const std::vector<hm::stitching::StitchingCalibrationFramePair>& frame_pairs) {
  // The next load in this process can adopt images rendered by this solve.
  const stitching::HuginProject::RenderedImagesRequest rendered_images;
  const auto cancelled = [this] { return calibration_cancelled_.load(std::memory_order_acquire); };
  if (end_relative_calibration_) {
    std::optional<YAML::Node> config;
    HM_ASSIGN_OR_RETURN(
        config, stitching::load_game_config_file(hm::game_storage::StatePath(config_file_, "config.yaml")));
    if (!config)
      return absl::NotFoundError("Calibration config disappeared");
    std::vector<stitching::CalibrationFrameInput> inputs;
    HM_ASSIGN_OR_RETURN(
        inputs,
        stitching::EndRelativeCalibrationInputs(
            config_file_, *config, calibration_frame_count_, cancelled, calibration_playback_start_ns_));
    return stitching::configure_stitching(
        config_file_,
        inputs,
        calibration_invalidation_id_,
        cancelled,
        max_output_width_,
        captured_frame_selection_fingerprint_,
        materialize_selected_frames_only_,
        canvas_renderer_,
        mask_frame_.expected_camera_fingerprint);
  }
  return stitching::configure_stitching(
      config_file_,
      frame_pairs,
      calibration_invalidation_id_,
      cancelled,
      max_output_width_,
      captured_frame_selection_fingerprint_,
      materialize_selected_frames_only_,
      canvas_renderer_,
      mask_frame_.expected_camera_fingerprint);
}

absl::Status StitcherPriv::configure_one_pass_from_frame_pairs(
    const std::vector<hm::stitching::StitchingCalibrationFramePair>& frame_pairs) {
  if (frame_pairs.empty()) {
    return absl::InvalidArgumentError("Stitching calibration requires at least one synchronized frame pair");
  }
  // Covers the whole configuration attempt, not just the solve: waiting on the
  // artifact lock, the interactive reviews inside configure_stitching, and the
  // control-mask reload afterwards all run with the decoders parked.
  CalibrationWatchdogSuspension watchdog_suspension(owner_element_);
  {
    std::lock_guard<std::mutex> artifact_lock(process_calibration_artifact_mu);
    bool is_configured;
    HM_ASSIGN_OR_RETURN(is_configured, stitching::is_stitching_configured(config_file_, max_output_width_));
    if (!is_configured || materialize_selected_frames_only_) {
      if (!one_pass_mode_) {
        return absl::FailedPreconditionError("Stitching is not configured");
      }
      g_print("hmstitcher: configuring stitching in one-pass mode\n");
      if (!calibration_starts_from_control_points()) {
        const bool retained_inputs = !cached_calibration_frame_pairs_.empty();
        report_calibration_progress(
            "input",
            "started",
            retained_inputs ? "Loading retained calibration frames"
                            : "Waiting for synchronized frames from both cameras");
        report_calibration_progress(
            "input",
            "complete",
            retained_inputs ? "Retained calibration frames are ready"
                            : "Captured synchronized frames from both cameras");
      }
      if (!orientation_ran_) {
        // Configurator resolves auto camera orientation and synchronization before
        // constructing this pipeline. Explicit UI Left/Right roles are authoritative
        // inputs, so rerunning discovery here could overwrite them after the source
        // pads have already been assigned.
        if (!calibration_starts_from_control_points()) {
          report_calibration_progress("orientation", "started", "Loading the configured camera orientation");
          report_calibration_progress("orientation", "complete", "Camera orientation is configured");
        }
        orientation_ran_ = true;
      }
      const auto configure_status = solve_calibration(frame_pairs);
      if (!configure_status.ok()) {
        std::cerr << configure_status << "\n" << std::flush;
        if (absl::IsCancelled(configure_status)) {
          // cancel-pending-work also requests base-class shutdown, so Cancelled
          // terminates the worker without pushing a second EOS or posting an
          // error on the pipeline bus.
          return configure_status;
        }
        return report_calibration_failure(configure_status);
      }
      if (materialize_selected_frames_only_) {
        release_captured_calibration_surfaces();
        if (!owner_element_ ||
            !gst_element_post_message(
                owner_element_,
                gst_message_new_element(
                    GST_OBJECT(owner_element_),
                    gst_structure_new(
                        "hstream-stitching-frames-materialized",
                        "selection-fingerprint",
                        G_TYPE_STRING,
                        captured_frame_selection_fingerprint_.c_str(),
                        "invalidation-id",
                        G_TYPE_STRING,
                        calibration_invalidation_id_.c_str(),
                        nullptr))))
          return absl::InternalError("Cannot report selected-frame materialization");
        if (!post_force_pipeline_eos(GST_ELEMENT(m_element)))
          return absl::InternalError("Cannot stop selected-frame materialization");
        return absl::CancelledError("Selected frames were materialized; output allocation is unnecessary");
      }
      {
        absl::MutexLock lk(&stitcher_mu_);
        stitcher_fp32_.reset();
        stitcher_fp16_.reset();
        stitcher_rgb10_fp16_.reset();
        hugin_generation_id_.clear();
        update_canvas_hints(0, 0);
      }
      configured_during_run_ = true;
    }
  }
  release_captured_calibration_surfaces();

  bool stitcher_ready = false;
  {
    absl::MutexLock lk(&stitcher_mu_);
    stitcher_ready = has_stitcher();
  }
  if (!stitcher_ready) {
    absl::Status reload_status = reload_stitcher_with_artifact_lock();
    if (!reload_status.ok()) {
      return configured_during_run_ ? report_calibration_failure(reload_status) : reload_status;
    }
  }
  {
    absl::MutexLock lk(&stitcher_mu_);
    stitcher_ready = has_stitcher();
  }
  if (!stitcher_ready) {
    const absl::Status status =
        absl::FailedPreconditionError("One-pass stitching configured but control masks could not be loaded");
    return configured_during_run_ ? report_calibration_failure(status) : status;
  }
  if (!canvas_width_hint_ || !canvas_height_hint_) {
    const absl::Status status = absl::FailedPreconditionError("One-pass stitching did not produce a canvas size");
    return configured_during_run_ ? report_calibration_failure(status) : status;
  }
  return absl::OkStatus();
}

absl::StatusOr<videoprep::RuntimeOutputSize> StitcherPriv::PrepareRuntimeOutputSize(
    NvDsBatchMeta* batch_meta,
    NvBufSurface* in_surface) {
  if (!UsesRuntimeOutputSize()) {
    return videoprep::RuntimeOutputSize{canvas_width_hint_, canvas_height_hint_, 0};
  }
  if (!batch_meta || !in_surface) {
    return absl::InvalidArgumentError("Cannot determine stitched canvas size without batch metadata and input surface");
  }
  if (reframe_pending_) {
    // Runs on the existing cancellable output worker, before inspecting or
    // capturing camera surfaces. A failed explicit request cannot fall through
    // to ordinary calibration or substitute different frames.
    CalibrationWatchdogSuspension watchdog_suspension(owner_element_);
    {
      std::lock_guard<std::mutex> artifact_lock(process_calibration_artifact_mu);
      // As for a solve: the load that follows takes the edited view's rendered images.
      const stitching::HuginProject::RenderedImagesRequest rendered_images;
      const auto status = stitching::reframe_stitching(
          config_file_,
          calibration_invalidation_id_,
          [this] { return calibration_cancelled_.load(std::memory_order_acquire); },
          max_output_width_,
          canvas_renderer_,
          mask_frame_.expected_camera_fingerprint);
      if (!status.ok())
        return absl::IsCancelled(status) ? status : report_fatal_calibration_failure(status);
    }
    reframe_pending_ = false;
    configured_during_run_ = true;
    if (configure_only_) {
      if (!post_force_pipeline_eos(GST_ELEMENT(m_element)))
        return absl::InternalError("Could not finish the edited-view calibration");
      return absl::CancelledError("Stitching view has been configured from the saved alignment");
    }
    HM_RETURN_IF_ERROR(reload_stitcher_with_artifact_lock());
    if (!canvas_width_hint_ || !canvas_height_hint_)
      return report_fatal_calibration_failure(absl::FailedPreconditionError("Edited view has no usable stitch canvas"));
    return videoprep::RuntimeOutputSize{
        canvas_width_hint_, canvas_height_hint_, GetOutputBatchSize(in_surface->batchSize, 0)};
  }
  bool retry_validated_artifacts = false;
  {
    absl::MutexLock lk(&stitcher_mu_);
    retry_validated_artifacts = validated_artifact_load_failed_;
  }
  if (retry_validated_artifacts) {
    HM_RETURN_IF_ERROR(reload_stitcher_with_artifact_lock());
    absl::MutexLock lk(&stitcher_mu_);
    if (!has_stitcher() || !canvas_width_hint_ || !canvas_height_hint_) {
      return absl::FailedPreconditionError("Validated control masks did not produce a usable stitcher after retry");
    }
    return videoprep::RuntimeOutputSize{
        canvas_width_hint_, canvas_height_hint_, GetOutputBatchSize(in_surface->batchSize, 0)};
  }
  if (in_surface->batchSize == 0 || in_surface->batchSize % 2 != 0 || in_surface->numFilled > in_surface->batchSize) {
    return absl::FailedPreconditionError(
        "Runtime stitching requires a positive even batch size and numFilled no greater than batchSize");
  }

  struct RuntimeFrameInfo {
    NvBufSurfaceParams* surface_params;
    size_t incoming_surface_index;
    uint64_t buf_pts{GST_CLOCK_TIME_NONE};
    NvDsFrameMeta* frame_meta;
  };
  std::vector<RuntimeFrameInfo> runtime_frames;
  std::vector<RuntimeFrameKey> runtime_frame_keys;
  std::vector<bool> used_slots(in_surface->numFilled);
  size_t frame_meta_count = 0;
  size_t decoded_sequence_meta_count = 0;
  for (NvDsFrameMetaList* frame_meta_list = batch_meta->frame_meta_list; frame_meta_list != nullptr;
       frame_meta_list = frame_meta_list->next) {
    ++frame_meta_count;
    NvDsFrameMeta* frame_meta = (NvDsFrameMeta*)frame_meta_list->data;
    if (!frame_meta || frame_meta->num_surfaces_per_frame != 1) {
      return absl::FailedPreconditionError("Invalid frame metadata while determining stitched canvas size");
    }
    bool decoded_sequence_present = false;
    HM_RETURN_IF_ERROR(validate_decoder_mux_sequence(frame_meta, &decoded_sequence_present));
    decoded_sequence_meta_count += decoded_sequence_present ? 1 : 0;
    const auto surface_index = frame_meta->batch_id;
    if (surface_index >= used_slots.size() || used_slots[surface_index])
      return absl::FailedPreconditionError("Invalid or repeated stitch input batch slot");
    used_slots[surface_index] = true;
    auto* surface_params = &in_surface->surfaceList[surface_index];
    runtime_frames.push_back(
        RuntimeFrameInfo{
            .surface_params = surface_params,
            .incoming_surface_index = surface_index,
            .buf_pts = static_cast<uint64_t>(frame_meta->buf_pts),
            .frame_meta = frame_meta,
        });
    runtime_frame_keys.push_back(RuntimeFrameKey{frame_meta->frame_num, frame_meta->source_id});
  }

  if (frame_meta_count != in_surface->numFilled) {
    return absl::FailedPreconditionError("Input surface and frame metadata counts differ during runtime sizing");
  }
  if (decoded_sequence_meta_count != 0 && decoded_sequence_meta_count != frame_meta_count) {
    return absl::FailedPreconditionError(
        "Lossless stitching decode/mux invariant failed: decoded-frame sequence metadata is missing from part of the "
        "runtime-sizing batch");
  }
  if (require_decoded_frame_sequence_meta_ && decoded_sequence_meta_count != frame_meta_count) {
    return absl::FailedPreconditionError(
        "Lossless stitching decode/mux invariant failed: decoded-frame sequence metadata is required on every "
        "runtime-sizing frame");
  }
  const EosSnapshot eos_snapshot = snapshot_eos_for_surface(in_surface);
  absl::StatusOr<std::pair<size_t, size_t>> selected_pair = select_runtime_stitch_pair(
      runtime_frame_keys,
      eos_snapshot.source_ids,
      eos_snapshot.pipeline_eos_seen,
      /*require_initial_continuity=*/false);
  if (!selected_pair.ok()) {
    if (calibration_frame_selector_ && absl::IsCancelled(selected_pair.status()) &&
        !calibration_frame_selector_->complete())
      return report_fatal_calibration_failure(calibration_frame_selector_->Finish());
    return selected_pair.status();
  }
  if (!cached_calibration_frame_pairs_.empty()) {
    // Preserve validation of the incoming synchronized batch, but solve from
    // already extracted CPU images without mapping or capturing these surfaces.
    const auto cached_frame_pairs = cached_calibration_frame_pairs_;
    HM_RETURN_IF_ERROR(configure_one_pass_from_frame_pairs(cached_frame_pairs));
    return videoprep::RuntimeOutputSize{
        canvas_width_hint_, canvas_height_hint_, GetOutputBatchSize(in_surface->batchSize, 0)};
  }
  std::map<gint, std::map<guint, size_t>> frame_indices;
  for (size_t index = 0; index < runtime_frame_keys.size(); ++index) {
    frame_indices[runtime_frame_keys[index].frame_num].emplace(runtime_frame_keys[index].source_id, index);
  }
  const size_t required_frame_count = end_relative_calibration_ ? 1 : calibration_frame_count_;
  std::vector<std::pair<size_t, size_t>> selected_pairs;
  selected_pairs.reserve(std::min(required_frame_count, frame_indices.size()));
  for (const auto& [frame_num, by_source] : frame_indices) {
    (void)frame_num;
    if (by_source.size() != 2) {
      continue;
    }
    selected_pairs.emplace_back(by_source.begin()->second, by_source.rbegin()->second);
    if (!calibration_frame_selector_ && selected_pairs.size() == required_frame_count) {
      break;
    }
  }
  if (selected_pairs.empty()) {
    selected_pairs.push_back(*selected_pair);
  }
  for (const auto& [left_index, right_index] : selected_pairs) {
    const RuntimeFrameInfo& selected_left = runtime_frames[left_index];
    const RuntimeFrameInfo& selected_right = runtime_frames[right_index];
    const uint64_t pair_pts_ns =
        GST_CLOCK_TIME_IS_VALID(selected_left.buf_pts) && GST_CLOCK_TIME_IS_VALID(selected_right.buf_pts)
        ? std::min<uint64_t>(selected_left.buf_pts, selected_right.buf_pts)
        : GST_CLOCK_TIME_NONE;

    bool capture_pair = false;
    HM_ASSIGN_OR_RETURN(
        capture_pair,
        should_capture_calibration_pair(pair_pts_ns, selected_left.frame_meta, selected_right.frame_meta));
    if (!capture_pair) {
      continue;
    }
#if defined(__aarch64__) && !defined(HSTREAM_USE_HIP)
    auto incoming_left_egl_surface_mapper = std::make_unique<hm::surface::EglSurfaceMapper>(
        in_surface, selected_left.incoming_surface_index, /*read_only=*/true);
    HM_RETURN_IF_ERROR(to_status(incoming_left_egl_surface_mapper->status()));
    hm::surface::Surface incoming_surface_left = incoming_left_egl_surface_mapper->get_surface();
    auto incoming_right_egl_surface_mapper = std::make_unique<hm::surface::EglSurfaceMapper>(
        in_surface, selected_right.incoming_surface_index, /*read_only=*/true);
    HM_RETURN_IF_ERROR(to_status(incoming_right_egl_surface_mapper->status()));
    hm::surface::Surface incoming_surface_right = incoming_right_egl_surface_mapper->get_surface();
    HM_RETURN_IF_ERROR(capture_calibration_pair(
        incoming_surface_left,
        incoming_surface_right,
        selected_left.frame_meta,
        selected_right.frame_meta,
        pair_pts_ns));
#else
    HM_RETURN_IF_ERROR(capture_calibration_pair(
        hm::surface::Surface(selected_left.surface_params),
        hm::surface::Surface(selected_right.surface_params),
        selected_left.frame_meta,
        selected_right.frame_meta,
        pair_pts_ns));
#endif
    if (captured_calibration_frame_pairs_.size() >= required_frame_count) {
      break;
    }
  }
  if (captured_calibration_frame_pairs_.empty()) {
    if (calibration_input_exhausted(eos_snapshot)) {
      return report_fatal_calibration_failure(
          absl::FailedPreconditionError("Stitching calibration reached EOS before capturing synchronized frame pairs"));
    }
    dropped_runtime_calibration_batches_before_output_ = true;
    return videoprep::runtime_output_pool_deferred_status("Waiting for at least one stitching calibration frame pair");
  }
  if (captured_calibration_frame_pairs_.size() < required_frame_count) {
    if (calibration_input_exhausted(eos_snapshot)) {
      return report_fatal_calibration_failure(
          absl::FailedPreconditionError(
              absl::StrFormat(
                  "Stitching calibration reached EOS after capturing %zu/%zu synchronized frame pairs",
                  captured_calibration_frame_pairs_.size(),
                  required_frame_count)));
    }
    dropped_runtime_calibration_batches_before_output_ = true;
    return videoprep::runtime_output_pool_deferred_status(
        absl::StrFormat(
            "Waiting for stitching calibration frame pairs %zu/%zu",
            captured_calibration_frame_pairs_.size(),
            required_frame_count));
  }
  std::vector<hm::stitching::StitchingCalibrationFramePair> captured_frame_pairs = captured_calibration_frame_pairs();
#if defined(__aarch64__) && !defined(HSTREAM_USE_HIP)
  std::vector<std::unique_ptr<hm::surface::EglSurfaceMapper>> egl_surface_mappers;
  (void)egl_surface_mappers;
#endif

  HM_RETURN_IF_ERROR(configure_one_pass_from_frame_pairs(captured_frame_pairs));
  return videoprep::RuntimeOutputSize{
      canvas_width_hint_, canvas_height_hint_, GetOutputBatchSize(in_surface->batchSize, 0)};
}

bool StitcherPriv::SetProperty(const Property& prop) {
  if (prop.key == "emit-frame-pair-meta") {
    if (caps_initialized_ || !parse_strict_bool(prop.value, emit_frame_pair_meta_))
      return false;
  } else if (prop.key == "emit-calibration-mask-fingerprint") {
    if (caps_initialized_ || !parse_strict_bool(prop.value, emit_calibration_mask_fingerprint_))
      return false;
  } else if (prop.key == "expected-hugin-generation-sha256") {
    if (caps_initialized_ || prop.value.size() != 64 ||
        prop.value.find_first_not_of("0123456789abcdef") != std::string::npos)
      return false;
    expected_hugin_generation_sha256_ = prop.value;
  } else if (prop.key == "expected-artifact-revision") {
    if (caps_initialized_)
      return false;
    expected_artifact_revision_ = prop.value;
  } else if (prop.key == "left-frame-offset-ns") {
    left_frame_offset_ns_ = std::atol(prop.value.c_str());
  } else if (prop.key == "right-frame-offset-ns") {
    right_frame_offset_ns_ = std::atol(prop.value.c_str());
  } else if (prop.key == "configure-only") {
    configure_only_ = !!std::atol(prop.value.c_str());
  } else if (prop.key == "materialize-selected-frames-only") {
    if (caps_initialized_ || !parse_strict_bool(prop.value, materialize_selected_frames_only_))
      return false;
  } else if (prop.key == "one-pass-mode") {
    one_pass_mode_ = !!std::atol(prop.value.c_str());
  } else if (prop.key == "calibrate-field-mask" || prop.key == "calibrate_field_mask") {
    calibrate_field_mask_ = !!std::atol(prop.value.c_str());
  } else if (prop.key == "force-scoreboard-config" || prop.key == "force_scoreboard_config") {
    force_scoreboard_config_ = !!std::atol(prop.value.c_str());
  } else if (prop.key == "show") {
    const bool requested = !!std::atol(prop.value.c_str());
    if (requested && high_bit_depth_) {
      std::cerr << "Cannot enable stitcher debug rendering with high-bit-depth input" << std::endl;
      return false;
    }
    show_ = requested;
  } else if (
      prop.key == "stitch-auto-adjust-exposure" || prop.key == "stitch_auto_adjust_exposure" ||
      prop.key == "match-exposure" || prop.key == "match_exposure") {
    match_exposure_ = !!std::atol(prop.value.c_str());
  } else if (prop.key == "fused-rgb10-remap" || prop.key == "fused_rgb10_remap") {
    if (caps_initialized_ || !parse_strict_bool(prop.value, fused_rgb10_remap_))
      return false;
  } else if (prop.key == "compact-workspace" || prop.key == "compact_workspace") {
    if (caps_initialized_ || !parse_strict_bool(prop.value, compact_workspace_))
      return false;
  } else if (prop.key == "use-cuda-pano-n" || prop.key == "use_cuda_pano_n") {
    bool requested = false;
    if (!parse_strict_bool(prop.value, requested)) {
      std::cerr << "Invalid stitch use-cuda-pano-n value: " << prop.value << std::endl;
      return false;
    }
    absl::MutexLock lk(&stitcher_mu_);
    if (has_stitcher() && requested != use_cuda_pano_n_) {
      std::cerr << "Cannot change the stitcher class after stitcher initialization" << std::endl;
      return false;
    }
    use_cuda_pano_n_ = requested;
  } else if (prop.key == "calibration-frame-count" || prop.key == "calibration_frame_count") {
    char* end = nullptr;
    const long parsed = std::strtol(prop.value.c_str(), &end, 10);
    if (end == prop.value.c_str() || *end != '\0' || parsed < 1 || parsed > 64) {
      std::cerr << "Invalid stitch calibration-frame-count value: " << prop.value << std::endl;
      return false;
    }
    calibration_frame_count_ = static_cast<size_t>(parsed);
  } else if (prop.key == "calibration-playback-start-ns") {
    if (prop.value.empty() || prop.value.find_first_not_of("0123456789") != std::string::npos)
      return false;
    try {
      calibration_playback_start_ns_ = std::stoull(prop.value);
    } catch (const std::exception&) {
      return false;
    }
  } else if (prop.key == "calibration-sample-span-ns" || prop.key == "calibration_sample_span_ns") {
    errno = 0;
    char* end = nullptr;
    const unsigned long long parsed = std::strtoull(prop.value.c_str(), &end, 10);
    if (end == prop.value.c_str() || *end != '\0' || errno == ERANGE) {
      std::cerr << "Invalid stitch calibration-sample-span-ns value: " << prop.value << std::endl;
      return false;
    }
    calibration_sample_span_ns_ = static_cast<uint64_t>(parsed);
  } else if (
      prop.key == "max-output-width" || prop.key == "max_output_width" || prop.key == "stitch-max-output-width" ||
      prop.key == "stitch_max_output_width") {
    char* end = nullptr;
    const long parsed = std::strtol(prop.value.c_str(), &end, 10);
    if (end == prop.value.c_str() || *end != '\0' || parsed < 0 || parsed > std::numeric_limits<int>::max()) {
      std::cerr << "Invalid stitch max-output-width value: " << prop.value << std::endl;
      return false;
    }
    absl::MutexLock lk(&stitcher_mu_);
    if (has_stitcher() && parsed != max_output_width_) {
      std::cerr << "Cannot change stitch max-output-width after stitcher initialization" << std::endl;
      return false;
    }
    max_output_width_ = static_cast<int>(parsed);
  } else if (prop.key == "require-decoded-frame-sequence-meta" || prop.key == "require_decoded_frame_sequence_meta") {
    require_decoded_frame_sequence_meta_ = !!std::atol(prop.value.c_str());
  } else if (prop.key == "high-bit-depth" || prop.key == "high_bit_depth") {
    bool requested = false;
    if (!parse_strict_bool(prop.value, requested)) {
      std::cerr << "Invalid high-bit-depth value: " << prop.value << std::endl;
      return false;
    }
    absl::MutexLock lk(&stitcher_mu_);
    if ((caps_initialized_ || has_stitcher()) && requested != high_bit_depth_) {
      std::cerr << "Cannot change high-bit-depth after stitcher caps initialization" << std::endl;
      return false;
    }
    if (requested && show_) {
      std::cerr << "Cannot enable high-bit-depth while stitcher debug rendering is enabled" << std::endl;
      return false;
    }
    high_bit_depth_ = requested;
    if (high_bit_depth_) {
      stitch_compute_precision_ = StitchComputePrecision::kFp16;
    }
  } else if (prop.key == "high-bit-depth-output" || prop.key == "high_bit_depth_output") {
    bool requested = false;
    if (!parse_strict_bool(prop.value, requested)) {
      std::cerr << "Invalid high-bit-depth-output value: " << prop.value << std::endl;
      return false;
    }
    absl::MutexLock lk(&stitcher_mu_);
    if ((caps_initialized_ || has_stitcher()) && requested != high_bit_depth_output_) {
      std::cerr << "Cannot change high-bit-depth-output after stitcher caps initialization" << std::endl;
      return false;
    }
    if (requested && !high_bit_depth_) {
      std::cerr << "High-bit-depth output requires high-bit-depth stitching" << std::endl;
      return false;
    }
    high_bit_depth_output_ = requested;
  } else if (prop.key == "shadow-lift") {
    double parsed = 0.0;
    if (!parse_finite_double(prop.value, parsed) || parsed < 0.0 || parsed > 100.0) {
      std::cerr << "Invalid shadow-lift value: " << prop.value << std::endl;
      return false;
    }
    shadow_lift_percent_.store(static_cast<float>(parsed), std::memory_order_relaxed);
  } else if (prop.key == "shadow-lift-black-point") {
    bool parsed = false;
    if (!parse_strict_bool(prop.value, parsed)) {
      std::cerr << "Invalid shadow-lift-black-point value: " << prop.value << std::endl;
      return false;
    }
    lift_shadow_black_point_.store(parsed, std::memory_order_relaxed);
  } else if (prop.key == "exposure") {
    double parsed = 0.0;
    if (!parse_finite_double(prop.value, parsed) || parsed < 0.0 || parsed > 1.3) {
      std::cerr << "Invalid exposure value: " << prop.value << std::endl;
      return false;
    }
    exposure_.store(static_cast<float>(parsed), std::memory_order_relaxed);
  } else if (prop.key == "scoreboard-ungraded-polygon") {
    // A value that is not four corners is refused, and the corners in force stay.
    const std::optional<scoreboard::Polygon> polygon = scoreboard::ParsePolygon(prop.value);
    if (!polygon) {
      std::cerr << "Invalid scoreboard-ungraded-polygon value: " << prop.value << std::endl;
      return false;
    }
    // The corners are in the output the stitcher produces now, at its launch or while it runs: the
    // rotation in force is theirs. Eight zeros give none, and every frame is toned whole again.
    // Frames may be converting on another thread, so the new corners are published whole and the
    // frames' own record of what they last chose is left to them.
    std::shared_ptr<const LaunchScoreboardPolygon> given;
    if (!scoreboard::IsDisabledPolygon(*polygon)) {
      const std::shared_ptr<const stitching::LiveOutputEpoch> epoch =
          std::atomic_load_explicit(&live_output_epoch_, std::memory_order_acquire);
      given = std::make_shared<const LaunchScoreboardPolygon>(
          LaunchScoreboardPolygon{*polygon, epoch ? epoch->post_stitch_rotate_degrees : 0.0});
    }
    std::atomic_store_explicit(&given_scoreboard_, std::move(given), std::memory_order_release);
  } else if (prop.key == "cancel-pending-work") {
    calibration_cancelled_.store(true, std::memory_order_release);
    RequestShutdown();
  } else if (prop.key == "mask-preparation") {
    mask_preparation_ = std::atol(prop.value.c_str()) != 0;
  } else if (prop.key == "rink-mask-input-max-raw-bytes" || prop.key == "rink-mask-input-max-file-bytes") {
    if (caps_initialized_ || prop.value.empty() || prop.value.front() == '-')
      return false;
    errno = 0;
    char* end = nullptr;
    const auto bytes = std::strtoull(prop.value.c_str(), &end, 10);
    if (end == prop.value.c_str() || *end || errno == ERANGE || bytes == 0)
      return false;
    if (!mask_input_limits_)
      mask_input_limits_ = stitching::RinkMaskInputLimits{0, 0};
    if (prop.key == "rink-mask-input-max-raw-bytes")
      mask_input_limits_->max_raw_bytes = bytes;
    else
      mask_input_limits_->max_file_bytes = bytes;
  } else if (prop.key == "rink-mask-frame-time") {
    mask_frame_.selection = prop.value;
  } else if (prop.key == "calibration-camera-fingerprint" || prop.key == "rink-mask-camera-fingerprint") {
    mask_frame_.expected_camera_fingerprint = prop.value;
  } else if (prop.key == "rink-mask-frame-position-ns") {
    mask_frame_.recording_time_ns = std::stoull(prop.value);
  } else if (prop.key == "calibration-run-generation") {
    calibration_run_generation_ = prop.value;
  } else if (
      prop.key == "stitch-compute-precision" || prop.key == "stitch_compute_precision" ||
      prop.key == "stitcher-compute-precision" || prop.key == "stitcher_compute_precision") {
    const std::string value = normalized_property_value(prop.value);
    StitchComputePrecision requested_precision;
    if (value == "fp32" || value == "float32") {
      requested_precision = StitchComputePrecision::kFp32;
    } else if (value == "fp16" || value == "float16" || value == "half") {
      requested_precision = StitchComputePrecision::kFp16;
    } else {
      std::cerr << "Invalid stitch compute precision: " << prop.value << std::endl;
      return false;
    }
    absl::MutexLock lk(&stitcher_mu_);
    if (high_bit_depth_ && requested_precision != StitchComputePrecision::kFp16) {
      std::cerr << "High-bit-depth stitching requires fp16 stitch compute" << std::endl;
      return false;
    }
    if (has_stitcher() && requested_precision != stitch_compute_precision_) {
      std::cerr << "Cannot change stitch compute precision after stitcher initialization" << std::endl;
      return false;
    }
    stitch_compute_precision_ = requested_precision;
  } else if (prop.key == "blend-mode" || prop.key == "blend_mode") {
    const absl::StatusOr<hm::stitching::BlendMode> requested = hm::stitching::ParseBlendMode(prop.value);
    if (!requested.ok()) {
      std::cerr << requested.status().message() << std::endl;
      return false;
    }
    absl::MutexLock lk(&stitcher_mu_);
    if (has_stitcher() && *requested != blend_mode_) {
      std::cerr << "Cannot change blend mode after stitcher initialization" << std::endl;
      return false;
    }
    blend_mode_ = *requested;
  } else if (prop.key == "blend-feather-fraction" || prop.key == "blend_feather_fraction") {
    double parsed_fraction = 0.0;
    if (!parse_finite_double(prop.value, parsed_fraction) || parsed_fraction < 0.0 ||
        parsed_fraction > hm::pano::BlendSettings::kMaxFeatherFraction) {
      std::cerr << "Invalid blend feather fraction: " << prop.value << std::endl;
      return false;
    }
    absl::MutexLock lk(&stitcher_mu_);
    if (has_stitcher() && static_cast<float>(parsed_fraction) != blend_feather_fraction_) {
      std::cerr << "Cannot change blend feather fraction after stitcher initialization" << std::endl;
      return false;
    }
    blend_feather_fraction_ = static_cast<float>(parsed_fraction);
  } else if (prop.key == "canvas-renderer" || prop.key == "canvas_renderer") {
    const absl::StatusOr<hm::stitching::CanvasRenderer> requested = hm::stitching::ParseCanvasRenderer(prop.value);
    if (!requested.ok()) {
      std::cerr << requested.status().message() << std::endl;
      return false;
    }
    canvas_renderer_ = *requested;
  } else if (
      prop.key == "post-stitch-rotate-degrees" || prop.key == "post_stitch_rotate_degrees" ||
      prop.key == "stitch-rotate-degrees" || prop.key == "stitch_rotate_degrees") {
    double parsed_rotation = 0.0;
    if (!parse_finite_double(prop.value, parsed_rotation)) {
      std::cerr << "Invalid post-stitch rotation value: " << prop.value << std::endl;
      return false;
    }
    update_live_output_epoch(parsed_rotation, std::nullopt, std::nullopt);
  } else if (prop.key == "stitched-output-epoch" || prop.key == "stitched_output_epoch") {
    auto epoch = stitching::parse_live_output_epoch(prop.value);
    if (!epoch.ok()) {
      std::cerr << "Invalid stitched-output epoch value: " << epoch.status() << std::endl;
      return false;
    }
    update_live_output_epoch(
        epoch->post_stitch_rotate_degrees,
        std::move(epoch->authorization_id),
        std::move(epoch->scoreboard_property_value));
  }
  return true;
}

void StitcherPriv::release_rotation_scratch() {
  if (rotation_scratch_data_) {
    cudaFreeAsync(rotation_scratch_data_, cuda_stream_);
  }
  rotation_scratch_data_ = nullptr;
  rotation_scratch_pitch_ = 0;
  rotation_scratch_width_ = 0;
  rotation_scratch_height_ = 0;
  std::memset(&rotation_scratch_params_, 0, sizeof(rotation_scratch_params_));
}

absl::Status StitcherPriv::ensure_rotation_scratch(const hm::surface::Surface& surface, size_t width, size_t height) {
  if (surface->colorFormat != NVBUF_COLOR_FORMAT_RGBA) {
    return absl::FailedPreconditionError("post-stitch rotation only supports RGBA surfaces");
  }
  if (width > surface.width() || height > surface.height()) {
    return absl::FailedPreconditionError("post-stitch rotation dimensions exceed output surface");
  }
  if (rotation_scratch_data_ && rotation_scratch_width_ == width && rotation_scratch_height_ == height &&
      rotation_scratch_pitch_ == surface.pitch()) {
    return absl::OkStatus();
  }

  release_rotation_scratch();
  rotation_scratch_width_ = width;
  rotation_scratch_height_ = height;
  rotation_scratch_pitch_ = surface.pitch();
  XCUDA_RETURN_IF_ERROR(
      cudaMallocAsync(&rotation_scratch_data_, rotation_scratch_pitch_ * rotation_scratch_height_, cuda_stream_));

  std::memset(&rotation_scratch_params_, 0, sizeof(rotation_scratch_params_));
  rotation_scratch_params_.pitch = rotation_scratch_pitch_;
  rotation_scratch_params_.colorFormat = surface->colorFormat;
  rotation_scratch_params_.width = rotation_scratch_width_;
  rotation_scratch_params_.height = rotation_scratch_height_;
  rotation_scratch_params_.planeParams.num_planes = 1;
  rotation_scratch_params_.planeParams.width[0] = rotation_scratch_width_;
  rotation_scratch_params_.planeParams.height[0] = rotation_scratch_height_;
  rotation_scratch_params_.planeParams.pitch[0] = rotation_scratch_pitch_;
  rotation_scratch_params_.planeParams.psize[0] = rotation_scratch_pitch_ * rotation_scratch_height_;
  rotation_scratch_params_.planeParams.bytesPerPix[0] = 4;
  rotation_scratch_params_.dataSize = rotation_scratch_params_.planeParams.psize[0];
  rotation_scratch_params_.dataPtr = rotation_scratch_data_;
  rotation_scratch_params_.layout = NVBUF_LAYOUT_PITCH;
  return absl::OkStatus();
}

absl::Status StitcherPriv::apply_post_stitch_rotation(
    hm::surface::Surface surface,
    size_t width,
    size_t height,
    double post_stitch_rotate_degrees) {
  if (!rotates_stitched_output(post_stitch_rotate_degrees)) {
    release_rotation_scratch();
    return absl::OkStatus();
  }
  HM_RETURN_IF_ERROR(ensure_rotation_scratch(surface, width, height));

  hm::surface::Surface scratch_surface(&rotation_scratch_params_);
  const double radians = -post_stitch_rotate_degrees * M_PI / 180.0;
  const double cos_angle = std::cos(radians);
  const double sin_angle = std::sin(radians);
  const double cx = (static_cast<double>(width) - 1.0) / 2.0;
  const double cy = (static_cast<double>(height) - 1.0) / 2.0;
  const double coeffs[2][3] = {
      {cos_angle, sin_angle, (1.0 - cos_angle) * cx - sin_angle * cy},
      {-sin_angle, cos_angle, sin_angle * cx + (1.0 - cos_angle) * cy},
  };
  XCUDA_RETURN_IF_ERROR(
      cudaMemsetAsync(scratch_surface.dataptr(), 0, scratch_surface.pitch() * scratch_surface.height(), cuda_stream_));
#ifdef HSTREAM_USE_HIP
  const auto w = static_cast<int>(width);
  const auto h = static_cast<int>(height);
  const gpu::Image input{surface.dataptr(), nullptr, surface.pitch(), 0, w, h, gpu::PixelFormat::kRgba8};
  const gpu::PackedRgb output{scratch_surface.dataptr(), scratch_surface.pitch(), w, h, gpu::PixelFormat::kRgba8};
  XCUDA_RETURN_IF_ERROR(gpu::WarpAffineBack(input, coeffs, output, cuda_stream_));
#else
  NppStreamContext npp_stream_context;
  std::memset(&npp_stream_context, 0, sizeof(npp_stream_context));
  npp_stream_context.hStream = cuda_stream_;
  npp_stream_context.nStreamFlags = 0;
  npp_stream_context.nCudaDeviceId = m_gpuId;

  const NppiSize image_size{static_cast<int>(width), static_cast<int>(height)};
  const NppiRect roi{0, 0, static_cast<int>(width), static_cast<int>(height)};

  XCUDA_RETURN_IF_ERROR(mapNppStatusToCudaError(nppiWarpAffineBack_8u_C4R_Ctx(
      surface.dataptr<Npp8u*>(),
      image_size,
      surface.pitch(),
      roi,
      scratch_surface.dataptr<Npp8u*>(),
      scratch_surface.pitch(),
      roi,
      coeffs,
      NPPI_INTER_LINEAR,
      npp_stream_context)));
#endif
  XCUDA_RETURN_IF_ERROR(cudaMemcpy2DAsync(
      surface.dataptr(),
      surface.pitch(),
      scratch_surface.dataptr(),
      scratch_surface.pitch(),
      width * surface.bytes_per_pixel(),
      height,
      cudaMemcpyDeviceToDevice,
      cuda_stream_));
  return absl::OkStatus();
}

struct ModifyBatchFrames {
  ModifyBatchFrames(NvDsBatchMeta* batch_meta, const std::vector<NvDsFrameMeta*>& remove) : batch_meta_(batch_meta) {
    // 1. Acquire the meta lock to ensure thread safety
    nvds_acquire_meta_lock(batch_meta);

    for (NvDsFrameMeta* f : remove) {
      nvds_remove_frame_meta_from_batch(batch_meta_, f);
    }
  }

  bool add_frame(const std::function<bool(NvDsFrameMeta* frame_meta)>& cb) {
    NvDsFrameMeta* frame_meta = nvds_acquire_frame_meta_from_pool(batch_meta_);
    if (!frame_meta) {
      return false;
    }
    if (!cb(frame_meta)) {
      return false;
    }
    nvds_add_frame_meta_to_batch(batch_meta_, frame_meta);
    return true;
  }
  ~ModifyBatchFrames() {
    // 5. Release the meta lock
    nvds_release_meta_lock(batch_meta_);
  }
  NvDsBatchMeta* batch_meta_;
};

absl::Status StitcherPriv::GenerateOutput(
    NvDsBatchMeta* batch_meta,
    NvBufSurface* in_surface,
    NvBufSurface* out_surface) {
  if (!batch_meta || !in_surface || !out_surface) {
    return absl::InvalidArgumentError("Stitcher GenerateOutput requires batch meta, input surface, and output surface");
  }
  if (in_surface->batchSize == 0 || in_surface->batchSize % 2 != 0 || in_surface->numFilled > in_surface->batchSize) {
    return absl::FailedPreconditionError(
        "Stitcher output requires a positive even batch size and numFilled no greater than batchSize");
  }
  // assert(in_surface->isContiguous);

  struct FrameInfo {
    NvBufSurfaceParams* surface_params;
    // This is the actual frame meta for this surface
    NvDsFrameMeta* frame_meta;
    // This is the frame meta that we'll keep for the final stitched frame (we'll discard on of them)
    // NvDsFrameMeta* persistent_frame_meta;
    size_t incoming_surface_index;
  };

  //  frame_number -> source_id -> NvBufSurfaceParams*
  std::map<int, std::map<int, FrameInfo>> frame_source_surfaces;

  const EosSnapshot eos_snapshot = snapshot_eos_for_surface(in_surface);

  std::map<guint, NvDsFrameMeta*> source_frame_metas;
  std::set<guint> observed_source_ids;

  guint min_source_id = std::numeric_limits<guint>::max();
  guint max_source_id = 0;
  std::vector<bool> used_slots(in_surface->numFilled);
  size_t frame_meta_count = 0;
  size_t duplicate_frame_sources = 0;
  size_t invalid_surfaces_per_frame = 0;
  size_t decoded_sequence_meta_count = 0;
  for (NvDsFrameMetaList* frame_meta_list = batch_meta->frame_meta_list; frame_meta_list != nullptr;
       frame_meta_list = frame_meta_list->next) {
    ++frame_meta_count;
    NvDsFrameMeta* frame_meta = (NvDsFrameMeta*)frame_meta_list->data;
    if (!frame_meta) {
      ++invalid_surfaces_per_frame;
      continue;
    }
    if (frame_meta->num_surfaces_per_frame != 1) {
      ++invalid_surfaces_per_frame;
    }
    bool decoded_sequence_present = false;
    HM_RETURN_IF_ERROR(validate_decoder_mux_sequence(frame_meta, &decoded_sequence_present));
    decoded_sequence_meta_count += decoded_sequence_present ? 1 : 0;
    const auto surface_index = frame_meta->batch_id;
    if (surface_index >= used_slots.size() || used_slots[surface_index])
      return absl::FailedPreconditionError("Invalid or repeated stitch input batch slot");
    used_slots[surface_index] = true;
    auto* surface_params = &in_surface->surfaceList[surface_index];
    // std::cout << "source_id=" << frame_meta->source_id << ", frame_num=" << frame_meta->frame_num << std::endl;
    auto& frame_sources = frame_source_surfaces[frame_meta->frame_num];
    min_source_id = std::min(min_source_id, frame_meta->source_id);
    max_source_id = std::max(max_source_id, frame_meta->source_id);
    observed_source_ids.insert(frame_meta->source_id);

    source_frame_metas.emplace(frame_meta->source_id, frame_meta);

    const FrameInfo frame_info{
        .surface_params = surface_params,
        .frame_meta = frame_meta,
        .incoming_surface_index = surface_index,
    };
    const bool inserted = frame_sources.emplace(frame_meta->source_id, frame_info).second;
    if (!inserted) {
      ++duplicate_frame_sources;
    }
  }
  if (decoded_sequence_meta_count != 0 && decoded_sequence_meta_count != frame_meta_count) {
    return absl::FailedPreconditionError(
        "Lossless stitching decode/mux invariant failed: decoded-frame sequence metadata is missing from part of the "
        "batch");
  }
  if (require_decoded_frame_sequence_meta_ && decoded_sequence_meta_count != frame_meta_count) {
    return absl::FailedPreconditionError(
        "Lossless stitching decode/mux invariant failed: decoded-frame sequence metadata is required on every frame");
  }

  std::set<guint> expected_source_ids;
  size_t incomplete_frame_groups = 0;
  size_t inconsistent_source_groups = 0;
  std::set<guint> missing_eos_source_ids;
  for (const auto& [frame_number, source_to_surface] : frame_source_surfaces) {
    (void)frame_number;
    if (source_to_surface.size() != 2) {
      ++incomplete_frame_groups;
      std::set<guint> group_missing_eos_source_ids;
      for (guint eos_source_id : eos_snapshot.source_ids) {
        if (!source_to_surface.count(eos_source_id)) {
          group_missing_eos_source_ids.insert(eos_source_id);
        }
      }
      missing_eos_source_ids.insert(group_missing_eos_source_ids.begin(), group_missing_eos_source_ids.end());
      continue;
    }

    std::set<guint> group_source_ids;
    for (const auto& [source_id, frame_info] : source_to_surface) {
      (void)frame_info;
      group_source_ids.insert(source_id);
    }
    if (expected_source_ids.empty()) {
      expected_source_ids = group_source_ids;
    } else if (group_source_ids != expected_source_ids) {
      ++inconsistent_source_groups;
      for (guint expected_source_id : expected_source_ids) {
        if (!group_source_ids.count(expected_source_id) && eos_snapshot.source_ids.count(expected_source_id)) {
          missing_eos_source_ids.insert(expected_source_id);
        }
      }
    }
  }
  if (observed_source_ids.size() < 2) {
    for (guint eos_source_id : eos_snapshot.source_ids) {
      if (!observed_source_ids.count(eos_source_id)) {
        missing_eos_source_ids.insert(eos_source_id);
      }
    }
  }
  const bool invalid_frame_sequence = (in_surface->batchSize % 2 != 0) || (in_surface->numFilled % 2 != 0) ||
      frame_meta_count != in_surface->numFilled || duplicate_frame_sources > 0 || invalid_surfaces_per_frame > 0 ||
      observed_source_ids.size() != 2 || frame_source_surfaces.size() != in_surface->numFilled / 2 ||
      incomplete_frame_groups > 0 || inconsistent_source_groups > 0;
  if (invalid_frame_sequence) {
    std::string reason = "invalid_frame_sequence";
    if (in_surface->numFilled % 2 != 0) {
      reason = "odd_num_filled";
    } else if (duplicate_frame_sources > 0) {
      reason = "duplicate_frame_source";
    } else if (incomplete_frame_groups > 0) {
      reason = "incomplete_frame_group";
    } else if (inconsistent_source_groups > 0 || observed_source_ids.size() != 2) {
      reason = "inconsistent_sources";
    } else if (frame_meta_count != in_surface->numFilled) {
      reason = "surface_metadata_mismatch";
    }
    const bool valid_surface_envelope =
        in_surface->batchSize > 0 && in_surface->batchSize % 2 == 0 && in_surface->numFilled <= in_surface->batchSize;
    const bool metadata_valid_unpairable_batch = valid_surface_envelope && in_surface->numFilled > 0 &&
        frame_meta_count == in_surface->numFilled && duplicate_frame_sources == 0 && invalid_surfaces_per_frame == 0 &&
        observed_source_ids.size() <= 2;
    std::set<guint> observed_or_eos_source_ids = observed_source_ids;
    observed_or_eos_source_ids.insert(eos_snapshot.source_ids.begin(), eos_snapshot.source_ids.end());
    const bool source_eos_explains_unpairable_batch =
        metadata_valid_unpairable_batch && !eos_snapshot.source_ids.empty() && observed_or_eos_source_ids.size() <= 2;
    const absl::Status mismatch_status = frame_sequence_mismatch_status(
        reason,
        frame_source_surfaces.size(),
        in_surface->numFilled,
        frame_meta_count,
        duplicate_frame_sources,
        incomplete_frame_groups,
        inconsistent_source_groups,
        invalid_surfaces_per_frame,
        observed_source_ids,
        missing_eos_source_ids,
        eos_snapshot.source_ids,
        eos_snapshot.pipeline_eos_seen && metadata_valid_unpairable_batch,
        eos_snapshot.pipeline_eos_seen);
    if (source_eos_explains_unpairable_batch) {
      if (calibration_frame_selector_ && !calibration_frame_selector_->complete())
        return report_fatal_calibration_failure(calibration_frame_selector_->Finish());
      // URI-MULTIPLE suppresses chapter-boundary EOS before nvstreammux. A source EOS observed here therefore means
      // that a camera has permanently ended, so stop stitched output instead of discarding frames and continuing.
      return absl::CancelledError(mismatch_status.message());
    }
    return mismatch_status;
  }

  std::vector<gint> complete_frame_numbers;
  complete_frame_numbers.reserve(frame_source_surfaces.size());
  for (const auto& [frame_number, source_to_surface] : frame_source_surfaces) {
    (void)source_to_surface;
    complete_frame_numbers.push_back(frame_number);
  }
  if (dropped_runtime_calibration_batches_before_output_ && !last_stitched_frame_num_.has_value() &&
      !complete_frame_numbers.empty()) {
    const gint first_output_frame = complete_frame_numbers.front();
    last_stitched_frame_num_ =
        first_output_frame == std::numeric_limits<gint>::min() ? first_output_frame : first_output_frame - 1;
    dropped_runtime_calibration_batches_before_output_ = false;
  }
  HM_ASSIGN_OR_RETURN(
      last_stitched_frame_num_, validate_stitch_frame_continuity(complete_frame_numbers, last_stitched_frame_num_));

  assert(cuda_stream_);

  HM_RETURN_IF_ERROR(to_status(cudaSetDevice(m_gpuId)));

#if !defined(__aarch64__) || defined(HSTREAM_USE_HIP)
  videoprep::CudaStreamCompletionFence completion_fence(cuda_stream_);
#endif

  // We will have this many output frames
  const size_t batch_size = frame_source_surfaces.size();
  HM_RETURN_IF_ERROR(prepare_stitch_output_surface(out_surface, batch_size));

#if defined(__aarch64__) && !defined(HSTREAM_USE_HIP)
  std::vector<std::unique_ptr<hm::surface::EglSurfaceMapper>> calibration_egl_surface_mappers;
#endif
  std::vector<hm::stitching::StitchingCalibrationFramePair> batch_calibration_frame_pairs;
  bool first_pass_stitcher_ready = false;
  bool first_pass_will_configure_stitching = false;
  if (process_pass_ == 0) {
    {
      absl::MutexLock lk(&stitcher_mu_);
      first_pass_stitcher_ready = has_stitcher();
    }
    first_pass_will_configure_stitching = configure_only_ || (!first_pass_stitcher_ready && one_pass_mode_);
  }
  if (first_pass_will_configure_stitching && !cached_calibration_frame_pairs_.empty()) {
    batch_calibration_frame_pairs = cached_calibration_frame_pairs_;
  } else if (first_pass_will_configure_stitching) {
    const size_t required_frame_count = end_relative_calibration_ ? 1 : calibration_frame_count_;
    batch_calibration_frame_pairs.reserve(std::min(required_frame_count, frame_source_surfaces.size()));
    for (const auto& [frame_number, source_to_surface] : frame_source_surfaces) {
      (void)frame_number;
      if (captured_calibration_frame_pairs_.size() + batch_calibration_frame_pairs.size() == required_frame_count) {
        break;
      }
      if (source_to_surface.size() != 2) {
        continue;
      }
      const FrameInfo& frame_info_left = source_to_surface.begin()->second;
      const FrameInfo& frame_info_right = source_to_surface.rbegin()->second;
      const uint64_t pair_pts_ns = GST_CLOCK_TIME_IS_VALID(frame_info_left.frame_meta->buf_pts) &&
              GST_CLOCK_TIME_IS_VALID(frame_info_right.frame_meta->buf_pts)
          ? std::min<uint64_t>(frame_info_left.frame_meta->buf_pts, frame_info_right.frame_meta->buf_pts)
          : GST_CLOCK_TIME_NONE;
      bool capture_pair = false;
      HM_ASSIGN_OR_RETURN(
          capture_pair,
          should_capture_calibration_pair(pair_pts_ns, frame_info_left.frame_meta, frame_info_right.frame_meta));
      if (!capture_pair) {
        continue;
      }
#if defined(__aarch64__) && !defined(HSTREAM_USE_HIP)
      auto incoming_left_egl_surface_mapper = std::make_unique<hm::surface::EglSurfaceMapper>(
          in_surface, frame_info_left.incoming_surface_index, /*read_only=*/true);
      HM_RETURN_IF_ERROR(to_status(incoming_left_egl_surface_mapper->status()));
      hm::surface::Surface incoming_surface_left = incoming_left_egl_surface_mapper->get_surface();
      calibration_egl_surface_mappers.push_back(std::move(incoming_left_egl_surface_mapper));
      auto incoming_right_egl_surface_mapper = std::make_unique<hm::surface::EglSurfaceMapper>(
          in_surface, frame_info_right.incoming_surface_index, /*read_only=*/true);
      HM_RETURN_IF_ERROR(to_status(incoming_right_egl_surface_mapper->status()));
      hm::surface::Surface incoming_surface_right = incoming_right_egl_surface_mapper->get_surface();
      calibration_egl_surface_mappers.push_back(std::move(incoming_right_egl_surface_mapper));
      HM_RETURN_IF_ERROR(capture_calibration_pair(
          incoming_surface_left,
          incoming_surface_right,
          frame_info_left.frame_meta,
          frame_info_right.frame_meta,
          pair_pts_ns));
#else
      HM_RETURN_IF_ERROR(capture_calibration_pair(
          hm::surface::Surface(frame_info_left.surface_params),
          hm::surface::Surface(frame_info_right.surface_params),
          frame_info_left.frame_meta,
          frame_info_right.frame_meta,
          pair_pts_ns));
#endif
    }
    batch_calibration_frame_pairs = captured_calibration_frame_pairs();
    if (batch_calibration_frame_pairs.empty()) {
      if (calibration_input_exhausted(eos_snapshot)) {
        return report_fatal_calibration_failure(
            absl::FailedPreconditionError(
                "Stitching calibration reached EOS before capturing synchronized frame pairs"));
      }
      return videoprep::runtime_output_pool_deferred_status(
          "Waiting for at least one stitching calibration frame pair");
    }
    if (batch_calibration_frame_pairs.size() < required_frame_count) {
      if (calibration_input_exhausted(eos_snapshot)) {
        return report_fatal_calibration_failure(
            absl::FailedPreconditionError(
                absl::StrFormat(
                    "Stitching calibration reached EOS after capturing %zu/%zu synchronized frame pairs",
                    batch_calibration_frame_pairs.size(),
                    required_frame_count)));
      }
      g_print(
          "hmstitcher: waiting for stitching calibration frame pairs %zu/%zu\n",
          batch_calibration_frame_pairs.size(),
          required_frame_count);
      return videoprep::runtime_output_pool_deferred_status(
          absl::StrFormat(
              "Waiting for stitching calibration frame pairs %zu/%zu",
              batch_calibration_frame_pairs.size(),
              required_frame_count));
    }
  }

  if (log_batches_enabled()) {
    g_print(
        "hmstitcher batch in: surface batchSize=%u numFilled=%u frame_meta_count=%u frame_meta_list_len=%u "
        "frame_pairs=%zu output_capacity=%u\n",
        in_surface->batchSize,
        in_surface->numFilled,
        batch_meta->num_frames_in_batch,
        g_list_length(batch_meta->frame_meta_list),
        batch_size,
        out_surface->batchSize);
  }

  std::vector<NvDsFrameMeta*> remove_frame_metas;
  remove_frame_metas.reserve(in_surface->batchSize / 2);

  // for (size_t batch_nr = 0; batch_nr < batch_size; batch_nr++) {
  size_t out_surface_index = 0;
  for (auto frame_iter = frame_source_surfaces.begin(), frame_end = frame_source_surfaces.end();
       frame_iter != frame_end;
       ++frame_iter, ++out_surface_index) {
    // const int frame_num = frame_iter->first;
    // std::cout << "frame_num=" << frame_num << std::endl;
    auto& source_to_surface = frame_iter->second;
    assert(source_to_surface.size() == 2);

    const FrameInfo& frame_info_left = source_to_surface.begin()->second;
    const FrameInfo& frame_info_right = source_to_surface.rbegin()->second;
    // This tests the assumption that the source ids come in sorted

    NvBufSurfaceParams* output_params = &out_surface->surfaceList[out_surface_index];

    // render("left", frame_info_left.surface_params, cuda_stream_);
    // render("right", frame_info_right.surface_params, cuda_stream_);

    NvDsFrameMeta* reuse_frame_meta{nullptr};
    assert(source_frame_metas.size() == 2);
    // URI playlists rebase both cameras at their independently positioned
    // starts. Retain the same camera used for automatic audio selection.
    if (left_frame_offset_ns_ <= right_frame_offset_ns_) {
      // left frame supplies the synchronized output metadata
      reuse_frame_meta = frame_info_left.frame_meta;
      remove_frame_metas.emplace_back(frame_info_right.frame_meta);
    } else {
      // Can't get renderer to pick up source-id 1 automatically, even if I change in frame meta

      // right frame supplies the synchronized output metadata
      reuse_frame_meta = frame_info_right.frame_meta;
      remove_frame_metas.emplace_back(frame_info_left.frame_meta);
    }

    if (emit_frame_pair_meta_) {
      const auto left = decoded_frame_sequence(frame_info_left.frame_meta);
      const auto right = decoded_frame_sequence(frame_info_right.frame_meta);
      if (!left || !right || !left->source_uri || !right->source_uri || !GST_CLOCK_TIME_IS_VALID(left->source_pts) ||
          !GST_CLOCK_TIME_IS_VALID(right->source_pts) ||
          !GST_CLOCK_TIME_IS_VALID(frame_info_left.frame_meta->buf_pts) ||
          !GST_CLOCK_TIME_IS_VALID(frame_info_right.frame_meta->buf_pts))
        return absl::FailedPreconditionError("Frame-pair analysis requires both complete decoded source identities");
      const StitchingFramePair pair{
          *left,
          *right,
          std::min(frame_info_left.frame_meta->buf_pts, frame_info_right.frame_meta->buf_pts),
          frame_info_left.surface_params->width,
          frame_info_left.surface_params->height,
          frame_info_right.surface_params->width,
          frame_info_right.surface_params->height};
      if (!add_stitching_frame_pair_meta(reuse_frame_meta, pair))
        return absl::ResourceExhaustedError("Could not preserve stitched frame-pair metadata");
    }

#if defined(__aarch64__) && !defined(HSTREAM_USE_HIP)
    hm::surface::EglSurfaceMapper incoming_left_elg_surface_mapper(
        in_surface, frame_info_left.incoming_surface_index, /*read_only=*/true);
    HM_RETURN_IF_ERROR(to_status(incoming_left_elg_surface_mapper.status()));
    hm::surface::Surface incoming_surface_left = incoming_left_elg_surface_mapper.get_surface();
    hm::surface::EglSurfaceMapper incoming_right_elg_surface_mapper(
        in_surface, frame_info_right.incoming_surface_index, /*read_only=*/true);
    HM_RETURN_IF_ERROR(to_status(incoming_right_elg_surface_mapper.status()));
    hm::surface::Surface incoming_surface_right = incoming_right_elg_surface_mapper.get_surface();
    hm::surface::EglSurfaceMapper outgoing_elg_surface_mapper(out_surface, out_surface_index, /*read_only=*/false);
    HM_RETURN_IF_ERROR(to_status(outgoing_elg_surface_mapper.status()));
    hm::surface::Surface outgoing_surface = outgoing_elg_surface_mapper.get_surface();
    // Complete queued reads/writes before these EGL mappings leave scope, including errors.
    videoprep::CudaStreamCompletionFence completion_fence(cuda_stream_);
#else
    hm::surface::Surface incoming_surface_left(frame_info_left.surface_params);
    hm::surface::Surface incoming_surface_right(frame_info_right.surface_params);
    hm::surface::Surface outgoing_surface(&out_surface->surfaceList[out_surface_index]);
#endif

    // Maybe configure stitching with these frames
    if (!process_pass_++) {
      bool stitcher_ready = false;
      {
        absl::MutexLock lk(&stitcher_mu_);
        stitcher_ready = has_stitcher();
      }
      if (!stitcher_ready || configure_only_) {
        if (one_pass_mode_ && !stitcher_ready) {
          HM_RETURN_IF_ERROR(configure_one_pass_from_frame_pairs(batch_calibration_frame_pairs));
        } else if (!configure_only_) {
          return absl::FailedPreconditionError("Stitching is not configured");
        } else {
          CalibrationWatchdogSuspension watchdog_suspension(owner_element_);
          // As in one-pass calibration, source pads already carry Configurator's
          // resolved Left/Right assignment. Rediscovery here would discard
          // runtime-only scoreboard exclusions and explicit camera roles.
          orientation_ran_ = true;
          const auto configure_status = solve_calibration(batch_calibration_frame_pairs);
          if (!configure_status.ok()) {
            std::cerr << configure_status << "\n" << std::flush;
            return to_status(CudaStatus(
                cudaError_t::cudaErrorLaunchFailure, (std::stringstream() << configure_status.message()).str()));
          }
          release_captured_calibration_surfaces();
          if (!post_force_pipeline_eos(GST_ELEMENT(m_element))) {
            std::cerr << "Failed to post pipeline EOS, returning an error to stop the pipeline\n";
          }
          return absl::CancelledError("Stitching has been configured");
        }
      }
    }

    {
      absl::MutexLock lk(&stitcher_mu_);
      HM_RETURN_IF_ERROR(
          stitching::CheckStitchSourceSizes(
              source_sizes_,
              {{{static_cast<int>(incoming_surface_left.width()), static_cast<int>(incoming_surface_left.height())},
                {static_cast<int>(incoming_surface_right.width()),
                 static_cast<int>(incoming_surface_right.height())}}}));
    }
    if (canvas_width_hint_ && canvas_height_hint_) {
      if (canvas_width_hint_ > outgoing_surface.width() || canvas_height_hint_ > outgoing_surface.height()) {
        return absl::FailedPreconditionError("Output surface is smaller than expected stitched canvas");
      }
      output_params->width = canvas_width_hint_;
      output_params->height = canvas_height_hint_;
    }

    // auto osw = outgoing_surface.width();
    // auto cvw = stitcher_->canvas_width();
    //  assert(outgoing_surface.width() == (uint32_t)stitcher_->canvas_width());
    //  assert(outgoing_surface.height() == (uint32_t)stitcher_->canvas_height());
    hm::CudaMat<uchar4> left(
        hm::SurfaceInfo{
            .width = (int)incoming_surface_left.width(),
            .height = (int)incoming_surface_left.height(),
            .pitch = (int)incoming_surface_left.pitch(),
            .data_ptr = incoming_surface_left.dataptr(),
        },
        /*batch_size=*/1);
    hm::CudaMat<uchar4> right(
        hm::SurfaceInfo{
            .width = (int)incoming_surface_right.width(),
            .height = (int)incoming_surface_right.height(),
            .pitch = (int)incoming_surface_right.pitch(),
            .data_ptr = incoming_surface_right.dataptr(),
        },
        /*batch_size=*/1);
    auto canvas = std::make_unique<hm::CudaMat<uchar4>>(
        hm::SurfaceInfo{
            .width = (int)output_params->width, // egl mapping may have slightly different width
            .height = (int)output_params->height,
            .pitch = (int)outgoing_surface.pitch(), // pitch may be egl image pitch
            .data_ptr = outgoing_surface.dataptr(),
        },
        /*batch_size=*/1);

    // render("left", left_params, cuda_stream_);
    // render("right", right_params, cuda_stream_);
    // Why suddenly now I need to clear the canvas?

    assert(cuda_stream_);

    const std::shared_ptr<const stitching::LiveOutputEpoch> output_epoch =
        std::atomic_load_explicit(&live_output_epoch_, std::memory_order_acquire);
    if (!output_epoch)
      return absl::InternalError("Stitched-output epoch state is unavailable");
    const double applied_post_stitch_rotation = output_epoch->post_stitch_rotate_degrees;
    const std::string& output_authorization_id = output_epoch->authorization_id;
    const std::string& output_scoreboard_property_value = output_epoch->scoreboard_property_value;
    // What this frame says of its scoreboard to a reader behind the stitcher. Only the high-bit
    // conversion below changes a frame's tones.
    stitching::StitchedScoreboardTone scoreboard_tone;
    // Keep borrowed compute output alive through one-pass rink-mask preparation below.
    std::unique_ptr<hm::CudaMat<half4>> high_bit_canvas;
    hm::CudaMat<half4>* current_high_bit_canvas = nullptr;
    // A blend allocation can fail after remapping was queued. Borrowed output
    // has no freeing destructor to fence those reads before input pool reuse.
    completion_fence.MarkSubmitted();
    if (stitcher_rgb10_fp16_) {
      if (!fused_rgb10_remap_)
        HM_RETURN_IF_ERROR(prepare_high_bit_inputs(incoming_surface_left, incoming_surface_right));
      high_bit_canvas = std::move(high_bit_canvas_);
      if (high_bit_canvas &&
          (high_bit_canvas->width() != canvas->width() || high_bit_canvas->height() != canvas->height()))
        high_bit_canvas.reset();
      // Consume the blender's full-canvas workspace on this stream. Hard seams
      // return owned output, which is cached below.
      if (fused_rgb10_remap_) {
        if (!isRgb10A2ColorFormat(incoming_surface_left->colorFormat) ||
            !isRgb10A2ColorFormat(incoming_surface_right->colorFormat))
          return absl::FailedPreconditionError("Fused high-bit stitching requires RGB10A2 inputs");
        // Non-owning pitched views: input GstBuffers remain retained until this stream completes.
        auto packed_view = [](hm::surface::Surface surface) {
          return hm::CudaMat<Rgb10A2>(
              hm::SurfaceInfo{
                  static_cast<int>(surface.width()),
                  static_cast<int>(surface.height()),
                  static_cast<int>(surface.pitch()),
                  surface.dataptr()},
              1);
        };
        auto packed_left = packed_view(incoming_surface_left);
        auto packed_right = packed_view(incoming_surface_right);
        HM_CUDA_ASSIGN_OR_RETURN(
            high_bit_canvas,
            stitcher_rgb10_fp16_->process(
                packed_left, packed_right, cuda_stream_, std::move(high_bit_canvas), /*borrow_workspace_output=*/true));
      } else {
        HM_CUDA_ASSIGN_OR_RETURN(
            high_bit_canvas,
            stitcher_rgb10_fp16_->process(
                *high_bit_left_,
                *high_bit_right_,
                cuda_stream_,
                std::move(high_bit_canvas),
                /*borrow_workspace_output=*/true));
      }

      current_high_bit_canvas = high_bit_canvas.get();
      NvBufSurfaceParams* stitched_output = outgoing_surface.get_mutable();
      stitched_output->width = high_bit_canvas->width();
      stitched_output->height = high_bit_canvas->height();
      stitched_output->planeParams.width[0] = stitched_output->width;
      stitched_output->planeParams.height[0] = stitched_output->height;
      const auto conversion = high_bit_depth_output_ ? convertHalf4ToBgr10A2 : convertHalf4ToRgba8;
      // The tone is applied here, and whatever reads the scoreboard downstream reads these pixels:
      // inside its corners they keep the camera's tones. The frame says so itself, from the values
      // this conversion is given: it changes a pixel where the lift or the exposure is above zero,
      // outside the corners.
      const float shadow_lift = shadow_lift_percent_.load(std::memory_order_relaxed);
      const float exposure = exposure_.load(std::memory_order_relaxed);
      const scoreboard::Polygon* const ungraded = ungraded_scoreboard_polygon(output_epoch);
      scoreboard_tone.toned = shadow_lift > 0.0f || exposure > 0.0f;
      if (scoreboard_tone.toned && ungraded)
        scoreboard_tone.untoned = *ungraded;
      HM_RETURN_IF_ERROR(to_status(conversion(
          high_bit_canvas->data(),
          high_bit_canvas->pitch(),
          high_bit_canvas->width(),
          high_bit_canvas->height(),
          stitched_output,
          applied_post_stitch_rotation,
          shadow_lift,
          lift_shadow_black_point_.load(std::memory_order_relaxed),
          exposure,
          cuda_stream_,
          ungraded)));
      // Cache owned output; borrowed scratch stays local.
      if (high_bit_canvas->owns_memory())
        high_bit_canvas_ = std::move(high_bit_canvas);
    } else if (stitcher_fp16_) {
      HM_RETURN_IF_ERROR(to_status(cudaMemsetAsync(
          canvas->data_raw(), 0, canvas->height() * canvas->pitch() * canvas->batch_size(), cuda_stream_)));
      HM_CUDA_ASSIGN_OR_RETURN(canvas, stitcher_fp16_->process(left, right, cuda_stream_, std::move(canvas)));
    } else if (stitcher_fp32_) {
      HM_RETURN_IF_ERROR(to_status(cudaMemsetAsync(
          canvas->data_raw(), 0, canvas->height() * canvas->pitch() * canvas->batch_size(), cuda_stream_)));
      HM_CUDA_ASSIGN_OR_RETURN(canvas, stitcher_fp32_->process(left, right, cuda_stream_, std::move(canvas)));
    } else {
      // Gray image
      HM_RETURN_IF_ERROR(to_status(cudaMemsetAsync(
          canvas->data_raw(), 128, canvas->height() * canvas->pitch() * canvas->batch_size(), cuda_stream_)));
    }
    NvBufSurfaceParams logical_output_params = *outgoing_surface.get_mutable();
    logical_output_params.width = canvas->width();
    logical_output_params.height = canvas->height();
    logical_output_params.planeParams.width[0] = canvas->width();
    logical_output_params.planeParams.height[0] = canvas->height();
    hm::surface::Surface logical_output_surface(&logical_output_params);

    std::string hugin_generation;
    {
      absl::MutexLock lk(&stitcher_mu_);
      hugin_generation = hugin_generation_id_;
    }
    std::string output_generation;
    HM_ASSIGN_OR_RETURN(
        output_generation,
        stitching::stitched_output_generation_id(
            hugin_generation, applied_post_stitch_rotation, canvas->width(), canvas->height()));
    const std::string completion_scope = stitching::calibration_completion_scope(
        output_generation, calibration_invalidation_id_, calibration_run_generation_);

    bool attempt_field_mask = should_attempt_one_pass_field_mask(
                                  field_mask_attempted_, field_mask_attempted_generation_, output_generation) ||
        field_mask_attempted_authorization_id_ != output_authorization_id;
    if (attempt_field_mask &&
        (field_mask_attempted_generation_ != output_generation ||
         field_mask_attempted_authorization_id_ != output_authorization_id)) {
      field_mask_publication_superseded_ = false;
      field_mask_authority_monitor_.reset();
    } else if (!attempt_field_mask && field_mask_publication_superseded_) {
      if (!field_mask_authority_monitor_) {
        return report_calibration_failure(absl::InternalError("Publication authority monitor is unavailable"));
      }
      const absl::Status authority = field_mask_authority_monitor_->status();
      if (absl::IsUnavailable(authority)) {
        // The control-plane worker is waiting for the superseding epoch to
        // retire; frame processing remains filesystem-free while it waits.
      } else if (authority.ok()) {
        field_mask_publication_superseded_ = false;
        field_mask_authority_monitor_.reset();
        attempt_field_mask = true;
      } else {
        return report_calibration_failure(authority);
      }
    }

    bool live_surface_rotated = false;
    if (one_pass_mode_ && attempt_field_mask) {
      if (field_mask_attempted_)
        calibration_completion_ready_ = false;
      published_mask_fingerprint_.clear();
      field_mask_attempted_ = true;
      field_mask_attempted_generation_ = output_generation;
      field_mask_attempted_authorization_id_ = output_authorization_id;
      bool mask_configured = !calibrate_field_mask_ ||
          (!mask_preparation_ &&
           stitching::is_field_mask_configured_for_loaded_generation(
               config_file_, output_generation, hugin_generation, calibration_invalidation_id_));
      OnePassCalibrationProgressPlan progress = one_pass_calibration_progress_plan(
          configured_during_run_,
          mask_configured,
          /*report_latched=*/!calibration_run_generation_.empty(),
          process_calibration_completion_latch.delivered(completion_scope));
      // A stitcher that holds a calibration run generation, or that configured the stitching in this run, has
      // a calibration of its own to announce until it has reported that calibration complete. Any other
      // stitcher is playing. A frame of its that carries an authorization was turned by a live rotation, and
      // the mask it makes for that frame's output is the rotation's: no application takes its completion or
      // restarts playback for it. So it announces no stage of a calibration and posts no completion. The phase
      // still suspends the watchdog, and the stitcher's own lines say what was made.
      const bool calibrating =
          (!calibration_run_generation_.empty() || configured_during_run_) && !calibration_completion_reported_;
      const bool rotation_mask = !calibrating && !output_authorization_id.empty();
      if (rotation_mask)
        progress.report = false;
      // A failure of a rotation's mask is reported wherever the mask ends: no start record stands before it
      // for a reader to go by. A stitcher that announced the start prints on these returns what it always did,
      // and its readers have that record. A cancellation is not a failure, and a publication that a newer
      // rotation superseded is tried again, not reported. The result is handed on as it came, a status or a
      // value with one, for the statement that returns on its failure.
      const auto report_for_rotation = [rotation_mask](auto&& result) -> decltype(auto) {
        const absl::Status& status = result_status(result);
        if (rotation_mask && !status.ok() && !absl::IsCancelled(status))
          (void)report_calibration_failure(status);
        return std::forward<decltype(result)>(result);
      };
      if (progress.create_mask && !rotation_mask) {
        report_calibration_progress("rink-mask", "started", "Looking for the ice surface in the stitched panorama");
      }
      if (progress.create_mask) {
        // Rink inference and its publication lock also park upstream decoders.
        CalibrationWatchdogSuspension watchdog_suspension(owner_element_);
        std::lock_guard<std::mutex> artifact_lock(process_calibration_artifact_mu);
        mask_configured = !calibrate_field_mask_ ||
            (!mask_preparation_ &&
             stitching::is_field_mask_configured_for_loaded_generation(
                 config_file_, output_generation, hugin_generation, calibration_invalidation_id_));
        if (!mask_configured) {
          hm::surface::Surface field_mask_surface = logical_output_surface;
          stitching::RinkMaskFrameProvenance frame = mask_frame_;
          frame.sources = {
              calibration_frame_source(frame_info_left.frame_meta),
              calibration_frame_source(frame_info_right.frame_meta)};
          auto saved = stitching::load_game_config_file(hm::game_storage::StatePath(config_file_, "config.yaml"));
          if (!saved.ok())
            return report_calibration_failure(saved.status());
          YAML::Node saved_config = saved->value_or(YAML::Node(YAML::NodeType::Map));
          HM_RETURN_IF_ERROR(report_for_rotation(
              stitching::ValidateCalibrationCameraFingerprint(saved_config, frame.expected_camera_fingerprint)));
          std::string requested_time;
          HM_ASSIGN_OR_RETURN(requested_time, report_for_rotation(stitching::read_rink_mask_frame_time(saved_config)));
          if (mask_preparation_ && frame.selection != requested_time)
            return report_calibration_failure(absl::AbortedError("Rink mask frame selection changed before capture"));
          if (mask_preparation_ && requested_time != "auto" && !frame.recording_time_ns)
            return report_calibration_failure(
                absl::FailedPreconditionError("Timed rink mask preparation requires its recording position"));
          std::optional<stitching::RinkMaskInput> retained;
          const auto is_cancelled = [this] { return calibration_cancelled_.load(std::memory_order_acquire); };
          const std::string input_format = stitcher_rgb10_fp16_ ? "half4-bits" : "rgba8";
          const auto input_started = std::chrono::steady_clock::now();
          // Rink inference reads an 8-bit canvas of its own unless the live
          // output is that image: on the half-float path, and for a reloaded input.
          const auto use_mask_canvas = [&]() -> absl::Status {
            if (!high_bit_field_mask_canvas_ || high_bit_field_mask_canvas_->width() != canvas->width() ||
                high_bit_field_mask_canvas_->height() != canvas->height()) {
              high_bit_field_mask_canvas_ = std::make_unique<hm::CudaMat<uchar4>>(
                  /*batch_size=*/1, canvas->width(), canvas->height(), /*pixel_channels=*/1);
            }
            if (!high_bit_field_mask_canvas_ || !high_bit_field_mask_canvas_->is_valid())
              return report_calibration_failure(
                  absl::ResourceExhaustedError("Could not allocate the ungraded rink-mask calibration canvas"));
            high_bit_field_mask_canvas_params_ =
                cuda_mat_surface_params(*high_bit_field_mask_canvas_, NVBUF_COLOR_FORMAT_RGBA);
            field_mask_surface = hm::surface::Surface(&high_bit_field_mask_canvas_params_);
            return absl::OkStatus();
          };
          // The preparation pass creates the model's session beside its capture.
          // A reload after a live rotation creates it afterwards, as it always
          // did: an attempt there can end before inference, when a newer
          // authorization owns publication.
          // However this attempt ends, it does not wait for a session it did
          // not use: a Stop during the capture is answered when the capture
          // returns. The thread creating the session drops it, and a later
          // attempt adopts that creation or the stitcher's destruction waits
          // for it.
          const struct DiscardUnusedRinkModel {
            stitching::RinkModelPrewarm& model;
            ~DiscardUnusedRinkModel() {
              model.Discard();
            }
          } discard_unused_rink_model{rink_model_};
          if (requested_time != "auto") {
            if (mask_preparation_) {
              // What inference allocates on the GPU comes before a session this
              // attempt starts, as when they were made in turn: a GPU without
              // room for all of it keeps these and runs the model on the CPU.
              // A creation adopted from an earlier attempt began after that
              // attempt's allocations. The rotation scratch stays from one
              // attempt to the next, so the order holds for it. The 8-bit
              // canvas does not: the earlier attempt released it after
              // create_field_mask, and it is allocated again here, when the
              // adopted creation may already have its memory.
              if (stitcher_rgb10_fp16_)
                HM_RETURN_IF_ERROR(use_mask_canvas());
              else if (rotates_stitched_output(applied_post_stitch_rotation))
                HM_RETURN_IF_ERROR(ensure_rotation_scratch(field_mask_surface, canvas->width(), canvas->height()));
              rink_model_.Start();
            }
            stitching::RinkMaskInputLimits limits;
            if (mask_input_limits_) {
              limits = *mask_input_limits_;
            } else {
              HM_ASSIGN_OR_RETURN(limits, report_for_rotation(stitching::ReadRinkMaskInputLimits(saved_config)));
            }
            // Keep the effective runtime bounds for validation of the saved
            // reference, including overrides supplied by the configurator.
            saved_config["stitching"]["rink_mask_input"]["max_raw_bytes"] = limits.max_raw_bytes;
            saved_config["stitching"]["rink_mask_input"]["max_file_bytes"] = limits.max_file_bytes;
            hm::ScopedStepTimer identity_timer("calibration", "mask-identity");
            auto lock = stitching::HuginProject::RecoverAndLock(config_file_);
            if (!lock.ok())
              return report_calibration_failure(lock.status());
            stitching::StitchArtifactContentIdentity identity;
            HM_ASSIGN_OR_RETURN(
                identity,
                report_for_rotation(
                    stitching::stitch_artifact_content_identity_locked(
                        hm::game_storage::StateDirectory(config_file_))));
            if (identity.generation_id != hugin_generation)
              return report_calibration_failure(absl::AbortedError("Rink-mask input mapping changed"));
            identity_timer.Stop();
            if (mask_preparation_) {
              stitching::RinkMaskInputDescription description;
              description.width = canvas->width();
              description.height = canvas->height();
              description.format = input_format;
              description.hugin_generation = identity.generation_id;
              description.hugin_fingerprint = identity.fingerprint;
              description.frame = frame;
              const void* original = stitcher_rgb10_fp16_
                  ? static_cast<const void*>(current_high_bit_canvas->data_raw())
                  : canvas->data_raw();
              const size_t pitch = stitcher_rgb10_fp16_ ? current_high_bit_canvas->pitch() : canvas->pitch();
              // One bounded D2H capture at the selected recording frame, before
              // rotation/tone, a band of rows per copy. Normal playback never
              // reads pixels back here.
              HM_ASSIGN_OR_RETURN(
                  retained,
                  stitching::PublishRinkMaskInput(
                      config_file_,
                      description,
                      limits,
                      [&](uint32_t first_row, uint32_t rows, void* pixels, size_t row_bytes) -> absl::Status {
                        HM_RETURN_IF_ERROR(to_status(cudaMemcpy2DAsync(
                            pixels,
                            row_bytes,
                            static_cast<const char*>(original) + first_row * pitch,
                            pitch,
                            row_bytes,
                            rows,
                            cudaMemcpyDeviceToHost,
                            cuda_stream_)));
                        return to_status(cudaStreamSynchronize(cuda_stream_));
                      },
                      is_cancelled));
              frame.input_id = retained->id;
            } else {
              HM_ASSIGN_OR_RETURN(
                  retained,
                  report_for_rotation(
                      stitching::LoadRinkMaskInputForConfig(
                          config_file_,
                          saved_config,
                          hugin_generation,
                          identity.fingerprint,
                          canvas->width(),
                          canvas->height(),
                          is_cancelled)));
              if (retained->description.format != input_format)
                return report_calibration_failure(
                    absl::FailedPreconditionError(
                        "Retained rink-mask input precision changed; a selected-frame preparation pass is required"));
              frame = retained->description.frame;
              frame.expected_camera_fingerprint = mask_frame_.expected_camera_fingerprint;
            }
          }
          const bool reuse_input = retained.has_value() && !mask_preparation_;
          if (stitcher_rgb10_fp16_ || reuse_input)
            HM_RETURN_IF_ERROR(use_mask_canvas());
          if (reuse_input) {
            // High-bit live output conversion is already queued on this stream.
            // Its borrowed blend workspace can now hold the retained original;
            // the outgoing video surface remains untouched.
            void* target = stitcher_rgb10_fp16_ ? static_cast<void*>(current_high_bit_canvas->data_raw())
                                                : high_bit_field_mask_canvas_->data_raw();
            const size_t pitch =
                stitcher_rgb10_fp16_ ? current_high_bit_canvas->pitch() : high_bit_field_mask_canvas_->pitch();
            HM_RETURN_IF_ERROR(report_for_rotation(
                stitching::ReadRinkMaskInputRows(
                    *retained,
                    [&](uint32_t y, const void* row, size_t bytes) -> absl::Status {
                      HM_RETURN_IF_ERROR(to_status(cudaMemcpyAsync(
                          static_cast<char*>(target) + y * pitch, row, bytes, cudaMemcpyHostToDevice, cuda_stream_)));
                      return to_status(cudaStreamSynchronize(cuda_stream_));
                    },
                    is_cancelled)));
          }
          if (stitcher_rgb10_fp16_) {
            HM_RETURN_IF_ERROR(report_for_rotation(to_status(convertHalf4ToCalibrationRgba8(
                current_high_bit_canvas->data(),
                current_high_bit_canvas->pitch(),
                current_high_bit_canvas->width(),
                current_high_bit_canvas->height(),
                &high_bit_field_mask_canvas_params_,
                applied_post_stitch_rotation,
                cuda_stream_))));
          } else {
            HM_RETURN_IF_ERROR(report_for_rotation(apply_post_stitch_rotation(
                field_mask_surface, canvas->width(), canvas->height(), applied_post_stitch_rotation)));
          }
          HM_RETURN_IF_ERROR(report_for_rotation(to_status(cudaStreamSynchronize(cuda_stream_))));
          if (retained) {
            const auto elapsed = std::chrono::steady_clock::now() - input_started;
            const uint64_t raw_bytes = uint64_t(canvas->width()) * canvas->height() * (stitcher_rgb10_fp16_ ? 8 : 4);
            std::cout << "Rink-mask input " << (reuse_input ? "reload" : "capture") << ": format=" << input_format
                      << " raw-bytes=" << raw_bytes << " file-bytes=" << retained->file_bytes
                      << " elapsed-ms=" << std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count()
                      << "\n"
                      << std::flush;
            hm::ReportStepTiming(
                "calibration",
                reuse_input ? "mask-reload" : "mask-capture",
                elapsed,
                TO_STRING(
                    "format=" << input_format << " raw-bytes=" << raw_bytes << " file-bytes=" << retained->file_bytes));
          }
          const auto inference_started = std::chrono::steady_clock::now();
          absl::Status mask_status = stitching::create_field_mask(
              config_file_,
              field_mask_surface,
              output_generation,
              calibration_invalidation_id_,
              [this] { return calibration_cancelled_.load(std::memory_order_acquire); },
              output_authorization_id,
              frame,
              &rink_model_,
              emit_calibration_mask_fingerprint_ ? &published_mask_fingerprint_ : nullptr);
          std::cout << "Rink-mask inference/publication: elapsed-ms="
                    << std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - inference_started)
                           .count()
                    << " status=" << mask_status << "\n"
                    << std::flush;
          // A first eight-bit preparation uses the live surface for inference;
          // mark it rotated so the delivery path does not rotate it twice.
          if (!stitcher_rgb10_fp16_ && !reuse_input)
            live_surface_rotated = true;
          release_high_bit_field_mask_canvas();
          if (!mask_status.ok()) {
            if (absl::IsAborted(mask_status)) {
              // A newer live output generation owns publication. Keep this
              // generation latched while a control-plane worker waits for an
              // epoch change or rollback before retrying expensive inference.
              std::cout << "Field-mask publication superseded: " << mask_status << "\n" << std::flush;
              field_mask_publication_superseded_ = true;
              if (!field_mask_authority_monitor_)
                field_mask_authority_monitor_ = std::make_unique<stitching::FieldMaskPublicationAuthorityMonitor>();
              const absl::Status monitor_status =
                  field_mask_authority_monitor_->Watch(config_file_, output_generation, output_authorization_id);
              if (!monitor_status.ok())
                return report_calibration_failure(monitor_status);
            } else {
              std::cerr << "Failed to create field mask: " << mask_status << "\n" << std::flush;
              if (absl::IsCancelled(mask_status)) {
                return mask_status;
              }
              calibration_completion_reported_ = true;
              return report_calibration_failure(mask_status);
            }
          } else {
            field_mask_publication_superseded_ = false;
            field_mask_authority_monitor_.reset();
            mask_configured = true;
          }
        }
      }
      progress = one_pass_calibration_progress_plan(
          configured_during_run_,
          mask_configured,
          /*report_latched=*/progress.report,
          process_calibration_completion_latch.delivered(completion_scope));
      calibration_completion_ready_ = progress.complete;
    }
    if (one_pass_mode_ && calibration_completion_ready_ && !calibration_completion_reported_) {
      if (g_getenv("HM_TEST_SUPPRESS_STITCHING_CALIBRATION_COMPLETION")) {
        calibration_completion_reported_ = true;
        g_print("hmstitcher: suppressing calibration completion for lifecycle test\n");
      } else if (owner_element_) {
        auto* record = gst_structure_new(
            "hstream-stitching-calibration-complete",
            "output-generation",
            G_TYPE_STRING,
            output_generation.c_str(),
            "hugin-generation",
            G_TYPE_STRING,
            hugin_generation.c_str(),
            "calibration-scope",
            G_TYPE_STRING,
            completion_scope.c_str(),
            nullptr);
        if (emit_calibration_mask_fingerprint_)
          gst_structure_set(record, "mask-fingerprint", G_TYPE_STRING, published_mask_fingerprint_.c_str(), nullptr);
        const bool delivered =
            gst_element_post_message(owner_element_, gst_message_new_element(GST_OBJECT(owner_element_), record));
        if (delivered) {
          calibration_completion_reported_ = true;
          if (process_calibration_completion_latch.try_begin_delivery(completion_scope)) {
            if (calibrate_field_mask_)
              report_calibration_progress("rink-mask", "complete", "Ice surface calibration is ready");
            if (!mask_preparation_)
              report_calibration_progress("calibration", "complete", "Stitching calibration is complete");
            g_print("hmstitcher: one-pass stitching configuration complete\n");
            std::fflush(stdout);
            process_calibration_completion_latch.finish_delivery(completion_scope, /*delivered=*/true);
          }
        }
      }
    }

    if (one_pass_mode_ && field_mask_publication_superseded_) {
      // No frame can advertise this output generation until its corresponding
      // mask publication succeeds. The worker drops this batch and the existing
      // control-plane monitor waits for supersession/rollback without blocking
      // the property acknowledgment or emitting stale-mask preview pixels.
      return videoprep::runtime_output_pool_deferred_status("Waiting for rink-mask publication authority");
    }
    if (!stitcher_rgb10_fp16_ && !live_surface_rotated) {
      HM_RETURN_IF_ERROR(apply_post_stitch_rotation(
          logical_output_surface, canvas->width(), canvas->height(), applied_post_stitch_rotation));
    }

    if (layout_frame_) {
      gpu::Image image{
          logical_output_surface.dataptr(),
          nullptr,
          logical_output_surface.pitch(),
          0,
          int(canvas->width()),
          int(canvas->height()),
          high_bit_depth_output_ ? gpu::PixelFormat::kBgr10A2 : gpu::PixelFormat::kRgba8};
      std::optional<uint64_t> segment_time;
#ifndef HSTREAM_USE_HIP
      segment_time = scoreboard::SourceSegmentGameTime(reuse_frame_meta);
#endif
      layout_frame_->ObserveStitched(image, output_generation, reuse_frame_meta->buf_pts, segment_time, cuda_stream_);
    }

    if (!stitching::add_stitched_output_generation_meta(
            reuse_frame_meta,
            output_generation,
            output_authorization_id,
            output_scoreboard_property_value,
            hugin_generation,
            scoreboard_tone)) {
      return absl::ResourceExhaustedError("Could not attach the stitched-output generation to the output frame");
    }

    if (show_) {
      render("HM Stitcher (LEFT)", incoming_surface_left, cuda_stream_);
      render("HM Stitcher (RIGHT)", incoming_surface_right, cuda_stream_);
      render("HM Stitcher", logical_output_surface, cuda_stream_);
    }

    // render("canvas", output_params, cuda_stream_);
    ++out_surface->numFilled;
    // Both should have the same 'persistent_frame_meta'
    // TODO: Should we do this later under a batch meta lock?
    // ModifyBatchFrames frame_adder(batch_meta, remove_frame_metas);

    reuse_frame_meta->source_frame_width = reuse_frame_meta->pipeline_width = canvas->width();
    reuse_frame_meta->source_frame_height = reuse_frame_meta->pipeline_height = canvas->height();
    reuse_frame_meta->num_surfaces_per_frame = 1;
    // This transform reduces two input sources (left/right) into a single stitched stream.
    // Downstream elements (nvstreamdemux, perf measurement, sinks) route using `pad_index`/`batch_id`.
    // When we reuse the right frame meta, `pad_index` and `batch_id` would otherwise remain `1` and route the stitched
    // output to source 1 (often unlinked), resulting in a "gray box" / no visible output.
    //
    // Normalize all stitched output frames to the first stream (min pad index) and to the current output surface slot.
    const guint out_pad_index = std::min(frame_info_left.frame_meta->pad_index, frame_info_right.frame_meta->pad_index);
    reuse_frame_meta->pad_index = out_pad_index;
    reuse_frame_meta->batch_id = static_cast<guint>(out_surface_index);
    reuse_frame_meta->surface_index = 0;
    reuse_frame_meta->source_id = min_source_id;
#if defined(__aarch64__) && !defined(HSTREAM_USE_HIP)
    HM_RETURN_IF_ERROR(to_status(completion_fence.Synchronize()));
#endif
  }

  if (out_surface->numFilled) {
    // batch_meta->num_frames_in_batch /= 2;
    ModifyBatchFrames modifier(batch_meta, remove_frame_metas);
    // batch_meta->max_frames_in_batch /= 2;
    // batch_meta->frame_meta_pool->max_elements_in_pool /= 2;
    batch_meta->max_frames_in_batch = batch_meta->num_frames_in_batch;
    // assert(batch_meta->max_frames_in_batch); // make sure we didnt do too many times and make it 0
#if !defined(__aarch64__) || defined(HSTREAM_USE_HIP)
    HM_RETURN_IF_ERROR(to_status(completion_fence.Synchronize()));
#endif
  }
  if (log_batches_enabled()) {
    g_print(
        "hmstitcher batch out: surface batchSize=%u numFilled=%u frame_meta_count=%u frame_meta_list_len=%u\n",
        out_surface->batchSize,
        out_surface->numFilled,
        batch_meta->num_frames_in_batch,
        g_list_length(batch_meta->frame_meta_list));
  }
  // videoprep::videoprep_add_surface_meta(videoprep->out_gst_buf, out_surface->numFilled, videoprep->source_id);
  return absl::OkStatus();
}

} // namespace stitcher
} // namespace hm
