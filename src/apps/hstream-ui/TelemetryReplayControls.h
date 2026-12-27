#pragma once

#include <yaml-cpp/yaml.h>
#include <QtCore/QStringList>
#include <QtWidgets/QWidget>
#include <functional>
#include <optional>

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
  // recording's tracks: while another observation source is selected the choice is sent and saved as off. The box
  // keeps its state on the screen until the game is saved; a save that completes shows what it wrote.
  bool plansCamera() const;
  // What stops a launch with these rink framing arguments: a planned camera takes the place of the follower that
  // rink-aware framing adjusts, and the runner refuses both. Empty where nothing does.
  QString cameraConflict(const QStringList& rink_framing_arguments) const;
  QString validateForRun();
  QStringList arguments(QString* error, bool validate = true);
  void applyChanges(YAML::Node& destination) const;
  void setChangedCallback(std::function<void()> callback) {
    changed_ = std::move(callback);
  }

 private:
  QStringList values() const;
  QStringList storedValues() const;
  void setValues(const QStringList& values);
  void loadRecordings();
  void refreshRecordings();
  void syncRecordingVersion();
  QString validateSelection(const QStringList& selected) const;
  void refresh();
  QComboBox* mode_;
  QComboBox* recording_version_;
  QComboBox* database_;
  QLineEdit* run_;
  QCheckBox* look_ahead_;
  QLabel* status_;
  QString game_;
  QStringList defaults_, saved_;
  // What the game's configuration holds for the planned camera: what the last load read, or what the last save
  // wrote. It can be on beside another observation source in a file written by hand; the next save then writes it
  // as off.
  QString stored_look_ahead_;
  // What `applyChanges` last left a configuration holding for it, until the window says that configuration was
  // saved (`markSaved`) or loads one. A save that fails before its file is replaced says neither, and nor do the
  // two after which the window marks nothing though the file is replaced or can be (`markSaved`).
  mutable std::optional<QString> written_look_ahead_;
  std::function<void()> changed_;
  bool automatic_recording_ = true;
  bool loading_ = false;
};
