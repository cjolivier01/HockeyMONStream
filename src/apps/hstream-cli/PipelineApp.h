#pragma once

#include "hstream/src/apps/apps-common/deepstream_sources.h"

#include <gst/gst.h>
#include <gst/video/videooverlay.h>
#include <sys/select.h>
#include <termios.h>
#include <unistd.h>
#include <array>
#include <atomic>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "absl/status/status.h"
#include "absl/synchronization/mutex.h"
#include "hstream/src/apps/apps-common/PreviewRouteOwner.h"
#include "hstream/src/libs/scoreboard/GameTimeline.h"

// Application and common headers.
#include "ApplicationPreview.h"
#include "BrowserSession.h"
#include "InterruptRoute.h"
#include "ModelPreparation.h"
#include "PlaybackProgress.h"
#include "PlayerFrameScan.h"
#include "PreviewOverlayRuntime.h"
#include "TerminalProgressUi.h"
#include "WebRotationTransaction.h"
#include "configurator.h"
#include "deepstream_app.h"
#include "hstream/src/libs/common/pipeline_utils.h"

namespace hm::scoreboard {
class PausedLayoutFrame;
}

// Forward declarations for DeepStream types.
typedef struct _AppCtx AppCtx;
typedef struct _NvDsBatchMeta NvDsBatchMeta;
typedef struct _NvDsFrameMeta NvDsFrameMeta;
typedef struct _NvDsObjectMeta NvDsObjectMeta;
typedef struct _NvDsAppPerfStruct NvDsAppPerfStruct;
// typedef struct _NvDsFrameLatencyInfo NvDsFrameLatencyInfo;
struct NvDsDisplayMeta;

//------------------------------------------------------------------------------
// CleanupStack: a simple RAII container for cleanup callbacks.
//------------------------------------------------------------------------------
class CleanupStack {
 public:
  /**
   * @brief Adds a cleanup callback to the stack.
   *
   * @param cleanup A function to call during cleanup.
   */
  void push(std::function<void()> cleanup);

  /**
   * @brief Destructor that executes cleanup callbacks in reverse order.
   */
  ~CleanupStack();

 private:
  std::vector<std::function<void()>> cleanups_;
};

//------------------------------------------------------------------------------
// PipelineApplication: encapsulates global state and pipeline functions.
//------------------------------------------------------------------------------
class PipelineApplication {
 public:
  PipelineApplication();
  ~PipelineApplication();

  /**
   * @brief Main run function to initialize and execute the application.
   *
   * @param argc Argument count.
   * @param argv Argument vector.
   * @return absl::Status indicating success or error.
   */
  absl::Status run(int argc, char* argv[]);
  bool was_interrupted() const {
    return player_scan_interrupted_ || cintr_;
  }
  int64_t publication_start_ms() const {
    return start_time_ns_ / GST_MSECOND;
  }
  // Writes the readings the run kept as its scoreboard timeline and registers the file for publication. A run
  // that kept none writes nothing. For a run that ended well: a failed one publishes nothing.
  absl::Status write_scoreboard_timeline();
  // The run's result once its scoreboard timeline is dealt with, for main to close publication with. A run that
  // ended well and was not interrupted writes its timeline, and a write that fails is the run's failure. Any other
  // run writes none, as it publishes no archive, and keeps its result.
  absl::Status finish_scoreboard_timeline(const absl::Status& run);

  // Helper functions for pipeline initialization and execution.
  absl::Status initializeInstances(CleanupStack& cleanup_stack);
  absl::Status configureInstances(size_t stage_index, std::vector<std::shared_ptr<HmApp>>& app_contexts);
  absl::Status createPipelines(std::vector<std::shared_ptr<HmApp>>& app_contexts, CleanupStack& cleanup_stack);
  absl::Status createMainLoop(
      std::vector<std::shared_ptr<HmApp>>& app_contexts,
      std::map<int, guintptr>& windows,
      CleanupStack& cleanup_stack);
  absl::Status playPipelines(std::vector<std::shared_ptr<HmApp>>& app_contexts, CleanupStack& cleanup_stack);
  absl::Status waitForPipelinesStopped(std::vector<std::shared_ptr<HmApp>>& app_contexts) const;
  absl::Status stopPipeline(std::shared_ptr<HmApp> app_context) const;

 private:
  std::string failure_binding_, failure_invocation_;
  unsigned failure_generation_{};
  friend struct PipelineToneControlsTestAccess;
  friend struct PipelineSeekAdmissionTestAccess;
  friend struct PipelineSeekStepsTestAccess;
  friend struct PipelineScoreboardCornersTestAccess;
  friend struct PipelineScoreboardTimelineTestAccess;
  friend struct ApplicationSourcesCallersTestAccess;
  friend struct PipelineApplicationPreviewTestAccess;
  // A stage builds its graph again after a rink-mask preparation pass and at a player scan's wrap. Each context
  // that has stopped is then replaced by a new one, with the application's callbacks and its configuration loaded
  // again.
  absl::Status replace_stage_contexts(std::vector<std::shared_ptr<HmApp>>& app_contexts);
  // Callback and helper functions.
  static void all_bbox_generated(AppCtx* app_ctx, GstBuffer* buf, NvDsBatchMeta* batch_meta, guint index);
  static void _intr_handler(void* application, int signum);
  void handle_intr(int signum);
  void _intr_setup();
  static void perf_cb_static(gpointer context, NvDsAppPerfStruct* str);
  void perf_cb(gpointer context, NvDsAppPerfStruct* str);
  void record_timed_run_progress(uint64_t processed_ns);
  // Starts over the minute a timed run's no-progress watchdog gives, where the watchdog is armed: time in which
  // the run could not have played is none of that minute. It takes the timing's lock and no other, so a thread
  // that is not the loop's may call it: the thread of the application's own windows does, for its key R.
  void refresh_timed_run_watchdog();
  // The operator's pause and resume of the stage's pipelines by a key, and the one place that notes such a
  // pause for the no-progress watchdog. Two handlers call them: the keys p and r of the application's input,
  // on the loop's thread, and the keys P and R of a window the application made, on the thread its preview
  // has for that window's events, which is handed the two (ApplicationPreview.h). The pause is noted only
  // where pause_pipeline answered that a pipeline is paused, which it also answers for one that stood paused
  // already, whoever paused it. The resume forgets the note, whatever the pipelines make of the key, and
  // starts the minute over where there was a note to forget: a resume that ended no pause leaves the minute
  // as it was. Neither takes a lock of its own: the two handlers are not serialized against each other, as
  // they were not when each paused and resumed the pipelines itself. A note that their meeting, or anything
  // else, leaves over pipelines that play holds nothing: the loop's look forgets it.
  void pause_by_key();
  void resume_by_key();
  void request_timed_run_stop();
  // Bound a playback graph's cameras to the pairs its run holds, where the graph plays from its first pair.
  void bound_playback_frames(HmApp* app);
  // Every bounded graph of the current stage has delivered its last pair.
  bool bounded_playback_delivered();
  // A clip's length: its end less the run's start, each read to the nearest nanosecond. Zero for a run without a
  // clip: the bound, the stop and the clip's result ask here whether there is one, so that the readings the
  // length comes from also say whether there is a length.
  uint64_t clip_length_ns() const {
    return clip_end_time_nearest_ns_ > start_time_nearest_ns_ ? clip_end_time_nearest_ns_ - start_time_nearest_ns_ : 0;
  }
  uint64_t playback_horizon_ns(AppCtx* app_ctx) const;
  uint64_t observed_playback_position_ns(guint index);
  hm::PlaybackProgressMetrics collect_progress_metrics(AppCtx* app_ctx);
  std::string format_progress_status(const hm::PlaybackProgressMetrics& metrics) const;
  hm::TerminalProgressSnapshot make_terminal_progress_snapshot(
      AppCtx* app_ctx,
      NvDsAppPerfStruct* str,
      const hm::PlaybackProgressMetrics& metrics) const;
  hm::TerminalProgressGraphSnapshot build_progress_graph_snapshot(
      const std::vector<std::shared_ptr<HmApp>>& app_contexts) const;
  static gboolean check_for_interrupt_static(gpointer data);
  gboolean check_for_interrupt();
  // Starts the look for a stop request beside the stage's loop; playPipelines stops it when the loop returns.
  void start_stop_watch();
  static void changemode(int dir);
  void print_runtime_commands() const;
  bool read_stdin_char(char* out) const;
  bool read_runtime_command_line(std::string* line);
  bool handle_runtime_command_line(const std::string& line);
  void reset_playback_progress_rates(uint64_t generation);
  bool runtime_seek_is_local_render_only() const;
  bool seek_runtime(uint64_t target_ns, uint64_t generation);
  bool seek_runtime_relative(gint64 delta_ns, uint64_t generation);
  bool seek_runtime_impl(uint64_t target_ns, std::optional<gint64> relative_delta_ns, uint64_t generation);
  void advance_runtime_seek();
  bool set_render_window_runtime(guint64 window_id);
  bool set_preview_active_runtime(const std::string& channel, guint64 generation);
  bool set_preview_overlays_runtime(const hm::pipeline_internal::PreviewOverlayCommand& command);
  // Live player-analytics drawing selection. Targets whichever Program and
  // preview elements this graph actually built, so a selection cannot fail
  // wholesale because one preview channel is not in use.
  bool set_player_drawing_runtime(guint64 generation, guint layers);
  bool apply_player_drawing_layers(guint layers);
  guint current_player_drawing_layers() const;
  std::optional<std::string> current_scoreboard_position() const;
  bool apply_preview_overlay_state(
      const hm::pipeline_internal::PreviewOverlaySelection& selection,
      bool apply_sinks,
      std::optional<uint64_t> generation = std::nullopt);
  bool update_preview_overlay_producers();
  bool capture_preview_frame_runtime(const std::string& channel, const std::string& path);
  bool set_render_audio_muted_runtime(bool muted);
  bool inspect_pipeline_graph_runtime(uint64_t request_id, long expected_stage, uint64_t expected_generation);
  bool inspect_element_properties_runtime(
      uint64_t request_id,
      long expected_stage,
      uint64_t expected_generation,
      size_t app_index,
      const std::string& element_path);
  bool set_inspected_element_property_runtime(
      uint64_t request_id,
      long expected_stage,
      uint64_t expected_generation,
      size_t app_index,
      const std::string& element_path,
      const std::string& property_name,
      const std::string& value);
  bool set_element_property_runtime(
      const std::string& element_name,
      const std::string& property_name,
      const std::string& value);
  bool set_element_properties_runtime(
      const std::vector<std::tuple<std::string, std::string, std::string>>& assignments,
      std::string* failure_reason = nullptr,
      bool emit_legacy_ack = true);
  bool set_tone_controls_runtime(const std::string& line);
  struct PreparedRuntimeProperty {
    std::string original_value;
    std::string applied_value;
    std::optional<std::string> owned_file_path;
    std::optional<std::string> replay_file_contents;
    std::optional<std::string> replay_group;
  };
  bool prepare_runtime_property(
      const std::string& element_name,
      const std::string& property_name,
      const std::string& value,
      PreparedRuntimeProperty* prepared);
  void commit_runtime_property(
      const std::string& element_name,
      const std::string& property_name,
      const PreparedRuntimeProperty& prepared);
  bool reapply_runtime_properties();
  static gboolean event_thread_func_static(gpointer arg);
  gboolean event_thread_func();
  static gboolean handle_element_message_static(AppCtx* app_ctx, GstMessage* message);
  gboolean handle_element_message(AppCtx* app_ctx, GstMessage* message);
  // Takes a `hstream-scoreboard-reading` message on the thread that posts it, so that a reading posted as a run
  // stops, when no main loop reads the bus, is kept like any other.
  static gboolean keep_scoreboard_reading_static(AppCtx* app_ctx, GstMessage* message);
  void remember_scoreboard_selection(AppCtx* app_ctx, GstObject* source, const std::string& epoch);
  // Gives the stitcher the scoreboard corners the cropper takes during the run, by a selection or
  // by a command. A stitcher that tones the panorama leaves them untoned. They are recorded for
  // the stitcher a rebuild creates. Does nothing in a run whose launch would have given its
  // stitcher no corners. True where a running stitcher took them.
  bool give_stitcher_scoreboard_corners(AppCtx* app_ctx, const std::string& corners, bool update_epoch = false);
  // Records, for a rebuilt graph, the scoreboard corners an output epoch given to the stitcher carries as its
  // own: for the cropper, and for a stitcher that leaves the board untoned. Nothing for an epoch that carries
  // none, under which both keep the corners they have.
  void record_epoch_scoreboard_corners(AppCtx* app_ctx, const std::string& epoch);
  static void handle_bus_message_static(AppCtx* app_ctx, GstMessage* message);
  void handle_bus_message(AppCtx* app_ctx, GstMessage* message);
  bool try_complete_runtime_seek();
  void finish_runtime_seek(
      const char* status,
      const char* reason = nullptr,
      uint64_t achieved_position_ns = GST_CLOCK_TIME_NONE,
      uint64_t source_pts_ns = GST_CLOCK_TIME_NONE);
  static void handle_fatal_pipeline_error_static(AppCtx* app_ctx);
  void handle_fatal_pipeline_error(AppCtx* app_ctx);
  static gboolean should_defer_eos_static(AppCtx* app_ctx);
  gboolean should_defer_eos(AppCtx* app_ctx);
  static gboolean stitch_frame_completion_timeout_static(gpointer arg);
  gboolean stitch_frame_completion_timeout(long stage, uint64_t main_loop_generation);
  void cancel_stitch_frame_completion_timeout();
  static gboolean rewind_after_stitching_calibration_static(gpointer arg);
  gboolean rewind_after_stitching_calibration(long stage, uint64_t main_loop_generation);
  void cancel_stitch_frame_rewind(uint64_t main_loop_generation);
  void reset_playback_timing_state(long stage);
  bool stitching_calibration_blocks_playback_accounting() const;
  uint64_t initial_pipeline_position_ns(const HmApp* app_ctx) const;
  static gboolean overlay_graphics_static(AppCtx* app_ctx, GstBuffer* buf, NvDsBatchMeta* batch_meta, guint index);
  gboolean overlay_graphics(AppCtx* app_ctx, GstBuffer* buf, NvDsBatchMeta* batch_meta, guint index);
  static void observe_processed_output_static(AppCtx* app_ctx, const GstBuffer* buf, const NvDsBatchMeta* batch_meta);
  void observe_processed_output(AppCtx* app_ctx, const GstBuffer* buf, const NvDsBatchMeta* batch_meta);
  static gboolean recreate_pipeline_thread_func_static(gpointer arg);
  gboolean recreate_pipeline_thread_func(gpointer arg);
  gboolean recreate_pipeline_impl(
      AppCtx* app_ctx,
      bool calibration_restart,
      bool runtime_seek_restart,
      uint64_t runtime_seek_target_ns,
      uint64_t runtime_seek_generation,
      bool* topology_changed);
  struct RuntimeSeekRecreationResult {
    PipelineApplication* application{nullptr};
    AppCtx* app_ctx{nullptr};
    uint64_t generation{0};
    gboolean success{FALSE};
    bool topology_changed{false};
  };
  void runtime_seek_recreation_worker(AppCtx* app_ctx, uint64_t target_ns, uint64_t generation);
  gboolean seek_runtime_sources(AppCtx* app_ctx, uint64_t target_ns);
  void seed_runtime_playtracker(
      HmApp* app_ctx,
      uint64_t absolute_position_ns,
      const std::function<bool(const std::string&)>& apply_checkpoint = {});
  void position_initial_sources_if_ready(AppCtx* app_ctx);
  bool dispatch_runtime_seek_recreation_completion();
  gboolean complete_runtime_seek_recreation(RuntimeSeekRecreationResult result);
  std::shared_ptr<hm::scoreboard::PausedLayoutFrame> current_layout_frame(long stage) const;
  struct ReceiverRequest {
    uint64_t peer, operation, sequence;
  };
  bool publish_paused_layout_frame(uint64_t generation, std::optional<ReceiverRequest> request = {});
  // Before (true) and after (false) a process pause changes the pipelines' state.
  void pause_web_preview_transport(bool begin);
  // After a process resume that named the request which asked for it has made the pipelines play again.
  void acknowledge_web_preview_resume(uint64_t request, uint64_t generation);
  void announce_inspector_session_locked();
  void publish_inspector_topology();
  void begin_pipeline_recreation();
  void end_pipeline_recreation(bool topology_changed = false);
  static gboolean inject_stitching_calibration_error_static(gpointer arg);
  gboolean inject_stitching_calibration_error();
  absl::Status auto_focus_cameras(const std::vector<std::shared_ptr<HmApp>>& app_contexts) const;
  absl::Status configure_preview_overlay_producers(const std::vector<std::shared_ptr<HmApp>>& app_contexts);
  absl::Status configure_source_preview_sinks(
      const std::vector<std::shared_ptr<HmApp>>& app_contexts,
      bool sources_only = false,
      bool restarting_after_calibration = false);

 private:
  // std::vector<std::unique_ptr<HmApp>> app_ctx_;
  std::map<long, std::vector<std::shared_ptr<HmApp>>> stage_app_contexts_;
  std::map<long, std::map</*instance_number=*/int, guintptr>> stage_windows_;
  std::set<unsigned> checked_detector_gpus_;
  std::set<AppCtx*> one_pass_calibration_contexts_;

  long current_stage_{0};
  volatile sig_atomic_t cintr_;
  GMainLoop* main_loop_{nullptr};
  // Command-line options / configuration
  gchar** cfg_files_{nullptr};
  gchar* settings_overlay_{nullptr};
  gchar** input_uris_{nullptr};
  gchar** game_id_{nullptr};
  gchar** enable_sources_{nullptr};
  gchar** enable_sinks_{nullptr};
  // TODO: how to work this into multiple configs? Maybe prefix with cfg file number?
  std::vector<std::map<std::string, std::string>> pipeline_options_;
  std::vector<std::set<NvDsSourceType>> enabled_source_types_;
  std::vector<std::set<NvDsSinkType>> enabled_sink_types_;
  gboolean print_version_;
  gboolean show_;
  gboolean encode_job_{FALSE};
  gboolean require_telemetry_replay_{FALSE};
  gdouble show_stitching_scale_{-1};
  gdouble show_playtracker_scale_{-1};
  gdouble show_scaled_scale_{-1};
  gdouble show_render_scale_{-1};
  gint64 render_window_id_{0};
  gboolean headless_render_video_{FALSE};
  gboolean ui_preview_realtime_{FALSE};
  gboolean stitching_calibration_only_{FALSE};
  // Stitched frames through the detector into a fake sink, nothing downstream.
  gboolean benchmark_detection_{FALSE};
  gboolean benchmark_stitching_only_{FALSE};
  gboolean stitching_materialize_selected_frames_{FALSE};
  bool stitching_frames_materialized_{false};
  gboolean stitching_calibration_with_ice_mask_{FALSE};
  gchar* stitching_player_scan_output_{nullptr};
  gchar* stitching_player_scan_reference_{nullptr};
  gchar* stitching_player_scan_playback_start_{nullptr};
  gint stitching_player_scan_interval_ms_{500};
  gint stitching_player_scan_frame_count_{4};
  std::unique_ptr<hm::pipeline::PlayerFrameScan> player_frame_scan_;
  std::shared_ptr<hm::pipeline::PlayerFrameScanSession> player_scan_session_;
  bool player_scan_natural_eos_{false};
  gchar* int8_sample_output_{nullptr};
  gint int8_sample_count_{64};
  gint int8_sample_width_{1984};
  gint int8_sample_height_{736};
  std::unique_ptr<hm::application::FrameSampler> int8_frame_sampler_;
  bool player_scan_clean_completion_{false};
  volatile sig_atomic_t player_scan_interrupted_{false};
  std::vector<guint64> source_render_window_ids_;
  std::map<std::string, guint64> ui_preview_window_ids_;
  std::string initial_ui_preview_channel_{"program"};
  std::map<std::string, hm::application::PreviewChannel> ui_preview_channels_;
  hm::preview::RouteOwner preview_routes_;
  std::string web_preview_run_id_;
  std::string retained_web_preview_selection_;
  std::unique_ptr<hm::preview::BrowserSession> web_preview_;
  // The readings the play cropper posts in a run that keeps them (rink.scoreboard.readings.record). The
  // application holds them because a seek replaces the cropper, and writes them once when the run ends. Made
  // before the first graph and kept for the run: the cropper's thread appends to it.
  std::unique_ptr<hm::scoreboard::TimelineRecorder> scoreboard_timeline_;
  std::filesystem::path scoreboard_timeline_directory_;
  std::string scoreboard_timeline_game_id_;
  std::atomic<bool> scoreboard_timeline_refused_{false};
  absl::Status prepare_web_preview(HmApp& app);
  void publish_web_preview_capability();
  hm::pipeline_internal::PreviewOverlayRuntimeState preview_overlay_state_;
  bool preview_overlay_initialized_{false};
  // Last accepted live drawing selection, re-applied when the graph is
  // rebuilt so a seek or stage restart does not silently restore the
  // launch-time choice.
  std::optional<guint> player_drawing_layers_;
  std::optional<hm::tracking::CameraControlValues> web_camera_defaults_, web_camera_controls_;
  YAML::Node web_camera_base_;
  std::unique_ptr<hm::preview::WebRotationTransaction> web_rotation_;
  absl::Status initialize_web_rotation_controls();
  std::string web_rotation_block_reason(const hm::preview::RouteOwner::Session& session, bool mutation) const;
  absl::StatusOr<uint64_t> apply_web_rotation_controls(
      const hm::program::RotationControlValues& controls,
      const std::set<std::string>& changed,
      const std::optional<hm::preview::WebRotationTransaction::Authorization>& authorization);

  guint64 player_drawing_generation_{0};
  bool rink_map_preview_requested_{false};
  bool rink_map_preview_active_{false};
  std::vector<GstElement*> preview_overlay_producers_;
  std::atomic<unsigned> preview_overlay_probe_flags_{0};
  gdouble stitch_rotate_degrees_{0.0};
  gboolean stitch_rotate_degrees_set_{FALSE};
  gboolean show_bbox_text_;
  gboolean print_dependencies_version_;
  // Stop conditions. The time limit is time_limit_ns_, the class's last member.
  uint64_t clip_end_time_ns_{0};
  // The clip end and the start read to the nearest nanosecond, where clip_end_time_ns_ and start_time_ns_ are
  // cut at it: a run's length comes from these two, and it seeks and reports with the other two.
  uint64_t clip_end_time_nearest_ns_{0};
  uint64_t start_time_nearest_ns_{0};
  std::atomic<bool> clip_end_boundary_reached_{false};
  gboolean quit_;
  gboolean dump_pipeline_dot_;
  gboolean force_reconfigure_;
  gboolean clean_stitching_artifacts_{FALSE};
  gboolean clean_stitching_from_control_points_{FALSE};
  gchar* clean_stitching_expected_invalidation_id_{nullptr};
  gboolean progress_ui_enabled_{FALSE};
  gboolean progress_ui_graph_{TRUE};
  gboolean progress_ui_no_graph_{FALSE};
  gboolean progress_ui_no_capture_{FALSE};
  gint progress_ui_lines_{11};
  gint progress_ui_refresh_ms_{1000};
  gint progress_ui_start_threshold_{0};
  gint return_value_;
  guint num_input_uris_;
  gint override_gpu_id_{hm::Configurator::kUseConfigFileGpu};
  GMutex fps_lock_;
  gdouble fps_[MAX_SOURCE_BINS];
  gdouble fps_avg_[MAX_SOURCE_BINS];
  struct ProgressState {
    bool initialized{false};
    uint64_t total_video_ns{GST_CLOCK_TIME_NONE};
    hm::PlaybackRateEstimator rate_estimator;
  };
  std::map<int, ProgressState> progress_states_;
  std::map<long, std::map<int, hm::PlaybackProgressMetrics>> ui_progress_by_stage_;
  uint64_t playback_progress_generation_{0};
  uint64_t process_pause_generation_{0};
  std::vector<std::weak_ptr<HmApp>> process_clock_paused_;
  bool process_pause_active_{false};
  // The operator paused a pipeline of the stage with a key and has not resumed it with one since
  // (pause_by_key, resume_by_key). The loop's look reads it on the loop's thread, trusts it only while a
  // pipeline of the stage does not play and forgets it otherwise; the thread of the application's own
  // windows writes it for its keys.
  std::atomic<bool> key_pause_active_{false};
  std::unique_ptr<hm::TerminalProgressUi> progress_ui_;
  std::mutex playback_timing_mu_;
  std::chrono::steady_clock::time_point timed_run_last_progress_wall_;
  uint64_t timed_run_last_progress_ns_{GST_CLOCK_TIME_NONE};
  std::atomic<bool> timed_run_stop_requested_{false};
  // The preview and the windows, as the backend has them (ApplicationPreview.h). It holds what the
  // windows need: the display, their event thread and the lock the two share were members here.
  std::unique_ptr<hm::application::Preview> preview_;
  guint rrow_, rcol_, rcfg_;
  gboolean rrowsel_, selecting_;
  std::unique_ptr<std::thread> editor_thread_;
  uint64_t start_time_ns_{0};
  bool explicit_start_time_{false};
  bool playback_defaults_resolved_{false};
  enum class RinkMaskPreparation { kNone, kAlignment, kMask };
  RinkMaskPreparation rink_mask_preparation_{RinkMaskPreparation::kNone};
  bool rink_mask_preparation_complete_{false};
  bool rink_mask_alignment_prepared_{false};
  bool rink_mask_prepared_{false};
  uint64_t rink_mask_playback_restart_generation_{0};
  uint64_t rink_mask_position_ns_{0};
  int64_t stitch_frame_time_ns_{0};
  std::map<const AppCtx*, uint64_t> resolved_stitch_frame_positions_;
  std::string stitch_frame_time_override_config_value_;
  std::string published_calibration_owner_;
  bool stitch_frame_time_set_{false};
  bool stitch_frame_time_loaded_from_config_{false};
  std::set<const AppCtx*> stitch_frame_rewound_contexts_;
  std::set<const AppCtx*> stitch_frame_rewind_pending_contexts_;
  std::atomic<bool> stitch_frame_calibration_active_{false};
  std::atomic<bool> stitching_configure_only_active_{false};
  guint stitch_frame_rewind_source_id_{0};
  guint stitch_frame_completion_timeout_source_id_{0};
  bool stitch_frame_rewind_cancellation_requested_{false};
  bool stitch_frame_restart_awaiting_playing_{false};
  std::chrono::steady_clock::time_point stitch_frame_rewind_deadline_;
  // Timing records of the restart after calibration: when the completion was
  // accepted, and when the step now under way began.
  std::chrono::steady_clock::time_point stitch_frame_restart_began_;
  std::chrono::steady_clock::time_point stitch_frame_restart_step_began_;
  bool clean_only_eligible_context_seen_{false};
  bool clean_only_action_completed_{false};
  uint64_t main_loop_generation_{0};
  std::map<guint, hm::ObservedPlaybackProgress> observed_playback_by_instance_;
  bool runtime_command_active_{false};
  bool config_selection_active_{false};
  std::string runtime_command_buffer_;
  enum class RuntimeSeekPhase { kRecreating, kWaitingForFrame };
  struct RuntimeSeekPending {
    AppCtx* app_ctx{nullptr};
    GstElement* pipeline{nullptr};
    uint64_t generation{0};
    uint64_t target_ns{0};
    uint64_t first_frame_pts_ns{GST_CLOCK_TIME_NONE};
    RuntimeSeekPhase phase{RuntimeSeekPhase::kRecreating};
    std::chrono::steady_clock::time_point deadline;
    std::chrono::steady_clock::time_point started{std::chrono::steady_clock::now()};
  };
  std::optional<RuntimeSeekPending> runtime_seek_pending_;
  std::optional<hm::preview::WebPreviewSeekRequest> web_seek_pending_;
  std::thread runtime_seek_recreation_thread_;
  std::mutex runtime_seek_recreation_result_mu_;
  std::optional<RuntimeSeekRecreationResult> runtime_seek_recreation_result_;
  // Also read from the X event thread, which cannot inspect runtime_seek_pending_.
  std::atomic<bool> runtime_seek_blocks_pause_{false};
  std::atomic<bool> runtime_seek_recreation_active_{false};
  std::atomic<bool> pipeline_recreation_active_{false};
  std::mutex pipeline_access_mu_;
  uint64_t inspector_topology_generation_ ABSL_GUARDED_BY(pipeline_access_mu_){0};
  uint64_t last_tone_request_id_ ABSL_GUARDED_BY(pipeline_access_mu_){0};
  bool runtime_seek_recreation_timed_out_{false};
  bool runtime_seek_shutdown_requested_{false};
  std::atomic<uint64_t> runtime_seek_recovery_frame_generation_{0};
  struct RuntimePropertyOverride {
    std::string element_name;
    std::string property_name;
    std::string value;
    std::optional<std::string> replay_file_contents;
    std::optional<std::string> replay_group;
  };
  std::vector<RuntimePropertyOverride> runtime_property_overrides_;
  bool replaying_runtime_properties_{false};
  std::atomic<uint64_t> runtime_playback_offset_ns_{0};
  std::atomic<uint64_t> runtime_seek_frame_generation_{0};
  static constexpr const char* default_config_file_name_ = "configs/ds_hockey_app_config.yaml";
  static PipelineApplication* instance_;
  // SIGINT reaches handle_intr through this, from _intr_setup until the
  // destructor closes it.
  hm::InterruptRoute interrupt_route_{this, _intr_handler};
  // A bounded run's time limit as a length in nanoseconds, and zero for none. The command line gives it in
  // the backend's form (ApplicationStartup.h), and a clip end without a limit sets its watchdog here. It is
  // the last member so that it moved no other one when it took the place of a count of whole seconds.
  uint64_t time_limit_ns_{0};
};
