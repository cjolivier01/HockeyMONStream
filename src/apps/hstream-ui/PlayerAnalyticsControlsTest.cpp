#include "src/apps/hstream-ui/PlayerAnalyticsControls.h"
#include "src/apps/hstream-ui/ScrollAreaReveal.h"

#include "hstream/src/libs/player_analytics/Types.h"

#include <QtTest/qtestmouse.h>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QTemporaryDir>
#include <QtGui/QRegion>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QStyle>
#include <QtWidgets/QStyleOptionButton>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>

namespace {
void Require(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}
template <class T>
T* Control(PlayerAnalyticsControls& widget, const char* name) {
  auto* result = widget.findChild<T*>(name);
  Require(result != nullptr, name);
  return result;
}
void SelectModel(PlayerAnalyticsControls& widget, const char* name, const char* id) {
  auto* control = Control<QComboBox>(widget, name);
  const int index = control->findData(id);
  Require(index >= 0, "Requested model choice is missing");
  control->setCurrentIndex(index);
}
void Write(const QString& path, const QByteArray& text) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile file(path);
  Require(file.open(QIODevice::WriteOnly) && file.write(text) == text.size(), "Cannot create test configuration");
}
YAML::Node Defaults() {
  // The team block mirrors configs/baseline.yaml: the feature has no
  // compiled-in tuning, so a baseline layer that omits it is not a valid
  // starting point for this widget.
  return YAML::Load(
      "plot: {plot_pose: false, plot_actions: false, plot_jersey_numbers: false, plot_teams: false}\n"
      "game: {home_is_dark: null}\n"
      "team: {enabled: false, rate_hz: 2, warmup_samples: 200, refit_interval: 600, min_margin: 0.12,\n"
      "       min_lightness_gap: 6.0, min_cluster_share: 0.25, acquisition_evidence: 1.0,\n"
      "       switch_hysteresis: 1.35, min_track_height: 60,\n"
      "       model: reidentificationnet-deployable-v1.2}\n"
      "pipeline: {primary-gie: {enable: 1}, tracker: {enable: 1}}\n");
}
YAML::Node PoseManifest() {
  auto node = YAML::Load(R"(
schema_version: 1
feature: pose
model_family: rtmpose
model_id: ui-metadata-test
source: {url: 'https://example.invalid/model.pth', license: Apache-2.0}
onnx: {file: model.onnx, opset: 17}
engine: {file: model.engine, tensorrt_version: '10.3.0', tensorrt_build_version: 1,
         cuda_runtime_version: 12060, gpu_name: Example GPU, compute_capability: '8.7', precision: fp16, max_batch: 8}
inputs: [{name: image, dtype: float32, shape: [-1,3,256,192]}]
outputs: [{name: simcc_x, dtype: float32, shape: [-1,17,384]}, {name: simcc_y, dtype: float32, shape: [-1,17,512]}]
topology_id: coco17
preprocessing: {id: rtmpose-coco17-affine-v1, color: rgb,
                mean: [123.675,116.28,103.53], std: [58.395,57.12,57.375],
                padding: 1.25, simcc_split_ratio: 2, flip_test: false}
)");
  for (const char* section : {"source", "onnx", "engine"})
    node[section]["sha256"] = std::string(64, 'a');
  node["source"]["config_sha256"] = std::string(64, 'b');
  return node;
}
YAML::Node TeamManifest() {
  auto node = PoseManifest();
  node["feature"] = "team";
  node["model_family"] = "reidentificationnet";
  node["inputs"] = YAML::Load("[{name: input, dtype: float32, shape: [-1,3,256,128]}]");
  node["outputs"] = YAML::Load("[{name: fc_pred, dtype: float32, shape: [-1,256]}]");
  node.remove("topology_id");
  node["preprocessing"] = YAML::Load(
      "{id: reidentificationnet-rgb-bilinear-v1, color: rgb, interpolation: bilinear, "
      "offsets: [123.675,116.28,103.53], scale: 0.01735207357279195}");
  return node;
}
QString Bundle(const QString& root, const QString& name, const YAML::Node& manifest = PoseManifest()) {
  const QString path = QDir(root).filePath(name);
  Require(QDir().mkpath(path), "Cannot create bundle fixture");
  Write(QDir(path).filePath("manifest.json"), QByteArray::fromStdString(YAML::Dump(manifest)));
  // Deliberately not real models. The UI may stat their existence but must never
  // deserialize/read them; runtime compatibility is the native engine's job.
  Write(QDir(path).filePath("model.engine"), "not an engine");
  Write(QDir(path).filePath("model.onnx"), "not an onnx");
  return path;
}
void PoseDrawingAndRate() {
  PlayerAnalyticsControls widget;
  widget.loadConfig(Defaults(), YAML::Node(), YAML::Node(), "/configs");
  auto* continuous = Control<QCheckBox>(widget, "playerContinuousPoseDrawing");
  auto* rate = Control<QLineEdit>(widget, "playerPoseRate");
  Require(continuous->isChecked() && rate->text() == "10" && !widget.isDirty(), "Pose defaults differ from runtime");
  continuous->setChecked(false);
  rate->setText("fps");
  Control<QCheckBox>(widget, "playerPoseEnable")->setChecked(true);
  Control<QCheckBox>(widget, "playerActionEnable")->setChecked(true);
  Require(widget.validateForRun().isEmpty(), "Every-frame pose rejected with actions enabled");
  Require(
      widget.arguments().contains("--options=pipeline.player-analytics.pose.rate-hz=fps") &&
          widget.arguments().contains("--options=pipeline.player-analytics.pose.continuous-drawing=false"),
      "Unsaved pose cadence/drawing choice was not exported");
  YAML::Node saved;
  Require(widget.applyChanges(saved).isEmpty(), "Cannot save pose preferences");
  widget.loadConfig(Defaults(), YAML::Node(), saved, "/configs");
  Require(!continuous->isChecked() && rate->text() == "fps" && !widget.isDirty(), "Pose preferences did not reload");
  rate->setText("invalid");
  Require(!widget.validateForRun().isEmpty(), "Invalid pose cadence accepted");
  widget.resetToDefaults();
  Require(continuous->isChecked() && rate->text() == "10", "Pose defaults were not restored");
  widget.loadConfig(
      Defaults(),
      YAML::Load("pipeline: {player-analytics: {pose: {continuous-drawing: false, rate-hz: 20}}}"),
      YAML::Load("pipeline: {player-analytics: {pose: {continuous-drawing: true, rate-hz: fps}}}"),
      "/configs");
  Require(continuous->isChecked() && rate->text() == "fps", "Game pose preferences lost layer precedence");
}
void Disabled() {
  PlayerAnalyticsControls widget;
  const auto invalid = YAML::Load(R"(
pipeline:
  player-analytics:
    pose: {enable: false, bundle: /proc/1/analytics-disabled-do-not-open, rate-hz: broken}
    jersey: {enable: false, bundle: [invalid], roi-mode: unknown}
    action: {enable: false, bundle: /proc/1/analytics-disabled-do-not-open}
    max-due-rois: invalid
  tracker: {reid-enable: false, reid-config-file: /proc/1/analytics-disabled-do-not-open, ll-config-file: custom.yaml}
)");
  widget.loadConfig(Defaults(), YAML::Node(), invalid, "/configs");
  Require(!widget.isDirty() && widget.validateForRun().isEmpty(), "Disabled inference inspected model limits/paths");
  const std::string before = YAML::Dump(invalid);
  auto saved = YAML::Clone(invalid);
  Require(
      widget.applyChanges(saved).isEmpty() && YAML::Dump(saved) == before, "Unrelated save rewrote native settings");
  Control<QCheckBox>(widget, "playerDrawPose")->setChecked(true);
  Control<QCheckBox>(widget, "playerDrawActions")->setChecked(true);
  Require(
      widget.validateForRun().isEmpty() && !Control<QCheckBox>(widget, "playerPoseEnable")->isChecked(),
      "Drawing activated compute or validated disabled models");
  const auto args = widget.arguments();
  Require(
      args.contains("--options=plot.plot_pose=true") &&
          args.contains("--options=pipeline.player-analytics.draw-pose=true") && !args.join(' ').contains("bundle=") &&
          !args.join(' ').contains("reid-config-file="),
      "Drawing preferences or disabled argument omission incorrect");
}
void ModelChoices(const QString& root) {
  PlayerAnalyticsControls widget;
  widget.loadConfig(Defaults(), YAML::Node(), YAML::Node(), root);
  const std::array<std::array<const char*, 3>, 4> models{{
      {{"playerPoseModel", "playerPoseEnable", "rtmpose-m-coco17-256x192"}},
      {{"playerJerseyModel", "playerJerseyEnable", "parseq-hockey-cvprw2024"}},
      {{"playerActionModel", "playerActionEnable", "stgcnpp-coco2d-joint-ntu60"}},
      {{"playerReidModel", "playerReidEnable", "deepstream"}},
  }};
  for (const auto& model : models) {
    Require(
        Control<QComboBox>(widget, model[0])->currentData() == model[2],
        "Missing settings did not select built-in model");
    Control<QCheckBox>(widget, model[1])->setChecked(true);
  }
  Require(
      Control<QComboBox>(widget, "playerJerseyModel")->currentText().contains("noncommercial") &&
          Control<QComboBox>(widget, "playerActionModel")->currentText().contains("generic activities"),
      "Model choices omitted license or activity scope");
  Require(
      widget.validateForRun().isEmpty() && Control<QLineEdit>(widget, "playerPoseBundle")->parentWidget()->isHidden() &&
          Control<QLineEdit>(widget, "playerReidConfig")->parentWidget()->isHidden(),
      "Built-in models required local files or exposed custom paths");
  const auto arguments = widget.arguments();
  for (const auto& model : models)
    Require(arguments.join(' ').contains(model[2]), "Enabled model selection missing from launch/export");
  Require(
      !arguments.join(' ').contains(".bundle=") && !arguments.join(' ').contains("reid-config-file="),
      "Built-in models exported custom path overrides");
  YAML::Node saved;
  Require(widget.applyChanges(saved).isEmpty(), "Cannot save default model enable choices");
  Require(
      !static_cast<const YAML::Node&>(saved["pipeline"]["player-analytics"]["pose"])["model"].IsDefined(),
      "Enabling a feature materialized an unedited model leaf");
  widget.loadConfig(Defaults(), YAML::Node(), saved, root);
  Require(!widget.isDirty() && widget.arguments() == arguments, "Built-in launch/export changed after save/reload");
  SelectModel(widget, "playerReidModel", "reidentificationnet-deployable-v1.2");
  Require(
      widget.validateForRun().isEmpty() &&
          widget.arguments().contains("--options=pipeline.tracker.reid-model=reidentificationnet-deployable-v1.2"),
      "Alternative NVIDIA appearance model required manual preparation or was not exported");
  SelectModel(widget, "playerReidModel", "deepstream");
  SelectModel(widget, "playerPoseModel", "custom");
  Require(
      !Control<QLineEdit>(widget, "playerPoseBundle")->parentWidget()->isHidden() && !widget.validateForRun().isEmpty(),
      "Explicit Custom accepted an empty path or failed to reveal its control");
  Control<QLineEdit>(widget, "playerPoseBundle")->setText(Bundle(root, "custom-selected-pose"));
  Require(widget.validateForRun().isEmpty(), "Custom model failed while other features used built-ins");

  auto legacy = YAML::Load(
      "pipeline: {player-analytics: {pose: {enable: true, bundle: /missing/legacy/pose, rate-hz: 20}}, "
      "tracker: {reid-enable: true, reid-config-file: /missing/legacy/reid}}");
  widget.loadConfig(Defaults(), YAML::Node(), legacy, root);
  Require(
      Control<QComboBox>(widget, "playerPoseModel")->currentData() == "custom" &&
          Control<QComboBox>(widget, "playerReidModel")->currentData() == "custom" && !widget.isDirty(),
      "Legacy custom paths were silently replaced by built-ins");
  const auto before = YAML::Dump(legacy);
  Require(
      widget.applyChanges(legacy).isEmpty() && YAML::Dump(legacy) == before, "Unedited legacy models were rewritten");
  SelectModel(widget, "playerPoseModel", models[0][2]);
  SelectModel(widget, "playerReidModel", models[3][2]);
  Require(widget.validateForRun().isEmpty(), "Built-in selections inspected retained custom paths");
  Require(widget.applyChanges(legacy).isEmpty(), "Cannot persist model selections");
  Require(
      legacy["pipeline"]["player-analytics"]["pose"]["bundle"].as<std::string>() == "/missing/legacy/pose" &&
          legacy["pipeline"]["player-analytics"]["pose"]["rate-hz"].as<int>() == 20 &&
          legacy["pipeline"]["tracker"]["reid-config-file"].as<std::string>() == "/missing/legacy/reid",
      "Model selection rewrote unedited legacy paths or advanced settings");
  widget.loadConfig(Defaults(), YAML::Node(), legacy, root);
  Require(!widget.isDirty() && widget.validateForRun().isEmpty(), "Saved built-in choices reverted to legacy paths");
  SelectModel(widget, "playerPoseModel", "custom");
  Require(widget.validateForRun().contains("Missing pose"), "Returning to Custom lost its retained path");

  auto user = YAML::Load("pipeline: {player-analytics: {pose: {bundle: /inherited/pose}}}");
  auto game = YAML::Load("pipeline: {player-analytics: {pose: {enable: true, model: rtmpose-m-coco17-256x192}}}");
  widget.loadConfig(Defaults(), user, game, root);
  Require(widget.validateForRun().isEmpty(), "Game model did not override inherited custom selection");
  widget.resetToDefaults();
  Require(
      Control<QComboBox>(widget, "playerPoseModel")->currentData() == "custom", "Reset lost inherited custom model");

  game["pipeline"]["player-analytics"]["pose"]["model"] = "unrecognized-pose";
  widget.loadConfig(Defaults(), YAML::Node(), game, root);
  Require(
      Control<QComboBox>(widget, "playerPoseModel")->currentData() == "unrecognized-pose" &&
          widget.validateForRun().contains("not a supported model") && !widget.isDirty(),
      "Unknown saved model was silently reinterpreted");
  Control<QCheckBox>(widget, "playerPoseEnable")->setChecked(false);
  Require(widget.validateForRun().isEmpty(), "Disabled unsupported model blocked playback");
  auto unknown_reid = YAML::Load("pipeline: {tracker: {reid-enable: true, reid-model: future-reid}}");
  widget.loadConfig(Defaults(), YAML::Node(), unknown_reid, root);
  Require(
      Control<QComboBox>(widget, "playerReidModel")->currentData() == "future-reid" &&
          widget.validateForRun().contains("Unsupported player appearance"),
      "Unknown ReID model was silently reinterpreted");
  auto malformed = YAML::Load(
      "pipeline: {player-analytics: {pose: {enable: true, bundle: [invalid]}}, "
      "tracker: {reid-enable: true, reid-config-file: {invalid: path}}}");
  widget.loadConfig(Defaults(), YAML::Node(), malformed, root);
  Require(!widget.validateForRun().isEmpty(), "Malformed implicit custom path was silently reinterpreted");
  SelectModel(widget, "playerPoseModel", models[0][2]);
  SelectModel(widget, "playerReidModel", models[3][2]);
  Require(widget.validateForRun().isEmpty(), "Explicit built-in models inspected malformed stale custom paths");
  Require(
      widget.applyChanges(malformed).isEmpty() &&
          malformed["pipeline"]["player-analytics"]["pose"]["bundle"].IsSequence() &&
          malformed["pipeline"]["tracker"]["reid-config-file"].IsMap(),
      "Repairing model selections rewrote unrelated malformed custom paths");
  auto null_models = YAML::Load(
      "pipeline: {player-analytics: {pose: {enable: true, model: null}}, "
      "tracker: {reid-enable: true, reid-model: null}}");
  widget.loadConfig(Defaults(), YAML::Node(), null_models, root);
  Require(
      widget.validateForRun().isEmpty() &&
          Control<QComboBox>(widget, "playerPoseModel")->currentData() == models[0][2] &&
          Control<QComboBox>(widget, "playerReidModel")->currentData() == models[3][2],
      "Null selections did not use the native default-model semantics");
  SelectModel(widget, "playerPoseModel", "custom");
  Control<QLineEdit>(widget, "playerPoseBundle")->setText("/retained/unused-custom-path");
  SelectModel(widget, "playerPoseModel", models[0][2]);
  Require(widget.validateForRun().isEmpty(), "Returning to an implicit built-in let its edited custom path take over");
  Require(widget.applyChanges(null_models).isEmpty(), "Cannot save a returned built-in choice");
  widget.loadConfig(Defaults(), YAML::Node(), null_models, root);
  Require(
      widget.validateForRun().isEmpty() && Control<QComboBox>(widget, "playerPoseModel")->currentData() == models[0][2],
      "Edited custom path changed a returned built-in selection after reload");
  auto implicit_custom = YAML::Load("pipeline: {tracker: {reid-enable: true, reid-config-file: /legacy/reid.yaml}}");
  widget.loadConfig(Defaults(), YAML::Node(), implicit_custom, root);
  Control<QLineEdit>(widget, "playerReidConfig")->clear();
  Require(!widget.validateForRun().isEmpty(), "Clearing an implicit custom path silently selected the default model");
  Require(widget.applyChanges(implicit_custom).isEmpty(), "Cannot preserve explicit Custom after clearing its path");
  widget.loadConfig(Defaults(), YAML::Node(), implicit_custom, root);
  Require(
      Control<QComboBox>(widget, "playerReidModel")->currentData() == "custom" && !widget.validateForRun().isEmpty(),
      "Cleared Custom path became a built-in after reload");
}
void LegacyProgramBoxes(const QString& root) {
  PlayerAnalyticsControls widget;
  auto defaults = Defaults();
  defaults["plot"]["debug_play_tracker"] = false;
  defaults["plot"]["plot_individual_player_tracking"] = false;
  auto game = YAML::Load("plot: {debug_play_tracker: true, retained: yes}");
  widget.loadConfig(defaults, YAML::Node(), game, root);
  auto* boxes = Control<QCheckBox>(widget, "playerDrawBoxes");
  Require(boxes->isChecked() && !widget.isDirty(), "Legacy debug boxes were not reflected in controls");
  const auto original = YAML::Dump(game);
  Require(
      widget.applyChanges(game).isEmpty() && YAML::Dump(game) == original,
      "Unchanged debug-only save rewrote its configuration");
  Require(
      !widget.arguments().join(' ').contains("plot-player-tracking=") &&
          !widget.arguments().join(' ').contains("plot_individual_player_tracking="),
      "Unchanged box arguments overrode inherited native/debug settings");
  boxes->setChecked(false);
  Require(
      widget.arguments().contains("--options=pipeline.hmplaycropper.plot-player-tracking=false"),
      "Explicit box edit did not reach launch/export");
  Require(
      widget.applyChanges(game).isEmpty() && game["plot"]["debug_play_tracker"].as<bool>() &&
          !game["pipeline"]["hmplaycropper"]["plot-player-tracking"].as<bool>(),
      "Box edit disabled other debug layers or failed to persist its override");
  widget.loadConfig(defaults, YAML::Node(), game, root);
  Require(!boxes->isChecked() && !widget.isDirty(), "Saved override lost against same-layer debug OR");
  auto user = YAML::Load("plot: {debug_play_tracker: true}");
  game = YAML::Load("plot: {plot_individual_player_tracking: false}");
  widget.loadConfig(defaults, user, game, root);
  Require(boxes->isChecked(), "Later individual false erased inherited debug true");
  user["pipeline"]["hmplaycropper"]["plot-player-tracking"] = false;
  widget.loadConfig(defaults, user, game, root);
  Require(!boxes->isChecked(), "False canonical rank displaced native override of true source");
  game["plot"]["debug_play_tracker"] = true;
  widget.loadConfig(defaults, user, game, root);
  Require(boxes->isChecked(), "Later true debug source did not override older native false");
}
void LayersAndPersistence(const QString& root) {
  PlayerAnalyticsControls widget;
  int changes = 0;
  widget.setChangedCallback([&] { ++changes; });
  auto defaults = Defaults();
  defaults["pipeline"]["player-analytics"]["draw-pose"] = true;
  auto user = YAML::Load("plot: {plot_pose: false}\npipeline: {player-analytics: {pose: {rate-hz: 20}}}");
  auto game = YAML::Load(R"(
plot: {plot_pose: true, unknown_flag: keep}
pipeline:
  tracker: {ll-config-file: existing-native.yaml, private: {retain: yes}}
  hmplaycropper: {private-properties: {plot-player-tracking: 1, retained: custom}}
  player-analytics:
    draw-pose: false
    gpu-id: 2
    max-due-rois: 12
    jersey: {confidence-threshold: 0.91, future-option: [a,b]}
    custom-model-option: keep
)");
  widget.loadConfig(defaults, YAML::Node(), YAML::Node(), root);
  Require(Control<QCheckBox>(widget, "playerDrawPose")->isChecked(), "Same-default native did not beat canonical");
  widget.loadConfig(defaults, user, YAML::Node(), root);
  Require(
      !Control<QCheckBox>(widget, "playerDrawPose")->isChecked(), "Higher user canonical did not beat default native");
  widget.loadConfig(defaults, user, game, root);
  Require(
      !widget.isDirty() && changes == 0 && !Control<QCheckBox>(widget, "playerDrawPose")->isChecked(),
      "Load emitted edits or ignored same-game native drawing");
  Control<QCheckBox>(widget, "playerDrawPose")->setChecked(true);
  Control<QCheckBox>(widget, "playerDrawBoxes")->setChecked(true);
  Require(widget.isDirty(), "Drawing edits did not mark dirty");
  Require(widget.applyChanges(game).isEmpty(), "Cannot save drawing choices");
  Require(
      game["plot"]["plot_pose"].as<bool>() && game["pipeline"]["player-analytics"]["draw-pose"].as<bool>() &&
          game["pipeline"]["tracker"]["ll-config-file"].as<std::string>() == "existing-native.yaml" &&
          game["pipeline"]["player-analytics"]["jersey"]["future-option"].size() == 2 &&
          game["pipeline"]["player-analytics"]["gpu-id"].as<int>() == 2 &&
          game["pipeline"]["hmplaycropper"]["private-properties"]["plot-player-tracking"].as<int>() == 1 &&
          game["pipeline"]["hmplaycropper"]["private-properties"]["retained"].as<std::string>() == "custom" &&
          game["plot"]["unknown_flag"].as<std::string>() == "keep",
      "Edited canonical drawing failed to reconcile its alias or destroyed advanced/native keys");
  const auto path = QDir(root).filePath("_hockeymon/config.yaml");
  Write(path, QByteArray::fromStdString(YAML::Dump(game)));
  widget.loadConfig(defaults, user, YAML::LoadFile(path.toStdString()), root);
  Require(
      !widget.isDirty() && Control<QCheckBox>(widget, "playerDrawPose")->isChecked(), "Saved drawing failed reload");
  const auto unchanged = YAML::Dump(game);
  Require(
      widget.applyChanges(game).isEmpty() && YAML::Dump(game) == unchanged,
      "Repeated save changed unknown/native values");
  widget.resetToDefaults();
  Require(
      widget.isDirty() && !Control<QCheckBox>(widget, "playerDrawPose")->isChecked(),
      "Reset did not restore inherited choice");
  widget.loadConfig(defaults, user, YAML::Node(), root);
  Require(
      !widget.isDirty() && !Control<QCheckBox>(widget, "playerDrawBoxes")->isChecked(),
      "Unsaved edits leaked between games");
  // A null canonical mapping is suppressed and retains a lower native value.
  auto null_user = YAML::Load("plot: {plot_pose: null}");
  widget.loadConfig(defaults, null_user, YAML::Node(), root);
  Require(Control<QCheckBox>(widget, "playerDrawPose")->isChecked(), "Null canonical erased inherited native drawing");
  widget.loadConfig(defaults, YAML::Node(), YAML::Load("pipeline: {player-analytics: null}"), root);
  Require(!Control<QCheckBox>(widget, "playerDrawPose")->isChecked(), "Null native subtree retained removed drawing");
  defaults = Defaults();
  defaults["plot"]["plot_pose"] = true;
  defaults["pipeline"]["player-analytics"]["pose"]["enable"] = true;
  defaults["pipeline"]["player-analytics"]["pose"]["bundle"] = "/inherited/pose";
  widget.loadConfig(defaults, null_user, YAML::Load("pipeline: {player-analytics: {pose: null}}"), root);
  Require(
      !Control<QCheckBox>(widget, "playerPoseEnable")->isChecked() &&
          Control<QLineEdit>(widget, "playerPoseBundle")->text().isEmpty() &&
          !Control<QCheckBox>(widget, "playerDrawPose")->isChecked() && widget.validateForRun().isEmpty() &&
          widget.arguments().contains("--options=pipeline.player-analytics.pose.enable=false"),
      "Null subtree retained inherited inference or null canonical mapping");
}
void DependenciesAndExport(const QString& root) {
  PlayerAnalyticsControls widget;
  auto defaults = Defaults();
  widget.loadConfig(defaults, YAML::Node(), YAML::Node(), root);
  Control<QCheckBox>(widget, "playerPoseEnable")->setChecked(true);
  Control<QCheckBox>(widget, "playerActionEnable")->setChecked(true);
  SelectModel(widget, "playerPoseModel", "rtmpose-m-harpet18-256x192");
  Require(widget.validateForRun().contains("same joint layout"), "Mixed hockey/COCO pair was accepted");
  SelectModel(widget, "playerActionModel", "stgcnpp-harpet18-actions4");
  Require(widget.validateForRun().isEmpty(), "Paired hockey selections require no custom files");
  Require(
      widget.arguments().contains("--options=pipeline.player-analytics.action.model=stgcnpp-harpet18-actions4"),
      "Hockey model selection did not reach the runner");
  widget.loadConfig(defaults, YAML::Node(), YAML::Node(), root);
  Control<QCheckBox>(widget, "playerActionEnable")->setChecked(true);
  SelectModel(widget, "playerActionModel", "custom");
  Control<QLineEdit>(widget, "playerActionBundle")->setText("/missing/action");
  Require(widget.validateForRun().contains("require explicit pose"), "Action without pose was accepted");
  widget.loadConfig(defaults, YAML::Node(), YAML::Node(), root);
  Control<QCheckBox>(widget, "playerJerseyEnable")->setChecked(true);
  SelectModel(widget, "playerJerseyModel", "custom");
  Control<QLineEdit>(widget, "playerJerseyBundle")->setText("/missing/jersey");
  Require(widget.validateForRun().contains("Missing jersey"), "BBox jersey incorrectly required pose");
  Control<QComboBox>(widget, "playerJerseyRoiMode")->setCurrentIndex(1);
  Require(widget.validateForRun().contains("require explicit pose"), "Guided jersey without pose accepted");
  auto advanced = YAML::Load(
      "pipeline: {player-analytics: {pose: {enable: 1, bundle: x, rate-hz: 9}, action: {enable: 1, bundle: y}}}");
  widget.loadConfig(defaults, YAML::Node(), advanced, root);
  Require(widget.validateForRun().contains("rate-hz >= 10"), "Action ignored inherited pose rate prerequisite");
  advanced = YAML::Load(
      "pipeline: {player-analytics: {pose: {enable: 1, bundle: x}, jersey: {enable: 1, bundle: y, roi-mode: pose}, max-due-rois: 1}}");
  widget.loadConfig(defaults, YAML::Node(), advanced, root);
  Require(widget.validateForRun().contains("max-due-rois >= 2"), "Guided budget prerequisite missing");
  widget.loadConfig(defaults, YAML::Node(), YAML::Node(), root);
  const auto bundle = Bundle(root, "prepared pose with spaces");
  Control<QCheckBox>(widget, "playerPoseEnable")->setChecked(true);
  SelectModel(widget, "playerPoseModel", "custom");
  Control<QLineEdit>(widget, "playerPoseBundle")->setText("prepared pose with spaces");
  Require(
      widget.validateForRun().isEmpty(), "UI attempted model deserialization or rejected valid metadata prerequisites");
  const auto unsaved = widget.arguments();
  Require(
      unsaved.contains("--options=pipeline.player-analytics.pose.enable=true") &&
          unsaved.contains("--options=pipeline.player-analytics.pose.bundle=" + bundle),
      "Unsaved effective choices/relative bundle did not reach runner arguments");
  YAML::Node saved;
  Require(widget.applyChanges(saved).isEmpty(), "Cannot persist enabled choice");
  widget.loadConfig(defaults, YAML::Node(), saved, root);
  Require(!widget.isDirty() && widget.arguments() == unsaved, "Save/reload changed effective exported arguments");
  QFile::remove(QDir(bundle).filePath("model.engine"));
  Require(
      widget.validateForRun().contains("Missing or unreadable prepared pose"), "Missing prepared engine not diagnosed");
  Write(QDir(bundle).filePath("model.engine"), "metadata-only test");
  defaults["pipeline"]["tracker"]["enable"] = 0;
  widget.loadConfig(defaults, YAML::Node(), saved, root);
  Require(widget.validateForRun().contains("tracker.enable"), "Disabled tracker prerequisite not shown");
  defaults = Defaults();
  defaults["pipeline"]["primary-gie"]["enable"] = 0;
  widget.loadConfig(defaults, YAML::Node(), saved, root);
  Require(widget.validateForRun().contains("primary-gie.enable"), "Disabled detector prerequisite not shown");
  defaults = Defaults();
  const auto special = Bundle(root, "saved,pose=one");
  saved["pipeline"]["player-analytics"]["pose"]["bundle"] = special.toStdString();
  widget.loadConfig(defaults, YAML::Node(), saved, root);
  Require(
      widget.validateForRun().isEmpty() && !widget.arguments().join(' ').contains("pose.bundle="),
      "Valid unchanged delimiter path was rejected or misserialized");
  Control<QLineEdit>(widget, "playerPoseBundle")->setText(special + "x");
  Require(
      widget.validateForRun().contains("unsaved custom model"), "Unrepresentable unsaved path was silently dropped");
}
void ReId(const QString& root) {
  PlayerAnalyticsControls widget;
  widget.loadConfig(Defaults(), YAML::Node(), YAML::Node(), root);
  Control<QCheckBox>(widget, "playerReidEnable")->setChecked(true);
  Require(widget.validateForRun().isEmpty(), "Built-in appearance matching required an existing configuration");
  SelectModel(widget, "playerReidModel", "custom");
  Require(widget.validateForRun().contains("prepared configuration"), "ReID without configuration accepted");
  const auto config = QDir(root).filePath("reid.yaml");
  Write(config, "ReID: {modelEngineFile: reid.engine}\n");
  Control<QLineEdit>(widget, "playerReidConfig")->setText("reid.yaml");
  Require(widget.validateForRun().contains("modelEngineFile"), "Missing ReID engine not reported");
  Require(widget.validateForRun(true).isEmpty(), "Historical tracks required an unused ReID engine");
  Require(!widget.validateForRun(false, true).isEmpty(), "Historical detections bypassed a live ReID prerequisite");
  Write(QDir(root).filePath("reid.engine"), "not read by UI");
  Require(
      widget.validateForRun().isEmpty() &&
          widget.arguments().contains("--options=pipeline.tracker.reid-config-file=" + config),
      "Prepared ReID prerequisite/export path failed");
  Control<QCheckBox>(widget, "playerReidEnable")->setChecked(false);
  Control<QLineEdit>(widget, "playerReidConfig")->setText("/proc/1/analytics-disabled-do-not-open");
  Require(widget.validateForRun().isEmpty(), "Disabled ReID inspected retained path");
}
// Ticking the team box must not block the run. The configurator's canonical
// mapping has not run at UI time, so the widget has to apply the same table
// itself -- without it the preview reports a missing baseline value the
// operator has no control to supply.
void TeamEnableIsUsable() {
  PlayerAnalyticsControls widget;
  widget.loadConfig(Defaults(), YAML::Node(), YAML::Node(), "/configs");
  Require(widget.validateForRun().isEmpty(), "A fresh widget failed validation");
  Control<QCheckBox>(widget, "playerTeamEnable")->setChecked(true);
  const QString error = widget.validateForRun();
  Require(error.isEmpty(), "Enabling team blocked the run: " + std::string(error.toUtf8().constData()));
  Control<QCheckBox>(widget, "playerDrawTeams")->setChecked(true);
  Require(widget.validateForRun().isEmpty(), "Drawing team labels blocked the run");
  const auto args = widget.arguments();
  Require(
      args.contains("--options=pipeline.player-analytics.team.enable=true") &&
          args.contains("--options=plot.plot_teams=true"),
      "Team compute and drawing choices did not reach the runner arguments");
}
void TeamModelAndPrecedence(const QString& root) {
  PlayerAnalyticsControls widget;
  const auto defaults = Defaults();
  const auto builtin = QString("reidentificationnet-deployable-v1.2");
  widget.loadConfig(defaults, YAML::Node(), YAML::Node(), root);
  Control<QCheckBox>(widget, "playerTeamEnable")->setChecked(true);
  Require(
      widget.arguments().contains("--options=pipeline.player-analytics.team.model=" + builtin),
      "Enabled team model was omitted from arguments");
  const auto bundle = Bundle(root, "prepared team with spaces", TeamManifest());
  SelectModel(widget, "playerTeamModel", "custom");
  Control<QLineEdit>(widget, "playerTeamBundle")->setText("prepared team with spaces");
  Require(widget.validateForRun().isEmpty(), "Custom team metadata was rejected");
  const auto frozen = widget.arguments();
  Require(
      frozen.contains("--options=pipeline.player-analytics.team.model=custom") &&
          frozen.contains("--options=pipeline.player-analytics.team.bundle=" + bundle),
      "Unsaved custom team selection did not reach launch/export");
  YAML::Node saved;
  Require(widget.applyChanges(saved).isEmpty(), "Cannot save custom team model");
  widget.loadConfig(defaults, YAML::Node(), saved, root);
  Require(
      !widget.isDirty() && widget.validateForRun().isEmpty() && widget.arguments() == frozen,
      "Save/reload changed custom team arguments");
  SelectModel(widget, "playerTeamModel", builtin.toUtf8().constData());
  Require(
      widget.arguments() != frozen && frozen.contains("--options=pipeline.player-analytics.team.model=custom"),
      "Next-run edits changed the frozen model choice");

  auto user = YAML::Load(
      "pipeline: {player-analytics: {home-is-dark: invalid, "
      "team: {warmup-samples: 900, rate-hz: -1, model: unknown}}}");
  auto game = YAML::Load(
      "game: {home_is_dark: true}\n"
      "team: {enabled: true, warmup_samples: 200, rate_hz: 2, model: reidentificationnet-deployable-v1.2}");
  widget.loadConfig(defaults, user, game, root);
  Require(
      widget.validateForRun().isEmpty() && Control<QComboBox>(widget, "playerTeamModel")->currentData() == builtin &&
          widget.arguments().contains("--options=pipeline.player-analytics.team.model=" + builtin),
      "Later canonical team settings did not override earlier native values");
  game["pipeline"]["player-analytics"]["team"]["warmup-samples"] = 900;
  widget.loadConfig(defaults, user, game, root);
  Require(!widget.validateForRun().isEmpty(), "Same-layer native tuning failed to beat canonical");
  game["pipeline"]["player-analytics"]["team"]["warmup-samples"] = 200;
  game["pipeline"]["player-analytics"]["team"]["model"] = "custom";
  game["pipeline"]["player-analytics"]["team"]["bundle"] = bundle.toStdString();
  widget.loadConfig(defaults, user, game, root);
  Require(
      widget.validateForRun().isEmpty() && Control<QComboBox>(widget, "playerTeamModel")->currentData() == "custom" &&
          widget.arguments().contains("--options=pipeline.player-analytics.team.model=custom"),
      "Same-layer native model failed to beat canonical");
  game["game"]["home_is_dark"] = YAML::Node();
  widget.loadConfig(defaults, user, game, root);
  Require(!widget.validateForRun().isEmpty(), "Canonical null incorrectly erased native home-is-dark");
  user["pipeline"]["player-analytics"]["home-is-dark"] = false;
  game["team"]["model"] = "custom";
  game["pipeline"]["player-analytics"]["team"].remove("model");
  widget.loadConfig(defaults, user, game, root);
  Require(
      widget.validateForRun().isEmpty() && Control<QComboBox>(widget, "playerTeamModel")->currentData() == "custom",
      "Canonical custom model was not displayed or validated with its native bundle");
}
} // namespace
// Drawing is the only part of this tab a running pipeline can honour, so the
// window needs the selection as a bitmask and the compute choices need to say
// plainly that they are waiting for the next run.
void LiveDrawingSelection() {
  PlayerAnalyticsControls widget;
  namespace pa = hm::player_analytics;
  Control<QCheckBox>(widget, "playerDrawPose")->setChecked(false);
  Control<QCheckBox>(widget, "playerDrawJerseys")->setChecked(false);
  Control<QCheckBox>(widget, "playerDrawActions")->setChecked(false);
  Control<QCheckBox>(widget, "playerDrawTeams")->setChecked(false);
  Control<QCheckBox>(widget, "playerDrawBoxes")->setChecked(false);
  Require(widget.drawingLayers() == 0, "No drawing selected must report no layers");
  Control<QCheckBox>(widget, "playerDrawTeams")->setChecked(true);
  Require(widget.drawingLayers() == pa::kDrawTeams, "Team labels must report their own layer");
  Control<QCheckBox>(widget, "playerDrawPose")->setChecked(true);
  Control<QCheckBox>(widget, "playerDrawBoxes")->setChecked(true);
  Require(
      widget.drawingLayers() == unsigned(pa::kDrawTeams | pa::kDrawPose | pa::kDrawPlayerBoxes),
      "Every drawing switch must contribute its layer");

  widget.setLiveDrawingOnly(true);
  Require(
      Control<QCheckBox>(widget, "playerDrawTeams")->isEnabled() &&
          Control<QCheckBox>(widget, "playerDrawPose")->isEnabled() &&
          Control<QCheckBox>(widget, "playerDrawBoxes")->isEnabled(),
      "Drawing stays editable during a run");
  Require(
      !Control<QCheckBox>(widget, "playerPoseEnable")->isEnabled() &&
          !Control<QCheckBox>(widget, "playerTeamEnable")->isEnabled() &&
          !Control<QComboBox>(widget, "playerPoseModel")->isEnabled(),
      "Compute choices are disabled during a run");
  Require(
      Control<QLabel>(widget, "playerAnalyticsStatus")->text().contains("applies to this run"),
      "The status says why the compute choices are disabled");
  widget.setLiveDrawingOnly(false);
  Require(
      Control<QCheckBox>(widget, "playerPoseEnable")->isEnabled(),
      "Compute choices come back when no run owns the pipeline");
}

// Which sweater the home side wore is the only thing that turns DARK/LIGHT
// into HOME/AWAY, and it has to be sayable in the app rather than by hand.
void HomeSweater() {
  PlayerAnalyticsControls widget;
  auto* side = Control<QComboBox>(widget, "playerHomeSide");
  Require(side->currentData().toString().isEmpty(), "Nobody has named the sides by default");

  YAML::Node game;
  side->setCurrentIndex(side->findData(QString("true")));
  Require(widget.applyChanges(game).isEmpty(), "Saving the home sweater failed");
  Require(game["game"]["home_is_dark"].as<bool>(), "Home wearing dark must save as true");

  PlayerAnalyticsControls reloaded;
  reloaded.loadConfig(YAML::Node(), YAML::Node(), game, QDir::currentPath());
  Require(
      Control<QComboBox>(reloaded, "playerHomeSide")->currentData().toString() == "true",
      "The saved home sweater must come back");

  // The configurator writes the mapped native flag as 1/0.
  YAML::Node native;
  native["pipeline"]["player-analytics"]["home-is-dark"] = 0;
  PlayerAnalyticsControls mapped;
  mapped.loadConfig(YAML::Node(), native, YAML::Node(), QDir::currentPath());
  Require(
      Control<QComboBox>(mapped, "playerHomeSide")->currentData().toString() == "false",
      "A native 1/0 home sweater must be understood");

  YAML::Node cleared;
  Control<QComboBox>(reloaded, "playerHomeSide")->setCurrentIndex(0);
  Require(reloaded.applyChanges(cleared).isEmpty(), "Clearing the home sweater failed");
  Require(
      cleared["game"]["home_is_dark"].IsNull(),
      "Clearing it must say nobody named the sides rather than dropping the key");
  // Saved and unsaved clears have to agree: an edit reconciles the native key
  // the same way the other mapped flags do, so a run cannot read HOME/AWAY
  // from a native setting the operator just cleared.
  YAML::Node with_native;
  with_native["pipeline"]["player-analytics"]["home-is-dark"] = 1;
  PlayerAnalyticsControls over_native;
  over_native.loadConfig(YAML::Node(), YAML::Node(), with_native, QDir::currentPath());
  Control<QComboBox>(over_native, "playerHomeSide")->setCurrentIndex(0);
  Require(over_native.applyChanges(with_native).isEmpty(), "Clearing over a native sweater failed");
  Require(
      with_native["pipeline"]["player-analytics"]["home-is-dark"].IsNull() &&
          with_native["game"]["home_is_dark"].IsNull(),
      "An edited clear must reconcile the native key rather than leave it naming the sides");
  // An edited clear has to reach a run that was never saved, like every other
  // control here; an untouched one must stay out of the way of a native value.
  Require(
      reloaded.arguments().contains("--options=pipeline.player-analytics.home-is-dark=null"),
      "A cleared home sweater must reach an unsaved run");
  PlayerAnalyticsControls untouched;
  Require(
      untouched.arguments().filter("home-is-dark").isEmpty(), "An untouched home sweater must not override anything");
}

// The main window puts this page in a scroll area, as it does Runtime and
// Detection, in the pane the Program Controls drawer leaves it, and the page is
// wider than that pane: 571 px in 305 in a window 1480 px wide. The form gives
// each Drawing box a whole row of the page, so the end of the row, which is
// empty, lies beyond the pane's edge and a box's whole rectangle is never in
// view. What an operator reads and presses of a box, its indicator and its
// label, is in view or comes into view with the pane's scroll bars. The
// effects regression required the whole rectangle and stopped at the first box.
// While Program renders the pane is 373 px high and shows the five boxes
// together at the end of the page; the idle window's pane is 126 px high and
// shows them a few at a time.
void DrawingBoxesInTheWindowsPane(const QSize& area, bool five_together) {
  const std::string where = std::to_string(area.width()) + "x" + std::to_string(area.height());
  QScrollArea pane;
  pane.setWidgetResizable(true);
  pane.setFrameShape(QFrame::NoFrame);
  auto* page = new PlayerAnalyticsControls();
  page->loadConfig(Defaults(), YAML::Node(), YAML::Node(), "/configs");
  pane.setWidget(page);
  pane.resize(area);
  pane.show();
  QApplication::processEvents();
  const std::array<const char*, 5> ids{
      "playerDrawBoxes", "playerDrawPose", "playerDrawJerseys", "playerDrawActions", "playerDrawTeams"};
  std::array<QCheckBox*, 5> boxes{};
  for (size_t index = 0; index < ids.size(); ++index)
    boxes[index] = Control<QCheckBox>(*page, ids[index]);
  auto* down = pane.verticalScrollBar();
  auto* across = pane.horizontalScrollBar();
  const QSize view = pane.viewport()->size();
  Require(
      page->width() > view.width() && across->maximum() > 0 && down->maximum() > 0,
      "The page must be wider and taller than the window's pane of " + where + ": page " +
          std::to_string(page->width()) + "x" + std::to_string(page->height()) + ", viewport " +
          std::to_string(view.width()) + "x" + std::to_string(view.height()));
  const auto face_shown = [](QCheckBox* box) { return shown_whole(box, checkbox_face(box)); };
  for (auto* box : boxes) {
    const QRect face = checkbox_face(box);
    Require(
        box->width() > view.width() && face.width() < view.width() && face.height() <= view.height() &&
            !reveal_in_scroll_area(&pane, box),
        "A Drawing box's row must be wider than the pane and its indicator and label narrower, so that no scrolling "
        "shows the whole row: " +
            box->objectName().toStdString() + " row " + std::to_string(box->width()) + ", indicator and label " +
            std::to_string(face.width()) + ", viewport " + std::to_string(view.width()));
  }
  bool together = false;
  for (int value = down->minimum(); value <= down->maximum(); ++value) {
    down->setValue(value);
    together = together || std::all_of(boxes.begin(), boxes.end(), face_shown);
  }
  Require(
      together == five_together,
      five_together ? "The pane of " + where + " must show the five Drawing boxes together somewhere down the page"
                    : "No scroll position of the pane of " + where + " can show all five Drawing boxes");
  down->setValue(down->minimum());
  QApplication::processEvents();
  int steps = 0;
  for (auto* box : boxes) {
    Require(
        reveal_in_scroll_area(&pane, box, checkbox_face(box), &steps) && face_shown(box),
        "Every Drawing box's indicator and label must come into view with the scroll bars' keys in the pane of " + where +
            ": " + box->objectName().toStdString());
    const bool before = box->isChecked();
    QStyleOptionButton option;
    option.initFrom(box);
    QTest::mouseClick(
        box,
        Qt::LeftButton,
        Qt::NoModifier,
        box->style()->subElementRect(QStyle::SE_CheckBoxIndicator, &option, box).center());
    QApplication::processEvents();
    Require(box->isChecked() != before, "A Drawing box that was brought into view takes an ordinary click on its indicator");
  }
  Require(steps > 0 && across->value() == across->minimum(), "Reaching the five boxes takes scrolling down the page only");
  // Across as well as down: an operator who has scrolled to the far side of the
  // page comes back to a box with the other bar's keys.
  QTest::keyClick(across, Qt::Key_End);
  QApplication::processEvents();
  const bool at_far_side = across->value() == across->maximum() && !face_shown(boxes.front());
  int sideways = 0;
  const bool back = reveal_in_scroll_area(&pane, boxes.front(), checkbox_face(boxes.front()), &sideways);
  Require(
      at_far_side && back && sideways > 0 && face_shown(boxes.front()) && across->value() < across->maximum(),
      "From the far side of the page the scroll bar's keys must bring a Drawing box's indicator and label back in the "
      "pane of " +
          where + ": at the far side " + std::to_string(at_far_side) + ", brought back " + std::to_string(back) +
          " in " + std::to_string(sideways) + " key presses, bar " + std::to_string(across->value()) + " of " +
          std::to_string(across->maximum()) + ", page " + std::to_string(page->width()) + ", viewport " +
          std::to_string(view.width()) + ", box at " +
          std::to_string(boxes.front()->mapTo(pane.viewport(), QPoint(0, 0)).x()));
  // Up as well as down: from the end of the page back to its first control.
  auto* first = Control<QCheckBox>(*page, "playerPoseEnable");
  QTest::keyClick(down, Qt::Key_End);
  QApplication::processEvents();
  Require(
      !face_shown(first) && reveal_in_scroll_area(&pane, first, checkbox_face(first)) && face_shown(first) &&
          down->value() < down->maximum(),
      "The same keys bring the top of the page back into view");
  // What is outside the scroll area cannot be brought into it.
  QCheckBox elsewhere;
  Require(!reveal_in_scroll_area(&pane, &elsewhere), "A control outside the pane is not reachable by scrolling it");
}

int main(int argc, char** argv) {
  QApplication application(argc, argv);
  {
    PlayerAnalyticsControls widget;
    const auto buttons = widget.findChildren<QPushButton*>();
    Require(!buttons.empty(), "Custom analytics controls need their Browse actions");
    for (const auto* button : buttons)
      Require(!button->icon().isNull(), "Custom analytics Browse actions retain their Open icon");
  }
  QTemporaryDir directory;
  Require(directory.isValid(), "Cannot create test directory");
  Disabled();
  // The pane while Program renders in a window of 1480x900, and the idle window's pane at 1440x900.
  DrawingBoxesInTheWindowsPane(QSize(319, 387), true);
  DrawingBoxesInTheWindowsPane(QSize(320, 126), false);
  LiveDrawingSelection();
  HomeSweater();
  PoseDrawingAndRate();
  ModelChoices(directory.path());
  LegacyProgramBoxes(directory.path());
  LayersAndPersistence(directory.path());
  DependenciesAndExport(directory.path());
  ReId(directory.path());
  TeamEnableIsUsable();
  TeamModelAndPrecedence(directory.path());
  std::cout
      << "Player analytics UI defaults, layers, native preservation, prerequisites, save/reload and export passed\n";
}
