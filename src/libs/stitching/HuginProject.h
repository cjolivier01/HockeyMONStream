#pragma once

#include <array>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "hstream/src/libs/stitching/FeatureMatcher.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/HomographyMaps.h"
#include "hstream/src/libs/stitching/PanoramaCrop.h"
#include "hstream/src/libs/stitching/PanoramaRender.h"

namespace hm::stitching {

// Hard-seam generation is a diagnostic fallback and must be explicitly opted
// into with HM_ALLOW_HARD_SEAM_FALLBACK=1.
bool hard_seam_fallback_enabled();

class HuginProject {
 public:
  // Additive multi-frame calibrations can contain tens of thousands of points.
  static constexpr size_t kMaximumProjectBytes = 64ULL * 1024 * 1024;
  // Reads only a stable regular file, allocating its actual size within the cap.
  static absl::StatusOr<std::string> ReadProject(const std::filesystem::path& path);

  // Legacy remaps address pixels of their representative PNGs. Inspect only
  // the 33-byte PNG headers so this also works during saved-preview admission.
  static std::optional<StitchSourceSizes> ReadSourceImageSizes(const std::filesystem::path& artifact_directory);
  // The same from descriptors of the two stills, for a caller that has pinned
  // them. The descriptors stay open and their offsets do not move.
  static std::optional<StitchSourceSizes> ReadSourceImageSizes(int left_descriptor, int right_descriptor);

  static absl::Status CheckSavedRecordingGeometry(const std::filesystem::path& game, const YAML::Node& config);
  static absl::Status CheckSavedRecordingGeometry(
      const std::filesystem::path& game,
      const YAML::Node& config,
      const std::optional<StitchSourceSizes>& calibrated);

  class ArtifactLock {
   public:
    ~ArtifactLock();
    ArtifactLock(const ArtifactLock&) = delete;
    ArtifactLock& operator=(const ArtifactLock&) = delete;

   private:
    friend class HuginProject;
    explicit ArtifactLock(int descriptor) : descriptor_(descriptor) {}
    int descriptor_{-1};
  };

  struct CameraPose {
    double roll;
    double pitch;
    double yaw;
  };

  struct CanvasProvenance {
    bool display_oriented{false};
    std::optional<StitchSourceSizes> source_sizes;
    size_t max_output_width{0};
    size_t max_canvas_dimension{0};
    size_t source_canvas_width{0};
    size_t source_canvas_height{0};
    size_t canvas_width{0};
    size_t canvas_height{0};
    bool max_output_width_applied{false};
    bool max_canvas_dimension_applied{false};
    std::optional<MappingBackend> mapping_backend;
    std::optional<StitchProjection> projection;
    std::optional<std::vector<double>> projection_parameters;
    std::optional<StitchProjectionFraming> projection_framing;
    std::optional<ControlPointMatcher> control_point_matcher;
    std::optional<ControlPointResolution> control_point_resolution;
    std::optional<ControlPointFiltering> control_point_filtering;
    std::optional<ControlPointSelection> control_point_selection;
    std::optional<std::string> akaze_calibration_fingerprint;
    std::optional<StitchCameraSelection> camera;
    std::string calibration_frame_selection_fingerprint;
    std::string calibration_frame_diagnostics;
    std::string manual_control_point_fingerprint;
  };

  struct Options {
    bool display_oriented{false};
    using ProgressCallback =
        std::function<void(const std::string& stage, const std::string& status, const std::string& message)>;
    using LevelingSelectionCallback = std::function<absl::StatusOr<std::optional<std::array<double, 3>>>(
        const std::filesystem::path& staging_directory,
        const StitchProjectionFraming& published_framing)>;

    double horizontal_fov{127.2};
    double vertical_fov{95.0};
    std::string camera_configuration{"gopro-mission-1"};
    StitchInputLens input_lens;
    StitchInputCameras input_cameras;
    std::optional<std::array<StitchCameraOptics, 2>> ordered_input_cameras;
    std::optional<size_t> max_canvas_dimension;
    std::optional<size_t> max_output_width;
    // Required: callers must set this from the resolved configuration. Left
    // engaged so a forgotten assignment is a visible SuperPoint value rather
    // than an indeterminate one; it is not the shipped default, which lives in
    // configs/baseline.yaml.
    ControlPointMatcher control_point_matcher{ControlPointMatcher::kSuperPointLightGlue};
    ControlPointResolution control_point_resolution{ControlPointResolution::kNative};
    ControlPointFiltering control_point_filtering;
    ControlPointSelection control_point_selection{ControlPointSelection::kLegacy};
    std::string calibration_frame_selection_fingerprint;
    std::string calibration_frame_diagnostics;
    std::string manual_control_point_fingerprint;
    MappingBackend mapping_backend{MappingBackend::kNona};
    // Required: callers set this from the resolved stitching.canvas_renderer.
    // Left engaged with the reference renderer so a forgotten assignment runs
    // nona and enblend, which the timing records show, rather than an
    // indeterminate one; it is not the shipped default, which lives in
    // configs/baseline.yaml.
    CanvasRenderer canvas_renderer{CanvasRenderer::kHugin};
    bool run_autooptimizer{true};
    std::optional<StitchProjection> projection;
    std::vector<double> projection_parameters;
    StitchProjectionFraming projection_framing;
    std::string expected_invalidation_id;
    std::optional<StitchingBackendChoices> expected_backend_choices;
    AkazeMatchingCalibration akaze_calibration;
    ProgressCallback progress;
    // Called once the candidate's geometric alignment has succeeded. Failures
    // after this boundary are canvas, seam, validation, or publication errors
    // and must not be hidden by trying a different sampled frame.
    std::function<void()> alignment_complete;
    // Optional interactive boundary used by the desktop configuration flow.
    // It runs after alignment and an initial projection have succeeded, but
    // before the full-resolution maps, seam and panorama are rendered.
    // nullopt keeps the configured rotation; a value replaces it.
    LevelingSelectionCallback select_leveling;
    // Runs after leveling, before maps, against the final projected geometry.
    std::function<absl::StatusOr<StitchProjectionFraming>(const std::filesystem::path&, const StitchProjectionFraming&)>
        select_crop;
    // The caller can reuse saved geometry and apply operator paint before the
    // crop is installed. Called with the stitch artifact lock already held.
    std::function<absl::StatusOr<PanoramaCropContent>(const std::filesystem::path&, const cv::Mat&)> analyze_crop;
    // The pixels of left_image and right_image, from a solve that still holds
    // the frames it encoded them from: each as cv::imwrite was given it, 8-bit
    // BGR or BGRA or 16-bit BGR. The in-process renderer takes them instead of
    // decoding the two files. Left empty, it decodes the files.
    std::array<cv::Mat, 2> image_pixels;
    // Set by a solve whose left_image and right_image are still being written
    // when it calls Configure. The two files may then be absent or incomplete
    // until await_images returns OK. Configure calls it, from the calling
    // thread, before anything opens them (a leveling or crop prompt, nona, a
    // renderer that was not given image_pixels, publication). It also calls
    // it before every return without a published generation, one that
    // precedes its staging directory as well as one that removes it, so
    // nothing is writing the images once Configure has returned. It may be
    // called any number of times and gives the same answer. Where Configure
    // needs the images, what it returns other than OK ends Configure with
    // that status; on the way out of an attempt that has failed already, the
    // attempt's own status stands. It must not throw: one of those calls is
    // made while Configure cleans up.
    std::function<absl::Status()> await_images;
    // Stand-ins for the two files until then: each a PNG with the header and
    // the EXIF of its image and no pixels, which is all pto_gen and
    // autooptimiser read of an image. Once the images are complete, pto_gen is
    // asked again with them. If it then writes another project, or failed on
    // the stand-ins, or an image cannot be given its stand-in's time, nothing
    // of the attempt is kept and Configure starts again from the complete
    // images, as without stand-ins. Left empty, Configure waits for the images
    // before it does anything else.
    std::array<std::filesystem::path, 2> image_stand_ins;
    // left_image and right_image are scratch files of the caller's own: no
    // one else names them. Configure then puts each into its staging
    // directory, and so into the generation it publishes, as a second name of
    // the same file where the file system has hard links, instead of a copy.
    // It removes the caller's name of such a file itself, before it
    // publishes: a published file has one name, and nothing changes it once
    // the transaction that published it has released the stitch lock. Until
    // then the caller's names stay, for a pass that is given up and for an
    // attempt that ends earlier, and what is left of them when Configure has
    // returned is the caller's to remove. Left false, or where a link cannot
    // be made, it copies: a retained input belongs to its bundle and must not
    // come to share a file with a generation.
    bool images_are_scratch{false};
    // Polled from several threads at once while the maps, seam and panorama are rendered: by the
    // in-process renderer's workers and writers, and for nona's two processes. It must be safe
    // to call concurrently.
    std::function<bool()> is_cancelled;
    // Ordered camera inputs pinned by the capture graph, checked under the final config lock.
    std::string expected_camera_fingerprint;
  };

  struct ReframeOptions {
    bool review_saved_view{false};
    std::string expected_source_generation;
    StitchProjection projection{StitchProjection::kGeneralPanini};
    std::vector<double> projection_parameters;
    StitchProjectionFraming projection_framing;
    // Required, as Options::canvas_renderer is: the renderer of the edited view.
    // It is today's setting, not the one the source generation was made with.
    CanvasRenderer canvas_renderer{CanvasRenderer::kHugin};
    std::optional<size_t> max_canvas_dimension;
    std::optional<size_t> max_output_width;
    Options::ProgressCallback progress;
    Options::LevelingSelectionCallback select_leveling;
    decltype(Options::select_crop) select_crop;
    decltype(Options::analyze_crop) analyze_crop;
    // Called from several threads at once during the render, as Options::is_cancelled is.
    std::function<bool()> is_cancelled;
    // Both callbacks run with artifact -> config locks already held. They
    // must not reacquire either lock. Source validation runs before staging
    // and again immediately before publication, including cancellation/retry.
    std::function<absl::Status()> validate_source;
    // Called with the fully rendered, validated staging directory. Return a
    // complete calibration config with pending rink work and no reframe intent.
    std::function<
        absl::StatusOr<std::string>(const std::filesystem::path& staging, const StitchProjectionFraming& framing)>
        build_config;
  };

  // Pure helpers exposed for focused contract tests.
  // Hugin d/e are pixel offsets from the image center. Reject runaway solves
  // before accepting alignment or asking the operator to mark calibrated rays.
  // Missing offsets mean zero; linked offsets use the referenced image's pixels.
  static absl::Status ValidateLensCenters(const std::string& pto, bool* runaway = nullptr);

  static absl::StatusOr<std::string> InsertControlPoints(
      const std::string& pto,
      const std::vector<FeatureMatch>& matches,
      size_t minimum_control_points = kMinimumCalibrationControlPoints);
  static absl::StatusOr<std::pair<size_t, size_t>> ParseCanvasSize(const std::string& pto);
  static absl::StatusOr<int> ParseProjection(const std::string& pto);
  static absl::StatusOr<double> ParseHorizontalFov(const std::string& pto);
  static absl::StatusOr<CameraPose> ParseCameraPose(const std::string& pto, size_t image_index);

  // Resolves the configured Hugin override, then /usr/bin, then PATH. Shared
  // with the desktop preview so calibration and preview use the same tool.
  static absl::StatusOr<std::string> ResolveExecutable(
      const std::string& override_name,
      const std::string& executable_name);

  // Builds the exact pano_modify argument list used to apply projection and
  // framing, shared with the desktop leveling preview. Auto crop starts with a full canvas here. The content crop is
  // applied after leveling, before generating the maps.
  static absl::StatusOr<std::vector<std::string>> ProjectionPanoModifyArguments(
      StitchProjection projection,
      const std::vector<double>& projection_parameters,
      const StitchProjectionFraming& projection_framing,
      const std::string& output_path,
      const std::string& input_path);

  // Rewrites autooptimiser_out.pto to the selected Nona/Hugin projection in an
  // unpublished staging directory before mapping TIFF generation.
  static absl::Status ApplyProjection(
      const std::filesystem::path& staging_directory,
      StitchProjection projection,
      const std::function<bool()>& is_cancelled = {});
  static absl::Status ApplyProjection(
      const std::filesystem::path& staging_directory,
      StitchProjection projection,
      const std::vector<double>& projection_parameters,
      const std::function<bool()>& is_cancelled = {});
  static absl::Status ApplyProjection(
      const std::filesystem::path& staging_directory,
      StitchProjection projection,
      const std::vector<double>& projection_parameters,
      const StitchProjectionFraming& projection_framing,
      const std::function<bool()>& is_cancelled = {});

  // Normalize freshly generated private nona coordinate maps to each RGBA
  // placement rectangle. Preserve the original uint16 values without resizing.
  static absl::Status NormalizeNonaCoordinateMaps(const std::filesystem::path& staging_directory);

  // Convert enblend's explicitly positioned grayscale TIFF mask into the
  // canonical PNG canvas. Preserve retained pixels, extend cropped borders,
  // and clip at most one excess right/bottom pixel from TIFF placement rounding.
  static absl::Status NormalizeEnblendMask(
      const std::filesystem::path& mask_path,
      const std::filesystem::path& seam_path,
      int canvas_width,
      int canvas_height);

  // Validate a two-camera enblend seam and expand any pixel-offset crop to the
  // full mapping canvas expected by hm-cupano.
  static absl::Status ValidateAndNormalizeSeam(
      const std::filesystem::path& seam_path,
      int canvas_width,
      int canvas_height);
  static absl::Status ValidateAndNormalizeSeam(
      const std::filesystem::path& seam_path,
      int native_canvas_width,
      int native_canvas_height,
      int effective_canvas_width,
      int effective_canvas_height);
  static absl::Status ValidateAndNormalizeSeam(
      const std::filesystem::path& seam_path,
      int native_canvas_width,
      int native_canvas_height,
      int effective_canvas_width,
      int effective_canvas_height,
      double scale);
  // ValidateAndNormalizeSeam for a seam whose layout needs it: an offset, or a
  // size other than the canvas. A seam that already fills the canvas is left
  // undecoded, for a caller that checks its pixels with
  // ValidateSeamForConfiguredArtifacts on the private copy it loads.
  static absl::Status NormalizeSeamLayout(const std::filesystem::path& seam_path, int canvas_width, int canvas_height);
  // How many seams this process has decoded to check them. Tests only.
  static uint64_t SeamDecodesForTesting();
  static absl::Status ValidateSeamLayout(
      const std::filesystem::path& seam_path,
      int native_canvas_width,
      int native_canvas_height,
      int effective_canvas_width,
      int effective_canvas_height);
  static absl::Status ValidateSeamForConfiguredArtifacts(
      const std::filesystem::path& seam_path,
      int native_canvas_width,
      int native_canvas_height,
      int effective_canvas_width,
      int effective_canvas_height);

  // The caller must hold the artifact lock for the published crop's maps.
  static absl::Status RepairCroppedSeam(
      const std::filesystem::path& seam_path,
      int effective_canvas_width,
      int effective_canvas_height,
      double scale);

  // The validation Configure and Reframe run on a staged generation before they
  // publish it, exposed for its contract tests. With `rendered` holding what an
  // in-process render encoded the staged maps and seam from, the coordinate
  // pairs and the seam labels are checked on those images and the staged files
  // by their headers and tags, the two placement files by their first row and
  // last strip as well; HM_STITCH_VALIDATE_STAGED_FILES=1 also decodes the
  // files, which then have to equal the images. Without the images, or once
  // they have been reset because they do not describe the staged placement,
  // every check decodes the files. They are also reset when the staged seam
  // does not fill the canvas, which a render's own always does: that seam is
  // decoded from its file, after the coordinate pairs were checked on the
  // images. The rules and their statuses are the same.
  static absl::Status ValidateStagedRender(
      const std::filesystem::path& staging,
      std::optional<PanoramaRendered>* rendered,
      const std::function<bool()>& is_cancelled = {});

  // HM_STITCH_VALIDATE_STAGED_FILES, HM_STITCH_HANDOFF and
  // HM_STITCH_VERIFY_HANDOFF are diagnostic switches in the environment: "0"
  // or "1", and `unset` when the variable is unset or empty. Any other value
  // is an InvalidArgument error that names the variable, so that a comparison
  // run with a mistyped value fails instead of passing without having
  // compared anything. Configure and Reframe refuse such a value of any of
  // the three, and an unknown HM_STITCH_ARTIFACT_FORMAT, where they begin:
  // before anything is solved and before the operator's dialogs, for every
  // NONA solve and reframe whose renderer is the in-process one. An Auto Crop
  // solve is refused too, although nona and enblend render it. A solve or a
  // reframe whose renderer is nona and enblend, and a solve with an OpenCV
  // mapping backend, never read the four.
  static absl::StatusOr<bool> DiagnosticSwitch(const char* name, bool unset);

  // Asks Configure and Reframe, called on this thread while the object lives,
  // to offer the images of the render they publish (OfferRenderedImages
  // below). The stitcher holds one around its own configure and reframe calls,
  // because its next load takes the images. Any other caller (a web job's
  // saved-view edit, stitching-replay) publishes without one and keeps
  // nothing, so a process that never runs a stitcher load holds no rendered
  // images after it.
  class RenderedImagesRequest {
   public:
    RenderedImagesRequest();
    ~RenderedImagesRequest();
    RenderedImagesRequest(const RenderedImagesRequest&) = delete;
    RenderedImagesRequest& operator=(const RenderedImagesRequest&) = delete;
  };

  // The first stitcher load after an in-process render takes the renderer's
  // images instead of decoding the files it has just published. For a caller
  // that holds a RenderedImagesRequest, Configure and Reframe offer what a
  // published render's maps and seam were encoded from, under the logical id
  // and fingerprint of the generation they published; one offer is kept for
  // the process, and every render through them withdraws it, whoever called.
  // TakeRenderedImages hands the images out once, to a loader that holds
  // the artifact lock and has found the published sidecar naming that id and
  // fingerprint with its bindings unchanged
  // (stitch_artifact_bound_identity_locked): nobody has published, rolled back
  // or replaced a file since. WithdrawRenderedImages releases an offer nobody
  // took: the stitcher's load calls it when it returns, whatever it loaded
  // from, so the images are not kept until the next render.
  // HM_STITCH_HANDOFF=0 in the environment keeps nothing, so that every load
  // decodes the published files.
  static void OfferRenderedImages(
      const std::string& generation_id,
      const std::string& fingerprint,
      PanoramaRendered images);
  static bool HasRenderedImages(const std::string& generation_id, const std::string& fingerprint);
  static std::shared_ptr<const PanoramaRendered> TakeRenderedImages(
      const std::string& generation_id,
      const std::string& fingerprint);
  static void WithdrawRenderedImages();

  // Builds all Hugin products in a private same-filesystem directory and only
  // publishes them into game_dir after every required mapping has validated.
  // An owned solve publishes matching complete calibration state and pending
  // rink-mask work in the same transaction, independently of later segmentation.
  static absl::Status Configure(
      const std::filesystem::path& game_dir,
      const std::vector<FeatureMatch>& matches,
      const Options& options);

  // As above, but consume immutable, run-private synchronized images. The
  // images are copied into and published with the locked Hugin generation, so
  // concurrent calibrations cannot pair one run's matches with another run's
  // public left.png/right.png files.
  static absl::Status Configure(
      const std::filesystem::path& game_dir,
      const std::filesystem::path& left_image,
      const std::filesystem::path& right_image,
      const std::vector<FeatureMatch>& matches,
      const Options& options);

  // Reprojects a published NONA solve without extracting frames, matching, or
  // optimizing. The existing generation remains authoritative until maps and
  // config commit together. Requires AUTO canvas for legacy capped projects.
  static absl::Status Reframe(const std::filesystem::path& game_dir, const ReframeOptions& options);

  // Checks that reprojecting applied only the requested shared view rotation:
  // source image geometry and control points stay fixed, and both camera poses
  // receive the same rotation within Hugin's serialization precision.
  static absl::Status ValidateReframeAlignment(
      const std::string& source_pto,
      const std::string& reframed_pto,
      const std::array<double, 3>& published_rotation,
      const std::array<double, 3>& desired_rotation);

  // Transactionally republishes one validated experiment generation into a
  // game directory. The destination receives a fresh generation identity;
  // no feature matching, optimization, mapping, or seam generation is rerun.
  static absl::Status PromoteArtifacts(
      const std::filesystem::path& experiment_game_dir,
      const std::filesystem::path& game_dir);

  // Promotes the artifact generation and publishes the selected config/rink
  // invalidation under the same artifact/config locks. The durable artifact
  // journal uses the expected config contents to finish or roll back an
  // interrupted selection as one generation. The source is a read-only locked
  // snapshot: its owner and artifacts are preserved, and pending source
  // transactions must be recovered by their owner before selection can proceed.
  // With destination_retry, a busy destination can be tried again before
  // staging. No source lock is held between attempts.
  static absl::Status PromoteArtifactsAndConfig(
      const std::filesystem::path& experiment_game_dir,
      const std::filesystem::path& game_dir,
      const std::function<absl::StatusOr<std::string>()>& build_config,
      hm::game_operation::Asking* destination_retry = nullptr);

  // Recover an interrupted durable publication before opening the flat Hugin
  // artifact set from game_dir.
  static absl::Status Recover(const std::filesystem::path& game_dir);

  // Recover and retain the publication lock while a caller decodes the flat
  // artifact set. This prevents a concurrent calibration from exposing a
  // mixed generation to ControlMasks readers.
  // With wait=false, return Unavailable if a stitch/config/rink lock is held.
  static absl::StatusOr<std::unique_ptr<ArtifactLock>> RecoverAndLock(
      const std::filesystem::path& game_dir,
      bool wait = true);

  // Identifies the currently published flat Hugin generation. The supplied
  // lock must still be held so every artifact belongs to one generation.
  static absl::StatusOr<std::string> GenerationId(const std::filesystem::path& game_dir, const ArtifactLock& lock);

  // Reads constraint and canvas metadata published with newer mapping generations.
  // Callers decide the migration policy for a missing legacy provenance file.
  static absl::StatusOr<std::optional<CanvasProvenance>> ReadCanvasProvenance(
      const std::filesystem::path& game_dir,
      const ArtifactLock& lock);
  // As above for callers holding the shared artifact lock through another
  // lock wrapper (for example CanvasConstraintArtifactLock). Does not lock.
  static absl::StatusOr<std::optional<CanvasProvenance>> ReadCanvasProvenanceLocked(
      const std::filesystem::path& game_dir);

  // Reads an already pinned flat staging/snapshot bundle. Does not add _hockeymon.
  static absl::StatusOr<std::optional<CanvasProvenance>> ReadCanvasProvenanceAtDirectory(
      const std::filesystem::path& directory);

 private:
  // One pass of Configure. `stand_ins_refused` is set when the pass ends
  // because the stand-ins of Options::image_stand_ins did not serve.
  static absl::Status ConfigureOnce(
      const std::filesystem::path& game_dir,
      const std::filesystem::path& left_image,
      const std::filesystem::path& right_image,
      const std::vector<FeatureMatch>& matches,
      const Options& options,
      bool* stand_ins_refused);
};

} // namespace hm::stitching
