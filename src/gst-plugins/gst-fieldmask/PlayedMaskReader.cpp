#include "PlayedMaskReader.h"

#include <opencv2/core.hpp>

#include <filesystem>
#include <string>
#include <utility>

#include "PlayedMaskLoad.h"
#include "dsfieldmask_ctx.h"
#include "hstream/src/libs/common/Status.h"
#include "hstream/src/libs/detection/RinkDetectionMask.h"
#include "hstream/src/libs/stitching/ConfigureStitching.h"
#include "hstream/src/libs/stitching/StitchedOutputGenerationPayload.h"

namespace fs = std::filesystem;

namespace hm::fieldmask {

absl::Status ProcessPlayedFrame(NvDsFrameMeta* frame, DsFieldMaskCtx* ctx) {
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
    // The fingerprint names the mask a restart from calibration selected. It
    // is asked of the first mask this context loads for ordinary playback. A
    // live rotation's mask is another file, and so is the first mask of a run
    // that was turned to another output before its first pair. A run turned
    // away and back before its first pair has the launch's own mask as its
    // first, with nothing published. Either first frame carries the
    // authorization it was turned under, and its mask is loaded by generation
    // and owner without the fingerprint.
    const std::string fingerprint = ctx->detection_u8_mask.empty() && id->authorization_id().empty()
        ? ctx->initParams.expected_mask_fingerprint
        : std::string();
    // This is a load: the context's first, or the first of another output. A
    // frame that carries a live authorization left the stitcher under it.
    // Where that authorization turned the run to another output, it published
    // that output's mask first, and the publication retired it. Where it
    // turned the run back to the output whose mask is the saved one, no mask
    // was made and nothing was published. Either way the mask saved for the
    // frame's generation is the frame's, whatever is pending by now. A frame
    // without an authorization is ordinary playback.
    cv::Mat mask;
    HM_ASSIGN_OR_RETURN(
        mask,
        id->authorization_id().empty()
            ? hm::fieldmask::LoadPlayedMask(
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
  // The context holds this frame's mask under the frame's own names now, and
  // the shared reader loads only for names its context does not hold: it
  // checks the frame's size against the mask, prunes the frame's detections
  // and attaches the rink. Its own load is the one playback had before an
  // output could be turned during a run. Nothing reaches it from here, and no
  // product and no test runs it now. Called without this fill it loads again
  // at each changed authorization and refuses a frame without one beside any
  // pending authorization. It stays because NVIDIA's plugin compiles its
  // file, and goes with the next change that may alter the plugin.
  return DsFieldMaskProcessSavedFrame(frame, ctx);
}

} // namespace hm::fieldmask
