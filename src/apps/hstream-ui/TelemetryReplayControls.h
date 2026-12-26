#pragma once

#include <yaml-cpp/yaml.h>
#include <QtCore/QStringList>
#include <QtWidgets/QWidget>
#include <functional>

class QCheckBox;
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
  // The next run shows a camera planned over the recording (rink.camera.look_ahead.enabled). Only with the
  // recording's tracks: while another observation source is selected the box keeps its state on the screen, and
  // the choice is sent and saved as off.
  bool plansCamera() const;
  // What stops a launch with these rink framing arguments: a planned camera takes the place of the follower that
  // rink-aware framing adjusts, and the runner refuses both. Empty where nothing does.
  QString cameraConflict(const QStringList& rink_framing_arguments) const;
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
  QCheckBox* look_ahead_;
  QLabel* status_;
  QString game_;
  QStringList defaults_, saved_;
  // What the loaded or last saved configuration holds for the planned camera. It can be on beside another
  // observation source in a file written by hand; the next save then writes it as off.
  QString stored_look_ahead_;
  std::function<void()> changed_;
  bool loading_ = false;
};
