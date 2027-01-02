#include "src/apps/hstream-ui/TelemetryReplayControls.h"

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QSignalBlocker>
#include <QtCore/QUuid>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPushButton>
#include <algorithm>
#include <stdexcept>
#include <string>
#include <vector>

#include "hstream/src/libs/recording/Database.h"
#include "hstream/src/libs/tracking/LookAheadCamera.h"
#include "src/apps/hstream-ui/ActionIcons.h"
#include "src/apps/hstream-ui/ArchiveCatalog.h"
#include "src/apps/hstream-ui/RecordingVersionCombo.h"

namespace {
// What the status gains while a camera is planned, and what refuses a planned camera beside rink-aware framing.
// The generated web contract carries both, for HockeyMONWeb's companion change to say the same in the browser.
constexpr char kPlannedCameraStatus[] =
    "The Program camera is planned over the recording before the first frame; reading a game's camera rows takes "
    "up to a minute from a network drive.";
constexpr char kCameraConflict[] =
    "The look-ahead camera and rink-aware framing both decide the Program frame. Turn one of them off.";

QStringList Read(const YAML::Node& root) {
  const auto node = root["telemetry"]["reuse"];
  // The key as the runner reads it: a boolean, or the 1 and 0 a configuration written by hand can hold.
  const auto planned = hm::tracking::LookAheadEnabled(root);
  if (!planned.ok())
    throw std::runtime_error(std::string(planned.status().message()));
  return {
      QString::fromStdString(node["mode"].as<std::string>()),
      QString::fromStdString(node["database"].as<std::string>()),
      QString::fromStdString(node["run_id"].as<std::string>()),
      *planned ? "true" : "false"};
}
} // namespace

TelemetryReplayControls::TelemetryReplayControls(const YAML::Node& baseline, QWidget* parent)
    : QWidget(parent), defaults_(Read(baseline)), saved_(defaults_), stored_look_ahead_(defaults_[3]) {
  setObjectName("telemetryReplayControls");
  auto* form = new QFormLayout(this);
  form->setContentsMargins(0, 0, 0, 0);
  mode_ = new QComboBox(this);
  mode_->setObjectName("telemetryReplayMode");
  mode_->addItem("Run detection and tracking", "off");
  mode_->addItem("Historical detections; run tracking", "detections");
  mode_->addItem("Historical detections and tracks", "tracks");
  form->addRow("Observation source (next run)", mode_);
  recording_version_ = new QComboBox(this);
  recording_version_->setObjectName("telemetryReplayRecordingVersion");
  hm::ui::PopulateRecordingVersionCombo(recording_version_, {});
  form->addRow("Recording version", recording_version_);
  database_ = new QComboBox(this);
  database_->setObjectName("telemetryReplayDatabase");
  database_->setEditable(true);
  database_->setInsertPolicy(QComboBox::NoInsert);
  auto* row = new QHBoxLayout();
  row->addWidget(database_, 1);
  auto* browse = new QPushButton(action_icon(ActionIcon::Open), "Browse…", this);
  browse->setObjectName("telemetryReplayBrowse");
  row->addWidget(browse);
  form->addRow("Historical database", row);
  run_ = new QLineEdit(this);
  run_->setObjectName("telemetryReplayRun");
  run_->setPlaceholderText("Automatic when the database contains one matching run");
  form->addRow("Recorded run UUID", run_);
  look_ahead_ = new QCheckBox("Plan the camera over this recording", this);
  look_ahead_->setObjectName("lookAheadCameraCheck");
  look_ahead_->setToolTip(
      "On the next run, plan the Program camera over the whole recording instead of following the play as it "
      "comes: it stands still while the play stays near, leaves early for where the play goes, and keeps the "
      "recording's average zoom. Needs the recording's detections and tracks.");
  form->addRow("Look-ahead camera (next run)", look_ahead_);
  status_ = new QLabel(this);
  status_->setObjectName("telemetryReplayStatus");
  status_->setWordWrap(true);
  form->addRow(status_);
  connect(browse, &QPushButton::clicked, this, [this] {
    const auto file = QFileDialog::getOpenFileName(
        this, "Select historical telemetry", game_, "Telemetry databases (*.db *.sqlite *.sqlite3)");
    if (!file.isEmpty())
      database_->setEditText(
          QFileInfo(file).absolutePath() == QDir(game_).absolutePath() ? QFileInfo(file).fileName() : file);
  });
  const auto changed = [this] {
    refresh();
    if (!loading_ && changed_)
      changed_();
  };
  connect(mode_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, changed] {
    // A model run can publish the game's first recording while the game stays open.
    if (!loading_ && active())
      refreshRecordings();
    changed();
  });
  connect(recording_version_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, changed] {
    if (loading_)
      return;
    automatic_recording_ = hm::ui::LatestCameraRecordingSelected(recording_version_);
    if (const auto recording = hm::ui::SelectedCameraRecording(recording_version_)) {
      loading_ = true;
      database_->setEditText(
          QFileInfo(recording->database_path).absolutePath() == QDir(game_).absolutePath()
              ? QFileInfo(recording->database_path).fileName()
              : recording->database_path);
      run_->setText(recording->run_id);
      loading_ = false;
    }
    changed();
  });
  const auto edited_database = [this, changed] {
    if (!loading_) {
      automatic_recording_ = false;
      loading_ = true;
      run_->clear();
      loading_ = false;
      syncRecordingVersion();
    }
    changed();
  };
  const auto edited_run = [this, changed] {
    if (!loading_) {
      automatic_recording_ = false;
      syncRecordingVersion();
    }
    changed();
  };
  connect(database_, &QComboBox::currentTextChanged, this, edited_database);
  connect(run_, &QLineEdit::textChanged, this, edited_run);
  connect(look_ahead_, &QCheckBox::toggled, this, changed);
  setValues(defaults_);
}
QStringList TelemetryReplayControls::values() const {
  // The fourth is what a launch and a saved preset are given: a camera is planned only over recorded tracks, so
  // with another source the box's state goes, and is saved, as off, and stays on the screen until a save shows
  // what it wrote. A game's saved settings then never ask a run that replays nothing for a planned camera, which
  // the runner refuses.
  return {
      mode_->currentData().toString(),
      database_->currentText().trimmed(),
      run_->text(),
      plansCamera() ? "true" : "false"};
}
QStringList TelemetryReplayControls::storedValues() const {
  auto selected = values();
  if (automatic_recording_) {
    selected[1].clear();
    selected[2].clear();
  }
  return selected;
}
void TelemetryReplayControls::setValues(const QStringList& values) {
  loading_ = true;
  const auto index = mode_->findData(values[0]);
  if (index < 0)
    throw std::runtime_error("Unknown historical telemetry reuse mode");
  automatic_recording_ = values[1].trimmed().isEmpty() && values[2].isEmpty();
  mode_->setCurrentIndex(index);
  database_->setEditText(values[1]);
  run_->setText(values[2]);
  look_ahead_->setChecked(values[3] == "true");
  int recording_index = recording_version_->count() - 1;
  if (automatic_recording_) {
    recording_index = hm::ui::LatestCameraRecordingVersionIndex(recording_version_);
    if (recording_index >= 0) {
      recording_version_->setCurrentIndex(recording_index);
      const auto recording = hm::ui::SelectedCameraRecording(recording_version_);
      database_->setEditText(
          QFileInfo(recording->database_path).absolutePath() == QDir(game_).absolutePath()
              ? QFileInfo(recording->database_path).fileName()
              : recording->database_path);
      run_->setText(recording->run_id);
    }
  } else if (!values[2].isEmpty()) {
    const QString path = QDir(game_).absoluteFilePath(values[1]);
    const int found = hm::ui::FindCameraRecordingVersion(recording_version_, path, values[2]);
    if (found >= 0)
      recording_index = found;
  }
  if (recording_index >= 0)
    recording_version_->setCurrentIndex(recording_index);
  else
    recording_version_->setCurrentIndex(recording_version_->count() - 1);
  loading_ = false;
  refresh();
}
void TelemetryReplayControls::syncRecordingVersion() {
  const QString path = QDir(game_).absoluteFilePath(database_->currentText().trimmed());
  const int index =
      run_->text().isEmpty() ? -1 : hm::ui::FindCameraRecordingVersion(recording_version_, path, run_->text());
  const QSignalBlocker blocker(recording_version_);
  recording_version_->setCurrentIndex(index >= 0 ? index : recording_version_->count() - 1);
}
void TelemetryReplayControls::loadRecordings() {
  loading_ = true;
  database_->clear();
  std::vector<std::pair<uint64_t, QString>> recordings;
  for (const auto& name :
       game_.isEmpty() ? QStringList() : QDir(game_).entryList({"*.db", "*.sqlite", "*.sqlite3"}, QDir::Files)) {
    try {
      const auto generation = hm::recording::TelemetryDatabaseGeneration(name.toStdString());
      if (generation)
        recordings.emplace_back(*generation, name);
    } catch (const std::exception&) {
    }
  }
  std::sort(recordings.rbegin(), recordings.rend());
  for (const auto& recording : recordings)
    database_->addItem(recording.second);
  hm::ui::PopulateRecordingVersionCombo(
      recording_version_, hm::ui::DiscoverCameraRecordings(game_, QFileInfo(game_).fileName()));
}
void TelemetryReplayControls::refreshRecordings() {
  if (!automatic_recording_)
    return;
  const auto stored = storedValues();
  const bool look_ahead_draft = look_ahead_->isChecked();
  loadRecordings();
  setValues(stored);
  loading_ = true;
  look_ahead_->setChecked(look_ahead_draft);
  loading_ = false;
  refresh();
}
void TelemetryReplayControls::loadConfig(const YAML::Node& effective, const QString& game) {
  // Read first: a value that is refused leaves the control as it was.
  const QStringList loaded = Read(effective);
  game_ = game;
  loadRecordings();
  setValues(loaded);
  markSaved();
  stored_look_ahead_ = loaded[3];
}
void TelemetryReplayControls::resetToDefaults() {
  setValues(defaults_);
  if (changed_)
    changed_();
}
void TelemetryReplayControls::markSaved() {
  // The window calls this after a load, where the control can send off for a file that says on, and after a save
  // it knows replaced the file, whether it loads that file again or not: the save's durability can go unconfirmed,
  // and the window then keeps Save enabled and loads nothing. Two ways out of a save call nothing though the file
  // is replaced or can be, and the window returns from each before it marks any of its controls: where a publish
  // reports failure and the window cannot read the file back to see whether it is the one it wrote, and where the
  // game's inventory cannot be refreshed right after the settings were published. What the file holds for the
  // planned camera is what the load read, or what `applyChanges` wrote for the save.
  saved_ = storedValues();
  if (written_look_ahead_) {
    stored_look_ahead_ = *written_look_ahead_;
    written_look_ahead_.reset();
  }
}
bool TelemetryReplayControls::isDirty() const {
  return storedValues() != saved_;
}
bool TelemetryReplayControls::active() const {
  return values()[0] != "off";
}
bool TelemetryReplayControls::usesRecordedTracks() const {
  return mode_->currentData().toString() == "tracks";
}
bool TelemetryReplayControls::plansCamera() const {
  return usesRecordedTracks() && look_ahead_->isChecked();
}
QString TelemetryReplayControls::cameraConflict(const QStringList& rink_framing_arguments) const {
  if (plansCamera() &&
      rink_framing_arguments.contains("--options=pipeline.ds-playtracker.private-properties.rink-camera-enable=1"))
    return kCameraConflict;
  return {};
}
QString TelemetryReplayControls::validateForRun() {
  if (active())
    refreshRecordings();
  return validateSelection(values());
}
QString TelemetryReplayControls::validateSelection(const QStringList& selected) const {
  if (selected[0] == "off")
    return {};
  if (selected[1].isEmpty())
    return "Select a historical telemetry database in Detection.";
  if (selected[1].contains(';') || selected[1].contains(',') || selected[1].contains('=') ||
      selected[1].contains('\n') || selected[1].contains('\r'))
    return "The telemetry database path cannot contain commas, semicolons, equals signs or newlines.";
  const auto recording = hm::ui::SelectedCameraRecording(recording_version_);
  const QString& run_id = selected[2];
  if (!run_id.isEmpty() || recording) {
    const QUuid uuid(run_id);
    if (uuid.isNull() || uuid.toString(QUuid::WithoutBraces).compare(run_id, Qt::CaseInsensitive) != 0 ||
        (recording && recording->run_id != run_id))
      return "Recorded run must be a UUID, or empty for automatic selection.";
  }
  const QString path = QDir(game_).absoluteFilePath(selected[1]);
  if (!QFileInfo(path).isFile())
    return "The selected historical telemetry database is unavailable.";
  if (!run_id.isEmpty() &&
      !hm::ui::HasCompletedRecording(path, run_id, recording ? QFileInfo(game_).fileName() : QString()))
    return "The selected historical telemetry run is unavailable.";
  return {};
}
QStringList TelemetryReplayControls::arguments(QString* error, bool validate) {
  if (active())
    refreshRecordings();
  const auto selected = values();
  const QString validation_error = validateSelection(selected);
  if (error)
    *error = validation_error;
  if (validate && !validation_error.isEmpty())
    return {};
  // A camera is planned only over recorded tracks. A choice kept from another selection goes as off.
  const QString look_ahead = QString("--options=rink.camera.look_ahead.enabled=") + (plansCamera() ? "true" : "false");
  if (!active())
    return {"--options=telemetry.reuse.mode=" + selected[0], look_ahead};
  return {
      "--require-telemetry-replay",
      "--options=telemetry.reuse.mode=" + selected[0],
      "--options=telemetry.reuse.database=" + selected[1],
      "--options=telemetry.reuse.run_id=" + selected[2],
      look_ahead};
}
void TelemetryReplayControls::applyChanges(YAML::Node& destination) const {
  const auto selected = storedValues();
  const char* keys[] = {"mode", "database", "run_id"};
  for (int i = 0; i < 3; ++i)
    if (selected[i] != saved_[i])
      destination["telemetry"]["reuse"][keys[i]] = selected[i].toStdString();
  if (selected[3] != stored_look_ahead_)
    destination["rink"]["camera"]["look_ahead"]["enabled"] = selected[3] == "true";
  written_look_ahead_ = selected[3];
}
void TelemetryReplayControls::refresh() {
  recording_version_->setEnabled(active());
  database_->setEnabled(active());
  run_->setEnabled(active());
  findChild<QPushButton*>("telemetryReplayBrowse")->setEnabled(active());
  look_ahead_->setEnabled(usesRecordedTracks());
  status_->setText(
      !active() ? "Run the selected detector and player tracker."
          : values()[0] == "tracks"
          ? "Reuse recorded player IDs and boxes. The current stitching, rink mask, source timeline and requested range must match. Detection and tracking models are not run."
          : "Reuse recorded detector boxes and run the current player tracker, including ReID when enabled. Stitching, source timeline and requested range are checked at startup.");
  if (plansCamera())
    status_->setText(status_->text() + " " + kPlannedCameraStatus);
}
