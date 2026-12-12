#include "src/apps/hstream-ui/TelemetryReplayControls.h"

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QUuid>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPushButton>
#include <algorithm>
#include <stdexcept>
#include <vector>

#include "hstream/src/libs/recording/Database.h"
#include "src/apps/hstream-ui/ActionIcons.h"

namespace {
QStringList Read(const YAML::Node& root) {
  const auto node = root["telemetry"]["reuse"];
  return {
      QString::fromStdString(node["mode"].as<std::string>()),
      QString::fromStdString(node["database"].as<std::string>()),
      QString::fromStdString(node["run_id"].as<std::string>())};
}
} // namespace

TelemetryReplayControls::TelemetryReplayControls(const YAML::Node& baseline, QWidget* parent)
    : QWidget(parent), defaults_(Read(baseline)), saved_(defaults_) {
  setObjectName("telemetryReplayControls");
  auto* form = new QFormLayout(this);
  form->setContentsMargins(0, 0, 0, 0);
  mode_ = new QComboBox(this);
  mode_->setObjectName("telemetryReplayMode");
  mode_->addItem("Run detection and tracking", "off");
  mode_->addItem("Historical detections; run tracking", "detections");
  mode_->addItem("Historical detections and tracks", "tracks");
  form->addRow("Observation source (next run)", mode_);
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
  status_ = new QLabel(this);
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
  connect(mode_, qOverload<int>(&QComboBox::currentIndexChanged), this, changed);
  connect(database_, &QComboBox::currentTextChanged, this, changed);
  connect(run_, &QLineEdit::textChanged, this, changed);
  setValues(defaults_);
}
QStringList TelemetryReplayControls::values() const {
  return {mode_->currentData().toString(), database_->currentText().trimmed(), run_->text().trimmed()};
}
void TelemetryReplayControls::setValues(const QStringList& values) {
  loading_ = true;
  const auto index = mode_->findData(values[0]);
  if (index < 0)
    throw std::runtime_error("Unknown historical telemetry reuse mode");
  mode_->setCurrentIndex(index);
  database_->setEditText(values[1]);
  run_->setText(values[2]);
  loading_ = false;
  refresh();
}
void TelemetryReplayControls::loadConfig(const YAML::Node& effective, const QString& game) {
  game_ = game;
  loading_ = true;
  database_->clear();
  std::vector<std::pair<uint64_t, QString>> recordings;
  for (const auto& name :
       game.isEmpty() ? QStringList() : QDir(game).entryList({"*.db", "*.sqlite", "*.sqlite3"}, QDir::Files)) {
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
  setValues(Read(effective));
  markSaved();
}
void TelemetryReplayControls::resetToDefaults() {
  setValues(defaults_);
  if (changed_)
    changed_();
}
void TelemetryReplayControls::markSaved() {
  saved_ = values();
}
bool TelemetryReplayControls::isDirty() const {
  return values() != saved_;
}
bool TelemetryReplayControls::active() const {
  return values()[0] != "off";
}
bool TelemetryReplayControls::usesRecordedTracks() const {
  return mode_->currentData().toString() == "tracks";
}
QString TelemetryReplayControls::validateForRun() const {
  if (!active())
    return {};
  const auto selected = values();
  if (selected[1].isEmpty())
    return "Select a historical telemetry database in Detection.";
  if (selected[1].contains(';') || selected[1].contains(',') || selected[1].contains('=') ||
      selected[1].contains('\n') || selected[1].contains('\r'))
    return "The telemetry database path cannot contain commas, semicolons, equals signs or newlines.";
  if (!selected[2].isEmpty() && QUuid(selected[2]).isNull())
    return "Recorded run must be a UUID, or empty for automatic selection.";
  if (!QFileInfo(QDir(game_).filePath(selected[1])).isFile())
    return "The selected historical telemetry database is unavailable.";
  return {};
}
QStringList TelemetryReplayControls::arguments() const {
  const auto selected = values();
  if (!active())
    return {"--options=telemetry.reuse.mode=" + selected[0]};
  return {
      "--require-telemetry-replay",
      "--options=telemetry.reuse.mode=" + selected[0],
      "--options=telemetry.reuse.database=" + selected[1],
      "--options=telemetry.reuse.run_id=" + selected[2]};
}
void TelemetryReplayControls::applyChanges(YAML::Node& destination) const {
  const auto selected = values();
  const char* keys[] = {"mode", "database", "run_id"};
  for (int i = 0; i < 3; ++i)
    if (selected[i] != saved_[i])
      destination["telemetry"]["reuse"][keys[i]] = selected[i].toStdString();
}
void TelemetryReplayControls::refresh() {
  database_->setEnabled(active());
  run_->setEnabled(active());
  findChild<QPushButton*>("telemetryReplayBrowse")->setEnabled(active());
  status_->setText(
      !active() ? "Run the selected detector and player tracker."
          : values()[0] == "tracks"
          ? "Reuse recorded player IDs and boxes. The current stitching, rink mask, source timeline and requested range must match. Detection and tracking models are not run."
          : "Reuse recorded detector boxes and run the current player tracker, including ReID when enabled. Stitching, source timeline and requested range are checked at startup.");
}
