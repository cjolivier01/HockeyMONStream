#pragma once

#include "absl/status/statusor.h"
#include "absl/strings/match.h"

#include "yaml-cpp/yaml.h"

#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "hstream/src/apps/apps-common/deepstream_sources.h"
#include "hstream/src/libs/common/filesystem.h"
#include "hstream/src/libs/common/pipeline_utils.h"
#include "hstream/src/libs/stitching/CalibrationFailure.h"
#include "hstream/src/libs/stitching/CalibrationPlaylists.h"
#include "hstream/src/libs/stitching/ConfigureStitching.h"
#include "hstream/src/libs/stitching/Orientation.h"
#include "hstream/src/libs/stitching/RinkSegmentation.h"
#include "hstream/src/libs/stitching/VideoDiscovery.h"

struct NvDsConfig;
struct NvDsPipeline;

namespace hm {
class ScopedStepTimer;
namespace stitching {
struct StitchingBackendChoices;
}
namespace configurator_internal {

struct AutomaticHighBitDepthDecision {
  bool enabled{false};
  size_t source_count{0};
  size_t unknown_source_count{0};
  unsigned int minimum_source_bit_depth{0};
};

struct RenderSinkDimensions {
  long width{0};
  long height{0};
};

AutomaticHighBitDepthDecision decide_automatic_high_bit_depth(
    const std::vector<std::optional<unsigned int>>& source_bit_depths);
std::optional<RenderSinkDimensions> scaled_render_sink_dimensions(const YAML::Node& pipeline, double show_render_scale);

bool bitrate_density_greater(
    uint64_t candidate_numerator,
    uint64_t candidate_denominator,
    uint64_t selected_numerator,
    uint64_t selected_denominator);

using stitching::ExplicitStitchingVideoSelection;
using stitching::generated_camera_roles_expired;
using stitching::refresh_generated_camera_roles;
using stitching::saved_camera_roles_are_current;
using stitching::select_explicit_stitching_videos;
using stitching::validate_mixed_explicit_auto_playlists;
absl::StatusOr<std::optional<std::filesystem::path>> preserve_existing_archive_work_file(
    const std::filesystem::path& output_path);
absl::StatusOr<std::filesystem::path> reserve_unique_archive_work_file(
    const std::filesystem::path& configured_path,
    const std::string& run_id,
    bool managed = false);
std::filesystem::path archive_work_owner_lock_path(const std::filesystem::path& work_path);
absl::StatusOr<int> acquire_archive_work_owner_lock(const std::filesystem::path& work_path);
absl::StatusOr<int> acquire_archive_output_lock(const std::filesystem::path& configured_path);
absl::Status claim_unique_archive_output_path(
    std::map<std::string, std::string>& claimed_paths,
    const std::filesystem::path& configured_path,
    const std::string& sink_name);
absl::StatusOr<std::vector<std::filesystem::path>> recover_stale_archive_work_files(
    const std::filesystem::path& configured_path);
absl::Status remove_archive_entry_if_owned_for_test(
    const std::filesystem::path& path,
    uintmax_t expected_device,
    uintmax_t expected_inode);
absl::StatusOr<double> effective_stitch_output_rotation(const YAML::Node& config);
bool hmstitcher_owns_stitching_cleanup(const YAML::Node& config);
std::vector<std::optional<std::string>> enabled_source_video_paths(const YAML::Node& pipeline);
using ConfigLeafRanks = std::map<std::string, int>;
absl::StatusOr<YAML::Node> build_effective_playtracker_config(
    const YAML::Node& effective_config,
    const ConfigLeafRanks& canonical_value_ranks,
    int native_base_rank,
    const YAML::Node& base_playtracker_config);

} // namespace configurator_internal

class Configurator {
  friend struct ConfiguratorTestAccess;

 public:
  static constexpr int kUseConfigFileGpu = -1;

  Configurator(
      const std::string& game_id,
      const std::string& config_root_dir,
      int override_gpu_id,
      bool clean_only = false);
  virtual ~Configurator();
  absl::StatusOr<YAML::Node> load_config();
  // Where the application's YAML is, which is one of the places a game's file reference is looked for. A
  // launch says it before configure(), so that load_config() asks for a game's play-tracker file where the
  // launch later looks for it.
  void set_application_config_directory(const std::filesystem::path& directory) {
    application_config_directory_ = directory;
  }

  virtual absl::Status configure();

  bool underlay_config(const std::string& node_name, const std::string& filename);
  bool overlay_config(const std::string& node_name, const std::string& filename);
  // Root-level one-run settings, distinct from structural app pipeline files.
  absl::Status apply_settings_overlay(const std::filesystem::path& path);

  absl::Status apply_config_options(const std::map<std::string, std::string>& options);
  absl::Status apply_config_item(const std::string& key, const std::string& value);
  absl::Status prepare_stitching_benchmark();

  void set_encode_job(bool enabled) {
    encode_job_ = enabled;
  }

  // Translate canonical baseline/user/game/CLI settings into the native
  // pipeline properties that currently implement those features.
  absl::Status apply_supported_baseline_mappings();

  absl::StatusOr<std::optional<YAML::Node>> load_private_config();
  absl::Status save_private_config(
      const YAML::Node& private_config,
      const std::string& expected_invalidation_id = {},
      bool remove_canvas_artifacts = false);
  absl::Status validate_clean_generation(const std::string& expected_owner, bool edit_reference) const;
  absl::Status validate_clean_playback_start(bool explicit_start, uint64_t start_ns) const;
  absl::Status persist_stitch_frame_time_override(const std::string& normalized_stitch_frame_time);
  absl::Status persist_effective_stitching_backend_choices(
      const std::string& expected_invalidation_id = {},
      std::optional<uint64_t> playback_start_ns = std::nullopt,
      const std::optional<std::string>& replaced_owner = std::nullopt);
  absl::StatusOr<bool> reconcile_stitch_frame_time_override(
      const std::string& normalized_stitch_frame_time,
      const std::string& expected_invalidation_id = {});
  // The standalone cleaner's reference edit. It has rules of its own, so it is a function of its own.
  absl::StatusOr<bool> reconcile_clean_stitch_frame_time(
      const std::string& normalized_stitch_frame_time,
      const std::string& expected_invalidation_id);

  static std::filesystem::path get_game_dir(const std::string& game_id);
  static std::filesystem::path get_private_config_file_name(const std::string& game_id);

  template <typename T_ENUM>
  std::vector<size_t> enable_sections(
      const std::string& section_prefix,
      const std::string& enum_field_name,
      const std::set<T_ENUM>& enable_field_values,
      bool disable_others,
      const std::string& return_id_label);

  // return vector of source id's
  std::vector<size_t> enable_source_types(const std::set<NvDsSourceType>& source_enums, bool disable_others);
  size_t disable_source_types(const std::set<NvDsSourceType>& source_enums);

  const YAML::Node& config() const {
    return config_;
  }
  const YAML::Node& game_private_config() const {
    return private_config_;
  }
  // Detached snapshots of the loaded layers and the full resolved launch YAML.
  YAML::Node recording_configuration() const;

  bool stitching_calibration_required() const {
    return stitching_calibration_required_;
  }
  // A separate configure-only graph also consumes calibration pairs, without a one-pass playback restart.
  bool uses_calibration_position() const {
    return stitching_calibration_required_ || stitching_matcher_model_required_;
  }
  // Project the actual completed native configuration without loading files,
  // changing preferences or provisioning models.
  absl::StatusOr<stitching::failure::Context> calibration_failure_context(bool calibration_only) const;
  const std::string& stitching_calibration_start_stage() const {
    return stitching_calibration_start_stage_;
  }
  // A preceding bounded preparation already reported calibration completion.
  // Call only after complete_configuration has revalidated the published mask.
  absl::Status accept_prepared_rink_mask() {
    if (rink_mask_required_ || stitching_matcher_model_required_ ||
        (stitching_calibration_required_ && stitching_calibration_start_stage_ != "rink-mask"))
      return absl::AbortedError("Calibration changed after rink mask preparation");
    stitching_calibration_required_ = false;
    return absl::OkStatus();
  }
  bool rink_mask_required() const {
    return rink_mask_required_;
  }
  bool stitching_matcher_model_required() const {
    return stitching_matcher_model_required_;
  }
  const std::string& active_stitching_invalidation_id() const {
    return active_stitching_invalidation_id_;
  }
  // Whether this launch's stitcher leaves the scoreboard's corners untoned: it stitches in high
  // bit depth and so tones the panorama, a reading layout is in use, and the board is read in the
  // panorama and not from a camera of its own. The launch gives such a stitcher the corners the
  // play cropper starts with. Corners selected during the run are for the application to give it.
  bool stitcher_leaves_scoreboard_untoned() const {
    return scoreboard_readings_enabled_ && stitcher_leaves_scoreboard_untoned_;
  }
  void enable_edited_scoreboard_readings() {
    scoreboard_readings_enabled_ = true;
  }
  // rink.scoreboard.readings.record in a launch of a game that reads a board: the directory the run writes its
  // scoreboard timeline in, the managed run's or the game's working output, and the most it keeps of readings.
  // Empty and zero for a launch that keeps none.
  const std::filesystem::path& scoreboard_timeline_directory() const {
    return scoreboard_timeline_directory_;
  }
  uint64_t scoreboard_timeline_bytes() const {
    return scoreboard_timeline_bytes_;
  }
  const std::string& game_id() const {
    return game_id_;
  }

  absl::Status complete_configuration(
      bool force,
      bool clean_stitching_artifacts = false,
      bool clean_stitching_from_control_points = false,
      const std::string& clean_expected_invalidation_id = {},
      bool show_render_sink = false,
      double show_render_scale = -1.0,
      const std::filesystem::path& pipeline_config_dir = {},
      bool stitching_calibration_only = false,
      std::optional<uint64_t> playback_start_ns = std::nullopt);

  absl::Status prepare_initial_pipeline_position(
      NvDsPipeline& pipeline,
      const NvDsConfig& config,
      uint64_t start_time_ns);
  absl::Status post_config_pipeline(NvDsPipeline& pipeline, const NvDsConfig& config, uint64_t start_time_ns);

  absl::StatusOr<bool> does_need_stitching(const std::string& game_dir) const;

  absl::Status load_sub_configs(
      const std::string& parent_node_name,
      const std::vector<std::string>& allowed_prefixes,
      const std::string& config_path);

 private:
  absl::Status configure_program_watch(YAML::Node& pipeline);
  absl::Status configure_encode_job(YAML::Node& pipeline, bool stitching_calibration_only);
  absl::Status configure_job_telemetry(YAML::Node& pipeline, bool stitching_calibration_only);
  bool encode_job_{false};
  bool require_saved_stitching_{false};
  absl::Status save_private_config_with_backend_claim(
      const YAML::Node& private_config,
      const std::string& expected_invalidation_id,
      bool remove_canvas_artifacts,
      const stitching::StitchingBackendChoices* backend_choices,
      std::optional<uint64_t> playback_start_ns = std::nullopt,
      const std::optional<std::string>& replaced_owner = std::nullopt);
  absl::Status ensure_user_config_snapshot();
  std::filesystem::path resolved_game_dir();
  void record_explicit_overlay(const YAML::Node& overlay, const std::string& prefix, int rank);
  int explicit_value_rank(const std::string& path) const;
  absl::Status apply_gpu_memory_profile(
      YAML::Node& pipeline,
      std::optional<uint64_t> detected_total_memory_bytes = std::nullopt);
  absl::Status map_stitch_max_output_width();
  absl::Status resolve_effective_stitching_camera(bool force_video_discovery);
  absl::Status reconcile_selected_frame_count_override(
      const std::string& expected_invalidation_id,
      std::string* changed_invalidation_id = nullptr);

  // Refactoring helpers to keep complete_configuration() readable
  void apply_gpu_override(YAML::Node& pipeline);
  absl::Status setup_stitcher_and_masks(
      YAML::Node& pipeline,
      const std::filesystem::path& game_dir,
      bool force,
      bool& has_hmstitcher);
  absl::Status finalize_rink_mask_input_precision(YAML::Node& pipeline);
  absl::Status map_common_config_keys();
  absl::Status materialize_playtracker_config(
      YAML::Node& pipeline,
      const std::filesystem::path& game_dir,
      const std::filesystem::path& pipeline_config_dir);
  absl::Status invalidate_rotation_dependent_cache_if_needed(const std::filesystem::path& game_dir);
  absl::Status invalidate_canvas_dependent_cache_if_needed(const std::filesystem::path& game_dir);
  absl::StatusOr<stitching::LockedStitchingArtifacts> lock_current_stitching_artifacts(
      const std::filesystem::path& game_dir,
      size_t max_output_width);
  void clear_materialized_scoreboard_perspective();
  absl::Status apply_scoreboard_perspective(YAML::Node& pipeline);
  absl::Status gather_stitching_videos(
      const std::filesystem::path& game_dir,
      bool force,
      std::vector<std::string>& left_files,
      std::vector<std::string>& right_files,
      YAML::Node& offsets);
  absl::Status apply_frame_offsets_and_sizes(
      const std::vector<std::string>& left_files,
      const std::vector<std::string>& right_files,
      const YAML::Node& offsets,
      size_t& ww,
      size_t& hh,
      size_t& area,
      YAML::Node& pipeline);
  std::tuple<long, long> cap_playcropper_output(long width, long height) const;
  absl::Status set_output_dimensions(
      YAML::Node& pipeline,
      bool is_camera_source,
      const std::map<int, YAML::Node>& camera_sources,
      const std::vector<std::string>& left_files,
      const std::vector<std::string>& right_files,
      bool has_hmstitcher,
      const std::filesystem::path& game_dir,
      size_t& ww,
      size_t& hh,
      size_t& area,
      size_t& num_video_sources);
  void configure_audio(
      YAML::Node& pipeline,
      const std::vector<std::string>& left_files,
      const std::vector<std::string>& right_files,
      size_t& num_video_sources);
  absl::Status configure_archive_codecs(YAML::Node& pipeline) const;
  absl::Status configure_encode_file_outputs(YAML::Node& pipeline, const std::vector<std::string>& source_video_paths)
      const;
  // `timing`, where given, is the caller's record of this step. Its detail
  // says how the precision was decided: forced, header, or probed N for the N
  // chapters the discoverer was asked about. No record when no stitcher runs.
  absl::Status configure_source_bit_depth(
      YAML::Node& pipeline,
      const std::vector<std::optional<std::string>>& source_video_paths,
      bool stitching_calibration_only,
      hm::ScopedStepTimer* timing = nullptr);
  absl::Status configure_stitching_calibration_archive_name(YAML::Node& pipeline);
  void log_enabled_bins(const YAML::Node& pipeline) const;

  std::string file_maybe_in_game_dir(const std::string& basename);
  YAML::Node merge_nodes(const YAML::Node& base, const YAML::Node& overlay, bool warn_if_key_not_in_dest);

  YAML::Node auto_config(YAML::Node&& config);

  const bool clean_only_;
  const std::string game_id_;
  const std::string config_root_dir_;
  std::filesystem::path application_config_directory_;
  const int override_gpu_id_;

  // The fully-realzied merged config
  YAML::Node config_;
  YAML::Node recording_config_layers_;
  YAML::Node recording_config_documents_;
  // Bundled baseline plus the user overlay, before per-game values. This is
  // the lower layer used to decide whether a game must persist an explicit
  // zero/nonzero override.
  YAML::Node lower_layer_config_;
  // Leaf-path provenance: user=1, game=2, CLI=3. Structural app YAML is not
  // recorded, and bundled baseline is implicit rank 0.
  std::map<std::string, int> explicit_value_ranks_;
  std::optional<YAML::Node> user_config_snapshot_;
  std::filesystem::path user_config_snapshot_path_;
  std::optional<std::filesystem::path> resolved_game_dir_;
  YAML::Node private_config_;
  YAML::Node persisted_private_config_;
  std::optional<stitching::ValidatedStitchingArtifacts> validated_stitching_artifacts_;
  std::string active_stitching_invalidation_id_;
  std::string stitching_calibration_start_stage_;
  bool stitching_calibration_required_{false};
  bool rink_mask_required_{false};
  std::optional<std::string> retained_rink_mask_input_format_;
  bool retained_rink_mask_skip_pending_{false};
  bool stitching_matcher_model_required_{false};
  bool scoreboard_readings_enabled_{false};
  std::filesystem::path scoreboard_timeline_directory_;
  uint64_t scoreboard_timeline_bytes_{0};
  bool stitcher_leaves_scoreboard_untoned_{false};
  bool scoreboard_perspective_materialized_from_rink_{false};
  bool loaded_generated_stitching_backend_choices_{false};
  mutable std::map<std::string, int> archive_lock_fds_;
  mutable std::map<std::string, int> archive_work_lock_fds_;
  mutable std::map<std::string, std::filesystem::path> archive_run_paths_;
  std::map<std::string, int> playtracker_runtime_lock_fds_;

  bool set_stream_offsets_{false};
  // Test seam. Where set, it stands in for creating the rink model's session
  // when gather_stitching_videos infers camera roles, so that a test can take
  // a start through an inference without the model.
  std::function<absl::StatusOr<stitching::RinkOrientationInference>()> create_rink_inference_for_test_;
};

template <typename T_ENUM>
inline std::vector<size_t> Configurator::enable_sections(
    const std::string& section_prefix,
    const std::string& enum_field_name,
    const std::set<T_ENUM>& enable_field_values,
    bool disable_others,
    const std::string& return_id_label) {
  if (enable_field_values.empty()) {
    return {};
  }
  std::vector<size_t> enabled_ids;
  YAML::Node pipeline = config_["pipeline"];
  if (!pipeline.IsDefined()) {
    return enabled_ids;
  }
  for (auto kv : pipeline) {
    std::string key = kv.first.as<std::string>();
    if (absl::StartsWith(key, section_prefix)) {
      YAML::Node section_node = kv.second;
      constexpr int kInvalid = std::numeric_limits<int>::max();
      const T_ENUM type = static_cast<T_ENUM>(get_node_value(section_node, enum_field_name, kInvalid));
      if (static_cast<int>(type) == kInvalid) {
        std::cerr << "Entry has no type" << std::endl;
        continue;
      }
      if (enable_field_values.count(type)) {
        section_node["enable"] = "1";
        if (!has_node(section_node, return_id_label, /*non_null=*/true)) {
          std::cerr << "No " << return_id_label << " in enabled " << section_prefix << " section: " << key << std::endl;
          enabled_ids.emplace_back(std::numeric_limits<size_t>::max());
        } else {
          enabled_ids.emplace_back(section_node[return_id_label].as<int>());
        }
      } else if (disable_others) {
        section_node["enable"] = "0";
      }
      // std::cout << "\n" << key << ":\n" << section_node << "\n" << std::endl;
    }
  }
  return enabled_ids;
}

} // namespace hm
