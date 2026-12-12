#pragma once

#include <yaml-cpp/yaml.h>
#include <QtCore/QStringList>
#include <QtCore/QVariant>
#include <QtWidgets/QWidget>

#include <functional>
#include <vector>

class QLabel;

// Next-run preferences, with one exception the widget still does not act on
// itself: drawing selections are reported through drawingLayers() so the
// window can apply them to a running pipeline. This widget never emits runtime
// commands, loads an inference engine, or inspects disabled model/config
// paths. Separate layers preserve native-over-canonical precedence without
// flattening away provenance.
class PlayerAnalyticsControls : public QWidget {
 public:
  // The shared Python backend currently implements the default catalog contracts.
  explicit PlayerAnalyticsControls(QWidget* parent = nullptr, bool default_models_only = false);
  void setChangedCallback(std::function<void()> callback);
  // defaults contains canonical baseline plus structural pipeline under pipeline.
  void loadConfig(
      const YAML::Node& defaults,
      const YAML::Node& user,
      const YAML::Node& game,
      const QString& structural_directory);
  void resetToDefaults();
  bool isDirty() const;
  // Transactionally update only edited leaves, preserving all other settings.
  QString applyChanges(YAML::Node& destination) const;
  // Complete effective UI choices; used by both launch and saved job arguments.
  // Does not access files; callers validate before launching a Program run.
  QStringList arguments() const;
  // Bounded enabled-only manifest/config checks; no engine/ONNX bytes or CUDA.
  QString validateForRun(bool recorded_tracks = false, bool recorded_detections = false);
  // Selected drawing layers as a player_analytics::kDraw* bitmask. Drawing is
  // the only part of this widget a running pipeline can honour: it picks among
  // results the models already produced and starts nothing.
  unsigned drawingLayers() const;
  // While a run owns the pipeline, leave the drawing selections editable and
  // disable the compute choices, which cannot take effect until it restarts.
  void setLiveDrawingOnly(bool live);

 private:
  enum class Kind { kFlag, kPath, kRoi, kModel, kRate, kSide };
  struct Field {
    QString key;
    QString native_alias;
    Kind kind;
    QWidget* editor{nullptr};
    QVariant loaded;
    bool valid{true};
    bool touched{false};
    QWidget* row{nullptr};
    QWidget* label{nullptr};
    bool default_on{false};
  };
  QVariant value(const Field& field) const;
  QVariant read(const Field& field, const std::vector<YAML::Node>& layers, bool* valid) const;
  void setValue(Field& field, const QVariant& value);
  bool changed(const Field& field) const;
  void changed(size_t index);
  YAML::Node effectiveConfig() const;
  QString validation(bool inspect_files, bool recorded_tracks = false, bool recorded_detections = false) const;
  QString selectedModel(const QString& key) const;
  static bool isDrawingField(const QString& key);
  void updateStatus();
  bool live_drawing_only_{false};
  bool default_models_only_{false};
  void addFlag(
      const QString& key,
      const QString& alias,
      const QString& name,
      const QString& label,
      QWidget* parent,
      bool default_on = false);
  void addModel(const QString& key, const QString& name, const QString& label, QWidget* parent);
  void addPath(const QString& key, const QString& name, bool directory, QWidget* parent);
  std::vector<Field> fields_;
  YAML::Node defaults_;
  YAML::Node user_;
  YAML::Node game_;
  QString structural_directory_;
  QLabel* status_{nullptr};
  std::function<void()> changed_callback_;
  bool loading_{false};
};
