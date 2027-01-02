#pragma once

#include "src/apps/hstream-ui/ProgramJobDialog.h"

#include "hstream/src/libs/common/GameOperationOwner.h"
#include "hstream/src/libs/stitching/CalibrationFailureProtocol.h"
#include "src/apps/hstream-ui/ApplicationIdentity.h"
#include "src/apps/hstream-ui/BackendOptions.h"
#include "src/apps/hstream-ui/DetectorOptions.h"
#include "src/apps/hstream-ui/SavedCalibrationState.h"
#include "src/apps/hstream-ui/ScoreboardTeamsDialog.h"
#include "src/apps/hstream-ui/SourceCameraPlayer.h"

#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDoubleSpinBox>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QRadioButton>
#include <QtWidgets/QSlider>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QTextEdit>
#include <QtWidgets/QTimeEdit>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QWidget>

#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QPointer>
#include <QtCore/QProcess>
#include <QtCore/QStringList>

#include <yaml-cpp/yaml.h>

#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/LiveRotationConfigOwner.h"
#include "hstream/src/libs/stitching/VideoLensMetadata.h"

#include <array>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

class StitchingStillPreview;
class LogWindowTextEdit;
class QProcessEnvironment;
class QCloseEvent;
class QDialog;
class QEvent;
class QGroupBox;
class QIcon;
class QProgressBar;
class QScrollArea;
class QSplitter;
class QFileSystemWatcher;
class QThread;
class QTimer;
class QTemporaryDir;
class QToolButton;
class PipelineInspectorWidget;
class PlayerAnalyticsControls;
class RinkFramingControls;
class TelemetryReplayControls;
class RinkLevelingDialog;
class ScoreboardSelectionDialog;
class ProjectionCropDialog;
namespace hm::ui {
class BackendPreview;
}

namespace hm::ui_internal {

struct StitchingIterationSettings {
  // Startup resolves the values from the required baseline. Empty storage
  // must never supply policy for an absent configuration key.
  QString sync_method;
  bool show_crop_dialog{};
  bool show_leveling_dialog{};
  QString playback_start_time;
  bool paint_rink_mask{};

  bool operator!=(const StitchingIterationSettings& other) const {
    return sync_method != other.sync_method || show_crop_dialog != other.show_crop_dialog ||
        show_leveling_dialog != other.show_leveling_dialog || playback_start_time != other.playback_start_time ||
        paint_rink_mask != other.paint_rink_mask;
  }
};

struct StitchingCanvasConstraintDecision {
  bool calibration_required{false};
  bool cleanup_required{false};
};

struct LockedStitchingCanvasConstraintCheck {
  StitchingCanvasConstraintDecision decision;
  std::unique_ptr<hm::stitching::CanvasConstraintArtifactLock> artifact_lock;
};

// Restores only paths cleared by the UI's automatic video selection. Other
// keys may have been updated by another config owner in the meantime.
void restore_auto_selection_paths(YAML::Node& current, const YAML::Node& previous);
bool supports_x11_embedding(const QString& platform_name);
QString preview_channel_for_tab(int tab_index, int camera_count);
// Selects the pipeline runner and source workspace that belong to a Bazel-built
// UI executable without consulting the mutable bazel-bin workspace symlink.
QString matching_development_pipeline_runner(const QString& application_path);
QString matching_development_bazel_bin(const QString& application_path);
QString development_runtime_root_for_application(const QString& application_path);
// Returns an empty string when all artifacts needed by a Bazel development
// runtime are present, or the missing artifact path otherwise.
QString missing_development_runtime_artifact(const QString& bazel_bin_path);
bool remove_owned_path_for_test(
    const QString& path,
    quint64 expected_device,
    quint64 expected_inode,
    QString* error = nullptr);
bool reconcile_cleanup_directory_for_test(const QString& directory_path, QString* error = nullptr);
StitchingCanvasConstraintDecision decide_stitching_canvas_constraint_change(
    bool width_changed,
    const std::optional<bool>& artifacts_compatible,
    const std::optional<bool>& requires_regeneration);
// Mirrors the runner's GPU precedence. Invalid or negative configured values
// cannot name a CUDA/HIP ordinal and return no selection.
std::optional<unsigned> configured_pipeline_gpu(const YAML::Node& effective_config);
// Resolves the configured profile from the non-game baseline/user layers with
// the runner's dashed/underscored alias precedence. An absent or entirely
// non-scalar profile resolves to auto; invalid scalar values return an empty string.
QString configured_gpu_memory_profile(const YAML::Node& baseline_config, const YAML::Node& user_config);

} // namespace hm::ui_internal

class InputLensWidget;
class CameraOpticsWidget;
class CameraSourceStartWidget;

class HStreamWindow : public QMainWindow {
  friend struct HStreamWindowTestAccess;

 public:
  explicit HStreamWindow(QWidget* parent = nullptr, const hm::ui::BackendOptions& backend = {});
  ~HStreamWindow() override;

  QString pipelineStateText() const;
  QString outputStateText(const QString& id) const;
  QString logText() const;
  QString completeLogText() const;
  QString scoreboardSelectorUrl() const;
  QString gameIdText() const;
  QString gameDirectoryText() const;
  int videoSetCount() const;
  double cameraControlValue(const QString& id) const;
  int cameraTabCount() const;
  void openGame(const QString& game_id, bool play, bool calibration_only = false);

 protected:
  void closeEvent(QCloseEvent* event) override;
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  enum class CopiedImportCleanupResult {
    kSuccess,
    kRolledBack,
    kCommittedWithCleanupFailure,
  };

  struct PendingRuntimeControl {
    QString element;
    QString property;
    QString runtime_value;
    quint64 batch_id;
  };

  // A program detector offered in the Detection tab, from hstream_ui.detector_models.
  using DetectorModel = hm::ui::DetectorModel;

  struct LiveRotationAuthorization {
    QString game_id;
    std::string game_dir;
    std::string pending_generation;
    std::string authorization_id;
    bool invalidate_scoreboard{false};
    QString scoreboard_property_value;
  };

  struct RuntimeControlBatch {
    std::map<QString, double> controls;
    size_t pending_commands;
    bool failed;
    std::optional<LiveRotationAuthorization> live_rotation_authorization;
  };

  struct RuntimePropertyCommand {
    QString element;
    QString property;
    QString value;
  };

  enum class PreviewRequestReason {
    kStartup,
    kTabChange,
    kRecovery,
    kRenderToggle,
    kDeferred,
  };

  enum class PlaybackProgressState {
    kIdle,
    kRunning,
    kCompleted,
    kError,
    kStopped,
  };

  enum class ArchiveFinalizeStage {
    kIdle,
    kRemux,
    kSyncCompleted,
    kPublishTelemetry,
    kSyncRecovery,
  };

  struct PendingArchiveFinalization {
    QString source_path;
    QString game_id;
    QString output_id;
    bool hevc_video{false};
    bool stitched_archive{false};
  };

  void buildUi();
  void buildTopBar(QVBoxLayout* root);
  void buildMainArea(QVBoxLayout* root);
  void buildGameControls(QVBoxLayout* root);
  void buildPreviewPane(QVBoxLayout* root);
  void buildOutputControls(QVBoxLayout* parent);
  void buildCameraControls(QVBoxLayout* parent, bool program_stage);
  void buildLog(QVBoxLayout* root);
  void scrollLogToTail();
  void configureControlHelp();
  void loadBaselineDefaults();
  void applyScoreboardPromptEnvironment(QProcessEnvironment& environment) const;

  void startPipeline(QString accepted_chapter_warning = {});
  void playSourceCamera(int camera, bool play, std::optional<qint64> seek = {});
  void stopSourceCamera();
  void pollSourceCamera();
  void updateSourceCameraControls(bool available);
  QStringList sourceCameraFiles(int camera) const;

  void pauseOrResumePipeline();
  void confirmStopPipeline();
  void stopPipeline(bool publish_partial = false);
  void handlePipelineStarted();
  void handlePipelineFinished(int exit_code, QProcess::ExitStatus exit_status);
  void finishPipelinePublication(
      bool archive_completed,
      bool completed_successfully,
      const QString& archive_game_id,
      bool retain_archive_log_guard_for_recovery);
  void handlePipelineError(QProcess::ProcessError error);
  void readPipelineOutput();
  void handlePipelineOutputLine(const QString& line, bool stderr_output);
  void flushPipelineOutputFragments();
  bool handleStartupProgressOutput(const QString& line);
  bool handleHighBitDepthOutput(const QString& line);
  bool handlePlaybackProgressOutput(const QString& line);
  bool resumeProcessPause(quint64 generation);
  void completeProcessPause(quint64 generation);
  bool handleProcessPauseOutput(const QString& line);
  bool handlePlaybackSeekOutput(const QString& line);
  void setPlaybackStartupStage(const QString& stage, const QString& detail);
  void resetPlaybackProgress(bool starting);
  void setPlaybackProgressState(PlaybackProgressState state, const QString& detail = {});
  void updatePlaybackProgressPresentation();
  void updatePlaybackSeekControls();
  hm::ui_internal::StitchingIterationSettings stitchingIterationSettings() const;
  void setStitchingIterationSettings(const hm::ui_internal::StitchingIterationSettings& settings);
  qint64 playbackSeekPositionForSliderValue(int value) const;
  void updatePlaybackSeekPositionPresentation();
  void requestPlaybackSeek(qint64 target_ns);
  void requestPlaybackSeekRelative(qint64 delta_ns);
  void sendPlaybackSeek(qint64 target_ns);
  void beginPlaybackProgressReset();
  void sendPlaybackProgressReset(quint64 generation);
  int playbackProgressResetTimeoutMs() const;
  void handleTelemetryOutputStatus(const QString& line);
  void handleArchiveOutputStatus(const QString& line);
  // The per-route archive state the runner's HSTREAM_OUTPUT lines update. Bound
  // once per reported kind so the recovery and output branches cannot drift,
  // and so a route is one case rather than another column of ternaries.
  struct ActiveArchiveRoute {
    QString& output_path;
    QString& recovery_path;
    qint64& initial_size;
    qint64& initial_mtime_ms;
    bool& video_is_hevc;
    QLabel* path_label;
  };
  ActiveArchiveRoute activeArchiveRoute(const QString& reported_kind, bool stitched);
  // The Output Routing path label for an "archive-*" id.
  QLabel* archiveRouteLabel(const QString& output_id) const;
  void updateArchiveOutputPathLabel();
  void beginArchiveJobLog(const QString& configured_output_path, const QString& run_id);
  void resolveArchiveJobLogPath(const QString& resolved_output_path);
  bool reopenArchiveJobLog(
      const QString& path,
      QString* error,
      quint64 expected_device = 0,
      quint64 expected_inode = 0);
  void finishArchiveJobLog(bool retire_identity_guard = true);
  void finishArchiveJobLogAfterFinalizationFailure();
  std::unique_ptr<hm::game_operation::Lock> archiveCompletion(const QString& game_id);
  void retainArchiveFinalization(const QString& detail);
  void startArchiveFinalization(
      const QString& source_path,
      const QString& game_id,
      bool hevc_video,
      bool stitched_archive,
      const QString& output_id = "archive-file");
  void ensureArchiveFinalizationDialog();
  void startManagedArchiveFinalization();
  void showManagedArchiveFinalizationFailure(
      const QString& detail,
      const std::deque<PendingArchiveFinalization>& outputs,
      const QString& recovery_manifest);
  void startNextArchiveFinalization();
  void readArchiveFinalizationProgress();
  void finishArchiveFinalization(int exit_code, QProcess::ExitStatus exit_status);
  bool startArchiveDurabilitySync(const QString& path, ArchiveFinalizeStage stage, QString* error);
  void startStandaloneTelemetryPublication(const QString& game_id);
  void startTelemetryCsvPublication(
      const QString& manifest_path,
      const QString& game_directory,
      const QString& destination_suffix,
      qint64 final_size,
      bool source_removed,
      bool source_was_replaced);
  void completeArchiveFinalization();
  void finishCompletedArchivePresentation(qint64 final_size, bool source_removed, bool source_was_replaced);
  // Records the game-time origin of a freshly published archive, which the file
  // itself does not carry. Highlights reads it to keep its times in game time.
  void writeCompletedArchiveSidecar();
  void showArchiveFinalizationFailure(const QString& failure_detail);
  void failArchiveFinalization(const QString& message);
  bool acquireArchiveFinalizerOwnership(const QString& source_path, QString* error);
  void releaseArchiveFinalizerOwnership(bool remove_lock_file);
  bool releaseArchiveFinalizeSource(bool remove_guard, bool require_target_identity = false);
  bool releaseArchiveFinalizeTarget(bool remove_guard);
  bool isArchiveFinalizing() const;
  void showStitchingCalibrationDialog();
  // The text below the calibration dialog's headline. Every change of it goes
  // through here, so that the dialog is fitted to it.
  void setStitchingCalibrationDetail(const QString& text);
  // Gives that text's view the height the wrapped text needs, up to what the
  // screen leaves beside the dialog's other rows, and sizes the dialog to its
  // content: exactly, or only ever larger while a calibration's captions change.
  void fitStitchingCalibrationDialog(bool exact);
  // Moves a shown calibration dialog back inside the screen's available area.
  void keepStitchingCalibrationDialogOnScreen();
  // Shows a failed calibration dialog again when it is not all on the screen
  // once the window system has said where it is.
  void placeFailedStitchingCalibrationDialog();
  bool beginObservedStitchingCalibration(const QString& reported_stage, bool terminal_failure = false);
  bool liveRotationOwnsRinkMaskPass() const;
  void handleStitchingCalibrationOutput(const QString& line);
  void setStitchingCalibrationStage(const QString& stage, const QString& status, const QString& message);
  void completeStitchingCalibration();
  void failStitchingCalibration(const QString& message);
  void closeStitchingCalibrationDialog();
  void handleScoreboardSelectorOutput(const QString& line);
  bool scoreboardGraphicSelected() const;
  void chooseScoreboardTeams();
  QString scoreboardLayout() const;
  QString resolvedScoreboardLayout(const QString& selection) const;
  void refreshScoreboardLayoutCatalog(const QString& selected);
  void updateScoreboardRinkLayout();
  void manageScoreboardLayouts();
  void openScoreboardLayoutEditor(quint64 pauseGeneration = 0, bool resumeOnClose = false);
  void checkScoreboardLayoutAvailability(bool selectionChanged = false);
  void applyScoreboardLayoutAvailability(const absl::Status& status);
  void applyScoreboardRecordingRate(quint64 revision, const std::optional<std::pair<int, int>>& rate);
  QString scoreboardReadingError() const;
  std::array<bool, 2> savedScoreboardFlips(const YAML::Node& config, const YAML::Node& user) const;
  void loadScoreboardControls(const YAML::Node& config);
  void updateScoreboardControls();
  void updateScoreboardReadingRateRange();
  void changeScoreboardPosition();
  void requestScoreboardSelection();
  void configureScoreboardCamera();
  bool sendScoreboardCommand(const QString& property, const QString& value);
  bool handleScoreboardControlOutput(const QString& line);
  void handleRinkMaskPaintOutput(const QString& line);
  void closeRinkMaskPaintDialog();
  void handleRinkLevelingOutput(const QString& line);
  void handleProjectionCropOutput(const QString& line);
  void switchPipelineRenderTarget(int tab_index);
  bool requestPipelinePreviewChannel(const QString& channel, PreviewRequestReason reason);
  QString selectedPipelinePreviewChannel() const;
  int previewReadyTimeoutMs() const;
  void clearPreviewFrames();
  void updatePreviewTabResolution(const QString& channel, int width, int height);
  bool handleGpuPreviewStatus(const QString& line);
  bool handlePreviewOverlayDiagnostic(const QString& line);
  bool handlePreviewOverlayResponse(const QString& line);
  bool handlePlayerDrawingResponse(const QString& line);
  QLabel* previewStatusForChannel(const QString& channel) const;
  QWidget* previewSurfaceForChannel(const QString& channel) const;
  QWidget* previewTargetForChannel(const QString& channel) const;
  void schedulePreviewReadyTimeout(const QString& channel, quint64 generation, int timeout_ms);
  void schedulePreviewDisableTimeout(quint64 generation, int timeout_ms);
  void scheduleInspectorPreviewIdleRetry(int timeout_ms);
  void recoverPreviewDisableFailure(const QString& reason, bool force = false);
  int previewDisableTimeoutMs() const;
  bool setRuntimeRenderAudioMuted(bool muted);
  bool previewCommandsBlockedByPause() const;
  void clearDeferredPreviewCommands();
  void flushDeferredPreviewCommands();
  void setRuntimePreviewOverlays(bool reconciliation = false);
  void setPreviewOverlayControls(bool players, bool play, bool rink);
  void setConfirmedPreviewOverlays(bool players, bool play, bool rink);
  void preparePreviewOverlayUserRequest();
  void resetPreviewOverlayReconciliationState();
  bool adoptPreviewOverlayReconciliationFallback(const QString& reason);
  void restoreConfirmedPreviewOverlays(const QString& reason);
  void timeoutPreviewOverlayRequest(quint64 generation);
  void setRuntimeVideoRendering(bool enabled);
  void setPreviewRenderingLayout(bool rendering);
  void setPreviewFocusAvailable(const QString& channel, bool available);
  void setAllPreviewFocusAvailable(bool available);
  bool canFocusPreview(int tab_index) const;
  void togglePreviewFocus(int tab_index);
  void setPreviewFocusMode(bool focused, int tab_index);
  void restartStage();
  void deferPlay(const QString& message, const QString& accepted_chapter_warning);
  void maybeStartDeferredRestart();
  bool savePreset(
      bool require_rink_framing_ready = false,
      QString* validation_error = nullptr,
      bool initialize_only = false,
      bool validate_telemetry = false);
  QString controlConfigDirectory() const;
  bool saveDefaultsPreset();
  void selectDefaults();
  void resetDefaultsToBaseline();
  void saveJobScript();
  void openProgramJob(ProgramJobDialog::Action action);
  ProgramJobDialog* createProgramDialog(ProgramJobDialog::Action action, const QString& game);
  void updateProgramMonitor(const QString& game, const QString& owner);
  void detachProgramMonitor();
  void bindProgramMonitor(ProgramJobDialog* dialog, const QString& workflow);
  void resetCameraControls();
  void cleanStitchingCalibration();
  void updateStitchFrameTimeAvailability();
  void setStitchFrameTime(const QString& value);
  void updateInheritedStitchFrameTime();
  void updateWindowTitle();
  void captureSavedControlState();
  bool autoInputLensFrozen() const;
  void updatePresetDirtyState();
  void updateCameraControlDependencies();
  void refreshGames();
  void browseGameRoot();
  void selectGame(const QString& game_id);
  QString rememberedGame() const;
  void rememberGameSelection();
  void createOrLoadGame();
  void addVideoPath();
  bool addVideoFile(const QString& path);
  void browseVideoPath();
  void removeSelectedVideoSet();
  void refreshVideoSets();
  QString selectedVideoRole() const;
  QString gameRoot() const;
  QString gameDirectory(const QString& game_id) const;
  QString relativeToGameDir(const QString& path) const;
  bool ensureGameDirectory();
  bool importVideoPath(const QString& source_path, QString* imported_relative_path, bool* created);
  // These helpers mutate video/config state and require the caller to hold a
  // GameConfigTransactionLock for the selected game.
  bool saveCopiedImport(
      const QString& relative_path,
      const QString& auto_group_family = {},
      const QString& source_parent = {});
  bool rollbackImportedVideoPath(const QString& relative_path);
  CopiedImportCleanupResult removeClearedCopiedExplicitImports(
      const QByteArray& original_config,
      bool had_config,
      bool restore_auto_selection_on_failure = true,
      const QByteArray& published_auto_config = {});
  bool syncRuntimeExplicitVideoConfig(YAML::Node& config);
  bool savePrivateConfigForRole(
      const QString& role,
      const QString& relative_path,
      QByteArray* original_config,
      bool* had_config,
      QByteArray* published_config);
  bool removePrivateConfigForRole(
      const QString& role,
      const QString& relative_path,
      QByteArray* original_config,
      bool* had_config,
      bool* copied_import,
      QByteArray* published_config);
  bool restorePrivateConfigAfterRemoveFailure(
      const QByteArray& original_config,
      bool had_config,
      const QByteArray& removed_config);
  bool resolveImportedVideoPath(const QString& relative_path, bool allow_regular_delete, QString* imported_path);
  bool removeImportedVideoPath(const QString& relative_path, bool allow_regular_delete = false);
  void toggleOutput(const QString& id, bool enabled);
  void redirectYoutube();
  void addRtspOutput();
  void appendLog(const QString& message, bool stderr_output = false, const char* diagnostic_source = nullptr);
  void recordStitchingCalibrationDiagnostic(const QString& line);
  QString stitchingCalibrationFailureAnalysis(const QString& message) const;
  QString writePlaytrackerRuntimeConfig();
  void schedulePlaytrackerRuntimeControl(const QString& id, double value);
  void applyCameraControls();
  void captureAppliedCameraControls(bool accept_launch = true);
  void updateCameraApplyState();
  void finishCameraApply(const std::map<QString, double>& controls, bool failed);
  void restoreFailedCameraApply(const std::map<QString, double>& controls);
  void schedulePlaycropperRuntimeControl(const QString& id, int value);
  void schedulePlayerDrawingRuntimeControl();
  QString pipelineRunnerPath() const;
  QString nativeRunnerPath() const;
  bool hockeyMonProgram() const;
  void prepareBackendPreview(QProcessEnvironment& environment);
  bool handleBackendPublication(const QString& line);
  bool handleBackendLaunch(const QString& line);
  QString pipelineConfigPath(const QString& config_name) const;
  QString pipelineWorkingDirectory() const;
  QStringList pipelineArguments(
      bool standalone = false,
      bool job_export = false,
      QString* telemetry_error = nullptr,
      bool validate_telemetry = true) const;
  std::optional<int> stitchRotationOverride() const;
  QString highBitDepthMode() const;
  QString detectorPrecision() const;
  // Seam blend mode for the next run.
  QString blendMode() const;
  double blendFeatherFraction() const;
  std::vector<DetectorModel> detectorModels() const;
  QString detectorModel() const;
  QString detectorConfigPrefix() const;
  void prepareRecordedInt8();
  bool detectorSelectionChanged() const;
  QString detectorConfigName() const;
  QString detectorEnginePath() const;
  void loadDetectorPrecision(const YAML::Node& config);
  void loadBlendMode(const YAML::Node& config);
  void updateDefaultGpuMemoryProfile(const YAML::Node& game_config);
  void loadPlayerAnalyticsConfig(const YAML::Node& config);
  bool validateProgramControlsForRun();
  void updateDetectorPrecisionStatus();
  void setHighBitDepthMode(const QString& mode);
  bool setupPretrainedAssets(const QStringList& pipeline_args);
  int stitchingCalibrationControlPoints() const;
  int stitchingCalibrationFrameCount() const;
  int stitchingMaxOutputWidth() const;
  bool runAutooptimizer() const;
  QString stitchFrameTime() const;
  QString controlPointMatcher() const;
  void updateControlPointResolution();
  QString controlPointSelectionFromGameConfig(const YAML::Node& config) const;
  QString controlPointResolutionFromGameConfig(const YAML::Node& config) const;
  hm::stitching::ControlPointFiltering controlPointFilteringFromGameConfig(const YAML::Node& config) const;
  void setControlPointFiltering(hm::stitching::ControlPointFiltering filtering);
  QString mappingBackend() const;
  // stitching.canvas_renderer as the control shows it: who makes the next calibration's or
  // view change's maps, seam and panorama. Changing it leaves a saved calibration valid.
  QString canvasRenderer() const;
  void loadCanvasRenderer(const YAML::Node& config);
  void updateCanvasRendererAvailability();
  hm::stitching::StitchCameraSelection stitchCameraSelection() const;
  absl::StatusOr<hm::stitching::StitchCameraSelection> stitchCameraSelectionFromGameConfig(
      const YAML::Node& config) const;
  absl::StatusOr<hm::stitching::StitchProjectionFraming> stitchProjectionFramingFromGameConfig(
      const YAML::Node& config) const;
  void applyCameraConfigurationDefaults(bool reset_defaults = true);
  void updateInputCameraTabs(const hm::stitching::AutoInputLensResult& result);
  void changeInputCameraOptics(size_t index, bool refresh);
  QString stitchProjection() const;
  std::vector<double> stitchProjectionParameters() const;
  hm::stitching::StitchProjectionFraming stitchProjectionFraming() const;
  void updateProjectionParameterControls();
  void updateProjectionFramingControls();
  void loadRinkLevelingControls(const YAML::Node& config);
  void updateRinkLevelingControls();
  void updateCalibrationEditors();
  bool cropRotationSuppressed() const;
  void updateCropRotationControls();
  double cameraPresetControlValue(const QString& id) const;
  void selectRinkLeveling();
  void selectRinkMap();
  void selectProjectionCrop();
  bool ensureProjectionCropReviewed(bool* cancelled = nullptr);
  bool hasPendingCropSelection() const;
  bool rinkLevelingInputsUnchanged() const;
  bool writeRinkLevelingSelection(YAML::Node& config);
  void storeProjectionParameterControls();
  void updateProjectionCompatibility();
  bool resolveInitialProgramSources(const std::function<bool(const QString&)>& confirm_chapters);
  bool prepareStitchingCalibrationRun(
      bool* calibration_required, hm::ui_internal::LockedStitchingCanvasConstraintCheck width_constraint_check);
  std::optional<hm::ui_internal::LockedStitchingCanvasConstraintCheck> lockStitchingCanvasConstraint(
      const QString& game_id, bool* busy = nullptr);
  bool evaluateStitchingCanvasConstraint(
      const QString& game_id,
      int max_output_width,
      bool width_changed,
      hm::ui_internal::LockedStitchingCanvasConstraintCheck* check);
  // Invalidates the game's stitching calibration in this process, through the
  // library the CLI's own cleanup and the web adapter call. An empty owner is
  // the operator's Clean Stitching, which also cancels a pending view edit.
  // Under an admission the window already held, it deletes nothing once that
  // admission's owner has been asked to stop.
  bool runStitchingClean(bool from_control_points, const QString& expected_invalidation_id);
  bool saveStitchingCalibrationState(
      const QString& game_id,
      int control_points,
      const QString& status,
      const QString& stale_from,
      const QString& expected_invalidation_id,
      bool artifacts_invalidated,
      bool require_matching_pending,
      bool* applied = nullptr);
  QStringList enabledSinkNames(bool job_export = false) const;
  // Whether the next Play writes an archive: one of its outputs is an encoded file.
  bool playWritesArchive() const;
  // Why this Play or job cannot start: it plans the camera and frames by the rink map. Empty when it can.
  QString plannedCameraConflict() const;
  bool isCalibrationRun() const;
  bool activeRunSkipsRinkMask() const;
  // Re-reads the game directory for published archives. Highlights has nothing
  // to cut from until one exists, so the button follows this.
  void refreshArchiveAvailability();
  // Shift videos: one dialog a game. The button opens the selected game's, or raises the one that is open.
  void openShiftVideos();
  // The Shift videos dialog of another game than the selected one closes, unless it holds what a person typed.
  void closeShiftVideosOfAnotherGame();
  void updateRunControls();
  void updateStitchingStillPreview();
  void synchronizeStitchedColorControls();
  void updateStitchedColorPrecisionControls();
  bool applySavedControlConfig(
      YAML::Node& config,
      bool* invalidate_rink_masks,
      bool* invalidate_scoreboard,
      QString* published_playtracker_sidecar,
      int selected_max_output_width,
      const std::optional<hm::ui_internal::StitchingCanvasConstraintDecision>& max_width_decision = std::nullopt,
      QString* validation_error = nullptr,
      bool validate_telemetry = false);
  // The file a play-tracker reference names, looked for where a reference of that layer is (2 a game's, 1
  // the user's, 0 the baseline's), or nothing.
  QString locatePlaytrackerConfig(const QString& configured, int native_rank, const QString& game_dir) const;
  // hm::config::RestoreUnreadableGeneratedPlaytracker with this window's search, on a game's settings in
  // place. Returns its sentence, or nothing where the settings stay as they are, as the defaults always do.
  QString restoreGeneratedPlaytracker(YAML::Node& game_config, const QString& game_dir) const;
  std::pair<QString, int> resolvePlaytrackerConfig(
      const YAML::Node& game_config,
      bool original,
      const QString& game_dir) const;
  std::map<QString, double> readPlayerSizeControls(
      const YAML::Node& game_config,
      bool inherited,
      QString* native_error = nullptr) const;
  void loadSavedControlConfig(bool baseline_only = false);
  bool ensureSavedControlConfigLoaded();
  bool sendLiveCameraControl(const QString& id, double value);
  bool publishRuntimeControlBatch(
      const std::map<QString, double>& controls,
      const std::vector<RuntimePropertyCommand>& commands,
      const std::optional<LiveRotationAuthorization>& live_rotation_authorization = std::nullopt);
  bool publishRotationRuntimeControls(
      std::map<QString, int> controls,
      const std::optional<int>& authorized_stitch_rotation,
      const std::optional<LiveRotationAuthorization>& live_rotation_authorization);
  hm::stitching::LiveRotationConfigOwner& liveRotationConfigOwner();
  void pollLiveRotationConfigOwner();
  void refreshFinishedGameInventory();
  void rollbackLiveRotationAuthorization(
      const LiveRotationAuthorization& authorization,
      const QString& reason,
      std::function<void(bool, const std::optional<LiveRotationAuthorization>&, const QString&)> complete = {});
  void adoptRestoredLiveRotationAuthorization(
      const std::optional<LiveRotationAuthorization>& restored,
      const QString& reason);
  void rollbackActiveLiveRotationAuthorization(const QString& reason);
  void resolveLiveRotationRuntimeBatch(quint64 batch_id);
  void finishRuntimeControlBatch(quint64 batch_id, bool failed, const QString& reason = {});
  void startLiveRotationAuthorization(std::map<QString, int> controls, int rotation);
  void completeLiveRotationAuthorization(
      std::map<QString, int> controls,
      quint64 generation,
      quint64 pipeline_run_generation,
      const QString& game_id,
      int rotation,
      bool authorized,
      const std::string& pending_generation,
      const std::string& authorization_id,
      bool invalidate_scoreboard,
      const QString& scoreboard_property_value,
      const std::string& game_dir,
      const QString& error);
  void flushScheduledRuntimeControls();
  void timeoutRuntimeControlBatch(quint64 batch_id);
  int runtimeControlAckTimeoutMs() const;
  void scheduleRotationRuntimeControl(const QString& id, int value);
  void synchronizeFixedEdgeRotationControls(const QString& changed_id, int value);
  void handleRuntimeControlResponse(const QString& line);
  void failPendingRuntimeControls(const QString& reason);
  QSlider* addSlider(QVBoxLayout* layout, const QString& id, const QString& label, int minimum, int maximum, int value);
  QSpinBox* addCameraSpinBox(QVBoxLayout* layout, const QString& id, const QString& label, int value);
  QDoubleSpinBox* addCameraDoubleSpinBox(QVBoxLayout* layout, const QString& id, const QString& label, double value);
  QCheckBox* addCameraCheckBox(QVBoxLayout* layout, const QString& id, const QString& label, bool checked);

  QLabel* backend_mode_{nullptr};
  QLabel* pipeline_state_{nullptr};
  QLabel* ownership_notice_{nullptr};
  bool reviewing_ownership_{false};
  bool start_mouse_pressed_{false};
  QProgressBar* playback_progress_{nullptr};
  QWidget* playback_seek_controls_{nullptr};
  QSlider* playback_seek_slider_{nullptr};
  QPushButton* playback_seek_back_button_{nullptr};
  QPushButton* playback_seek_forward_button_{nullptr};
  QLabel* playback_seek_position_{nullptr};
  QLabel* preview_status_{nullptr};
  QLabel* program_preview_status_{nullptr};
  QLabel* stitched_status_{nullptr};
  QLabel* preview_external_notice_{nullptr};
  QLabel* stitched_external_notice_{nullptr};
  QLabel* game_path_label_{nullptr};
  QLabel* video_sets_path_label_{nullptr};
  QLineEdit* output_label_edit_{nullptr};
  QString saved_output_label_;
  QLabel* archive_output_path_label_{nullptr};
  QLabel* stitched_archive_output_path_label_{nullptr};
  QLabel* program_4k_output_path_label_{nullptr};
  QLabel* program_mobile_output_path_label_{nullptr};
  QWidget* game_controls_{nullptr};
  QWidget* video_controls_{nullptr};
  QComboBox* game_selector_{nullptr};
  QString selected_game_root_;
  QLineEdit* game_root_edit_{nullptr};
  QComboBox* run_mode_selector_{nullptr};
  QComboBox* blend_mode_combo_{nullptr};
  QDoubleSpinBox* blend_feather_spin_{nullptr};
  QWidget* blend_feather_row_{nullptr};
  QString default_blend_mode_{"laplacian"};
  double default_blend_feather_fraction_{0.05};
  QCheckBox* epipolar_ransac_check_{nullptr};
  QCheckBox* homography_consistency_check_{nullptr};
  hm::stitching::ControlPointFiltering control_point_filtering_;
  QComboBox* control_point_selection_combo_{nullptr};
  QComboBox* control_point_resolution_combo_{nullptr};
  QString control_point_selection_{};
  QString control_point_resolution_{"native"};
  QSpinBox* control_points_spin_{nullptr};
  QSpinBox* calibration_frame_count_spin_{nullptr};
  QSpinBox* stitch_max_output_width_spin_{nullptr};
  QCheckBox* run_autooptimizer_check_{nullptr};
  QComboBox* control_point_matcher_combo_{nullptr};
  QComboBox* mapping_backend_combo_{nullptr};
  QComboBox* canvas_renderer_combo_{nullptr};
  // What updateRunControls last gave the mapping backend and the Alignment tab's other next-run
  // inputs: false while a run, a deferred start, unverified cleanup or another owner holds the
  // game. The Map renderer is refreshed between those updates too, when the mapping backend
  // changes or a game loads, and takes this then instead of deciding for itself.
  bool alignment_inputs_enabled_{true};
  InputLensWidget* input_lens_widget_{nullptr};
  QComboBox* camera_configuration_combo_{nullptr};
  QCheckBox* camera_auto_fov_check_{nullptr};
  QGroupBox* camera_metadata_group_{nullptr};
  QLabel* camera_metadata_label_{nullptr};
  QGroupBox* camera_fov_group_{nullptr};
  QGroupBox* input_camera_defaults_group_{nullptr};
  std::vector<CameraOpticsWidget*> camera_optics_widgets_;
  std::vector<CameraSourceStartWidget*> camera_start_widgets_;
  hm::stitching::CameraSourceStarts camera_source_starts_;
  std::vector<std::string> camera_optics_sources_;
  hm::stitching::AutoInputLensResult camera_optics_result_;
  QLabel* camera_fov_source_label_{nullptr};
  QDoubleSpinBox* camera_horizontal_fov_spin_{nullptr};
  QDoubleSpinBox* camera_vertical_fov_spin_{nullptr};
  QComboBox* projection_combo_{nullptr};
  std::array<QLabel*, 3> projection_parameter_labels_{{nullptr, nullptr, nullptr}};
  std::array<QDoubleSpinBox*, 3> projection_parameter_spins_{{nullptr, nullptr, nullptr}};
  std::array<QCheckBox*, 3> projection_parameter_checks_{{nullptr, nullptr, nullptr}};
  QCheckBox* projection_auto_fov_check_{nullptr};
  QDoubleSpinBox* projection_fov_spin_{nullptr};
  QCheckBox* projection_auto_canvas_check_{nullptr};
  QCheckBox* projection_auto_crop_check_{nullptr};
  QPushButton* projection_crop_button_{nullptr};
  QComboBox* rink_configuration_combo_{nullptr};
  QComboBox* rink_mask_time_mode_{nullptr};
  QLineEdit* rink_mask_time_edit_{nullptr};
  QLabel* rink_mask_time_source_{nullptr};
  QString saved_rink_mask_time_mode_;
  QString saved_rink_mask_time_text_;
  // Configured ice-mask frame for venues that do not name one, resolved with
  // the rink profiles so the inherited hint does not reload the baseline.
  std::string rink_mask_time_default_;
  std::array<QDoubleSpinBox*, 2> rink_angle_spins_{};
  QPushButton* rink_leveling_button_{nullptr};
  QPushButton* rink_map_button_{nullptr};
  QCheckBox* output_rink_map_check_{nullptr};
  QComboBox* output_rink_map_size_{nullptr};
  QComboBox* output_rink_map_position_{nullptr};
  QString outputRinkMapState() const;
  QString saved_output_rink_map_;
  QCheckBox* rink_map_preview_check_{nullptr};
  QComboBox* rink_map_size_combo_{nullptr};
  QComboBox* rink_map_position_combo_{nullptr};
  QLabel* rink_map_preview_status_{nullptr};
  QString rink_map_run_message_;
  bool rink_map_editor_active_{false};
  std::map<QString, QString> rink_map_frame_messages_;
  QString rink_map_status_game_;
  quint64 rink_map_status_generation_{0};
  quint64 rink_map_requested_generation_{0};
  void updateRinkMapControls();
  bool handleRinkMapStatus(const QString& line);
  QPushButton* rink_default_button_{nullptr};
  SavedCalibrationReader saved_calibration_;
  QLabel* rink_rotation_source_{nullptr};
  std::vector<hm::stitching::StitchRinkConfiguration> rink_configurations_;
  QString saved_rink_configuration_;
  QByteArray pending_leveling_revision_;
  // Keep the edited crop's revision when Auto temporarily hides it. Enforce it
  // only while the effective crop differs from the saved preset.
  QByteArray crop_selection_revision_;
  QLineEdit* stitch_frame_time_edit_{nullptr};
  bool stitch_frame_time_inherits_playback_{false};
  QTimeEdit* playback_start_time_edit_{nullptr};
  QCheckBox* gyro_sync_check_{nullptr};
  QCheckBox* show_crop_dialog_check_{nullptr};
  QCheckBox* paint_rink_mask_check_{nullptr};
  QCheckBox* show_leveling_dialog_check_{nullptr};
  QString enabled_gyro_sync_method_{"auto"};
  hm::ui_internal::StitchingIterationSettings default_iteration_settings_;
  hm::ui_internal::StitchingIterationSettings saved_iteration_settings_;
  bool default_show_scoreboard_dialog_;
  bool show_scoreboard_dialog_;
  hm::ui_internal::StitchingIterationSettings active_iteration_settings_;
  QLineEdit* game_id_edit_{nullptr};
  QLineEdit* video_path_edit_{nullptr};
  QStringList selected_video_paths_;
  QListWidget* video_set_list_{nullptr};
  QRadioButton* role_auto_{nullptr};
  QRadioButton* role_left_{nullptr};
  QRadioButton* role_center_{nullptr};
  QRadioButton* role_right_{nullptr};
  QTextEdit* log_{nullptr};
  LogWindowTextEdit* program_log_{nullptr};
  ProgramJobDialog* program_monitor_{nullptr};
  bool program_current_{false};
  QString program_monitor_game_, program_owner_, program_state_;
  bool show_program_log_{false};
  // Tail following is a remembered state, not a per-append guess: any viewport
  // height change (window resize, splitter drag, horizontal scrollbar) moves
  // the scrollbar maximum away from its value without the user scrolling.
  bool log_follows_tail_{true};
  bool log_scroll_is_programmatic_{false};
  QTabWidget* preview_tabs_{nullptr};
  PipelineInspectorWidget* pipeline_inspector_{nullptr};
  int pipeline_inspector_tab_index_{-1};
  QWidget* top_bar_{nullptr};
  QWidget* setup_panel_{nullptr};
  QWidget* setup_controls_scroll_{nullptr};
  bool setup_split_seeded_{false};
  bool log_height_chosen_{false};
  QWidget* log_panel_{nullptr};
  QSplitter* main_log_splitter_{nullptr};
  QSplitter* setup_preview_splitter_{nullptr};
  QWidget* preview_surface_{nullptr};
  QWidget* preview_render_target_{nullptr};
  QWidget* stitched_surface_{nullptr};
  StitchingStillPreview* stitching_still_preview_{nullptr};
  bool stitching_still_starting_{false};
  QWidget* stitched_render_target_{nullptr};
  std::vector<QWidget*> camera_preview_surfaces_;
  std::vector<QWidget*> camera_preview_render_targets_;
  std::vector<QLabel*> camera_preview_notices_;
  std::unique_ptr<hm::ui::SourceCameraPlayer> source_camera_player_;
  int source_camera_index_{-1};
  bool source_camera_available_{false};
  bool source_camera_redraw_pending_{false};
  std::array<qint64, 2> source_camera_positions_{};
  std::array<qint64, 2> source_camera_durations_{};
  std::vector<QPushButton*> source_camera_play_, source_camera_stop_;
  std::vector<QSlider*> source_camera_seek_;
  std::vector<QLabel*> source_camera_time_;

  QTabWidget* program_control_tabs_{nullptr};
  PlayerAnalyticsControls* player_analytics_controls_{nullptr};
  RinkFramingControls* rink_framing_controls_{nullptr};
  TelemetryReplayControls* telemetry_replay_controls_{nullptr};
  QStringList active_rink_framing_arguments_;
  QStringList active_player_analytics_arguments_;
  QString active_gpu_memory_profile_;
  QComboBox* gpu_memory_profile_combo_{nullptr};
  bool gpu_memory_profile_user_selected_{false};
  QComboBox* detector_model_combo_{nullptr};
  QComboBox* detector_precision_combo_{nullptr};
  QCheckBox* tiled_detection_check_{nullptr};
  bool saved_tiled_detection_{false};
  QLabel* detector_precision_status_{nullptr};
  QString saved_detector_precision_;
  QString saved_detector_model_;
  QString prepared_int8_engine_, prepared_int8_manifest_;
  // The detector model the prepared INT8 engine was built from. An engine built
  // for one model must never be paired with another model's inference config.
  QString prepared_int8_model_;
  QString saved_prepared_int8_engine_, saved_prepared_int8_manifest_, saved_prepared_int8_model_;
  QTabWidget* stitched_control_tabs_{nullptr};
  std::vector<QWidget*> preview_hosts_;
  std::vector<QWidget*> associated_control_panels_;
  std::vector<QToolButton*> associated_control_toggles_;
  std::vector<bool> normal_associated_controls_visible_;
  std::vector<QWidget*> focus_hidden_widgets_;
  QVBoxLayout* output_list_{nullptr};
  bool beginGameOperation(const std::string& kind, bool* busy = nullptr);
  void requestPlay();
  std::string observed_cancel_token_;
  void releaseGameOperationIfStopped();
  std::filesystem::path operation_game_;
  std::string operation_token_;
  bool operation_starting_{false};
  bool pipeline_completion_proof_pending_{false};
  bool archive_completion_proof_pending_{false};
  qint64 operation_retirement_started_ms_{0};
  bool operation_retirement_proof_unavailable_{false};
  bool unlaunched_play_retirement_pending_{false};
  QProcess* pipeline_process_{nullptr};
  QPushButton* start_button_{nullptr};
  QPushButton* submit_program_button_{nullptr};
  QPushButton* restart_stage_button_{nullptr};
  QPushButton* pause_button_{nullptr};
  QPushButton* save_preset_button_{nullptr};
  QPushButton* apply_camera_button_{nullptr};
  QPushButton* stitching_experiments_button_{nullptr};
  QPushButton* highlights_button_{nullptr};
  QPushButton* shift_videos_button_{nullptr};
  // The Shift videos dialog that is open, a ShiftVideosDialog; null where none is.
  QPointer<QDialog> shift_videos_dialog_;
  QPushButton* clean_stitching_button_{nullptr};
  QPushButton* stop_button_{nullptr};
  QCheckBox* render_video_toggle_{nullptr};
  QCheckBox* realtime_playback_toggle_{nullptr};
  QCheckBox* show_player_tracking_toggle_{nullptr};
  QCheckBox* show_play_tracking_toggle_{nullptr};
  QCheckBox* show_rink_mask_toggle_{nullptr};
  bool confirmed_show_player_tracking_{false};
  bool confirmed_show_play_tracking_{false};
  bool confirmed_show_rink_mask_{false};
  quint64 preview_overlay_generation_{0};
  quint64 pending_preview_overlay_generation_{0};
  bool preview_overlay_stale_apply_observed_{false};
  bool pending_preview_overlay_is_reconciliation_{false};
  quint64 unresolved_preview_overlay_reconciliation_generation_{0};
  bool preview_overlay_reconciliation_fallback_valid_{false};
  bool preview_overlay_reconciliation_fallback_players_{false};
  bool preview_overlay_reconciliation_fallback_play_{false};
  bool preview_overlay_reconciliation_fallback_rink_{false};
  int preview_overlay_reconciliation_attempts_{0};
  QCheckBox* drivegpt_csv_toggle_{nullptr};
  bool active_run_telemetry_requested_{false};
  QString active_telemetry_manifest_path_;
  QString active_run_completed_archive_suffix_;
  bool pipeline_paused_{false};
  bool pipeline_cooperative_pause_{false};
  quint64 process_pause_generation_{0};
  quint64 pending_process_pause_generation_{0};
  quint64 pending_process_resume_generation_{0};
  bool pipeline_uses_process_group_{false};
  bool pipeline_stop_requested_{false};
  bool pipeline_publish_partial_{false};
  bool pipeline_final_output_draining_{false};
  bool pipeline_render_embedded_{false};
  QString playback_elapsed_;
  QString playback_total_;
  QString playback_remaining_;
  QString playback_eta_;
  QString playback_speed_;
  QString playback_fps_;
  QString playback_fps_average_;
  QString playback_stage_;
  QString playback_startup_detail_;
  QString playback_instances_;
  QString playback_terminal_detail_;
  PlaybackProgressState playback_progress_state_{PlaybackProgressState::kIdle};
  int playback_progress_x10_{0};
  bool playback_progress_determinate_{false};
  bool playback_warming_after_resume_{false};
  bool playback_accept_stale_after_reset_timeout_{false};
  quint64 playback_reset_generation_{0};
  quint64 pending_playback_reset_generation_{0};
  int playback_reset_attempts_{0};
  qint64 playback_position_ns_{0};
  qint64 playback_duration_ns_{0};
  std::optional<qint64> deferred_playback_seek_ns_;
  std::optional<qint64> pending_playback_seek_target_ns_;
  bool resume_progress_reset_waiting_for_seek_{false};
  quint64 playback_seek_generation_{0};
  quint64 pending_playback_seek_generation_{0};
  quint64 playback_seek_recovery_generation_{0};
  bool playback_seek_channel_available_{false};
  bool active_run_local_render_only_{false};
  std::optional<int> active_stitch_rotation_override_;
  bool calibration_pending_{false};
  bool calibration_dialog_failed_{false};
  QString calibration_failure_message_;
  std::string calibration_failure_binding_;
  hm::stitching::failure::Session calibration_failure_session_;
  bool calibration_waiting_for_playback_restart_{false};
  bool calibration_playback_restart_observed_{false};
  bool preview_focus_mode_{false};
  bool preview_layout_compacted_{false};
  int focused_preview_tab_{-1};
  QList<int> normal_main_log_sizes_;
  QList<int> normal_setup_preview_sizes_;
  quint64 preview_generation_{1};
  QString active_preview_channel_;
  QString pending_preview_channel_;
  quint64 pending_preview_generation_{0};
  int preview_recovery_attempts_{0};
  int preview_disable_attempts_{0};
  bool preview_runtime_ready_{false};
  bool preview_overlay_deferred_{false};
  quint64 deferred_preview_run_generation_{0};
  QString deferred_preview_channel_;
  std::optional<bool> deferred_render_audio_muted_;
  struct DeferredPreviewOverlays {
    bool players;
    bool play;
    bool rink;
    bool reconciliation;
  };
  std::optional<DeferredPreviewOverlays> deferred_preview_overlays_;
  std::set<QString> preview_frame_channels_received_;
  QString active_run_game_id_;
  QString active_archive_output_path_;
  QString active_archive_recovery_path_;
  QString active_program_4k_output_path_;
  QString active_program_4k_recovery_path_;
  qint64 active_program_4k_initial_size_{-1};
  qint64 active_program_4k_initial_mtime_ms_{-1};
  bool active_program_4k_video_is_hevc_{false};
  QString active_program_mobile_output_path_;
  QString active_program_mobile_recovery_path_;
  qint64 active_program_mobile_initial_size_{-1};
  qint64 active_program_mobile_initial_mtime_ms_{-1};
  bool active_program_mobile_video_is_hevc_{false};
  QString active_stitched_archive_output_path_;
  QString active_stitched_archive_recovery_path_;
  QFile archive_job_log_;
  QString archive_job_log_path_;
  QString archive_job_log_guard_path_;
  QStringList archive_job_log_cleanup_directories_;
  QStringList archive_job_log_recovery_paths_;
  QStringList archive_job_log_stale_paths_;
  quint64 archive_job_log_device_{0};
  quint64 archive_job_log_inode_{0};
  bool archive_job_log_enabled_{false};
  qint64 active_archive_initial_size_{-1};
  qint64 active_archive_initial_mtime_ms_{-1};
  bool active_archive_video_is_hevc_{false};
  qint64 active_stitched_archive_initial_size_{-1};
  qint64 active_stitched_archive_initial_mtime_ms_{-1};
  bool active_stitched_archive_video_is_hevc_{false};
  QString archive_job_log_output_kind_;
  std::deque<PendingArchiveFinalization> pending_archive_finalizations_;
  QString managed_archive_manifest_;
  QProcess* archive_finalize_process_{nullptr};
  QThread* telemetry_publication_worker_{nullptr};
  QDialog* archive_finalize_dialog_{nullptr};
  QLabel* archive_finalize_icon_{nullptr};
  QLabel* archive_finalize_headline_{nullptr};
  QLabel* archive_finalize_detail_{nullptr};
  QProgressBar* archive_finalize_progress_{nullptr};
  QPushButton* archive_finalize_ok_button_{nullptr};
  QString archive_finalize_source_path_;
  QString archive_finalize_source_guard_path_;
  QString archive_finalize_game_id_;
  QString archive_finalize_target_path_;
  QString archive_finalize_target_guard_path_;
  QString archive_finalize_partial_path_;
  QString archive_finalize_temporary_dir_;
  QString archive_finalize_blocked_source_path_;
  QString archive_finalize_stdout_buffer_;
  QString archive_finalize_error_output_;
  QString archive_finalize_pending_failure_detail_;
  QStringList archive_finalize_failure_summaries_;
  QStringList archive_finalize_cleanup_warnings_;
  QString archive_finalize_owner_lock_path_;
  qint64 archive_finalize_duration_us_{-1};
  int archive_finalize_owner_lock_fd_{-1};
  int archive_finalize_source_fd_{-1};
  int archive_finalize_target_fd_{-1};
  int archive_finalize_recovery_log_fd_{-1};
  quint64 archive_finalize_source_device_{0};
  quint64 archive_finalize_source_inode_{0};
  quint64 archive_finalize_target_device_{0};
  quint64 archive_finalize_target_inode_{0};
  quint64 archive_finalize_recovery_log_device_{0};
  quint64 archive_finalize_recovery_log_inode_{0};
  ArchiveFinalizeStage archive_finalize_stage_{ArchiveFinalizeStage::kIdle};
  bool archive_finalize_failed_{false};
  bool archive_finalize_is_stitched_{false};
  QString archive_finalize_output_id_{"archive-file"};
  // --start-time of the run that is producing the archives being finalized.
  qint64 active_run_start_time_ms_{0};
  bool have_published_archives_{false};
  bool active_run_is_calibration_{false};
  bool active_run_high_bit_depth_{false};
  bool active_run_high_bit_depth_resolved_{false};
  QString active_run_high_bit_depth_mode_;
  int active_run_source_count_{0};
  int active_run_unknown_source_count_{0};
  int active_run_minimum_source_bit_depth_{0};
  int active_calibration_control_points_{0};
  int active_calibration_frame_count_{0};
  int active_stitch_max_output_width_{0};
  bool active_run_autooptimizer_{false};
  QString active_stitch_frame_time_;
  hm::stitching::ControlPointFiltering active_control_point_filtering_;
  QString active_control_point_selection_{};
  QString active_control_point_resolution_{"native"};
  QString active_control_point_matcher_;
  QString active_mapping_backend_;
  hm::stitching::StitchCameraSelection active_camera_selection_;
  bool active_auto_input_lens_frozen_{false};
  QString active_projection_;
  std::vector<double> active_projection_parameters_;
  hm::stitching::StitchProjectionFraming active_projection_framing_;
  QString active_calibration_start_stage_;
  QString active_calibration_invalidation_id_;
  bool calibration_restart_requested_{false};
  bool active_force_reconfigure_{false};
  bool active_stitching_reframe_{false};
  bool active_stitching_review_{false};
  QString pipeline_stdout_buffer_;
  QString pipeline_stderr_buffer_;
  bool capture_complete_log_{false};
  QString complete_log_;
  QString scoreboard_selector_url_;
  QPushButton* scoreboard_select_button_{nullptr};
  QPushButton* scoreboard_camera_button_{nullptr};
  YAML::Node scoreboard_camera_config_;
  QComboBox* scoreboard_position_combo_{nullptr};
  QDoubleSpinBox* scoreboard_scale_spin_{nullptr};
  double saved_scoreboard_scale_{};
  QComboBox* scoreboard_display_combo_{nullptr};
  QPushButton* scoreboard_teams_button_{nullptr};
  hm::ui::ScoreboardTeams scoreboard_teams_, saved_scoreboard_teams_;
  QComboBox* scoreboard_layout_combo_{nullptr};
  QSpinBox* scoreboard_reading_rate_spin_{nullptr};
  int saved_scoreboard_reading_rate_{};
  // rink.scoreboard.readings.record: the next playback keeps its readings as a timeline with its archives.
  QCheckBox* scoreboard_timeline_check_{nullptr};
  bool saved_scoreboard_timeline_{false};
  // The box's help, which it shows but while no archive output is enabled.
  QString scoreboard_timeline_help_;
  // The frame rate Program plays the selected game's recordings at, as a header read on the layout check's
  // worker gave it. Empty until that read ends, and for a game whose recordings give none.
  std::optional<std::pair<int, int>> scoreboard_recording_rate_;
  QLineEdit* scoreboard_layout_path_{nullptr};
  QPushButton* scoreboard_manage_layouts_{nullptr};
  QFileSystemWatcher* scoreboard_layout_watcher_{nullptr};
  bool scoreboard_layout_probe_due_{true};
  bool scoreboard_layout_game_busy_{false};
  QThread* scoreboard_layout_probe_{nullptr};
  quint64 scoreboard_layout_revision_{0};
  QString scoreboard_layout_reason_;
  QString scoreboard_layout_game_;
  std::unique_ptr<QTemporaryDir> scoreboard_frame_directory_;
  QString scoreboard_playback_frame_reason_;
  quint64 scoreboard_manage_pause_{0};
  QJsonObject scoreboard_catalog_;
  bool scoreboard_game_catalog_{false};
  QString scoreboard_catalog_error_;
  // The text of each layout's own row in the Arena layout list, by what selects it: a bundled layout's identifier
  // or managed:<id>.
  std::map<QString, QString> scoreboard_layout_labels_;
  QString saved_scoreboard_display_, saved_scoreboard_layout_, scoreboard_unlisted_layout_;
  struct ScoreboardFlipControl {
    const char* key;
    QCheckBox* check{};
    bool saved{};
  };
  ScoreboardFlipControl scoreboard_flips_[2]{{"flip_horizontal"}, {"flip_vertical"}};
  QLabel* scoreboard_controls_status_{nullptr};
  QString saved_scoreboard_position_{"upper-left"};
  QString pending_scoreboard_property_;
  QString pending_scoreboard_value_;
  quint64 pending_scoreboard_run_{0};
  quint64 scoreboard_request_id_{0};
  bool scoreboard_runtime_ready_{false};
  bool scoreboard_reselect_waiting_{false};
  ScoreboardSelectionDialog* scoreboard_selection_dialog_{nullptr};
  ProjectionCropDialog* projection_crop_dialog_{nullptr};
  std::string pending_crop_geometry_;
  QDialog* rink_mask_paint_dialog_{nullptr};
  RinkLevelingDialog* rink_leveling_dialog_{nullptr};
  QDialog* calibration_dialog_{nullptr};
  QLabel* calibration_icon_{nullptr};
  QLabel* calibration_headline_{nullptr};
  QLabel* calibration_detail_{nullptr};
  // Scrolls calibration_detail_, whose text can be longer than the screen is high.
  QScrollArea* calibration_detail_scroll_{nullptr};
  // Runs placeFailedStitchingCalibrationDialog() shortly after the dialog last changed.
  QTimer* calibration_dialog_placement_{nullptr};
  QProgressBar* calibration_progress_{nullptr};
  QPushButton* calibration_ok_button_{nullptr};
  QPushButton* calibration_cancel_button_{nullptr};
  QString active_calibration_stage_;
  std::map<QString, QLabel*> calibration_stage_icons_;
  std::map<QString, QLabel*> calibration_stage_labels_;
  std::map<QString, QLabel*> calibration_stage_durations_;
  // How long each stage has been the active one in the calibration this dialog
  // shows: a clock that runs while the stage is active, and its total so far.
  struct CalibrationStageTime {
    QElapsedTimer running;
    qint64 total_ms{0};
  };
  std::map<QString, CalibrationStageTime> calibration_stage_times_;
  int dynamic_rtsp_count_{0};
  std::map<QString, QLabel*> output_states_;
  std::map<QString, QCheckBox*> output_toggles_;
  std::map<QString, QSlider*> camera_sliders_;
  std::map<QString, QWidget*> camera_control_rows_;
  std::map<QString, QSpinBox*> camera_spinboxes_;
  std::map<QString, QDoubleSpinBox*> camera_double_spinboxes_;
  std::map<QString, double> inherited_player_size_controls_;
  QString unavailable_playtracker_config_error_;
  // Defaulted controls after a failed load must never replace authoritative
  // game settings (in particular the attached calibration frame selection).
  QString saved_control_config_load_error_;
  std::map<QString, QCheckBox*> camera_checkboxes_;
  std::map<QString, QLabel*> camera_value_labels_;
  std::map<QString, QSlider*> stitched_color_sliders_;
  std::map<QString, QWidget*> stitched_color_control_rows_;
  std::map<QString, QCheckBox*> stitched_color_checkboxes_;
  std::map<QString, QLabel*> stitched_color_value_labels_;
  QLabel* stitched_color_precision_status_{nullptr};
  std::map<QString, double> camera_defaults_;
  std::optional<std::pair<double, double>> loaded_follower_scale_;
  bool editing_defaults_{false};
  bool building_defaults_template_{false};
  bool defaults_reset_pending_{false};
  bool defaults_save_retry_{false};
  YAML::Node defaults_template_;
  QPushButton* reset_defaults_button_{nullptr};
  YAML::Node baseline_config_;
  // Keep explicit layers separate for settings with canonical/native alias precedence.
  YAML::Node baseline_layer_;
  YAML::Node user_layer_;
  QString user_config_source_;
  QString baseline_config_root_;
  int runtime_control_debounce_ms_;
  int runtime_control_ack_timeout_ms_;
  int pipeline_stop_timeout_ms_;
  int pipeline_kill_timeout_ms_;
  bool default_drivegpt_database_enabled_;
  bool default_playback_realtime_;
  QString default_stitch_frame_time_{"00:00:00"};
  int default_stitch_control_points_{0};
  int default_stitch_max_output_width_{0};
  bool default_run_autooptimizer_{true};
  hm::stitching::ControlPointFiltering default_control_point_filtering_;
  QString default_control_point_selection_{};
  QString default_control_point_resolution_{"native"};
  // Seeded from the resolved baseline; configs/baseline.yaml owns the default.
  QString default_control_point_matcher_;
  QString default_mapping_backend_{"nona"};
  // Resolved from the baseline and the user layer in loadBaselineDefaults; no literal here.
  QString default_canvas_renderer_;
  std::vector<hm::stitching::StitchCameraConfiguration> camera_configurations_;
  hm::stitching::StitchCameraSelection default_camera_selection_;
  QString default_projection_{"general-panini"};
  std::map<QString, std::vector<double>> default_projection_parameters_;
  hm::stitching::StitchProjectionFraming default_projection_framing_;
  hm::stitching::StitchProjectionFraming loaded_projection_framing_;
  std::map<QString, double> saved_camera_controls_;
  // Preserve preset angles while the visible/effective values are forced to zero.
  std::map<QString, int> suppressed_crop_rotation_controls_;
  QLabel* crop_rotation_explanation_{nullptr};
  QString saved_high_bit_depth_mode_{"auto"};
  QString default_high_bit_depth_mode_;
  int saved_stitching_control_points_{0};
  int saved_stitching_calibration_frame_count_{0};
  int saved_stitch_max_output_width_{0};
  bool saved_run_autooptimizer_{false};
  QString development_runtime_root_;
  QString development_pipeline_runner_;
  hm::ui::BackendOptions backend_;
  QString initial_launch_game_;
  std::optional<bool> initial_program_requires_stitching_;
  std::unique_ptr<QTemporaryDir> backend_preview_directory_;
  std::unique_ptr<hm::ui::BackendPreview> backend_preview_;
  bool active_hockeymon_program_{false};
  bool active_backend_initial_launch_{false};
  bool backend_launch_received_{false};
  bool backend_launch_failed_{false};
  QStringList active_backend_output_kinds_;
  bool backend_publication_complete_{false};
  QString backend_publication_error_;
  QString development_bazel_bin_;
  QString saved_stitch_frame_time_;
  hm::stitching::ControlPointFiltering saved_control_point_filtering_;
  QString saved_control_point_selection_{};
  QString saved_control_point_resolution_{"native"};
  QString saved_blend_mode_{"laplacian"};
  double saved_blend_feather_fraction_{0.05};
  QString saved_control_point_matcher_;
  QString saved_mapping_backend_;
  QString saved_canvas_renderer_;
  hm::stitching::StitchCameraSelection saved_camera_selection_;
  bool saved_auto_input_lens_frozen_{false};
  QString saved_projection_;
  std::map<QString, std::vector<double>> projection_parameter_values_;
  std::map<QString, double> projection_fov_values_;
  std::map<QString, std::vector<double>> saved_projection_parameters_;
  hm::stitching::StitchProjectionFraming saved_projection_framing_;
  QString projection_parameter_controls_projection_;
  QString projection_fov_controls_projection_;
  std::set<QString> preset_save_retry_game_ids_;
  std::vector<PendingRuntimeControl> pending_runtime_controls_;
  std::map<quint64, RuntimeControlBatch> runtime_control_batches_;
  std::map<QString, int> scheduled_rotation_controls_;
  std::map<QString, double> scheduled_playtracker_controls_;
  std::map<QString, double> staged_playtracker_controls_;
  std::map<QString, double> applied_camera_controls_;
  std::map<QString, double> approved_camera_controls_;
  bool staged_playtracker_force_all_targets_{false};
  bool camera_apply_in_flight_{false};
  bool camera_apply_force_all_targets_{false};
  std::set<QString> failed_camera_controls_;
  std::map<QString, int> scheduled_playcropper_controls_;
  // Player-analytics drawing selection waiting to reach a running pipeline,
  // and the one it is already showing. Drawing is the only live part of the
  // Players tab; compute choices wait for the next run.
  std::optional<unsigned> scheduled_player_drawing_layers_;
  std::optional<unsigned> published_player_drawing_layers_;
  std::optional<unsigned> pending_player_drawing_layers_;
  quint64 player_drawing_request_{0};
  bool scheduled_rotation_controls_ready_{false};
  bool live_rotation_authorization_pending_{false};
  bool deferred_restart_requested_{false};
  bool deferred_play_requested_{false};
  quint64 deferred_restart_pipeline_generation_{0};
  QString deferred_restart_game_id_;
  QString deferred_play_chapter_warning_;
  std::optional<LiveRotationAuthorization> active_live_rotation_authorization_;
  std::unique_ptr<hm::stitching::LiveRotationConfigOwner> live_rotation_config_owner_;
  QString pending_finished_game_inventory_directory_;
  std::function<void()> pending_pipeline_completion_;
  bool close_waiting_for_live_rotation_authorization_{false};
  bool scheduled_playtracker_controls_ready_{false};
  bool scheduled_playcropper_controls_ready_{false};
  bool scheduled_player_drawing_ready_{false};
  std::optional<std::map<QString, double>> publishing_playtracker_controls_;
  bool scheduled_playtracker_force_all_targets_{false};
  bool publishing_playtracker_force_all_targets_{false};
  quint64 next_runtime_control_batch_id_{0};
  quint64 pipeline_run_generation_{0};
  // The run whose runner has acknowledged a stitched-output epoch from this
  // window. Its stitcher makes the turned output's rink mask in the running
  // graph and no runner restarts playback for it.
  quint64 live_rotation_epoch_run_generation_{0};
  quint64 scheduled_rotation_control_generation_{0};
  quint64 scheduled_playtracker_control_generation_{0};
  quint64 scheduled_playcropper_control_generation_{0};
  quint64 scheduled_player_drawing_generation_{0};
  QString last_playtracker_runtime_snapshot_;
};
