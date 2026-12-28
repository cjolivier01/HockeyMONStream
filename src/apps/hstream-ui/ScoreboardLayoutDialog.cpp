#include "src/apps/hstream-ui/ScoreboardLayoutDialog.h"

#include "hstream/src/libs/scoreboard/CameraConfig.h"
#include "hstream/src/libs/scoreboard/LayoutFrame.h"
#include "hstream/src/libs/scoreboard/ReadingFields.h"
#include "src/apps/hstream-ui/ActionIcons.h"
#include "src/apps/hstream-ui/PreviewDialogWindow.h"
#include "src/apps/hstream-ui/ScoreboardBoxCanvas.h"

#include <QtCore/QBuffer>
#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QProcess>
#include <QtCore/QRegularExpression>
#include <QtCore/QSignalBlocker>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>
#include <QtGui/QImageReader>
#include <QtGui/QShortcut>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QSplitter>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <thread>

namespace {
QJsonObject parseResponse(QProcess& process, QString* error) {
  const auto response = QJsonDocument::fromJson(process.readAllStandardOutput());
  if (process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0 && response.isObject())
    return response.object();
  *error = QString::fromUtf8(process.readAllStandardError()).trimmed().left(1000);
  if (error->isEmpty())
    *error = "The scoreboard layout tool returned an invalid response.";
  return {};
}

void startTool(QProcess& process, const QString& path, QString command, const QJsonObject& input) {
  process.start(path, {command});
  process.write(QJsonDocument(input).toJson(QJsonDocument::Compact));
  process.closeWriteChannel();
}

QJsonObject runTool(const QString& tool, QString command, const QJsonObject& input, QString* error) {
  QProcess process;
  startTool(process, tool, command, input);
  if (!process.waitForStarted() || !process.waitForFinished(5000)) {
    *error = process.errorString();
    process.kill();
    process.waitForFinished();
    return {};
  }
  return parseResponse(process, error);
}

QPushButton* button(QString text, ActionIcon icon, const char* id = nullptr) {
  auto* result = new QPushButton(action_icon(icon), text);
  result->setAutoDefault(false);
  if (id)
    result->setObjectName(id);
  return result;
}

QRect rectangle(const QJsonValue& cell) {
  const auto v = cell.toArray();
  return {v.at(0).toInt(), v.at(1).toInt(), v.at(2).toInt(), v.at(3).toInt()};
}

QJsonObject readLayoutProfile(const QString& path) {
  QFile file(path);
  if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly))
    return {};
  const auto bytes = file.read(65537);
  if (!hm::scoreboard::ReadingLayout::Parse(bytes.toStdString()).ok())
    return {};
  return QJsonDocument::fromJson(bytes).object();
}
} // namespace

QString installedScoreboardLayoutLabel(const QString& id, const QJsonObject& profile) {
  auto name = profile["name"].toString();
  if (name != id || name != name.toLower())
    return name;
  auto words = name.replace('_', '-').split('-', Qt::SkipEmptyParts);
  for (auto& word : words)
    word[0] = word[0].toUpper();
  return words.join(' ');
}

QMap<QString, QJsonObject> installedScoreboardLayouts(const QString& directory) {
  static const QRegularExpression idPattern("^[a-zA-Z0-9][a-zA-Z0-9_-]{0,80}$");
  QMap<QString, QJsonObject> profiles;
  for (const auto& file : QDir(directory).entryInfoList({"*.json"}, QDir::Files, QDir::Name)) {
    const auto id = file.completeBaseName();
    if (id == "custom" || id == "managed" || !idPattern.match(id).hasMatch())
      continue;
    const auto profile = readLayoutProfile(file.filePath());
    if (!profile.isEmpty())
      profiles.insert(id, profile);
  }
  return profiles;
}

QString scoreboardLayoutTool(const QString& development_root) {
  const QString script = "scripts/scoreboard_layout_tool.py";
  for (const QString& root :
       {development_root,
        QCoreApplication::applicationFilePath() + ".runfiles/_main",
        qEnvironmentVariable("TEST_SRCDIR") + "/_main"}) {
    if (!root.isEmpty() && QFileInfo(QDir(root).filePath(script)).isFile())
      return QDir(root).filePath(script);
  }
  return "/usr/bin/hstream-scoreboard-layout";
}
QJsonObject scoreboardLayoutCatalog(const QString& tool, QString* error) {
  return runTool(tool, "catalog", {}, error);
}

std::optional<PausedScoreboardFrame> readPausedScoreboardFrame(
    const QString& directory,
    quint64 generation,
    QString* error) {
  *error = "The current playback frame is unavailable. Resume playback until the scoreboard is visible and try again.";
  if (directory.isEmpty() || generation == 0)
    return {};
  const QDir root(directory);
  QFile receipt(root.filePath("frame.json"));
  if (!receipt.open(QIODevice::ReadOnly) || receipt.size() > 16384)
    return {};
  const auto record = QJsonDocument::fromJson(receipt.readAll()).object();
  if (record["version"].toInt() != 1 || record["generation"].toString() != QString::number(generation))
    return {};
  if (!record["error"].toString().isEmpty()) {
    *error = record["error"].toString();
    return {};
  }
  const auto source = record["source"].toString();
  const auto time = record["time_ns"].toString();
  bool ok = false;
  const auto ns = time.toLongLong(&ok);
  if (!ok || ns < 0 || (source != "stitched" && source != "camera"))
    return {};
  QFile image(root.filePath("frame.png"));
  if (!image.open(QIODevice::ReadOnly) || image.size() <= 0 || image.size() > 16 * 1024 * 1024)
    return {};
  QByteArray png = image.readAll();
  QBuffer data(&png);
  data.open(QIODevice::ReadOnly);
  const QImageReader reader(&data, "png");
  const QSize size(record["width"].toInt(), record["height"].toInt());
  if (size.width() < 2 || size.height() < 2 || size.width() > 4096 || size.height() > 4096 || reader.size() != size)
    return {};
  error->clear();
  const QString title = source == "camera" ? "Paused scoreboard camera" : "Paused stitched frame";
  std::optional<std::array<bool, 2>> flips;
  if (record["flip_horizontal"].isBool() && record["flip_vertical"].isBool())
    flips = std::array{record["flip_horizontal"].toBool(), record["flip_vertical"].toBool()};
  return PausedScoreboardFrame{std::move(png), QString("%1 · %2 s").arg(title).arg(ns / 1e9, 0, 'f', 3), flips};
}

struct ScoreboardLayoutDialog::Editor {
  ScoreboardLayoutDialog* dialog;
  QString tool, installedDirectory, customPath, rink, game, result, key, draftRevision;
  YAML::Node scoreboard;
  QJsonObject catalog, revisionReply, fields, selectedProfile, reviewProfile;
  std::optional<QJsonObject> gameCatalog;
  QJsonObject effectiveCatalog() const {
    return gameCatalog.value_or(catalog);
  }
  QMap<QString, QJsonObject> installedProfiles;
  QSize reference;
  // Only frames captured by Program or the game reader have an entry. Imports are upright images for the saved game.
  QMap<int, std::optional<std::array<bool, 2>>> capturedFlips;
  QComboBox *profiles, *frames, *field, *format, *role, *cell, *illumination;
  QLineEdit *name, *time;
  QCheckBox *useForRink, *implicitDecimal;
  QPushButton *save, *clone, *load, *removeCell, *removeFormat, *removeField, *clearRink;
  ScoreboardBoxCanvas* canvas;
  QPushButton* drawBox;
  QCheckBox* showAllFields;
  QLabel *status, *instructions, *rinkAssignment;
  QPlainTextEdit* readings;
  QString validationWarning;
  void showValidation(const QString& warning) {
    if (!warning.isEmpty() || status->text() == validationWarning)
      status->setText(warning);
    validationWarning = warning;
  }
  QPushButton *alignmentMode, *resetAlignment, *newLayout, *reload;
  QWidget* individualControls;
  QString initialSelection;
  bool alignmentReview = false;
  bool invalidFit = false;
  void setAlignmentMode(bool enabled);
  QJsonObject alignment() const;
  QSpinBox* coords[4];
  QSpinBox* registrationRadius;
  QTimer debounce;
  QProcess* preview{};
  QByteArray frameBytes;
  quint64 frameSelection = 0;
  std::optional<qint64> playbackStartNs;
  QTemporaryDir captured;
  bool libraryChanged = false, dirty = false, frozen = false, loading = false, catalogueReady = false;
  std::atomic<bool> cancelled{false};
  std::thread worker;

  Editor(
      ScoreboardLayoutDialog* owner,
      QString program,
      QString dir,
      QString selected,
      QString arena,
      QString gameDir,
      YAML::Node board,
      std::optional<qint64> startNs,
      std::optional<PausedScoreboardFrame> pausedFrame,
      QJsonObject runProfile,
      std::optional<QJsonObject> pinnedCatalog)
      : dialog(owner),
        tool(program),
        installedDirectory(dir),
        customPath(QDir::isAbsolutePath(selected) ? selected : QString{}),
        rink(arena),
        game(gameDir),
        scoreboard(board),
        reviewProfile(std::move(runProfile)),
        gameCatalog(std::move(pinnedCatalog)),
        playbackStartNs(startNs) {
    initialSelection = selected;
    build();
    alignmentReview = !reviewProfile.isEmpty();
    if (alignmentReview) {
      catalogueReady = true;
      profiles->addItem(reviewProfile["name"].toString(), selected);
      select(selected);
      setAlignmentMode(true);
      alignmentMode->setEnabled(false);
      profiles->setEnabled(false);
      dialog->findChild<QPushButton*>("layoutImportFrames")->hide();
    } else
      reloadLibrary(selected);
    if (pausedFrame) {
      const auto file = captured.filePath("paused.png");
      QFile output(file);
      if (!captured.isValid() || !output.open(QIODevice::WriteOnly) ||
          output.write(pausedFrame->png) != pausedFrame->png.size())
        throw std::runtime_error("Cannot open the paused scoreboard frame in the editor.");
      output.close();
      load->hide();
      time->hide();
      const QSignalBlocker blocker(frames);
      capturedFlips.insert(frames->count(), pausedFrame->flips);
      frames->addItem(pausedFrame->label, file);
      frames->setCurrentIndex(frames->count() - 1);
      showFrame();
      if (canvas->board.isNull())
        throw std::runtime_error("Cannot decode the paused scoreboard frame.");
    } else if (!game.isEmpty()) {
      loadGameFrame();
    }
  }
  ~Editor() {
    cancelled = true;
    if (worker.joinable())
      worker.join();
    stopPreview();
  }

  QJsonObject profile() const {
    QJsonObject value{
        {"schema", "hstream-scoreboard-layout-v1"},
        {"name", name->text().trimmed()},
        {"size", QJsonArray{reference.width(), reference.height()}},
        {"fields", fields}};
    if (registrationRadius->value())
      value["clock_registration_radius"] = registrationRadius->value();
    if (illumination->currentData() == "red")
      value["illumination"] = "red";
    return value;
  }
  QString fieldName() const {
    return field->currentText().trimmed();
  }
  QJsonObject variants() const {
    return fields[fieldName()].toObject();
  }
  QJsonObject group() const {
    return variants()[format->currentText()].toObject();
  }
  QJsonArray cells() const {
    return group()[role->currentData().toString()].toArray();
  }
  bool discard() {
    return !dirty ||
        QMessageBox::question(
            dialog,
            "Discard layout changes?",
            "Discard the unsaved changes to this layout?",
            QMessageBox::Discard | QMessageBox::Cancel,
            QMessageBox::Cancel) == QMessageBox::Discard;
  }
  void stopPreview() {
    debounce.stop();
    if (preview) {
      QObject::disconnect(preview, nullptr, dialog, nullptr);
      preview->kill();
      preview->deleteLater();
      preview = nullptr;
    }
  }
  void build();
  void reloadLibrary(const QString& selected);
  void fillProfiles();
  void reloadProfiles(const QString& selected);
  void showRinkDefault();
  void clearRinkDefault();
  void select(const QString& selected);
  void create(bool copy);
  void display();
  void selectBox(const ScoreboardBoxId& id);
  void formats(const ScoreboardBoxId& desired = {});
  void roles(const ScoreboardBoxId& desired = {});
  void cellList(int selected = 0);
  void selectCell();
  void storeRect(QRect box, bool append = false);
  void updateGroup(QJsonArray values, int removed = -1);
  void schedulePreview();
  void recognize();
  void loadFiles();
  void showFrame();
  void loadGameFrame();
  void publish();
};

void ScoreboardLayoutDialog::Editor::build() {
  dialog->setObjectName("scoreboardLayoutDialog");
  dialog->setWindowTitle("Manage scoreboard layouts");
  configure_preview_dialog_window(dialog);
  dialog->resize(1120, 760);
  auto* outer = new QVBoxLayout(dialog);
  auto* head = new QHBoxLayout;
  profiles = new QComboBox;
  profiles->setObjectName("layoutLibrary");
  profiles->setPlaceholderText("Unsaved layout");
  auto* add = newLayout = button("New", ActionIcon::Add, "layoutNew");
  clone = button("Clone", ActionIcon::Document, "layoutClone");
  head->addWidget(new QLabel("Layout"));
  head->addWidget(profiles, 1);
  head->addWidget(add);
  head->addWidget(clone);
  reload = button("Reload", ActionIcon::Refresh, "layoutReload");
  QObject::connect(reload, &QPushButton::clicked, dialog, [this] {
    if (discard()) {
      reloadLibrary(key);
      if (catalogueReady)
        libraryChanged = true;
    }
  });
  head->addWidget(reload);
  outer->addLayout(head);

  auto* sources = new QHBoxLayout;
  frames = new QComboBox;
  frames->setObjectName("layoutFrames");
  auto* import = button("Add board images…", ActionIcon::Open, "layoutImportFrames");
  import->setToolTip("Choose upright, rectified images of the same physical scoreboard.");
  const bool camera = scoreboard.IsMap() && scoreboard["camera"] && scoreboard["camera"]["enabled"].as<bool>(false);
  const bool live = camera && scoreboard["camera"]["uri"] && !scoreboard["camera"]["uri"].IsNull() &&
      !scoreboard["camera"]["uri"].as<std::string>().empty();
  time = new QLineEdit(camera ? QString::fromStdString(scoreboard["camera"]["preview_time"].as<std::string>()) : QString());
  time->setObjectName("layoutCameraTime");
  time->setAccessibleName("Scoreboard recording time");
  time->setMaximumWidth(125);
  time->setToolTip("Time from the start of the independent scoreboard recording.");
  time->setVisible(camera && !live && !game.isEmpty());
  load = button(
      camera ? (live ? "Capture camera frame" : "Load camera frame") : "Refresh game frame",
      ActionIcon::Camera,
      "layoutGameFrame");
  load->setEnabled(!game.isEmpty());
  sources->addWidget(new QLabel("Frame"));
  sources->addWidget(frames, 1);
  sources->addWidget(import);
  sources->addWidget(time);
  sources->addWidget(load);
  outer->addLayout(sources);

  auto* split = new QSplitter(Qt::Horizontal);
  auto* picture = new QWidget;
  auto* pictureLayout = new QVBoxLayout(picture);
  pictureLayout->setContentsMargins(0, 0, 0, 0);
  auto* maximize = new PreviewDialogWindowSizeButton(dialog);
  maximize->setObjectName("layoutMaximize");
  auto* modeRow = new QHBoxLayout;
  alignmentMode = button("Align all boxes for this game", ActionIcon::Inspect, "layoutAlignGame");
  alignmentMode->setCheckable(true);
  resetAlignment = button("Reset alignment", ActionIcon::Reset, "layoutResetAlignment");
  modeRow->addWidget(alignmentMode);
  modeRow->addWidget(resetAlignment);
  modeRow->addStretch();
  modeRow->addWidget(maximize);
  pictureLayout->addLayout(modeRow);
  canvas = new ScoreboardBoxCanvas;
  maximize->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  auto* navigation = new QHBoxLayout;
  auto* zoomOut = button("Zoom out", ActionIcon::ZoomOut, "layoutZoomOut");
  auto* zoomIn = button("Zoom in", ActionIcon::ZoomIn, "layoutZoomIn");
  auto* fit = button("Fit", ActionIcon::Fit, "layoutFit");
  auto* pan = button("Pan", ActionIcon::Inspect, "layoutPan");
  drawBox = button("Add box", ActionIcon::Add, "layoutDrawBox");
  for (auto* action : {zoomOut, zoomIn, fit, pan, drawBox})
    navigation->addWidget(action);
  navigation->addStretch();
  pictureLayout->addLayout(navigation);
  pictureLayout->addWidget(canvas, 1);
  QObject::connect(zoomOut, &QPushButton::clicked, dialog, [this] { canvas->zoomBy(0.8, canvas->rect().center()); });
  QObject::connect(zoomIn, &QPushButton::clicked, dialog, [this] { canvas->zoomBy(1.25, canvas->rect().center()); });
  QObject::connect(fit, &QPushButton::clicked, dialog, [this] { canvas->fit(); });
  pan->setCheckable(true);
  drawBox->setCheckable(true);
  QObject::connect(pan, &QPushButton::toggled, dialog, [this](bool checked) {
    canvas->pan = checked;
    if (checked)
      drawBox->setChecked(false);
  });
  QObject::connect(drawBox, &QPushButton::toggled, dialog, [this, pan](bool checked) {
    canvas->drawBox = checked;
    if (checked)
      pan->setChecked(false);
  });
  canvas->drawn = [this] { drawBox->setChecked(false); };
  auto* cancelDraw = new QShortcut(QKeySequence(Qt::Key_Escape), dialog);
  cancelDraw->setEnabled(false);
  cancelDraw->setAutoRepeat(false);
  QObject::connect(drawBox, &QPushButton::toggled, cancelDraw, &QShortcut::setEnabled);
  QObject::connect(cancelDraw, &QShortcut::activated, dialog, [this] {
    canvas->cancelGesture();
    drawBox->setChecked(false);
  });
  canvas->moveGroup = [this](const auto& ids, QPoint delta) {
    for (const auto& id : ids) {
      auto variants = fields[id.field].toObject();
      auto pattern = variants[id.format].toObject();
      auto values = pattern[id.role].toArray();
      const auto r = rectangle(values.at(id.index)).translated(delta);
      values[id.index] = QJsonArray{r.x(), r.y(), r.width(), r.height()};
      pattern[id.role] = values;
      variants[id.format] = pattern;
      fields[id.field] = variants;
    }
    dirty = true;
    cellList(cell->currentData().toInt());
    schedulePreview();
  };
  auto* pane = new QWidget;
  auto* panel = new QVBoxLayout(pane);
  individualControls = new QWidget;
  auto* individual = new QVBoxLayout(individualControls);
  individual->setContentsMargins(0, 0, 0, 0);
  panel->addWidget(individualControls);
  auto* form = new QFormLayout;
  form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
  name = new QLineEdit;
  name->setObjectName("layoutName");
  form->addRow("Layout name", name);
  illumination = new QComboBox;
  illumination->setObjectName("layoutIllumination");
  illumination->addItem("All colors", "");
  illumination->addItem("Red LEDs", "red");
  illumination->setToolTip("Use red LEDs to distinguish lit red segments from white reflections.");
  form->addRow("Display lights", illumination);
  registrationRadius = new QSpinBox;
  registrationRadius->setObjectName("layoutRegistrationRadius");
  registrationRadius->setRange(0, 32);
  registrationRadius->setToolTip(
      "Search this far from the game clock separators to align all reading boxes on each frame. Zero turns alignment off.");
  form->addRow("Clock alignment radius (px)", registrationRadius);
  field = new QComboBox;
  field->setObjectName("layoutField");
  field->setEditable(true);
  field->setInsertPolicy(QComboBox::NoInsert);
  field->setToolTip("Select a field or type home_penalty_3_clock, for example.");
  form->addRow("Field", field);
  showAllFields = new QCheckBox("Show boxes from all fields and formats");
  showAllFields->setObjectName("layoutShowAllFields");
  form->addRow(showAllFields);
  QObject::connect(showAllFields, &QCheckBox::toggled, dialog, [this](bool checked) {
    canvas->showAllFields = checked;
    selectCell();
  });
  format = new QComboBox;
  format->setObjectName("layoutFormat");
  form->addRow("Display format", format);
  implicitDecimal = new QCheckBox("No decimal light");
  implicitDecimal->setToolTip(
      "For tenths shown without a lit dot, mark both dark colon dots and the unused blank digit.");
  implicitDecimal->setObjectName("layoutImplicitDecimal");
  form->addRow(implicitDecimal);
  role = new QComboBox;
  role->setObjectName("layoutRole");
  form->addRow("Box type", role);
  cell = new QComboBox;
  cell->setObjectName("layoutCell");
  form->addRow("Box", cell);
  auto* positions = new QGridLayout;
  const char* names[] = {"X", "Y", "Width", "Height"};
  for (int i = 0; i < 4; ++i) {
    coords[i] = new QSpinBox;
    coords[i]->setRange(i < 2 ? 0 : 1, 4096);
    coords[i]->setAccessibleName(names[i]);
    auto* label = new QLabel(names[i]);
    label->setBuddy(coords[i]);
    positions->addWidget(label, i / 2, 2 * (i % 2));
    positions->addWidget(coords[i], i / 2, 2 * (i % 2) + 1);
    QObject::connect(coords[i], qOverload<int>(&QSpinBox::valueChanged), dialog, [this] {
      if (!loading && cell->currentData().toInt() >= 0)
        storeRect(QRect(coords[0]->value(), coords[1]->value(), coords[2]->value(), coords[3]->value()));
    });
  }
  individual->addLayout(form);
  individual->addLayout(positions);
  removeCell = button("Remove box", ActionIcon::Remove, "layoutRemoveCell");
  removeFormat = button("Remove format", ActionIcon::Remove);
  removeField = button("Remove field", ActionIcon::Remove, "layoutRemoveField");
  auto* removals = new QHBoxLayout;
  removals->addWidget(removeCell);
  removals->addWidget(removeFormat);
  removals->addWidget(removeField);
  individual->addLayout(removals);
  instructions = new QLabel;
  instructions->setWordWrap(true);
  panel->addWidget(instructions);
  panel->addWidget(new QLabel("Recognized fields"));
  readings = new QPlainTextEdit;
  readings->setReadOnly(true);
  readings->setObjectName("layoutReadings");
  panel->addWidget(readings, 1);
  auto* paneScroll = new QScrollArea;
  paneScroll->setObjectName("layoutControlPane");
  paneScroll->setWidgetResizable(true);
  paneScroll->setWidget(pane);
  split->addWidget(picture);
  split->addWidget(paneScroll);
  split->setSizes({680, 415});
  outer->addWidget(split, 1);
  status = new QLabel;
  status->setWordWrap(true);
  status->setObjectName("layoutStatus");
  outer->addWidget(status);
  auto* footer = new QHBoxLayout;
  useForRink = new QCheckBox(rink.isEmpty() ? "Use as rink default" : "Use as default for " + rink);
  useForRink->setEnabled(!rink.isEmpty());
  useForRink->setObjectName("layoutRinkDefault");
  rinkAssignment = new QLabel;
  rinkAssignment->setObjectName("layoutRinkAssignment");
  clearRink = button("Clear rink default", ActionIcon::Reset, "layoutClearRinkDefault");
  QObject::connect(clearRink, &QPushButton::clicked, dialog, [this] { clearRinkDefault(); });
  footer->addWidget(rinkAssignment);
  footer->addWidget(clearRink);
  footer->addWidget(useForRink);
  footer->addStretch();
  save = button("Save and select", ActionIcon::Save, "layoutSave");
  auto* close = button("Cancel", ActionIcon::Cancel);
  footer->addWidget(save);
  footer->addWidget(close);
  outer->addLayout(footer);
  QObject::connect(alignmentMode, &QPushButton::clicked, dialog, [this](bool enabled) {
    if (!discard()) {
      alignmentMode->setChecked(!enabled);
      return;
    }
    select(key);
    setAlignmentMode(enabled);
  });
  canvas->align = [this](QRect rect) {
    invalidFit = false;
    canvas->gameBounds = rect;
    dirty = true;
    resetAlignment->setEnabled(rect != canvas->defaultBounds);
    schedulePreview();
  };
  QObject::connect(resetAlignment, &QPushButton::clicked, dialog, [this] {
    canvas->align(canvas->defaultBounds);
    canvas->update();
  });
  canvas->select = [this](const ScoreboardBoxId& id) { selectBox(id); };
  canvas->commit = [this](QRect box, bool append) { storeRect(box, append); };
  canvas->remove = [this] { removeCell->click(); };
  canvas->groupChanged = [this](bool grouped) {
    removeCell->setEnabled(!grouped && !frozen && cell->currentIndex() >= 0 && cell->currentData().toInt() >= 0);
  };
  debounce.setSingleShot(true);
  debounce.setInterval(180);
  QObject::connect(&debounce, &QTimer::timeout, dialog, [this] { recognize(); });
  QObject::connect(close, &QPushButton::clicked, dialog, &QDialog::reject);
  QObject::connect(add, &QPushButton::clicked, dialog, [this] { create(false); });
  QObject::connect(clone, &QPushButton::clicked, dialog, [this] { create(true); });
  QObject::connect(save, &QPushButton::clicked, dialog, [this] { publish(); });
  QObject::connect(import, &QPushButton::clicked, dialog, [this] { loadFiles(); });
  QObject::connect(load, &QPushButton::clicked, dialog, [this] { loadGameFrame(); });
  QObject::connect(frames, &QComboBox::currentIndexChanged, dialog, [this] { showFrame(); });
  QObject::connect(profiles, &QComboBox::activated, dialog, [this] {
    if (discard())
      select(profiles->currentData().toString());
    else
      profiles->setCurrentIndex(profiles->findData(key));
  });
  QObject::connect(name, &QLineEdit::textEdited, dialog, [this] {
    dirty = true;
    schedulePreview();
  });
  QObject::connect(registrationRadius, &QSpinBox::valueChanged, dialog, [this] {
    dirty = true;
    schedulePreview();
  });
  QObject::connect(illumination, &QComboBox::activated, dialog, [this] {
    dirty = true;
    schedulePreview();
  });
  QObject::connect(implicitDecimal, &QCheckBox::clicked, dialog, [this](bool checked) {
    auto pattern = group();
    if (checked) {
      pattern["implicit_decimal"] = true;
      pattern.remove("dots");
    } else {
      pattern.remove("implicit_decimal");
    }
    auto patterns = variants();
    patterns[format->currentText()] = pattern;
    fields[fieldName()] = patterns;
    dirty = true;
    roles();
    schedulePreview();
  });
  QObject::connect(useForRink, &QCheckBox::clicked, dialog, [this] { dirty = true; });
  QObject::connect(field, &QComboBox::currentTextChanged, dialog, [this] {
    if (!loading)
      formats();
  });
  QObject::connect(format, &QComboBox::currentIndexChanged, dialog, [this] {
    if (!loading)
      roles();
  });
  QObject::connect(role, &QComboBox::currentIndexChanged, dialog, [this] {
    if (!loading)
      cellList();
  });
  QObject::connect(cell, &QComboBox::currentIndexChanged, dialog, [this] {
    if (!loading)
      selectCell();
  });
  for (auto* picker : {format, role, cell}) {
    auto* shortcut = new QShortcut(QKeySequence(Qt::Key_Delete), picker);
    shortcut->setContext(Qt::WidgetShortcut);
    shortcut->setAutoRepeat(false);
    QObject::connect(shortcut, &QShortcut::activated, dialog, [this] {
      if (!QApplication::activePopupWidget())
        removeCell->click();
    });
  }
  QObject::connect(removeCell, &QPushButton::clicked, dialog, [this] {
    auto boxes = cells();
    const auto index = cell->currentData().toInt();
    boxes.removeAt(index);
    updateGroup(boxes, index);
    cellList(std::min(index, int(boxes.size()) - 1));
  });
  QObject::connect(removeField, &QPushButton::clicked, dialog, [this] {
    fields.remove(fieldName());
    dirty = true;
    formats();
    schedulePreview();
  });
  QObject::connect(removeFormat, &QPushButton::clicked, dialog, [this] {
    auto values = variants();
    values.remove(format->currentText());
    if (values.isEmpty())
      fields.remove(fieldName());
    else
      fields[fieldName()] = values;
    dirty = true;
    roles();
    schedulePreview();
  });
}

void ScoreboardLayoutDialog::Editor::reloadLibrary(const QString& selected) {
  QString error;
  const auto response = scoreboardLayoutCatalog(tool, &error);
  catalogueReady = response["catalog"].isObject();
  if (catalogueReady || (profiles->count() == 0 && !dirty)) {
    installedProfiles = installedScoreboardLayouts(installedDirectory);
    if (!customPath.isEmpty()) {
      const auto profile = readLayoutProfile(customPath);
      if (!profile.isEmpty())
        installedProfiles.insert(customPath, profile);
    }
    revisionReply = response;
    catalog = response["catalog"].toObject();
    const auto requested = selected == "@rink" ? effectiveCatalog()["rinks"].toObject()[rink].toString() : selected;
    dirty = false;
    reloadProfiles(requested);
    if (!requested.isEmpty() && profiles->findData(requested) < 0)
      status->setText("The selected layout is unavailable. Choose another layout or create one.");
  }
  if (!catalogueReady) {
    showRinkDefault();
    save->setEnabled(false);
    status->setText(error.isEmpty() ? "Cannot read the scoreboard layout catalog." : error);
  }
}
void ScoreboardLayoutDialog::Editor::fillProfiles() {
  profiles->clear();
  for (auto it = installedProfiles.begin(); it != installedProfiles.end(); ++it)
    profiles->addItem(
        installedScoreboardLayoutLabel(it.key(), it.value()) +
            (QDir::isAbsolutePath(it.key()) ? " (custom JSON)" : " (installed)"),
        it.key());
  auto owned = catalog["layouts"].toObject();
  const auto pinned = gameCatalog.value_or(QJsonObject{})["layouts"].toObject();
  for (auto it = pinned.begin(); it != pinned.end(); ++it)
    owned.insert(it.key(), it.value());
  for (auto it = owned.begin(); it != owned.end(); ++it)
    profiles->addItem(
        it.value().toObject()["name"].toString() + (pinned.contains(it.key()) ? " (game catalog)" : ""),
        "managed:" + it.key());
}
void ScoreboardLayoutDialog::Editor::reloadProfiles(const QString& selected) {
  fillProfiles();
  const int index = profiles->findData(selected);
  if (index >= 0) {
    profiles->setCurrentIndex(index);
    select(selected);
  } else if (profiles->count()) {
    profiles->setCurrentIndex(0);
    select(profiles->currentData().toString());
  } else
    create(false);
}
void ScoreboardLayoutDialog::Editor::setAlignmentMode(bool enabled) {
  canvas->cancelGesture();
  drawBox->setChecked(false);
  drawBox->setVisible(!enabled && !frozen);
  canvas->alignGame = enabled;
  canvas->editable = enabled || !frozen;
  canvas->setRegistrationOffset({});
  if (!enabled) {
    display();
    return;
  }
  alignmentMode->setChecked(true);
  newLayout->hide();
  clone->hide();
  reload->hide();
  individualControls->hide();
  resetAlignment->show();
  useForRink->hide();
  clearRink->hide();
  rinkAssignment->hide();
  instructions->setText("Drag inside the outline to move every box. Drag an edge or corner to resize them together.");
  save->setText(alignmentReview ? "Use alignment and continue" : "Save game alignment");
  selectCell();
  resetAlignment->setEnabled(
      invalidFit || (!canvas->gameBounds.isEmpty() && canvas->gameBounds != canvas->defaultBounds));
  schedulePreview();
}

QJsonObject ScoreboardLayoutDialog::Editor::alignment() const {
  const auto r = canvas->gameBounds;
  if (r.isEmpty() || r == canvas->defaultBounds)
    return {};
  return {{"layout", key}, {"bounds", QJsonArray{r.x(), r.y(), r.width(), r.height()}}};
}

void ScoreboardLayoutDialog::Editor::select(const QString& selected) {
  key = selected;
  const bool managed = key.startsWith("managed:");
  const auto pinned = gameCatalog.value_or(QJsonObject{})["layouts"].toObject();
  frozen = alignmentReview || !managed || pinned.contains(key.mid(8));
  const auto value = alignmentReview ? reviewProfile
      : !managed                     ? installedProfiles.value(key)
      : pinned.contains(key.mid(8))  ? pinned[key.mid(8)].toObject()
                                     : catalog["layouts"].toObject()[key.mid(8)].toObject();
  selectedProfile = value;
  name->setText(value["name"].toString());
  const auto size = value["size"].toArray();
  reference = {size.at(0).toInt(), size.at(1).toInt()};
  fields = value["fields"].toObject();
  {
    const QSignalBlocker blocker(registrationRadius);
    registrationRadius->setValue(value["clock_registration_radius"].toInt());
  }
  canvas->setRegistrationOffset({});
  illumination->setCurrentIndex(illumination->findData(value["illumination"].toString()));
  dirty = false;
  canvas->gameBounds = {};
  invalidFit = false;
  const auto saved = scoreboard.IsMap() ? scoreboard["layout_alignment"] : YAML::Node();
  const bool hasFit = !game.isEmpty() && saved.IsMap() && saved["layout"].as<std::string>("") == key.toStdString();
  if (hasFit) {
    hm::scoreboard::LayoutBox b{};
    try {
      b = saved["bounds"].as<hm::scoreboard::LayoutBox>();
    } catch (const YAML::Exception&) {
      // A malformed or obsolete rectangle can still be reset or replaced in this editor.
    }
    invalidFit = b[0] < 0 || b[1] < 0 || b[2] < 1 || b[3] < 1 || b[0] > reference.width() - b[2] ||
        b[1] > reference.height() - b[3];
    if (!invalidFit)
      canvas->gameBounds = {b[0], b[1], b[2], b[3]};
  }
  display();
  if (hasFit) {
    setAlignmentMode(true);
    if (invalidFit)
      status->setText("The saved alignment no longer fits this layout. Reset it or drag the outline to fit the board.");
  }
}
void ScoreboardLayoutDialog::Editor::create(bool copy) {
  if (!copy && !discard())
    return;
  const auto copied = canvas->selection();
  key.clear();
  canvas->gameBounds = {};
  frozen = false;
  profiles->setCurrentIndex(-1);
  if (!copy) {
    const QSignalBlocker blocker(registrationRadius);
    registrationRadius->setValue(0);
    canvas->setRegistrationOffset({});
    illumination->setCurrentIndex(0);
    name->clear();
    fields = {};
    reference = canvas->board.size();
  } else
    name->setText(name->text() + " copy");
  dirty = true;
  display();
  if (copy && copied.index >= 0)
    selectBox(copied);
  name->selectAll();
  name->setFocus();
}
void ScoreboardLayoutDialog::Editor::display() {
  newLayout->show();
  clone->show();
  reload->show();
  alignmentMode->setVisible(
      !game.isEmpty() && !key.isEmpty() &&
      (!gameCatalog || !key.startsWith("managed:") || gameCatalog->value("layouts").toObject().contains(key.mid(8))));
  alignmentMode->setChecked(false);
  resetAlignment->hide();
  individualControls->show();
  canvas->alignGame = false;
  useForRink->show();
  clearRink->show();
  rinkAssignment->show();
  draftRevision = revisionReply["revision"].toString();
  showRinkDefault();
  loading = true;
  field->clear();
  QStringList choices = {"home_score", "away_score", "game_clock", "period", "home_shots", "away_shots"};
  for (const auto side : {"home", "away"})
    for (int i = 1; i <= 2; ++i)
      for (const auto what : {"player", "clock"})
        choices << QString("%1_penalty_%2_%3").arg(side).arg(i).arg(what);
  for (const auto& extra : fields.keys())
    if (!choices.contains(extra))
      choices << extra;
  field->addItems(choices);
  field->setCurrentText(!fields.isEmpty() && !fields.contains("home_score") ? fields.begin().key() : "home_score");
  name->setReadOnly(frozen);
  illumination->setEnabled(!frozen);
  registrationRadius->setEnabled(!frozen);
  drawBox->setChecked(false);
  showAllFields->setVisible(!frozen);
  drawBox->setVisible(!frozen);
  canvas->editable = !frozen;
  canvas->setCursor(Qt::ArrowCursor);
  useForRink->setChecked(false);
  useForRink->setEnabled(!rink.isEmpty() && !QDir::isAbsolutePath(key));
  save->setEnabled(catalogueReady);
  save->setText(frozen ? "Select layout" : "Save and select");
  instructions->setText(
      frozen
          ? "Click a box to inspect it. Clone this layout to edit its boxes."
          : "Drag a box to move it or a handle to resize it. Drag around boxes to select them together. Shift-drag to add a box. "
            "Only this field and display format are shown. Delete removes the selected box.");
  status->clear();
  loading = false;
  formats();
  schedulePreview();
}
void ScoreboardLayoutDialog::Editor::selectBox(const ScoreboardBoxId& id) {
  loading = true;
  field->setCurrentText(id.field);
  loading = false;
  formats(id);
}
void ScoreboardLayoutDialog::Editor::formats(const ScoreboardBoxId& desired) {
  loading = true;
  format->clear();
  const QStringList patterns =
      fieldName().endsWith("_clock") ? QStringList{"m:ss", "mm:ss", "s.t", "ss.t"} : QStringList{"number"};
  format->addItems(patterns);
  for (const auto& p : patterns)
    if (variants().contains(p)) {
      format->setCurrentText(p);
      break;
    }
  if (patterns.contains(desired.format))
    format->setCurrentText(desired.format);
  loading = false;
  roles(desired);
}
void ScoreboardLayoutDialog::Editor::roles(const ScoreboardBoxId& desired) {
  loading = true;
  role->clear();
  const bool tenths = format->currentText() == "s.t" || format->currentText() == "ss.t";
  implicitDecimal->setVisible(tenths);
  implicitDecimal->setEnabled(!frozen && tenths);
  implicitDecimal->setChecked(tenths && group()["implicit_decimal"].toBool());
  role->addItem("Digit", "digits");
  if (fieldName().endsWith("_clock")) {
    if (!implicitDecimal->isChecked())
      role->addItem("Lit separator", "dots");
    role->addItem("Dark separator", "dark_dots");
    role->addItem("Blank digit", "blank_digits");
  }
  int chosen = role->findData(desired.role);
  if (chosen < 0) {
    for (int i = 0; i < role->count(); ++i) {
      if (!group()[role->itemData(i).toString()].toArray().isEmpty()) {
        chosen = i;
        break;
      }
    }
  }
  role->setCurrentIndex(std::max(0, chosen));
  loading = false;
  cellList(desired.index < 0 ? 0 : desired.index);
}
void ScoreboardLayoutDialog::Editor::cellList(int selected) {
  loading = true;
  cell->clear();
  const auto boxes = cells();
  if (!frozen)
    cell->addItem("New box", -1);
  for (int i = 0; i < boxes.size(); ++i) {
    const auto r = rectangle(boxes[i]);
    cell->addItem(
        QString("%1   (%2, %3)   %4 × %5").arg(i + 1).arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height()), i);
  }
  const int index = cell->findData(selected);
  cell->setCurrentIndex(index >= 0 ? index : 0);
  loading = false;
  selectCell();
}
void ScoreboardLayoutDialog::Editor::selectCell() {
  loading = true;
  const int i = cell->currentIndex() < 0 ? -1 : cell->currentData().toInt();
  const auto boxes = cells();
  const bool exists = i >= 0 && i < boxes.size();
  if (exists) {
    const auto r = rectangle(boxes[i]);
    const int v[] = {r.x(), r.y(), r.width(), r.height()};
    for (int j = 0; j < 4; ++j)
      coords[j]->setValue(v[j]);
  }
  for (auto* c : coords)
    c->setEnabled(!frozen && exists);
  removeCell->setEnabled(!frozen && exists);
  removeFormat->setEnabled(!frozen && variants().contains(format->currentText()));
  removeField->setEnabled(!frozen && fields.contains(fieldName()));
  canvas->reference = reference;
  if (!frozen && !canvas->alignGame) {
    const auto pattern = format->currentText();
    const QMap<QString, QString> examples{{"m:ss", "3:24"}, {"mm:ss", "12:34"}, {"s.t", "8.7"}, {"ss.t", "48.7"}};
    const auto scope = examples.contains(pattern) ? pattern + " (" + examples[pattern] + ")" : pattern;
    instructions->setText(
        QString(
            "Editing %1 · %2. Drag around boxes to select a group, then drag a selected box to move it. "
            "Choose Add box or Shift-drag to draw a %3.")
            .arg(QString(fieldName()).replace('_', ' '), scope, role->currentText().toLower()));
  }
  QString title;
  if (exists) {
    QString readable = fieldName();
    readable.replace('_', ' ');
    if (!readable.isEmpty())
      readable[0] = readable[0].toUpper();
    title = QString("%1 · %2 · %3 %4").arg(readable, format->currentText(), role->currentText()).arg(i + 1);
  }
  canvas->setBoxes(
      fields,
      {fieldName(), format->currentText(), role->currentData().toString(), i},
      canvas->alignGame ? QString("All boxes · this game") : title);
  loading = false;
}
// The selected group's boxes are now `values`, the box at `removed` gone when that is one of them.
void ScoreboardLayoutDialog::Editor::updateGroup(QJsonArray values, int removed) {
  auto pattern = group();
  auto patterns = variants();
  // A layout names a digit's dead segments in its JSON, one entry for each digit box: the editor has no control
  // for them. An entry stays with its box. A box that is removed takes its entry with it, a new box has none, and
  // the list goes when no digit is left with a dead segment.
  if (role->currentData().toString() == "digits" && pattern.contains("dead_segments")) {
    auto dead = pattern["dead_segments"].toArray();
    if (removed >= 0 && removed < dead.size())
      dead.removeAt(removed);
    while (dead.size() < values.size())
      dead.append(QString());
    const bool any =
        std::any_of(dead.begin(), dead.end(), [](const QJsonValue& entry) { return !entry.toString().isEmpty(); });
    if (any)
      pattern["dead_segments"] = dead;
    else
      pattern.remove("dead_segments");
  }
  if (values.isEmpty())
    pattern.remove(role->currentData().toString());
  else
    pattern[role->currentData().toString()] = values;
  if (pattern.isEmpty())
    patterns.remove(format->currentText());
  else
    patterns[format->currentText()] = pattern;
  if (patterns.isEmpty())
    fields.remove(fieldName());
  else
    fields[fieldName()] = patterns;
  dirty = true;
  schedulePreview();
}
void ScoreboardLayoutDialog::Editor::storeRect(QRect rect, bool append) {
  if (frozen || reference.isEmpty())
    return;
  static const QRegularExpression valid(
      "^(?:period|game_clock|(?:home|away)_(?:score|shots|penalty_[1-9][0-9]?_(?:player|clock)))$");
  if (!valid.match(fieldName()).hasMatch()) {
    status->setText("Choose a supported scoreboard field.");
    return;
  }
  if (!QRect(QPoint(0, 0), reference).contains(rect)) {
    status->setText("The box must fit inside the board.");
    selectCell();
    return;
  }
  const QJsonArray box{rect.x(), rect.y(), rect.width(), rect.height()};
  auto boxes = cells();
  const int i = append ? -1 : cell->currentData().toInt();
  if (i < 0)
    boxes.append(box);
  else
    boxes.replace(i, box);
  updateGroup(boxes);
  cellList(i < 0 ? int(boxes.size()) - 1 : i);
}

void ScoreboardLayoutDialog::Editor::loadFiles() {
  const auto files = QFileDialog::getOpenFileNames(
      dialog, "Add upright, rectified scoreboard images", {}, "Board images (*.png *.jpg *.jpeg)");
  dialog->addBoardImages(files);
}

void ScoreboardLayoutDialog::addBoardImages(const QStringList& files) {
  if (files.isEmpty())
    return;
  auto* frames = editor_->frames;
  const int first = frames->count();
  const QSignalBlocker blocker(frames);
  for (const auto& path : files)
    frames->addItem(QFileInfo(path).fileName(), path);
  frames->setCurrentIndex(first);
  editor_->showFrame();
}
void ScoreboardLayoutDialog::Editor::showFrame() {
  canvas->cancelGesture();
  ++frameSelection;
  stopPreview();
  frameBytes.clear();
  canvas->fit();
  canvas->board = {};
  canvas->setRegistrationOffset({});
  canvas->update();
  readings->clear();
  QImage image;
  const QString file = frames->currentData().toString();
  QFile encoded(file);
  if (!QFileInfo(file).isFile() || !encoded.open(QIODevice::ReadOnly) ||
      (frameBytes = encoded.read(16 * 1024 * 1024 + 1)).isEmpty() || frameBytes.size() > 16 * 1024 * 1024) {
    status->setText("Choose a PNG or JPEG of the rectified board, at most 16 MiB.");
    frameBytes.clear();
    return;
  }
  QBuffer source(&frameBytes);
  source.open(QIODevice::ReadOnly);
  QImageReader reader(&source);
  const auto size = reader.size();
  if (size.width() < 2 || size.height() < 2 || size.width() > 4096 || size.height() > 4096 ||
      (reader.format() != "png" && reader.format() != "jpeg")) {
    status->setText("Choose a PNG or JPEG of the rectified board, 2–4096 pixels per side.");
    frameBytes.clear();
    return;
  }
  image = reader.read();
  if (image.isNull()) {
    status->setText("Cannot decode the selected scoreboard image.");
    frameBytes.clear();
    return;
  }
  if (reference.isEmpty())
    reference = image.size();
  canvas->board = image;
  canvas->reference = reference;
  canvas->update();
  status->clear();
  schedulePreview();
}
void ScoreboardLayoutDialog::Editor::loadGameFrame() {
  if (worker.joinable())
    worker.join();
  const auto parsed = hm::scoreboard::ParseCameraStartOffset(time->text().trimmed().toStdString());
  if (!time->isHidden() && (!parsed.ok() || *parsed < 0)) {
    status->setText("Enter a nonnegative camera recording time as HH:MM:SS.ssss.");
    return;
  }
  load->setEnabled(false);
  status->setText("Loading scoreboard frame…");
  const auto ns = time->isHidden() ? int64_t(0) : *parsed;
  worker = std::thread([this, ns, requestedFrame = frameSelection] {
    hm::scoreboard::LayoutFrameOrigin origin{};
    auto still = hm::scoreboard::ReadLayoutFrame(
        game.toStdString(), scoreboard, ns, [this] { return cancelled.load(); }, nullptr, playbackStartNs, &origin);
    if (cancelled.load())
      return;
    QMetaObject::invokeMethod(
        dialog,
        [this, requestedFrame, origin, still = std::move(still)] {
          load->setEnabled(true);
          if (!still.ok()) {
            if (requestedFrame == frameSelection)
              status->setText(QString::fromStdString(still.status().ToString()));
            return;
          }
          QImage image(still->rgba.data(), still->width, still->height, still->width * 4, QImage::Format_RGBA8888);
          const int index = frames->count();
          const QString path = captured.filePath(QString("frame-%1.png").arg(index));
          if (!captured.isValid() || !image.save(path, "PNG")) {
            status->setText("Cannot retain this scoreboard frame.");
            return;
          }
          const QSignalBlocker blocker(frames);
          QString source;
          switch (origin) {
            case hm::scoreboard::LayoutFrameOrigin::kRinkMask:
              source = "Rink-mask calibration";
              break;
            case hm::scoreboard::LayoutFrameOrigin::kPlaybackStart:
              source = "Playback start";
              break;
            case hm::scoreboard::LayoutFrameOrigin::kLive:
              source = "Live game frame";
              break;
            case hm::scoreboard::LayoutFrameOrigin::kScoreboardCamera:
              source = "Scoreboard camera";
              break;
          }
          const auto label = QString("%1 · %2 s").arg(source).arg(still->time_ns / 1e9, 0, 'f', 3);
          capturedFlips.insert(
              index, std::array{scoreboard["flip_horizontal"].as<bool>(), scoreboard["flip_vertical"].as<bool>()});
          frames->addItem(label, path);
          if (requestedFrame == frameSelection) {
            frames->setCurrentIndex(index);
            showFrame();
          }
        },
        Qt::QueuedConnection);
  });
}
void ScoreboardLayoutDialog::Editor::schedulePreview() {
  stopPreview();
  readings->clear();
  if (!registrationRadius->value() || !fields.contains("game_clock"))
    canvas->setRegistrationOffset({});
  if (fields.isEmpty())
    showValidation({});
  if (frameBytes.isEmpty() || fields.isEmpty())
    return;
  readings->setPlainText("Reading…");
  debounce.start();
}
void ScoreboardLayoutDialog::Editor::recognize() {
  auto draft = profile();
  if (canvas->alignGame && !alignment().isEmpty()) {
    const auto r = canvas->gameBounds;
    const auto adjusted = hm::scoreboard::AlignedReadingProfile(
        QJsonDocument(draft).toJson(QJsonDocument::Compact).toStdString(), {r.x(), r.y(), r.width(), r.height()});
    if (!adjusted.ok()) {
      showValidation(QString::fromStdString(std::string(adjusted.status().message())));
      readings->clear();
      return;
    }
    draft = QJsonDocument::fromJson(QByteArray::fromStdString(*adjusted)).object();
  }
  const auto previewFields = draft["fields"].toObject();
  if (name->text().trimmed().isEmpty())
    draft["name"] = "Preview";
  QJsonObject complete;
  QString validation;
  for (auto it = previewFields.begin(); it != previewFields.end(); ++it) {
    QJsonObject patterns;
    const auto formats = it.value().toObject();
    for (auto fmt = formats.begin(); fmt != formats.end(); ++fmt) {
      auto check = draft;
      check["fields"] = QJsonObject{{it.key(), QJsonObject{{fmt.key(), fmt.value()}}}};
      auto parsed =
          hm::scoreboard::ReadingLayout::Parse(QJsonDocument(check).toJson(QJsonDocument::Compact).toStdString());
      if (parsed.ok())
        patterns[fmt.key()] = fmt.value();
      else if (validation.isEmpty())
        validation = QString::fromStdString(std::string(parsed.status().message()));
    }
    if (!patterns.isEmpty())
      complete[it.key()] = patterns;
  }
  showValidation(validation);
  if (!complete.contains("game_clock"))
    canvas->setRegistrationOffset({});
  if (complete.isEmpty()) {
    readings->clear();
    return;
  }
  draft["fields"] = complete;
  preview = new QProcess(dialog);
  auto* task = preview;
  const auto fail = [this, task](const QString& error) {
    if (task != preview)
      return;
    preview = nullptr;
    task->deleteLater();
    canvas->setRegistrationOffset({});
    readings->setPlainText(error);
  };
  QObject::connect(
      task, &QProcess::errorOccurred, dialog, [task, fail](QProcess::ProcessError) { fail(task->errorString()); });
  QObject::connect(task, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), dialog, [this, task, fail] {
    if (task != preview)
      return;
    QString error;
    const auto reply = parseResponse(*task, &error);
    if (!error.isEmpty() || !reply["fields"].isObject()) {
      fail(error.isEmpty() ? "Invalid reading response." : error);
      return;
    }
    const auto offset = reply["offset"].toArray();
    const int radius = registrationRadius->value();
    const int x = offset.at(0).toInt(radius + 1), y = offset.at(1).toInt(radius + 1);
    canvas->setRegistrationOffset(
        !canvas->alignGame && offset.size() == 2 && x >= -radius && x <= radius && y >= -radius && y <= radius
            ? QPoint(x, y)
            : QPoint());
    const auto values = reply["fields"].toObject();
    QStringList rows;
    for (auto it = values.begin(); it != values.end(); ++it) {
      const auto value = it.value();
      auto label = it.key();
      label.replace('_', ' ');
      rows << label + "    " +
              (value.isNull()         ? QString("—")
                   : value.isObject() ? value.toObject()["display"].toString()
                                      : QString::number(value.toInt()));
    }
    readings->setPlainText(rows.join('\n'));
    preview = nullptr;
    task->deleteLater();
  });
  startTool(*task, tool, "preview", {{"profile", draft}, {"image", QString::fromLatin1(frameBytes.toBase64())}});
}
void ScoreboardLayoutDialog::Editor::showRinkDefault() {
  const auto assigned = catalog["rinks"].toObject()[rink].toString();
  const auto label = assigned.startsWith("managed:")
      ? catalog["layouts"].toObject()[assigned.mid(8)].toObject()["name"].toString()
      : installedProfiles.value(assigned)["name"].toString(assigned);
  rinkAssignment->setText(rink.isEmpty() ? QString() : "Rink default: " + (label.isEmpty() ? QString("None") : label));
  clearRink->setEnabled(catalogueReady && !assigned.isEmpty());
}
void ScoreboardLayoutDialog::Editor::clearRinkDefault() {
  const auto assigned = catalog["rinks"].toObject()[rink].toString();
  if (assigned.isEmpty())
    return;
  QString error;
  auto refresh = [this](const QJsonObject& response) {
    const auto updated = response["catalog"].toObject();
    const auto id = key.mid(8);
    if (draftRevision == revisionReply["revision"].toString() &&
        (!key.startsWith("managed:") ||
         updated["layouts"].toObject().value(id) == catalog["layouts"].toObject().value(id)))
      draftRevision = response["revision"].toString();
    libraryChanged = true;
    catalog = updated;
    revisionReply = response;
    fillProfiles();
    profiles->setCurrentIndex(profiles->findData(key));
    showRinkDefault();
  };
  const auto latest = scoreboardLayoutCatalog(tool, &error);
  if (!latest.contains("catalog")) {
    status->setText(error);
    return;
  }
  if (latest["revision"] != revisionReply["revision"])
    refresh(latest);
  const auto current = catalog["rinks"].toObject()[rink].toString();
  if (!current.isEmpty() && current != assigned) {
    status->setText("The rink default changed. Review its new layout before clearing it.");
    return;
  }
  if (!current.isEmpty()) {
    const auto updated = runTool(
        tool,
        "save",
        {{"revision", revisionReply["revision"]}, {"id", key}, {"rink", rink}, {"rink_layout", ""}},
        &error);
    if (!updated.contains("catalog")) {
      status->setText(error);
      return;
    }
    refresh(updated);
  }
  status->setText("Rink default cleared.");
}
void ScoreboardLayoutDialog::Editor::publish() {
  if (canvas->alignGame) {
    if (canvas->board.isNull()) {
      status->setText("Load a scoreboard frame before saving the alignment.");
      return;
    }
    const auto orientation = capturedFlips.constFind(frames->currentIndex());
    if (!alignment().isEmpty() && dialog->savedGameFlips && orientation != capturedFlips.cend() &&
        orientation.value() != dialog->savedGameFlips) {
      status->setText(
          !orientation.value()
              ? "This playback did not report the frame’s scoreboard flips. Import an upright board image or stop playback and reopen the editor."
              : alignmentReview
              ? "This frame’s scoreboard flips differ from the saved game. Reset alignment, or cancel and restart playback with the saved flips."
              : "This frame’s scoreboard flips differ from the saved game. Save the flip settings and reopen the editor, or import an upright board image.");
      return;
    }
    if (invalidFit) {
      status->setText("Reset the saved alignment or drag the outline before saving.");
      return;
    }
    const auto r = canvas->gameBounds.isEmpty() ? canvas->defaultBounds : canvas->gameBounds;
    const auto check = hm::scoreboard::AlignedReadingProfile(
        QJsonDocument(profile()).toJson(QJsonDocument::Compact).toStdString(), {r.x(), r.y(), r.width(), r.height()});
    if (!check.ok()) {
      showValidation(QString::fromStdString(std::string(check.status().message())));
      return;
    }
    result = initialSelection == "@rink" && effectiveCatalog()["rinks"].toObject()[rink].toString() == key
        ? initialSelection
        : key;
    if (dialog->saveGameAlignment) {
      QJsonObject current;
      QJsonObject library;
      if (!gameCatalog && (key.startsWith("managed:") || result == "@rink")) {
        QString error;
        library = scoreboardLayoutCatalog(tool, &error)["catalog"].toObject();
        if (!error.isEmpty()) {
          status->setText(error);
          return;
        }
      } else if (gameCatalog)
        library = *gameCatalog;
      if (key.startsWith("managed:"))
        current = library["layouts"].toObject()[key.mid(8)].toObject();
      else
        current = readLayoutProfile(QDir::isAbsolutePath(key) ? key : QDir(installedDirectory).filePath(key + ".json"));
      if (current != selectedProfile || (result == "@rink" && library["rinks"].toObject()[rink].toString() != key)) {
        status->setText("The scoreboard layout changed. Reopen the editor to review it.");
        return;
      }
      const auto error = dialog->saveGameAlignment(alignment(), result);
      if (!error.isEmpty()) {
        status->setText(error);
        return;
      }
    }
    dirty = false;
    dialog->accept();
    return;
  }
  QString id = key.startsWith("managed:") ? key.mid(8) : key;
  auto nameId = name->text().trimmed().toLower().replace(QRegularExpression("[^a-z0-9]+"), "-");
  nameId.remove(QRegularExpression("^-|-$"));
  if (!frozen && id.isEmpty()) {
    id = nameId;
    if (id.isEmpty() || id.size() > 80) {
      status->setText("Choose a layout name with a distinct, short identifier.");
      return;
    }
    if (catalog["layouts"].toObject().contains(id) || installedProfiles.contains(id)) {
      status->setText("This layout name is in use. Choose another name.");
      return;
    }
  }
  // A later package can introduce an installed name that a personal layout already uses.
  const auto savedName = catalog["layouts"].toObject()[id].toObject()["name"].toString();
  if (!frozen && name->text().trimmed().compare(savedName.trimmed(), Qt::CaseInsensitive) != 0) {
    for (auto it = installedProfiles.cbegin(); it != installedProfiles.cend(); ++it) {
      if (it.key() == nameId ||
          it.value()["name"].toString().compare(name->text().trimmed(), Qt::CaseInsensitive) == 0) {
        status->setText("This layout name is in use. Choose another name.");
        return;
      }
    }
  }
  const auto selected = frozen ? key : "managed:" + id;
  QJsonObject request{{"id", id}, {"revision", draftRevision}};
  if (!frozen) {
    const auto value = profile();
    auto parsed =
        hm::scoreboard::ReadingLayout::Parse(QJsonDocument(value).toJson(QJsonDocument::Compact).toStdString());
    if (!parsed.ok()) {
      showValidation(QString::fromStdString(std::string(parsed.status().message())));
      return;
    }
    request["profile"] = value;
  }
  if (useForRink->isChecked()) {
    request["rink"] = rink;
    request["rink_layout"] = selected;
  }
  if (!frozen || useForRink->isChecked()) {
    QString error;
    if (!runTool(tool, "save", request, &error).contains("catalog")) {
      status->setText(error.isEmpty() ? "Could not save the layout." : error);
      return;
    }
  }
  key = selected;
  result = useForRink->isChecked() ? "@rink" : selected;
  dirty = false;
  dialog->accept();
}
ScoreboardLayoutDialog::ScoreboardLayoutDialog(
    QString tool,
    QString installed,
    QString selection,
    QString rink,
    QString game,
    YAML::Node scoreboard,
    QWidget* parent,
    std::optional<qint64> playbackStartNs,
    std::optional<PausedScoreboardFrame> pausedFrame,
    QJsonObject reviewProfile,
    std::optional<QJsonObject> gameCatalog)
    : QDialog(parent, Qt::Window),
      editor_(
          std::make_unique<Editor>(
              this,
              tool,
              installed,
              selection,
              rink,
              game,
              scoreboard,
              playbackStartNs,
              std::move(pausedFrame),
              std::move(reviewProfile),
              std::move(gameCatalog))) {}
ScoreboardLayoutDialog::~ScoreboardLayoutDialog() = default;
QString ScoreboardLayoutDialog::selection() const {
  return editor_->result;
}
QJsonObject ScoreboardLayoutDialog::playbackLayout() const {
  QJsonObject fit;
  const auto profile = editor_->frozen ? editor_->selectedProfile : editor_->profile();
  if (editor_->canvas->alignGame)
    fit = editor_->alignment();
  else if (editor_->scoreboard.IsMap()) {
    const auto saved = editor_->scoreboard["layout_alignment"];
    if (saved.IsMap() && saved["layout"].as<std::string>("") == editor_->key.toStdString()) {
      const auto bounds = saved["bounds"].as<hm::scoreboard::LayoutBox>();
      // Edits can expand the profile's extent and shrink a digit below the
      // reader's minimum size when the previous game alignment is applied.
      const auto aligned = hm::scoreboard::AlignedReadingProfile(
          QJsonDocument(profile).toJson(QJsonDocument::Compact).toStdString(), bounds);
      if (!aligned.ok())
        throw std::runtime_error(
            "Layout saved. Review the game alignment before applying it to playback. " +
            std::string(aligned.status().message()));
      fit = {{"layout", editor_->key}, {"bounds", QJsonArray{bounds[0], bounds[1], bounds[2], bounds[3]}}};
    }
  }
  return {{"key", editor_->key}, {"profile", profile}, {"alignment", fit}};
}
QJsonObject ScoreboardLayoutDialog::gameAlignment() const {
  return editor_->alignment();
}
bool ScoreboardLayoutDialog::libraryChanged() const {
  return editor_->libraryChanged;
}
void ScoreboardLayoutDialog::reject() {
  if (editor_->discard())
    QDialog::reject();
}
