#include "dsfieldmask_lib.h"
#include "fieldmask_payload.h"
#include "hstream/src/libs/detection/RinkDetectionMask.h"
#include "hstream/src/gst-plugins/gst-fieldmask/fieldmask_payload.h"
#include "hstream/src/libs/common/PlotContext.h"
#include "hstream/src/libs/common/Status.h"
#include "hstream/src/libs/common/utils.h"
#include "hstream/src/libs/stitching/ConfigureStitching.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/StitchedOutputGenerationPayload.h"

#include "absl/status/status.h"

#include <opencv2/opencv.hpp>

#include <algorithm>
#include <cassert>
#include <filesystem>
#include <memory>
#include <optional>

#include <opencv2/core/types.hpp>
#include <stdio.h>
#include <stdlib.h>

#include "nvbufsurface.h"

namespace fs = std::filesystem;

#ifdef HAS_NVDS_CUSTOMUSERMETA
using FieldMaskPayload = hm::fieldmask::FieldMaskPayload;
#endif

struct DsFieldMaskCtx {
  DsFieldMaskInitParams initParams;
  size_t total_frame_count{0};
  cv::Mat detection_bit_mask;
  cv::Mat detection_u8_mask;
  cv::Point2f detection_mask_centroid;
  cv::Rect2i field_box;
  bool logged_mask_size_mismatch{false};
  std::string loaded_output_generation;
  std::string saved_hugin_generation;
  std::string loaded_output_authorization_id;
  std::optional<std::string> superseded_output_generation;
  std::string superseded_output_authorization_id;
  std::unique_ptr<hm::stitching::FieldMaskPublicationAuthorityMonitor> superseded_authority_monitor;
  std::string calibration_invalidation_id;
  std::optional<fs::file_time_type> required_mask_mtime;
  uintmax_t required_mask_size{0};
};

namespace {

void prune_detection_boxes(NvDsFrameMeta* frame_meta, const DsFieldMaskCtx* ctx, bool draw) {
  if (!frame_meta->obj_meta_list || !frame_meta->bInferDone) {
    return;
  }

  std::unique_ptr<hm::utils::PlotContext> plot_context;

  if (guint(ctx->detection_u8_mask.cols) != frame_meta->source_frame_width ||
      guint(ctx->detection_u8_mask.rows) != frame_meta->source_frame_height) {
    auto* ctx_mut = const_cast<DsFieldMaskCtx*>(ctx);
    if (!ctx_mut->logged_mask_size_mismatch) {
      ctx_mut->logged_mask_size_mismatch = true;
      g_printerr(
          "ds-fieldmask: detection mask size %dx%d does not match frame %ux%u; skipping prune\n",
          ctx->detection_u8_mask.cols,
          ctx->detection_u8_mask.rows,
          frame_meta->source_frame_width,
          frame_meta->source_frame_height);
    }
    return;
  }

  assert(frame_meta->pipeline_height);
  assert(frame_meta->pipeline_width);

  const float scale_height = float(frame_meta->source_frame_height) / frame_meta->pipeline_height;
  const float scale_width = float(frame_meta->source_frame_width) / frame_meta->pipeline_width;

  NvDsMetaList* l_next = nullptr;
  // static float max_y = 0;
  // static float max_x = 0;
  for (NvDsMetaList* l_obj = frame_meta->obj_meta_list; l_obj != NULL; l_obj = l_next) {
    l_next = l_obj->next;

    if (draw && !plot_context) {
      plot_context = std::make_unique<hm::utils::PlotContext>(frame_meta);
    }

    NvDsMetaList* remove_me{nullptr};
    NvDsObjectMeta* obj_meta = (NvDsObjectMeta*)(l_obj->data);
    NvBbox_Coords bbox_coords = obj_meta->detector_bbox_info.org_bbox_coords;
    if (bbox_coords.width <= 0.0F || bbox_coords.height <= 0.0F) {
      bbox_coords.left = obj_meta->rect_params.left;
      bbox_coords.top = obj_meta->rect_params.top;
      bbox_coords.width = obj_meta->rect_params.width;
      bbox_coords.height = obj_meta->rect_params.height;
    }
    const auto decision = hm::detection::EvaluateRinkDetection(
        ctx->detection_bit_mask, ctx->detection_u8_mask.size(), ctx->detection_mask_centroid,
        {bbox_coords.left, bbox_coords.top, bbox_coords.width, bbox_coords.height},
        {scale_width, scale_height}, ctx->initParams.raise_bbox_center_by_height_ratio,
        ctx->initParams.lower_bbox_bottom_by_height_ratio);
    if (plot_context) {
      plot_context->plot_circle(
          hm::Point{.x = decision.center.x, .y = decision.center.y},
          std::abs(decision.raised_center), std::max(1, std::abs(decision.raised_center) / 2),
          hm::utils::ColorRGB{0, 255, 0});
      plot_context->plot_circle(
          hm::Point{.x = decision.bottom.x, .y = decision.bottom.y},
          std::abs(decision.lowered_bottom), std::max(1, std::abs(decision.lowered_bottom) / 2),
          hm::utils::ColorRGB{255, 0, 0});
    }
    if (!decision.keep)
      remove_me = l_obj;
    if (remove_me) {
      nvds_remove_obj_meta_from_frame(frame_meta, obj_meta);
    }
  }
}
void attach_pruned_mask(NvDsFrameMeta* frame_meta, DsFieldMaskCtx* ctx, bool draw) {
  prune_detection_boxes(frame_meta, ctx, draw);
#ifdef HAS_NVDS_CUSTOMUSERMETA
  if (frame_meta && frame_meta->base_meta.batch_meta) {
    FieldMaskPayload::create_and_add<FieldMaskPayload>(
        frame_meta,
        ctx->detection_mask_centroid,
        ctx->field_box,
        ctx->detection_u8_mask,
        ctx->loaded_output_generation + ":" + ctx->loaded_output_authorization_id);
  }
#endif
  ++ctx->total_frame_count;
}
} // namespace

DsFieldMaskCtx* DsFieldMaskCtxInit(DsFieldMaskInitParams* initParams) {
  DsFieldMaskCtx* ctx = new DsFieldMaskCtx();
  ctx->initParams = *initParams;
  const char* calibration_invalidation_id = g_getenv("HSTREAM_CALIBRATION_INVALIDATION_ID");
  ctx->calibration_invalidation_id = calibration_invalidation_id ? calibration_invalidation_id : "";
  return ctx;
}

absl::Status DsFieldMaskProcessFrame(
    NvBufSurface* surface,
    size_t frame_index,
    NvDsFrameMeta* frame_meta,
    DsFieldMaskCtx* ctx,
    bool draw) {
  if (ctx->initParams.detection_mask_file.empty()) {
    if (ctx->initParams.require_existing_mask)
      return absl::FailedPreconditionError("Analysis requires a configured existing rink mask");
    // We are a No-op
    return absl::OkStatus();
  }
  if (std::filesystem::path(ctx->initParams.detection_mask_file).parent_path().filename() != "_hockeymon")
    return absl::InvalidArgumentError("Game rink masks must be inside _hockeymon");
  if (!frame_meta)
    return absl::InvalidArgumentError("Field-mask processing requires frame metadata");

  std::string output_generation;
  std::string output_authorization_id;
  std::string loaded_hugin_generation;
  if (const auto* payload = hm::stitching::find_stitched_output_generation_meta(frame_meta)) {
    output_generation = payload->generation();
    output_authorization_id = payload->authorization_id();
    loaded_hugin_generation = payload->hugin_generation();
  }
  if (ctx->total_frame_count > 0 && !ctx->loaded_output_generation.empty() && output_generation.empty()) {
    return absl::FailedPreconditionError("Stitched-output generation metadata disappeared after mask loading");
  }

  if (ctx->initParams.require_existing_mask) {
    if (output_generation.empty() || loaded_hugin_generation.empty())
      return absl::FailedPreconditionError("Analysis requires stitched-output generation metadata for rink pruning");
    const fs::path mask_path(ctx->initParams.detection_mask_file);
    std::error_code error;
    if (!fs::is_regular_file(mask_path, error) ||
        !fs::equivalent(mask_path, mask_path.parent_path() / "rink_mask_0.png", error))
      return absl::FailedPreconditionError("Analysis requires the existing generation-bound rink_mask_0.png");
    // The scan caches immutable mask pixels. Stat and authority checks catch
    // replacement without repeated PNG decode/packing on large native canvases.
    // The scan owner also binds the exact content hash at startup/completion.
    const auto mask_mtime = fs::last_write_time(mask_path, error);
    if (error)
      return absl::FailedPreconditionError("Could not inspect required rink mask: " + error.message());
    const auto mask_size = fs::file_size(mask_path, error);
    if (error)
      return absl::FailedPreconditionError("Could not inspect required rink mask: " + error.message());
    if (ctx->required_mask_mtime && (*ctx->required_mask_mtime != mask_mtime || ctx->required_mask_size != mask_size))
      return absl::FailedPreconditionError("Required rink mask changed during analysis");
    ctx->required_mask_mtime = mask_mtime;
    ctx->required_mask_size = mask_size;
    // Cancellation polling also takes the admission lock. A sampled frame must
    // wait for that metadata access, then validate the current authority; lock
    // contention neither invalidates the scan nor permits unvalidated pruning.
    HM_RETURN_IF_ERROR(
        hm::stitching::validate_field_mask_publication_authority(
            mask_path.parent_path().parent_path().string(), output_generation, output_authorization_id,
            /*wait=*/true));
  }

  // Only consider the mask "obsolete" if we've already loaded one but it no longer matches the current frame size.
  // On first frame, `detection_u8_mask` is empty and has (cols, rows) = (0, 0); treating that as obsolete would
  // unnecessarily regenerate the rink mask and block the whole pipeline.
  bool is_obsolete_detection_mask = false; // TODO: only check first frame
  if (!ctx->detection_u8_mask.empty() &&
      (guint(ctx->detection_u8_mask.cols) != frame_meta->source_frame_width ||
       guint(ctx->detection_u8_mask.rows) != frame_meta->source_frame_height)) {
    is_obsolete_detection_mask = true;
  }

  const bool output_generation_changed = output_generation != ctx->loaded_output_generation ||
      output_authorization_id != ctx->loaded_output_authorization_id;
  if (ctx->initParams.require_existing_mask &&
      (is_obsolete_detection_mask || (ctx->total_frame_count > 0 && output_generation_changed)))
    return absl::FailedPreconditionError(
        "Analysis stitched-output generation or dimensions changed after mask loading");
  if (ctx->superseded_output_generation.has_value() &&
      (*ctx->superseded_output_generation != output_generation ||
       ctx->superseded_output_authorization_id != output_authorization_id)) {
    ctx->superseded_output_generation.reset();
    ctx->superseded_output_authorization_id.clear();
    ctx->superseded_authority_monitor.reset();
  }
  if (ctx->detection_u8_mask.empty() || is_obsolete_detection_mask || output_generation_changed) {
    fs::path mask_path = ctx->initParams.detection_mask_file;
    const auto load_current_mask = [&]() {
      if (!output_generation.empty() && !loaded_hugin_generation.empty()) {
        return hm::stitching::load_field_mask_for_loaded_generation(
            mask_path.parent_path().parent_path().string(), output_generation, loaded_hugin_generation);
      }
      return hm::stitching::load_field_mask(mask_path.parent_path().parent_path().string(), output_generation);
    };
    if (ctx->superseded_output_generation.has_value()) {
      if (!ctx->superseded_authority_monitor)
        return absl::InternalError("Publication authority monitor is unavailable");
      const absl::Status authority = ctx->superseded_authority_monitor->status();
      if (absl::IsUnavailable(authority))
        return absl::OkStatus();
      HM_RETURN_IF_ERROR(authority);
      ctx->superseded_output_generation.reset();
      ctx->superseded_output_authorization_id.clear();
      ctx->superseded_authority_monitor.reset();
    }
    auto loaded_mask = load_current_mask();
    if (is_obsolete_detection_mask || !loaded_mask.ok()) {
      if (ctx->initParams.require_existing_mask)
        return loaded_mask.ok() ? absl::FailedPreconditionError("Required rink mask has obsolete dimensions")
                                : loaded_mask.status();
      if (!surface) {
        return absl::FailedPreconditionError("Cannot create field mask without an input surface");
      }
      assert(frame_index < surface->numFilled);
#ifdef __aarch64__
      hm::surface::EglSurfaceMapper egl_surface_mapper(surface, frame_index, /*read_only=*/true);
      HM_RETURN_IF_ERROR(hm::to_status(egl_surface_mapper.status()));
      hm::surface::Surface this_surface = egl_surface_mapper.get_surface();
#else
      hm::surface::Surface this_surface(&surface->surfaceList[frame_index]);
#endif
      const absl::Status created = hm::stitching::create_field_mask(
          mask_path.parent_path().parent_path().string(),
          this_surface,
          output_generation,
          ctx->calibration_invalidation_id,
          {},
          output_authorization_id);
      if (absl::IsAborted(created)) {
        ctx->superseded_output_generation = output_generation;
        ctx->superseded_output_authorization_id = output_authorization_id;
        if (!ctx->superseded_authority_monitor)
          ctx->superseded_authority_monitor = std::make_unique<hm::stitching::FieldMaskPublicationAuthorityMonitor>();
        HM_RETURN_IF_ERROR(ctx->superseded_authority_monitor->Watch(
            mask_path.parent_path().parent_path().string(), output_generation, output_authorization_id));
        return absl::OkStatus();
      }
      HM_RETURN_IF_ERROR(created);
      loaded_mask = load_current_mask();
    }
    HM_ASSIGN_OR_RETURN(ctx->detection_u8_mask, std::move(loaded_mask));
    if (ctx->initParams.require_existing_mask &&
        (ctx->detection_u8_mask.empty() || ctx->detection_u8_mask.type() != CV_8UC1 ||
         cv::countNonZero(ctx->detection_u8_mask) == 0))
      return absl::FailedPreconditionError("Analysis requires a nonempty CV_8UC1 rink mask with ice pixels");
    ctx->detection_mask_centroid = hm::detection::compute_centroid(ctx->detection_u8_mask, ctx->field_box);
    ctx->detection_bit_mask = hm::detection::convert_to_bit_mask(ctx->detection_u8_mask);
    ctx->loaded_output_generation = output_generation;
    ctx->loaded_output_authorization_id = output_authorization_id;
  }
  if (ctx->initParams.require_existing_mask &&
      (static_cast<guint>(ctx->detection_u8_mask.cols) != frame_meta->source_frame_width ||
       static_cast<guint>(ctx->detection_u8_mask.rows) != frame_meta->source_frame_height ||
       frame_meta->pipeline_width != frame_meta->source_frame_width ||
       frame_meta->pipeline_height != frame_meta->source_frame_height))
    return absl::FailedPreconditionError("Analysis rink-mask dimensions do not match the stitched frame");
  attach_pruned_mask(frame_meta, ctx, draw);
  return absl::OkStatus();
}

namespace {
// The live authorization pending in a game: the output it is for and its own
// name. Two empty strings where none is pending, or its owner has gone.
absl::StatusOr<std::pair<std::string, std::string>> PendingAuthorization(const fs::path& game) {
  const auto lock = hm::stitching::GameConfigTransactionLock::Acquire(game);
  if (!lock.ok())
    return lock.status();
  try {
    const YAML::Node saved = YAML::LoadFile((game / "_hockeymon" / "config.yaml").string());
    bool active = false;
    HM_ASSIGN_OR_RETURN(active, hm::stitching::live_stitched_output_authorization_is_active(saved));
    if (!active)
      return std::pair<std::string, std::string>();
    return std::pair<std::string, std::string>(
        saved["rink"]["stitched_output_pending_generation"].as<std::string>(),
        saved["rink"]["stitched_output_pending_authorization_id"].as<std::string>());
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError(
        std::string("Cannot read the game's pending output authorization: ") + error.what());
  }
}

// The mask saved for the output of a frame that carries no live authorization:
// ordinary playback of the output the game's mask is of. It is not read while
// a live authorization is pending for that same output, whose mask then has
// another owner. An authorization for another output does not hold it up: the
// desktop writes one as soon as its control is turned, which can be before the
// run's first frame is here, and the load refuses a saved mask that is not this
// output's. NVIDIA's reader takes such a frame. What is pending is read before
// the mask and after it, and the mask is taken where both reads say the same.
// Where they differ, an authorization was written while the mask was read, and
// it is read again.
absl::StatusOr<cv::Mat> LoadPlayedMask(
    const fs::path& game,
    const std::string& generation,
    const std::string& hugin_generation,
    const std::string& invalidation,
    const std::string& fingerprint) {
  std::pair<std::string, std::string> before, after;
  HM_ASSIGN_OR_RETURN(before, PendingAuthorization(game));
  for (int reads = 1;; ++reads) {
    if (before.first == generation)
      return absl::AbortedError("A live stitched-output authorization owns artifact publication");
    auto mask = hm::stitching::load_field_mask_for_loaded_generation(
        game.string(), generation, hugin_generation, invalidation, fingerprint);
    if (!mask.ok())
      return mask;
    HM_ASSIGN_OR_RETURN(after, PendingAuthorization(game));
    if (after == before)
      return mask;
    if (reads == 4)
      return absl::AbortedError("Live stitched-output authorizations kept changing while the saved rink mask was read");
    before = std::move(after);
  }
}
} // namespace

absl::Status DsFieldMaskProcessSavedFrame(NvDsFrameMeta* frame, DsFieldMaskCtx* ctx) {
  if (!ctx || !ctx->initParams.require_existing_mask || !frame || !frame->base_meta.batch_meta)
    return absl::InvalidArgumentError("Saved rink pruning requires a frame and an existing-mask context");
  const auto* id = hm::stitching::find_stitched_output_generation_meta(frame);
  if (!id || id->generation().empty() || id->hugin_generation().empty())
    return absl::FailedPreconditionError("Saved rink pruning requires the stitched calibration generation");

  // Playback owns the loaded calibration. Validate and load once per exact
  // generation; an immutable analysis scan independently rechecks each sample.
  // A mask is its output's: the stitcher makes none for the output whose mask
  // is the saved one, whatever authorization it is given that output under. A
  // frame of the output this context holds the mask of takes that mask, and
  // the game is not read for it. The desktop asks for the angle the completed
  // output has without an authorization, and can have authorized the next
  // change by the time such a frame is here.
  if (ctx->detection_u8_mask.empty() || id->generation() != ctx->loaded_output_generation ||
      id->hugin_generation() != ctx->saved_hugin_generation) {
    const fs::path path(ctx->initParams.detection_mask_file);
    if (path.filename() != "rink_mask_0.png" || path.parent_path().filename() != "_hockeymon")
      return absl::InvalidArgumentError("Saved rink pruning requires the game-private rink_mask_0.png");
    const fs::path game = path.parent_path().parent_path();
    // The fingerprint names the mask a restart from calibration selected,
    // which is the first this context loads. A live rotation's is another file.
    const std::string fingerprint =
        ctx->detection_u8_mask.empty() ? ctx->initParams.expected_mask_fingerprint : std::string();
    // This is a load: the context's first, or the first of another output. A
    // frame that carries a live authorization left the stitcher after that
    // authorization published the frame's own mask, and the publication
    // retired it: the mask saved for the frame's generation is the frame's,
    // whatever is pending by now. A frame without one is ordinary playback.
    cv::Mat mask;
    HM_ASSIGN_OR_RETURN(
        mask,
        id->authorization_id().empty()
            ? LoadPlayedMask(
                  game, id->generation(), id->hugin_generation(), ctx->calibration_invalidation_id, fingerprint)
            : hm::stitching::load_field_mask_for_loaded_generation(
                  game.string(),
                  id->generation(),
                  id->hugin_generation(),
                  ctx->calibration_invalidation_id,
                  fingerprint));
    if (mask.empty() || mask.type() != CV_8UC1 || cv::countNonZero(mask) == 0)
      return absl::FailedPreconditionError("Saved rink mask must contain ice pixels");
    if (frame->source_frame_width != static_cast<guint>(mask.cols) ||
        frame->source_frame_height != static_cast<guint>(mask.rows))
      return absl::FailedPreconditionError("Saved rink-mask dimensions do not match the stitched frame");
    cv::Rect field_box;
    const auto centroid = hm::detection::compute_centroid(mask, field_box);
    auto packed = hm::detection::convert_to_bit_mask(mask);
    ctx->detection_mask_centroid = centroid;
    ctx->field_box = field_box;
    ctx->detection_bit_mask = std::move(packed);
    ctx->detection_u8_mask = std::move(mask);
    ctx->loaded_output_generation = id->generation();
    ctx->saved_hugin_generation = id->hugin_generation();
  }
  // What is attached names the frame's own epoch.
  ctx->loaded_output_authorization_id = id->authorization_id();
  if (frame->source_frame_width != static_cast<guint>(ctx->detection_u8_mask.cols) ||
      frame->source_frame_height != static_cast<guint>(ctx->detection_u8_mask.rows) ||
      frame->pipeline_width != frame->source_frame_width || frame->pipeline_height != frame->source_frame_height)
    return absl::FailedPreconditionError("Saved rink-mask dimensions do not match the stitched frame");
  attach_pruned_mask(frame, ctx, false);
  return absl::OkStatus();
}

void DsFieldMaskCtxDeinit(DsFieldMaskCtx* ctx) {
  if (ctx) {
    delete ctx;
  }
}
