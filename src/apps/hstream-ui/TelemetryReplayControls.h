#pragma once

#include <yaml-cpp/yaml.h>
#include <QtCore/QStringList>
#include <QtWidgets/QWidget>
#include <functional>

class QComboBox;
class QLineEdit;
class QLabel;

class TelemetryReplayControls : public QWidget {
 public:
  explicit TelemetryReplayControls(const YAML::Node& baseline, QWidget* parent = nullptr);
  void loadConfig(const YAML::Node& effective, const QString& game);
  void resetToDefaults();
  void markSaved();
  bool isDirty() const;
  bool active() const;
  bool usesRecordedTracks() const;
  QString validateForRun() const;
  QStringList arguments() const;
  void applyChanges(YAML::Node& destination) const;
  void setChangedCallback(std::function<void()> callback) {
    changed_ = std::move(callback);
  }

 private:
  QStringList values() const;
  void setValues(const QStringList& values);
  void refresh();
  QComboBox* mode_;
  QComboBox* database_;
  QLineEdit* run_;
  QLabel* status_;
  QString game_;
  QStringList defaults_, saved_;
  std::function<void()> changed_;
  bool loading_ = false;
};
