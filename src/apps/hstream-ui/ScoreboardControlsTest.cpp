#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/ConfigLayers.h"
#include "hstream/src/libs/media/TestMp4.h"
#include "hstream/src/libs/scoreboard/Reading.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "src/apps/hstream-ui/HStreamWindow.h"
#include "src/apps/hstream-ui/ScoreboardLayoutDialog.h"
#include "src/apps/hstream-ui/SourceCameraTrack.h"
#include "src/apps/hstream-ui/ValueControlWheel.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QLockFile>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtGui/QCursor>
#include <QtGui/QEnterEvent>
#include <QtGui/QHelpEvent>
#include <QtGui/QImage>
#include <QtGui/QWheelEvent>
#include <QtTest/QTest>
#include <QtWidgets/QApplication>
#include <QtWidgets/QDialog>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QLayout>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QToolTip>

#include <exception>
#include <iostream>
#include <stdexcept>
#include <utility>

struct HStreamWindowTestAccess {
  static QString replaceConfigRoot(HStreamWindow& window, const QString& path) {
    const auto previous = window.baseline_config_root_;
    window.baseline_config_root_ = path;
    reload(window);
    return previous;
  }
  static void openLayoutEditor(HStreamWindow& window) {
    window.openScoreboardLayoutEditor();
  }
  static bool save(HStreamWindow& window) {
    return window.savePreset();
  }
  static QStringList args(const HStreamWindow& window) {
    return window.pipelineArguments(true);
  }
  static QStringList jobArgs(const HStreamWindow& window) {
    return window.pipelineArguments(true, true);
  }
  // What a header read would tell the window: of the recordings selected now, or of ones selected before.
  static void recordingRate(HStreamWindow& window, bool current, int fps_n, int fps_d) {
    window.applyScoreboardRecordingRate(
        window.scoreboard_layout_revision_ - (current ? 0 : 1), std::pair{fps_n, fps_d});
  }
  static void reload(HStreamWindow& window) {
    window.loadSavedControlConfig();
  }
  static void defaults(HStreamWindow& window) {
    window.selectDefaults();
  }
  static void reset(HStreamWindow& window) {
    window.resetDefaultsToBaseline();
  }
  static bool layoutProbeDueAfter(HStreamWindow& window, const absl::Status& status) {
    window.applyScoreboardLayoutAvailability(status);
    return window.scoreboard_layout_probe_due_;
  }
  static bool layoutProbeRunning(const HStreamWindow& window) {
    return window.scoreboard_layout_probe_ != nullptr;
  }
  static bool editActiveBoard(HStreamWindow& window) {
    // Drive the regular Qt pause/ack path with a live child that echoes its
    // control input. Runtime tests independently verify the pixels it publishes.
    QProcess child;
    child.start("/bin/cat");
    if (!child.waitForStarted())
      return false;
    auto* original = window.pipeline_process_;
    window.pipeline_process_ = &child;
    window.pipeline_uses_process_group_ = false;
    window.active_run_game_id_ = window.game_id_edit_->text().trimmed();
    window.calibration_pending_ = false;
    window.scoreboard_frame_directory_ = std::make_unique<QTemporaryDir>();
    const QDir frames(window.scoreboard_frame_directory_->path());
    QImage board(110, 58, QImage::Format_RGB32);
    board.fill(Qt::green);
    bool ok = board.save(frames.filePath("frame.png"));
    auto publish = [&] {
      QFile file(frames.filePath("frame.json"));
      const auto bytes = QJsonDocument(
                             QJsonObject{
                                 {"version", 1},
                                 {"generation", QString::number(window.process_pause_generation_)},
                                 {"source", "stitched"},
                                 {"flip_horizontal", true},
                                 {"flip_vertical", false},
                                 {"width", board.width()},
                                 {"height", board.height()},
                                 {"time_ns", "1230000000"}})
                             .toJson();
      return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(bytes) == bytes.size();
    };
    auto* manage = window.scoreboard_manage_layouts_;
    window.handlePipelineOutputLine("HSTREAM_SCOREBOARD_LAYOUT_READY source=none reason=camera-unavailable", false);
    ok &= !manage->isEnabled() && manage->toolTip().contains("scoreboard camera source") &&
        manage->toolTip().contains("restart playback");
    window.handlePipelineOutputLine("HSTREAM_SCOREBOARD_LAYOUT_READY source=none reason=corners", false);
    ok &= !manage->isEnabled() && manage->toolTip().contains("four scoreboard corners");
    window.handlePipelineOutputLine("HSTREAM_SCOREBOARD_LAYOUT_READY source=stitched", false);
    ok &= manage->isEnabled();
    bool sawFrame = false;
    auto closeEditor = [&] {
      auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
      if (dialog) {
        auto* gallery = dialog->findChild<QComboBox*>("layoutFrames");
        sawFrame = gallery && gallery->currentText() == "Paused stitched frame · 1.230 s" && window.pipeline_paused_;
        dialog->reject();
      }
    };
    // First Manage acquires the pause. Stop, a replacement run, or an already
    // paused game must never receive an automatic Resume from this dialog.
    manage->click();
    const auto gen = window.pending_process_pause_generation_;
    ok &= gen != 0 && window.scoreboard_manage_pause_ == gen && publish();
    QString frameError;
    const auto captured = readPausedScoreboardFrame(frames.path(), gen, &frameError);
    ok &= captured && captured->flips == std::optional(std::array{true, false});
    QTimer::singleShot(100, &window, closeEditor);
    window.handleProcessPauseOutput(QString("HSTREAM_PROCESS_PAUSE status=prepared generation=%1").arg(gen));
    ok &= QTest::qWaitFor([&] { return window.pending_process_resume_generation_ == gen && sawFrame; });
    window.handleProcessPauseOutput(QString("HSTREAM_PROCESS_PAUSE status=resumed generation=%1").arg(gen));
    // A normal Pause issued by the operator stays set when Manage closes.
    window.pauseOrResumePipeline();
    const auto manual = window.pending_process_pause_generation_;
    ok &= manual > gen && publish();
    window.handleProcessPauseOutput(QString("HSTREAM_PROCESS_PAUSE status=prepared generation=%1").arg(manual));
    bool saved = false;
    QTimer::singleShot(100, &window, [&] {
      auto* dialog = dynamic_cast<ScoreboardLayoutDialog*>(QApplication::activeModalWidget());
      if (!dialog)
        return;
      auto* library = dialog->findChild<QComboBox*>("layoutLibrary");
      const auto installed = library->findData("vallco");
      if (installed >= 0) {
        library->setCurrentIndex(installed);
        library->activated(installed);
        dialog->findChild<QPushButton*>("layoutClone")->click();
        dialog->findChild<QLineEdit*>("layoutName")->setText("Paused scoreboard");
        dialog->findChild<QPushButton*>("layoutSave")->click();
        saved = dialog->result() == QDialog::Accepted;
      }
      if (!saved)
        dialog->done(QDialog::Rejected);
    });
    manage->click();
    QFile selection(frames.filePath("selected-layout.json"));
    ok &= saved && selection.open(QIODevice::ReadOnly);
    const auto update = QJsonDocument::fromJson(selection.readAll()).object();
    ok &= update["generation"].toString() == QString::number(manual) && update["key"] == "managed:paused-scoreboard" &&
        update["profile"].toObject()["name"] == "Paused scoreboard" && window.pipeline_paused_ &&
        window.pending_process_resume_generation_ == 0;
    window.pauseOrResumePipeline();
    window.handleProcessPauseOutput(QString("HSTREAM_PROCESS_PAUSE status=resumed generation=%1").arg(manual));
    // An old receipt at a new pause must neither open a stale frame nor leave
    // a previously running game paused on failure.
    manage->click();
    const auto stale = window.pending_process_pause_generation_;
    window.handleProcessPauseOutput(QString("HSTREAM_PROCESS_PAUSE status=prepared generation=%1").arg(stale));
    ok &= QTest::qWaitFor([&] { return window.pending_process_resume_generation_ == stale; });
    ok &= window.scoreboard_controls_status_->text().contains("unavailable");
    window.handleProcessPauseOutput(QString("HSTREAM_PROCESS_PAUSE status=resumed generation=%1").arg(stale));
    window.handlePipelineOutputLine("HSTREAM_SCOREBOARD_LAYOUT_READY source=none", false);
    ok &= !manage->isEnabled();
    child.kill();
    child.waitForFinished();
    window.pipeline_process_ = original;
    window.active_run_game_id_.clear();
    window.updateRunControls();
    return ok;
  }
  static bool scaleDisabledDuringPlayback(HStreamWindow& window) {
    QProcess process;
    process.start("/bin/sleep", {"30"});
    if (!process.waitForStarted(5000))
      return false;
    auto* original = window.pipeline_process_;
    window.pipeline_process_ = &process;
    window.updateScoreboardControls();
    const bool disabled = !window.scoreboard_scale_spin_->isEnabled() &&
        !window.scoreboard_display_combo_->isEnabled() && !window.scoreboard_layout_combo_->isEnabled() &&
        !window.scoreboard_reading_rate_spin_->isEnabled() && !window.scoreboard_teams_button_->isEnabled() &&
        !window.scoreboard_manage_layouts_->isEnabled() && !window.scoreboard_flips_[0].check->isEnabled() &&
        !window.scoreboard_flips_[1].check->isEnabled();
    process.kill();
    const bool stopped = process.waitForFinished(5000);
    window.pipeline_process_ = original;
    window.updateScoreboardControls();
    return disabled && stopped && window.scoreboard_scale_spin_->isEnabled() &&
        window.scoreboard_reading_rate_spin_->isEnabled() && window.scoreboard_flips_[0].check->isEnabled() &&
        window.scoreboard_flips_[1].check->isEnabled();
  }
  // Whether Select scoreboard is offered while Program of the selected game plays and can take the request.
  static bool selectOfferedDuringPlayback(HStreamWindow& window) {
    QProcess process;
    process.start("/bin/sleep", {"30"});
    if (!process.waitForStarted(5000))
      throw std::runtime_error("Cannot start a stand-in for playback");
    auto* original = std::exchange(window.pipeline_process_, &process);
    window.active_run_game_id_ = window.game_id_edit_->text().trimmed();
    window.scoreboard_runtime_ready_ = true;
    window.updateScoreboardControls();
    const bool offered = window.scoreboard_select_button_->isEnabled();
    process.kill();
    process.waitForFinished(5000);
    window.pipeline_process_ = original;
    window.active_run_game_id_.clear();
    window.updateScoreboardControls();
    return offered;
  }
};
namespace {

// What the timeline's box says while the next Play writes no archive: the window's own sentence, whole, which the
// generated contract carries to the browser.
const char kTimelineNeedsArchive[] =
    "Enable an archive output to keep the scoreboard timeline: it is saved with the run's archives, and Highlights "
    "reads it with the archive of the same run.";
void Check(bool value, const char* message) {
  if (!value)
    throw std::runtime_error(message);
}
void Write(const QString& path, const QByteArray& text) {
  QFile file(path);
  Check(file.open(QIODevice::WriteOnly) && file.write(text) == text.size(), "Cannot write test configuration");
}
template <class T>
T* Find(QWidget& window, const char* name) {
  auto* result = window.findChild<T*>(name);
  Check(result != nullptr, name);
  return result;
}
QByteArray Read(const QString& path) {
  QFile file(path);
  Check(file.open(QIODevice::ReadOnly), "Cannot read test file");
  return file.readAll();
}

template <class Visit>
void OpenDialog(QPushButton* opener, const char* id, Visit visit) {
  Check(opener->isEnabled() && !opener->isHidden(), "Dialog button unavailable");
  QObject guard;
  bool visited = false;
  std::exception_ptr error;
  QTimer::singleShot(0, &guard, [&] {
    auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
    try {
      Check(dialog && dialog->objectName() == id, "Unexpected modal dialog");
      visit(*dialog);
      visited = true;
    } catch (...) {
      error = std::current_exception();
    }
    if (dialog && dialog->isVisible())
      dialog->reject();
  });
  opener->click();
  if (error)
    std::rethrow_exception(error);
  Check(visited, "Button did not open its dialog");
}

void ChooseLogo(QPushButton* opener, const QString& path) {
  QObject guard;
  bool visited = false;
  QTimer poll;
  QObject::connect(&poll, &QTimer::timeout, &guard, [&] {
    auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
    if (!dialog || visited)
      return;
    dialog->setDirectory(QFileInfo(path).absolutePath());
    auto* filename = dialog->findChild<QLineEdit*>("fileNameEdit");
    Check(filename != nullptr, "Logo file name field is missing");
    filename->setText(QFileInfo(path).fileName());
    visited = true;
    QMetaObject::invokeMethod(dialog, "accept");
  });
  QTimer::singleShot(5000, &guard, [&] {
    if (auto* modal = qobject_cast<QDialog*>(QApplication::activeModalWidget()))
      modal->reject();
  });
  poll.start(10);
  opener->click();
  poll.stop();
  Check(visited, "Logo file chooser did not open");
}

QPushButton* DialogButton(QDialog& dialog, QDialogButtonBox::StandardButton button) {
  auto* box = dialog.findChild<QDialogButtonBox*>();
  Check(box && box->button(button), "Missing dialog action");
  return box->button(button);
}

void PickTeams(QPushButton* teams, const QString& home, const QString& away) {
  OpenDialog(teams, "scoreboardTeamsDialog", [&](QDialog& dialog) {
    const auto select = [&](const char* id, const QString& name) {
      auto* combo = Find<QComboBox>(dialog, id);
      const int index = combo->findData(name);
      Check(index >= 0, "Team missing from the selector");
      combo->setCurrentIndex(index);
    };
    select("scoreboardHomeTeam", home);
    select("scoreboardAwayTeam", away);
    DialogButton(dialog, QDialogButtonBox::Ok)->click();
  });
}

YAML::Node StockHostJobConfig(const YAML::Node& game, const YAML::Node& baseline) {
  std::vector<std::string> options;
  for (const auto& argument : game["hstream_ui"]["job"]["arguments"].as<std::vector<std::string>>())
    if (argument.rfind("--options=", 0) == 0)
      options.push_back(argument.substr(10));
  const YAML::Node empty(YAML::NodeType::Map);
  const auto host = hm::config::ResolveProgramConfiguration(baseline, empty, game, empty, options);
  Check(host.ok(), "Could not resolve the exported options on a stock execution host");
  return host->values;
}

void CheckInheritedGraphicJob(HStreamWindow& window, const QString& path) {
  Check(HStreamWindowTestAccess::save(window), "Could not save the inherited graphic job recipe");
  const auto game = YAML::LoadFile(path.toStdString());
  const auto board = game["rink"]["scoreboard"];
  Check(
      !board["display"] && (!board["readings"] || !board["readings"]["layout"]) && !board["teams"],
      "Saving the job pinned an inherited graphic setting in the game preset");
  const auto baseline = hm::baseline_config::load();
  Check(baseline.ok(), "Cannot load the stock execution-host baseline");
  const auto host = StockHostJobConfig(game, baseline->values);
  Check(
      host["rink"]["scoreboard"]["readings"]["layout"].Scalar() == "eagles",
      "The exported graphic did not select Eagles by its portable installed name");
  const auto graphic = hm::scoreboard::ResolveReadingSettings(host);
  const auto eagles = Read(QString::fromStdString((baseline->root / "scoreboard-layouts/eagles.json").string()));
  Check(
      graphic.ok() && graphic->display == hm::scoreboard::DisplayMode::kGenerated &&
          graphic->profile == eagles.toStdString() && graphic->teams && graphic->teams->home.name == "007" &&
          graphic->teams->home.rgb == 0xF0F7FF && graphic->teams->away.name == "AWAY" &&
          graphic->teams->away.rgb == 0xF0F7FF,
      "Stock compute-host Defaults changed the exported graphic or its inherited labels");
}

void TestLayoutExport(HStreamWindow& window, const QTemporaryDir& root) {
  auto* games = Find<QComboBox>(window, "gameSelector");
  const auto file = root.filePath("games/layout-export/_hockeymon/config.yaml");
  const auto defaults = root.filePath(".config/hstream-ui/defaults.yaml");
  const auto catalog = root.filePath(".config/hstream-ui/scoreboard-layouts.json");
  Write(catalog, R"({"version":1,"layouts":{},"rinks":{"sharks-ice":"eagles"}})");
  Write(defaults, "rink: {scoreboard: {display: generated, readings: {layout: local-arena}}}\n");
  const auto baseline = hm::baseline_config::load();
  Check(baseline.ok(), "Cannot load baseline for exported layout");
  const auto vallco = Read(QString::fromStdString((baseline->root / "scoreboard-layouts/vallco.json").string()));
  const YAML::Node game_catalog(R"({"version":1,"layouts":{},"rinks":{"sharks-ice":"vallco"}})");
  auto config = YAML::Load("stitching: {rink_config: sharks-ice}\nrink: {scoreboard: {readings: {layout: '@rink'}}}\n");
  for (const auto& entry : {game_catalog, YAML::Node(YAML::NodeType::Null), YAML::Node("not JSON")}) {
    config["rink"]["scoreboard"]["readings"]["catalog"] = YAML::Clone(entry);
    Write(file, QByteArray::fromStdString(YAML::Dump(config)));
    if (games->currentText() == "layout-export")
      HStreamWindowTestAccess::reload(window);
    else
      games->setCurrentIndex(games->findText("layout-export"));
    Check(HStreamWindowTestAccess::save(window), "Could not export the game's own catalog reference");
    const auto saved = YAML::LoadFile(file.toStdString());
    const auto job = StockHostJobConfig(saved, baseline->values);
    Check(
        job["rink"]["scoreboard"]["readings"]["layout"].Scalar() == "@rink",
        "Export substituted the account's Eagles assignment for an explicit game catalog");
    const auto graphic = hm::scoreboard::ResolveReadingSettings(job);
    if (entry.IsScalar() && entry.Scalar() == game_catalog.Scalar()) {
      Check(graphic.ok() && graphic->profile == vallco.toStdString(), "Export did not read Vallco from the game");
      QImage frame(200, 90, QImage::Format_RGB32);
      frame.fill(Qt::black);
      const auto framePath = root.filePath("alignment-board.png");
      Check(frame.save(framePath), "Could not create the alignment frame");
      for (const bool changeDuringEdit : {false, true}) {
        bool checked = false;
        QTimer::singleShot(0, &window, [&] {
          auto* editor = dynamic_cast<ScoreboardLayoutDialog*>(QApplication::activeModalWidget());
          if (!editor)
            return;
          editor->addBoardImages({framePath});
          auto* profiles = Find<QComboBox>(*editor, "layoutLibrary");
          checked = profiles->currentData() == "vallco";
          Find<QPushButton>(*editor, "layoutAlignGame")->click();
          if (changeDuringEdit) {
            auto concurrent = YAML::LoadFile(file.toStdString());
            concurrent["rink"]["scoreboard"]["layout_alignment"] = YAML::Load("{layout: vallco, bounds: [5,5,100,60]}");
            Write(file, QByteArray::fromStdString(YAML::Dump(concurrent)));
          }
          Find<QPushButton>(*editor, "layoutSave")->click();
          if (changeDuringEdit) {
            checked &= Find<QLabel>(*editor, "layoutStatus")->text().contains("changed") && editor->isVisible();
            editor->reject();
          } else {
            checked &= editor->result() == QDialog::Accepted;
            if (!checked)
              editor->reject();
          }
        });
        HStreamWindowTestAccess::openLayoutEditor(window);
        const auto after = YAML::LoadFile(file.toStdString())["rink"]["scoreboard"];
        Check(checked && after["readings"]["catalog"].Scalar() == game_catalog.Scalar() &&
                  bool(after["layout_alignment"]) == changeDuringEdit,
              "Saving the alignment replaced the game's pinned catalog or lost a newer alignment");
      }
      // A second Defaults window can change an inherited orientation without touching the game file.
      auto inherited = YAML::LoadFile(file.toStdString());
      inherited["rink"]["scoreboard"].remove("flip_horizontal");
      inherited["rink"]["scoreboard"].remove("layout_alignment");
      Write(file, QByteArray::fromStdString(YAML::Dump(inherited)));
      const auto originalDefaults = Read(defaults);
      QString conflict;
      QTimer::singleShot(0, &window, [&] {
        auto* editor = dynamic_cast<ScoreboardLayoutDialog*>(QApplication::activeModalWidget());
        if (!editor)
          return;
        auto changed = YAML::Load(originalDefaults.toStdString());
        changed["rink"]["scoreboard"]["flip_horizontal"] = !editor->savedGameFlips->at(0);
        Write(defaults, QByteArray::fromStdString(YAML::Dump(changed)));
        conflict = editor->saveGameAlignment({{"layout", "vallco"}, {"bounds", QJsonArray{5, 5, 100, 60}}}, "@rink");
        editor->reject();
      });
      HStreamWindowTestAccess::openLayoutEditor(window);
      Write(defaults, originalDefaults);
      Check(
          conflict.contains("flip settings changed") &&
              !YAML::LoadFile(file.toStdString())["rink"]["scoreboard"]["layout_alignment"],
          "A changed inherited orientation allowed the obsolete fit to be saved");
    } else
      Check(!graphic.ok(), "A null or malformed game catalog fell back to the account's rink assignment");
  }
  // A concurrent writer removed the game catalog after the window loaded it.
  config["rink"]["scoreboard"]["readings"].remove("catalog");
  const auto replaced = QByteArray::fromStdString(YAML::Dump(config));
  Write(file, replaced);
  Check(
      !HStreamWindowTestAccess::save(window) && Read(file) == replaced,
      "A catalog-dependent save ignored changed game catalog ownership");
  HStreamWindowTestAccess::reload(window);
  Check(HStreamWindowTestAccess::save(window), "Reload did not adopt the account catalog");
  Find<QPushButton>(window, "resetCameraButton")->click();
  auto* editor = Find<QLineEdit>(window, "scoreboardLayoutPath");
  const auto displayed = editor->text();
  Check(
      displayed.endsWith("/scoreboard-layouts/local-arena.json") && HStreamWindowTestAccess::save(window),
      "Reset did not stage the unlisted installed layout from Defaults");
  const auto saved_layout = [&] {
    return YAML::LoadFile(file.toStdString())["rink"]["scoreboard"]["readings"]["layout"].Scalar();
  };
  const QString option = "--options=rink.scoreboard.readings.layout=";
  HStreamWindowTestAccess::reload(window);
  Check(
      saved_layout() == "local-arena" && editor->text() == displayed &&
          HStreamWindowTestAccess::jobArgs(window).contains(option + "local-arena"),
      "Reset, Save and reload turned a portable installed identifier into an export-host path");
  editor->setText(displayed + ".other");
  editor->setText(displayed);
  Check(
      HStreamWindowTestAccess::save(window) && saved_layout() == displayed.toStdString(),
      "An explicitly entered custom path was replaced by an installed identifier");
  HStreamWindowTestAccess::reload(window);
  Check(
      HStreamWindowTestAccess::jobArgs(window).contains(
          option + QString::fromLatin1(QUrl::fromLocalFile(displayed).toEncoded())),
      "Reload changed the explicit file reference into an installed identifier");
  Check(QFile::remove(defaults) && QFile::remove(catalog), "Cannot remove layout export fixtures");
}

void TestTeams(HStreamWindow& window, const QTemporaryDir& root) {
  auto* game = Find<QComboBox>(window, "gameSelector");
  auto* display = Find<QComboBox>(window, "scoreboardDisplayCombo");
  auto* teams = Find<QPushButton>(window, "scoreboardTeamsButton");
  auto* save = Find<QPushButton>(window, "savePresetButton");
  const auto path = root.filePath("games/teams/_hockeymon/config.yaml");
  const auto defaults = root.filePath(".config/hstream-ui/defaults.yaml");
  const auto catalog = root.filePath(".config/hstream-ui/scoreboard-teams.json");
  const QByteArray unrelated("another-setting: unchanged\n");
  Check(QDir().mkpath(QFileInfo(defaults).absolutePath()), "Cannot create defaults directory");
  Write(defaults, unrelated);
  game->setCurrentIndex(game->findText("teams"));
  const auto config = Read(path);
  Check(teams->isHidden() && !save->isEnabled(), "Real scoreboard exposed Teams or a dirty preset");
  display->setCurrentIndex(display->findData("none"));
  Check(teams->isHidden(), "Hidden scoreboard exposed Teams");
  display->setCurrentIndex(display->findData("both"));
  Check(!teams->isHidden() && !teams->icon().isNull(), "Both display did not offer Teams");
  Check(HStreamWindowTestAccess::scaleDisabledDuringPlayback(window), "Playback left Teams enabled");
  display->setCurrentIndex(display->findData("generated"));
  const auto screenshot = [&](QWidget& widget, const char* name) {
    const auto dir = qEnvironmentVariable("HSTREAM_SCOREBOARD_ARTIFACTS");
    if (!dir.isEmpty())
      Check(QDir().mkpath(dir) && widget.grab().save(QDir(dir).filePath(name)), "Cannot capture scoreboard teams");
  };
  screenshot(window, "qt-scoreboard-teams-footer.png");
  const QString club = "Bears (U18) & O'Neil";
  const auto external = R"({"version":1,"teams":[{"name":"007","color":"#F0F7FF"}]})";
  const auto logo = root.filePath("team-logo.png");
  QImage logoImage(2, 1, QImage::Format_RGBA8888);
  logoImage.fill(QColor("#12AB34"));
  Check(logoImage.save(logo, "PNG"), "Cannot create team logo fixture");
  OpenDialog(teams, "scoreboardTeamsDialog", [&](QDialog& picker) {
    auto* home = Find<QComboBox>(picker, "scoreboardHomeTeam");
    auto* away = Find<QComboBox>(picker, "scoreboardAwayTeam");
    auto* add = Find<QPushButton>(picker, "scoreboardAddTeamButton");
    Check(home->currentData() == "HOME" && away->currentData() == "AWAY", "Missing generic team choices");
    OpenDialog(add, "scoreboardAddTeamDialog", [&](QDialog& popup) {
      auto* name = Find<QLineEdit>(popup, "scoreboardTeamName");
      auto* color = Find<QLineEdit>(popup, "scoreboardTeamColor");
      auto* store = DialogButton(popup, QDialogButtonBox::Save);
      Check(color->text() == "#F0F7FF" && !store->isEnabled(), "New team did not start with the baseline color");
      for (const QString& bad :
           {QString("-Bad"), QString("Trailing "), QString(25, 'x'), QString("Bad,Name"), QString("É")}) {
        name->setText(bad);
        Check(!store->isEnabled(), "Invalid team name accepted");
      }
      name->setText(club);
      color->setText("#ABCD");
      Check(!store->isEnabled(), "Invalid team color accepted");
      color->setText("#d048ab");
      Check(store->isEnabled(), "Valid name or lower-case color rejected");
      screenshot(popup, "qt-scoreboard-add-team.png");
      DialogButton(popup, QDialogButtonBox::Cancel)->click();
    });
    Check(!QFileInfo::exists(catalog), "Cancelling Add team created the catalog");
    OpenDialog(add, "scoreboardAddTeamDialog", [&](QDialog& popup) {
      Find<QLineEdit>(popup, "scoreboardTeamName")->setText(club);
      Find<QLineEdit>(popup, "scoreboardTeamColor")->setText("#d048ab");
      auto* store = DialogButton(popup, QDialogButtonBox::Save);
      // A second window saved a team after the first opened its dialog.
      QLockFile lock(catalog + ".lock");
      Check(lock.tryLock(), "Cannot lock catalog fixture");
      Write(catalog, external);
      store->click();
      Check(popup.isVisible() && Read(catalog) == external, "Saving over a locked catalog lost its contents");
      lock.unlock();
      store->click();
      Check(!popup.isVisible(), "Retry did not save the team");
    });
    Check(home->count() == 3 && away->count() == 3 && home->findData("007") >= 0, "Lost concurrent catalog entry");
    OpenDialog(add, "scoreboardAddTeamDialog", [&](QDialog& popup) {
      const auto before = Read(catalog);
      Find<QLineEdit>(popup, "scoreboardTeamName")->setText(club.toUpper());
      DialogButton(popup, QDialogButtonBox::Save)->click();
      Check(
          popup.isVisible() && Read(catalog) == before &&
              Find<QLabel>(popup, "scoreboardAddTeamStatus")->text().contains("already saved"),
          "Catalog accepted a case-insensitive duplicate");
      DialogButton(popup, QDialogButtonBox::Cancel)->click();
    });
    auto* managed = Find<QComboBox>(picker, "scoreboardCatalogTeam");
    auto* edit = Find<QPushButton>(picker, "scoreboardEditTeamButton");
    auto* remove = Find<QPushButton>(picker, "scoreboardDeleteTeamButton");
    Check(
        managed->count() == 2 && edit->isEnabled() && remove->isEnabled() && !edit->icon().isNull() &&
            !remove->icon().isNull(),
        "Saved teams did not offer Edit and Delete");
    OpenDialog(add, "scoreboardAddTeamDialog", [&](QDialog& popup) {
      Find<QLineEdit>(popup, "scoreboardTeamName")->setText("Temporary");
      Find<QLineEdit>(popup, "scoreboardTeamColor")->setText("#010203");
      ChooseLogo(Find<QPushButton>(popup, "scoreboardTeamIconChoose"), logo);
      Check(!Find<QLabel>(popup, "scoreboardTeamIconPreview")->pixmap().isNull(), "Chosen logo did not preview");
      screenshot(popup, "qt-scoreboard-team-logo-editor.png");
      DialogButton(popup, QDialogButtonBox::Save)->click();
    });
    Check(managed->currentData() == "Temporary", "Adding a team did not select it for catalog editing");
    home->setCurrentIndex(home->findData("Temporary"));
    const auto hasTeam = [&](const QString& name, const QString& color) {
      const auto teams = QJsonDocument::fromJson(Read(catalog)).object()["teams"].toArray();
      return std::any_of(teams.begin(), teams.end(), [&](const auto& entry) {
        const auto team = entry.toObject();
        return team["name"].toString() == name && team["color"].toString() == color;
      });
    };
    const auto savedIcon = [&](const QString& name) {
      const auto teams = QJsonDocument::fromJson(Read(catalog)).object()["teams"].toArray();
      for (const auto& entry : teams)
        if (entry.toObject()["name"].toString() == name)
          return entry.toObject()["icon"].toString();
      return QString();
    };
    const auto importedIcon = savedIcon("Temporary");
    Check(
        !importedIcon.isEmpty() && !importedIcon.contains('=') && !importedIcon.contains('+') &&
            !importedIcon.contains('/'),
        "Team logo was not stored as unpadded base64url");
    const auto beforeEdit = Read(catalog);
    OpenDialog(edit, "scoreboardEditTeamDialog", [&](QDialog& popup) {
      auto* name = Find<QLineEdit>(popup, "scoreboardTeamName");
      auto* color = Find<QLineEdit>(popup, "scoreboardTeamColor");
      Check(name->text() == "Temporary" && color->text() == "#010203", "Edit did not load the selected team");
      name->setText(club.toUpper());
      DialogButton(popup, QDialogButtonBox::Save)->click();
      Check(
          popup.isVisible() && Read(catalog) == beforeEdit &&
              Find<QLabel>(popup, "scoreboardEditTeamStatus")->text().contains("already saved"),
          "Renaming a team accepted another team's name");
      name->setText("Replacement");
      color->setText("#13579b");
      DialogButton(popup, QDialogButtonBox::Save)->click();
    });
    Check(
        managed->currentData() == "Replacement" && hasTeam("Replacement", "#13579B") &&
            !hasTeam("Temporary", "#010203") && savedIcon("Replacement") == importedIcon &&
            home->currentData() == "Temporary" && home->currentData(Qt::UserRole + 1) == "#010203" &&
            home->currentData(Qt::UserRole + 2) == importedIcon && home->currentText().contains("(current)"),
        "Editing the catalog did not preserve the matchup snapshot");
    OpenDialog(edit, "scoreboardEditTeamDialog", [&](QDialog& popup) {
      auto* removeLogo = Find<QPushButton>(popup, "scoreboardTeamIconRemove");
      auto* preview = Find<QLabel>(popup, "scoreboardTeamIconPreview");
      Check(removeLogo->isEnabled(), "Remove logo was disabled with a saved logo");
      removeLogo->click();
      Check(preview->text() == "None", ("Preview text was " + preview->text()).toLatin1().constData());
      DialogButton(popup, QDialogButtonBox::Save)->click();
    });
    Check(
        savedIcon("Replacement").isEmpty() && home->currentData(Qt::UserRole + 2) == importedIcon,
        "Removing a catalog logo changed the matchup snapshot");
    OpenDialog(remove, "scoreboardDeleteTeamConfirmation", [&](QDialog& prompt) {
      Find<QPushButton>(prompt, "scoreboardDeleteTeamCancel")->click();
    });
    Check(hasTeam("Replacement", "#13579B"), "Cancelling Delete removed the team");
    OpenDialog(remove, "scoreboardDeleteTeamConfirmation", [&](QDialog& prompt) {
      Find<QPushButton>(prompt, "scoreboardDeleteTeamConfirm")->click();
    });
    Check(
        managed->count() == 2 && !hasTeam("Replacement", "#13579B") && home->currentData() == "Temporary" &&
            home->currentData(Qt::UserRole + 1) == "#010203" && home->currentText().contains("(current)"),
        "Deleting the catalog entry changed the matchup or another team");
    home->setCurrentIndex(home->findData(club));
    away->setCurrentIndex(away->findData("007"));
    screenshot(picker, "qt-scoreboard-teams-dialog.png");
    DialogButton(picker, QDialogButtonBox::Cancel)->click();
  });
  const auto teamArgs = [](const QStringList& args) { return args.filter("--options=rink.scoreboard.teams."); };
  Check(
      Read(path) == config && Read(defaults) == unrelated && teamArgs(HStreamWindowTestAccess::args(window)).isEmpty(),
      "Cancelling the matchup changed the game, defaults or launch");
  PickTeams(teams, club, "007");
  const QString prefix = "--options=rink.scoreboard.teams.";
  const QStringList draft{
      prefix + "home.name=" + club,
      prefix + "home.color=#D048AB",
      prefix + "home.icon=",
      prefix + "away.name=007",
      prefix + "away.color=#F0F7FF",
      prefix + "away.icon="};
  Check(
      save->isEnabled() && Read(path) == config && teamArgs(HStreamWindowTestAccess::args(window)) == draft &&
          teamArgs(HStreamWindowTestAccess::jobArgs(window)) == draft,
      "The edited matchup did not stay a draft for Play and job export");
  display->setCurrentIndex(display->findData("real"));
  Check(teamArgs(HStreamWindowTestAccess::jobArgs(window)).isEmpty(), "Real-board job received team overrides");
  display->setCurrentIndex(display->findData("generated"));
  Check(HStreamWindowTestAccess::save(window) && !save->isEnabled(), "Could not save the matchup");
  const auto stored = YAML::LoadFile(path.toStdString());
  const auto rows = stored["rink"]["scoreboard"]["teams"];
  Check(
      rows["home"]["name"].Scalar() == club.toStdString() && rows["home"]["color"].Scalar() == "#D048AB" &&
          rows["home"]["icon"].Scalar().empty() && rows["away"]["name"].Scalar() == "007" &&
          rows["away"]["name"].Tag() == "tag:yaml.org,2002:str" && rows["away"]["color"].Scalar() == "#F0F7FF" &&
          rows["away"]["icon"].Tag() == "tag:yaml.org,2002:str" && rows["away"]["icon"].Scalar().empty(),
      "Game YAML did not snapshot both names and colors as strings");
  const auto job = stored["hstream_ui"]["job"]["arguments"].as<std::vector<std::string>>();
  for (const auto& option : draft)
    Check(std::find(job.begin(), job.end(), option.toStdString()) != job.end(), "Saved job lost a team argument");
  const auto complete = Read(catalog);
  PickTeams(teams, "007", club);
  game->setCurrentIndex(game->findText("one"));
  display->setCurrentIndex(display->findData("both"));
  OpenDialog(teams, "scoreboardTeamsDialog", [&](QDialog& picker) {
    auto* home = Find<QComboBox>(picker, "scoreboardHomeTeam");
    Check(
        home->currentData() == "HOME" && home->findData(club) >= 0 &&
            Find<QComboBox>(picker, "scoreboardAwayTeam")->currentData() == "AWAY",
        "Game switch kept the previous game’s draft or lost the saved teams");
    DialogButton(picker, QDialogButtonBox::Cancel)->click();
  });
  Write(catalog, "not JSON");
  game->setCurrentIndex(game->findText("teams"));
  OpenDialog(teams, "scoreboardTeamsDialog", [&](QDialog& picker) {
    auto* home = Find<QComboBox>(picker, "scoreboardHomeTeam");
    Check(
        home->currentData() == club && home->currentData(Qt::UserRole + 1) == "#D048AB" &&
            Find<QComboBox>(picker, "scoreboardAwayTeam")->currentData() == "007" &&
            !Find<QPushButton>(picker, "scoreboardAddTeamButton")->isEnabled() &&
            !Find<QPushButton>(picker, "scoreboardEditTeamButton")->isEnabled() &&
            !Find<QPushButton>(picker, "scoreboardDeleteTeamButton")->isEnabled(),
        "An unreadable catalog changed the saved matchup or allowed an overwrite");
    DialogButton(picker, QDialogButtonBox::Ok)->click();
  });
  Check(
      teamArgs(HStreamWindowTestAccess::jobArgs(window)) == draft,
      "Re-exporting an unchanged matchup did not freeze both teams");
  Check(
      !save->isEnabled() && teamArgs(HStreamWindowTestAccess::args(window)).isEmpty() && Read(catalog) == "not JSON",
      "A saved matchup still depends on the team catalog");
  QJsonArray full;
  for (int i = 0; i < 256; ++i)
    full.append(QJsonObject{{"name", QString::number(i)}, {"color", "#EEEEEE"}});
  const auto fullCatalog = QJsonDocument(QJsonObject{{"version", 1}, {"teams", full}}).toJson();
  Write(catalog, fullCatalog);
  OpenDialog(teams, "scoreboardTeamsDialog", [&](QDialog& picker) {
    OpenDialog(Find<QPushButton>(picker, "scoreboardAddTeamButton"), "scoreboardAddTeamDialog", [&](QDialog& popup) {
      Find<QLineEdit>(popup, "scoreboardTeamName")->setText("One too many");
      DialogButton(popup, QDialogButtonBox::Save)->click();
      Check(
          popup.isVisible() && Find<QLabel>(popup, "scoreboardAddTeamStatus")->text().contains("256") &&
              Read(catalog) == fullCatalog,
          "Catalog limit did not preserve every saved team");
    });
  });
  Write(catalog, complete);
  HStreamWindowTestAccess::defaults(window);
  display->setCurrentIndex(display->findData("generated"));
  auto* layout = Find<QComboBox>(window, "scoreboardLayoutCombo");
  layout->setCurrentIndex(layout->findData("eagles"));
  PickTeams(teams, "007", "AWAY");
  Check(HStreamWindowTestAccess::save(window), "Could not save default matchup");
  const auto overlay = YAML::LoadFile(defaults.toStdString());
  Check(
      overlay["another-setting"].Scalar() == "unchanged" &&
          overlay["rink"]["scoreboard"]["teams"]["home"]["name"].Scalar() == "007" &&
          overlay["rink"]["scoreboard"]["teams"]["home"]["color"].Scalar() == "#F0F7FF" &&
          !overlay["rink"]["scoreboard"]["teams"]["away"],
      "Defaults lost a matching baseline color, pinned an untouched side or lost an unrelated setting");
  game->setCurrentIndex(game->findText("one"));
  OpenDialog(teams, "scoreboardTeamsDialog", [&](QDialog& picker) {
    Check(
        Find<QComboBox>(picker, "scoreboardHomeTeam")->currentData() == "007", "New game did not inherit default team");
    DialogButton(picker, QDialogButtonBox::Cancel)->click();
  });
  game->setCurrentIndex(game->findText("teams"));
  Find<QPushButton>(window, "resetCameraButton")->click();
  Check(
      teamArgs(HStreamWindowTestAccess::args(window)).contains(prefix + "home.name=007") &&
          teamArgs(HStreamWindowTestAccess::jobArgs(window)).contains(prefix + "away.name=AWAY") && save->isEnabled(),
      "Game reset did not stage the default matchup for Play and job export");
  const auto inherited = root.filePath("games/inherited-teams/_hockeymon/config.yaml");
  game->setCurrentIndex(game->findText("inherited-teams"));
  CheckInheritedGraphicJob(window, inherited);
  PickTeams(teams, "007", club);
  Check(HStreamWindowTestAccess::save(window), "Could not save the Away team override");
  const auto picked = YAML::LoadFile(inherited.toStdString())["rink"]["scoreboard"]["teams"];
  Check(
      !picked["home"] && picked["away"]["name"].Scalar() == club.toStdString() &&
          picked["away"]["color"].Scalar() == "#D048AB",
      "Saving Away froze the inherited Home team");
  HStreamWindowTestAccess::defaults(window);
  PickTeams(teams, "HOME", "AWAY");
  Check(HStreamWindowTestAccess::save(window), "Could not save generic default teams");
  const auto generic = YAML::LoadFile(defaults.toStdString());
  Check(
      generic["another-setting"].Scalar() == "unchanged" && !generic["rink"]["scoreboard"]["teams"] &&
          generic["rink"]["scoreboard"]["display"].Scalar() == "generated" &&
          generic["rink"]["scoreboard"]["readings"]["layout"].Scalar() == "eagles",
      "Selecting Generic left a team override or changed unrelated Defaults");
  game->setCurrentIndex(game->findText("one"));
  game->setCurrentIndex(game->findText("inherited-teams"));
  OpenDialog(teams, "scoreboardTeamsDialog", [&](QDialog& picker) {
    Check(
        Find<QComboBox>(picker, "scoreboardHomeTeam")->currentData() == "HOME" &&
            Find<QComboBox>(picker, "scoreboardAwayTeam")->currentData() == club,
        "Changing the default Home team replaced the saved Away team or did not reach Home");
  });
  HStreamWindowTestAccess::defaults(window);
  HStreamWindowTestAccess::reset(window);
  Check(
      HStreamWindowTestAccess::save(window) && YAML::LoadFile(defaults.toStdString()).size() == 0 &&
          Read(catalog) == complete,
      "Reset to Baseline retained team overrides or erased the catalog");
  Check(QFile::remove(defaults), "Cannot retire the test defaults");
  game->setCurrentIndex(game->findText("one"));
  const auto original = Read(path);
  Write(path, "rink: {scoreboard: {display: none, teams: broken, readings: {layout: eagles}}}\n");
  game->setCurrentIndex(game->findText("teams"));
  Check(
      teams->isHidden() && HStreamWindowTestAccess::save(window) &&
          YAML::LoadFile(path.toStdString())["rink"]["scoreboard"]["teams"].Scalar() == "broken",
      "A non-graphic save required or rewrote dormant team settings");
  display->setCurrentIndex(display->findData("generated"));
  Check(!HStreamWindowTestAccess::save(window), "Generated display accepted invalid teams");
  PickTeams(teams, "HOME", "AWAY");
  Check(
      HStreamWindowTestAccess::save(window) &&
          YAML::LoadFile(path.toStdString())["rink"]["scoreboard"]["teams"]["home"]["name"].Scalar() == "HOME",
      "Picking a valid matchup did not repair invalid team settings");
  Write(path, original);
}

// The row a widget is laid out in: the layout that holds it, under this one.
QLayout* RowOf(QLayout* layout, QWidget* widget) {
  if (!layout || layout->indexOf(widget) >= 0)
    return layout;
  for (int i = 0; i < layout->count(); ++i)
    if (auto* nested = layout->itemAt(i)->layout())
      if (auto* row = RowOf(nested, widget))
        return row;
  return nullptr;
}
} // namespace
int main(int argc, char** argv) {
  try {
    QTemporaryDir root;
    Check(root.isValid(), "Cannot create test directory");
    qputenv("HOME", root.path().toUtf8());
    qputenv("XDG_CONFIG_HOME", root.filePath("config").toUtf8());
    qputenv("HM_GAME_DIR", root.filePath("games").toUtf8());
    QDir().mkpath(root.filePath("games/one/_hockeymon"));
    QDir().mkpath(root.filePath("games/two/_hockeymon"));
    const auto config_path = root.filePath("games/one/_hockeymon/config.yaml");
    Write(
        config_path,
        "rink: {scoreboard: {scoreboard_scale: 1.2, flip_vertical: true}}\npipeline: {hmplaycropper: {private-properties: {scoreboard-scale: 1.7}}}\n");
    Write(
        root.filePath("games/two/_hockeymon/config.yaml"),
        "game: {videos: {single: one.mp4}}\nrink: {scoreboard: {perspective_polygon: [[2,2],[18,2],[18,12],[2,12]]}}\n");
    hm::media::test::Chapter(root.filePath("games/two/one.mp4").toStdString(), "blue", "0");
    // A game whose saved roles name no recording a reader of them can take.
    QDir().mkpath(root.filePath("games/unreadable/_hockeymon"));
    Write(
        root.filePath("games/unreadable/_hockeymon/config.yaml"),
        "hstream_ui: {video_roles: {left: [{chapter: 1}]}}\n");
    // A short recording at this many frames a second, in place of any that was there.
    const auto record = [&](const char* path, const char* frames) {
      hm::media::test::Ffmpeg(
          {"-y",
           "-f",
           "lavfi",
           "-i",
           std::string("color=c=red:s=64x64:d=0.4:r=") + frames,
           "-c:v",
           "libx264",
           "-pix_fmt",
           "yuv420p",
           root.filePath(path).toStdString()});
    };
    // A pair filmed at 59.94 and 29.97 frames a second, which Program plays at 29.97.
    QDir().mkpath(root.filePath("games/pair"));
    record("games/pair/left.mp4", "60000/1001");
    record("games/pair/right.mp4", "30000/1001");
    // A pair filmed at 50 and 30 frames a second, which Program does not play together, and three cameras, which
    // name no Program.
    QDir().mkpath(root.filePath("games/unpaired"));
    record("games/unpaired/left.mp4", "50");
    record("games/unpaired/right.mp4", "30");
    for (const char* recording : {"games/three/cam1/a.mp4", "games/three/cam2/b.mp4", "games/three/cam3/c.mp4"}) {
      QDir().mkpath(QFileInfo(root.filePath(recording)).path());
      record(recording, "30");
    }
    // A single recording that is replaced during the test, saved as the list of its one chapter.
    QDir().mkpath(root.filePath("games/changing/_hockeymon"));
    Write(root.filePath("games/changing/_hockeymon/config.yaml"), "game: {videos: {single: [clip.mp4]}}\n");
    record("games/changing/clip.mp4", "25");
    // A single Matroska recording, whose header loses its frame rate during the test.
    QDir().mkpath(root.filePath("games/matroska/_hockeymon"));
    Write(root.filePath("games/matroska/_hockeymon/config.yaml"), "game: {videos: {single: clip.mkv}}\n");
    record("games/matroska/clip.mkv", "50");
    // A Left camera filmed at 50 frames a second, with a Center beside it at 25.
    QDir().mkpath(root.filePath("games/beside/_hockeymon/hstream-ui/center"));
    Write(
        root.filePath("games/beside/_hockeymon/config.yaml"),
        "hstream_ui: {video_roles: {center: [_hockeymon/hstream-ui/center/panorama.mp4]}}\n");
    record("games/beside/left.mp4", "50");
    record("games/beside/_hockeymon/hstream-ui/center/panorama.mp4", "25");
    // A game that saved 30 readings a second of a recording at 60 frames a second, and every other control of the
    // scoreboard away from the baseline's value.
    QDir().mkpath(root.filePath("games/reset/_hockeymon"));
    const auto reset_path = root.filePath("games/reset/_hockeymon/config.yaml");
    Write(
        reset_path,
        "game: {videos: {single: clip.mp4}}\n"
        "rink: {scoreboard: {scoreboard_scale: 1.5, position: upper-right, display: both, flip_horizontal: true, "
        "flip_vertical: true, readings: {layout: eagles, per_second: 30, record: false}}}\n");
    record("games/reset/clip.mp4", "60");
    // A game whose board comes from its own camera.
    QDir().mkpath(root.filePath("games/board-camera/_hockeymon"));
    Write(
        root.filePath("games/board-camera/_hockeymon/config.yaml"), "rink: {scoreboard: {camera: {enabled: true}}}\n");
    // A game that saved 30 readings a second, for the backend that takes none.
    QDir().mkpath(root.filePath("games/locked/_hockeymon"));
    const auto locked_path = root.filePath("games/locked/_hockeymon/config.yaml");
    Write(locked_path, "rink: {scoreboard: {readings: {per_second: 30}}}\n");
    QDir().mkpath(root.filePath("games/layout-export/_hockeymon"));
    QDir().mkpath(root.filePath("games/inherited-teams/_hockeymon"));
    Write(root.filePath("games/inherited-teams/_hockeymon/config.yaml"), "rink: {scoreboard: {flip_vertical: true}}\n");
    QDir().mkpath(root.filePath("games/teams/_hockeymon"));
    Write(root.filePath("games/teams/_hockeymon/config.yaml"), "rink: {scoreboard: {readings: {layout: eagles}}}\n");
    QApplication app(argc, argv);
    install_value_control_wheel_guard();
    HStreamWindow window;
    auto* game = Find<QComboBox>(window, "gameSelector");
    auto* scale = Find<QDoubleSpinBox>(window, "scoreboardScaleSpin");
    auto* rate = Find<QSpinBox>(window, "scoreboardReadingRateSpin");
    auto* display = Find<QComboBox>(window, "scoreboardDisplayCombo");
    auto* layout = Find<QComboBox>(window, "scoreboardLayoutCombo");
    auto* path = Find<QLineEdit>(window, "scoreboardLayoutPath");
    auto* horizontal = Find<QCheckBox>(window, "scoreboardFlipHorizontal");
    auto* vertical = Find<QCheckBox>(window, "scoreboardFlipVertical");
    auto* save = Find<QPushButton>(window, "savePresetButton");
    auto* manage = Find<QPushButton>(window, "scoreboardManageLayouts");
    window.resize(1440, 900);
    window.show();
    TestTeams(window, root);
    TestLayoutExport(window, root);
    game->setCurrentIndex(game->findText("two"));
    Check(QTest::qWaitFor([&] { return manage->isEnabled(); }), "Saved scoreboard frame did not enable Manage");
    // Three readings a second are the baseline's. The most is the frame rate of the selected recording, 25 here,
    // which the window reads from the recording's header on the worker that checks the scoreboard's frame.
    const auto labels = window.findChildren<QLabel*>();
    Check(
        std::any_of(
            labels.begin(),
            labels.end(),
            [&](const QLabel* label) { return label->buddy() == rate && label->text() == "Readings per second:"; }),
        "The readings a second have no label");
    Check(rate->toolTip().contains("frame rate") && rate->toolTip().contains("next playback"), "No hover text");
    {
      // It follows Manage in the readings row, with its label before it.
      const auto* row = RowOf(rate->parentWidget()->layout(), rate);
      const int place = row ? row->indexOf(rate) : -1;
      const auto* label = place > 0 ? qobject_cast<QLabel*>(row->itemAt(place - 1)->widget()) : nullptr;
      Check(
          label && label->buddy() == rate && row->indexOf(manage) >= 0 && row->indexOf(manage) < place &&
              row->indexOf(layout) >= 0 && row->indexOf(layout) < row->indexOf(manage),
          "The readings a second do not follow Manage in the readings row");
    }
    Check(
        rate->value() == 3 && rate->minimum() == 1 && rate->singleStep() == 1 && rate->isEnabled(),
        "The baseline is three readings a second, and a step is one");
    Check(
        QTest::qWaitFor([&] { return rate->maximum() == 25; }),
        "The most readings a second did not follow the recording's frame rate");
    Check(rate->value() == 3 && !save->isEnabled(), "Learning the frame rate changed the readings a second");
    // A read of recordings that are no longer the selected ones is not taken. 59.94 frames a second round up.
    HStreamWindowTestAccess::recordingRate(window, false, 120, 1);
    Check(rate->maximum() == 25, "A read the selection had overtaken bounded the readings a second");
    HStreamWindowTestAccess::recordingRate(window, true, 60000, 1001);
    Check(rate->maximum() == 60, "59.94 frames a second do not give 60 readings a second");
    // Any part of a frame rounds up, and no frame rate takes the control past the reader's bound.
    HStreamWindowTestAccess::recordingRate(window, true, 121, 10);
    Check(rate->maximum() == 13, "12.1 frames a second do not give 13 readings a second");
    HStreamWindowTestAccess::recordingRate(window, true, 2000, 1);
    Check(rate->maximum() == 1000, "A frame rate took the readings a second past the reader's bound");
    {
      // The control is as wide for a recording's frame rate as for the reader's bound, which is two digits
      // longer: nothing in the readings row moves when the frame rate becomes known.
      auto* row = RowOf(rate->parentWidget()->layout(), rate);
      const auto places = [&] {
        QList<QRect> items;
        row->activate();
        for (int i = 0; i < row->count(); ++i)
          items << row->itemAt(i)->geometry();
        return items;
      };
      const auto widest = places();
      HStreamWindowTestAccess::recordingRate(window, true, 25, 1);
      Check(rate->maximum() == 25 && places() == widest, "The readings row moved when the frame rate became known");
    }
    {
      // The scoreboard and saved still workers hold this snapshot while checking calibration.
      // Poll ownership before the read finishes, as happens with large maps on network storage.
      auto* play = Find<QPushButton>(window, "startPipelineButton");
      auto* notice = Find<QLabel>(window, "gameOwnershipNotice");
      auto* poll = Find<QTimer>(window, "gameOperationPoll");
      std::unique_ptr<hm::stitching::CanvasConstraintArtifactLock> snapshot;
      Check(
          QTest::qWaitFor([&] {
            if (HStreamWindowTestAccess::layoutProbeRunning(window))
              return false;
            auto attempt = hm::stitching::try_lock_canvas_constraint_snapshot(root.filePath("games/two").toStdString());
            if (attempt.ok())
              snapshot = std::move(*attempt);
            return snapshot != nullptr;
          }),
          "Cannot take the scoreboard calibration snapshot");
      Check(manage->isVisible() && play->text() == "Play" && !notice->isVisible(), "Game must start idle");
      const QPoint position = manage->mapTo(&window, QPoint());
      for (QPushButton* control : {play, manage}) {
        QCursor::setPos(control->mapToGlobal(control->rect().center()));
        Check(QMetaObject::invokeMethod(poll, "timeout", Qt::DirectConnection), "Cannot poll game ownership");
        QApplication::processEvents();
        Check(play->text() == "Play" && !notice->isVisible(), "A calibration read was shown as a game owner");
        Check(
            manage->isEnabled() && manage->mapTo(&window, QPoint()) == position,
            "An ownership poll moved or disabled Manage while reading calibration");
      }
    }
    window.hide();
    const auto hoverManage = [&] {
      const auto center = manage->rect().center();
      QEvent leave(QEvent::Leave);
      QEnterEvent enter(center, manage->mapTo(&window, center), manage->mapToGlobal(center));
      for (int pass = 0; pass < 3; ++pass) {
        QApplication::sendEvent(manage, &leave);
        QApplication::sendEvent(manage, &enter);
        Check(!HStreamWindowTestAccess::layoutProbeRunning(window), "Hovering over Manage started a calibration check");
      }
    };
    hoverManage();
    Check(
        HStreamWindowTestAccess::layoutProbeDueAfter(window, absl::UnavailableError("Calibration is busy")),
        "An unavailable calibration lock should be polled again");
    Check(
        !HStreamWindowTestAccess::layoutProbeDueAfter(window, absl::AbortedError("Saved canvas dimensions changed")) &&
            !manage->isEnabled() && manage->toolTip().contains("dimensions changed"),
        "A mismatched generation should show its reason and wait for a change before reading the maps again");
    hoverManage();
    Check(!manage->isEnabled() && manage->toolTip().contains("dimensions changed"), "Hover lost the cached reason");
    QEvent activate(QEvent::WindowActivate);
    QApplication::sendEvent(&window, &activate);
    Check(QTest::qWaitFor([&] { return manage->isEnabled(); }), "Returning to the window did not refresh Manage");
    Check(scale->value() == 1, "Fresh game must read baseline scale 1");
    // Another game's recordings are not known until they are read: the reader's own bound stands meanwhile.
    // This pair was filmed at 59.94 and 29.97 frames a second. Program plays it at the slower camera's rate,
    // and 29.97 rounds up to 30.
    game->setCurrentIndex(game->findText("pair"));
    Check(rate->maximum() == 1000, "A game kept the frame rate of the recording selected before it");
    // A draft entered meanwhile comes down to the frame rate once it is known, and is still a draft. A new
    // pair has cameras of its own to save, so Save is compared with what it was.
    const bool unsaved = save->isEnabled();
    rate->setValue(500);
    Check(
        QTest::qWaitFor([&] { return rate->maximum() == 30; }),
        "The most readings a second is not the slower camera's frame rate, rounded up");
    Check(
        rate->value() == 30 && save->isEnabled() &&
            HStreamWindowTestAccess::args(window).contains("--options=rink.scoreboard.readings.per_second=30"),
        "A draft stayed above the recording's frame rate");
    rate->setValue(3);
    Check(save->isEnabled() == unsaved, "The saved readings a second count as a change");
    // A header that was read is not opened again while its file stays as it was: the check is repeated
    // whenever the window is raised. A file that changed is read again.
    game->setCurrentIndex(game->findText("changing"));
    Check(QTest::qWaitFor([&] { return rate->maximum() == 25; }), "A single source saved as a list gave no frame rate");
    const auto raise = [&] {
      const auto checked = [&] { return !HStreamWindowTestAccess::layoutProbeRunning(window); };
      Check(QTest::qWaitFor(checked), "The scoreboard's frame was never checked");
      QEvent raised(QEvent::WindowActivate);
      QApplication::sendEvent(&window, &raised);
      Check(!checked() && QTest::qWaitFor(checked), "Raising the window did not check the game again");
      QApplication::processEvents();
    };
    const auto clip = root.filePath("games/changing/clip.mp4");
    Check(QFile::setPermissions(clip, QFileDevice::Permissions()), "Cannot make the recording unreadable");
    raise();
    Check(rate->maximum() == 25, "A recording that had not changed was opened again");
    Check(QFile::setPermissions(clip, QFileDevice::ReadOwner | QFileDevice::WriteOwner), "Cannot restore the file");
    record("games/changing/clip.mp4", "50");
    raise();
    Check(rate->maximum() == 50, "A recording that changed kept the frame rate read before");
    // What the worker read of a game has reached the window once the scoreboard's frame is checked.
    const auto select_and_check = [&](const char* name) {
      game->setCurrentIndex(game->findText(name));
      Check(
          QTest::qWaitFor([&] {
            return !HStreamWindowTestAccess::layoutProbeRunning(window) && !manage->toolTip().contains("Checking");
          }),
          "The scoreboard's frame was never checked");
      QApplication::processEvents();
    };
    // Two rates Program does not play together give no frame rate, and neither do three cameras: no one of the
    // recordings bounds the readings a second.
    for (const char* name : {"unpaired", "three"}) {
      select_and_check(name);
      Check(rate->maximum() == 1000, "Recordings Program does not play together bounded the readings a second");
    }
    // Roles that name no recording give no frame rate, and the scoreboard's frame is still checked for what
    // it needs.
    select_and_check("unreadable");
    Check(
        rate->maximum() == 1000 && !manage->toolTip().isEmpty() &&
            !manage->toolTip().contains("Check the game configuration"),
        "Unreadable roles bounded the readings a second or replaced the scoreboard frame's own answer");
    // A Matroska header states its rate too. One whose track has lost its frame duration still reads, and states
    // no rate: the reader's own bound stands then, and the control is not held at one reading a second.
    select_and_check("matroska");
    Check(rate->maximum() == 50, "A Matroska recording gave no frame rate");
    {
      const auto recording = root.filePath("games/matroska/clip.mkv");
      QFile file(recording);
      Check(file.open(QIODevice::ReadWrite), "Cannot open the Matroska recording");
      QByteArray header = file.readAll();
      // The track's DefaultDuration element becomes an EBML Void of the same size.
      const auto at = header.indexOf(QByteArray("\x23\xe3\x83", 3));
      Check(at >= 0 && at + 3 < header.size(), "The Matroska recording has no frame duration to lose");
      const int size = 4 + (static_cast<unsigned char>(header[at + 3]) & 0x7F);
      QByteArray nothing(size, '\0');
      nothing[0] = char(0xEC);
      nothing[1] = char(0x80 | (size - 2));
      header.replace(at, size, nothing);
      Check(file.seek(0) && file.write(header) == header.size(), "Cannot rewrite the Matroska recording");
      file.close();
      const auto track = hm::ui::ReadSourceCameraTrack(recording, 5000);
      Check(
          track.ok() && track->width == 64 && track->height == 64 && track->fps_n == 0,
          "The Matroska recording did not read without its frame rate");
    }
    raise();
    Check(rate->maximum() == 1000, "A header that states no frame rate bounded the readings a second");
    // A Center beside one other camera is not stitched with it: Program plays that camera, at its own rate.
    select_and_check("beside");
    Check(rate->maximum() == 50, "A Center beside one other camera bounded the readings a second");
    // The same Center alone is the game's one camera, and Program plays it at its rate.
    Check(QFile::remove(root.filePath("games/beside/left.mp4")), "Cannot remove the Left recording");
    raise();
    Check(rate->maximum() == 25, "A Center alone gave no frame rate");
    // Reset Controls puts in the account's readings a second, or the baseline's where the account has none, as a
    // change: the next playback and an exported job take the number shown, as after the browser's Reset Controls.
    auto* reset_controls = Find<QPushButton>(window, "resetCameraButton");
    auto* position = Find<QComboBox>(window, "scoreboardPositionCombo");
    const auto launched_rate = [](const QStringList& arguments) { return arguments.filter("readings.per_second"); };
    const auto launched_board = [](const QStringList& arguments) { return arguments.filter("=rink.scoreboard."); };
    auto* keeps_timeline = Find<QCheckBox>(window, "scoreboardTimelineCheck");
    select_and_check("reset");
    Check(
        rate->value() == 30 && rate->maximum() == 60 && !save->isEnabled() &&
            launched_rate(HStreamWindowTestAccess::args(window)).isEmpty(),
        "A game's saved readings a second did not load as saved");
    Check(
        display->currentData() == "both" && layout->currentData() == "eagles" && scale->value() == 1.5 &&
            horizontal->isChecked() && vertical->isChecked() && position->currentData() == "upper-right" &&
            !keeps_timeline->isChecked() && launched_board(HStreamWindowTestAccess::args(window)).isEmpty(),
        "A game's saved scoreboard settings did not load as saved");
    reset_controls->click();
    Check(
        rate->value() == 3 && rate->maximum() == 60, "Reset Controls did not put in the baseline's readings a second");
    Check(
        save->isEnabled() &&
            launched_rate(HStreamWindowTestAccess::args(window)) ==
                QStringList{"--options=rink.scoreboard.readings.per_second=3"} &&
            launched_rate(HStreamWindowTestAccess::jobArgs(window)) ==
                QStringList{"--options=rink.scoreboard.readings.per_second=3"},
        "The readings a second Reset Controls shows are not what the next playback and Save Preset take");
    // The same for the scoreboard's other controls: each shows the account's value or the baseline's, and that
    // is what the next playback and an exported job are given.
    Check(
        display->currentData() == "real" && layout->currentData() == "@rink" && scale->value() == 1 &&
            !horizontal->isChecked() && !vertical->isChecked() && position->currentData() == "upper-left",
        "Reset Controls did not put in the baseline's scoreboard settings");
    const auto launches = [&](const char* option) {
      return HStreamWindowTestAccess::args(window).contains(option) &&
          HStreamWindowTestAccess::jobArgs(window).contains(option);
    };
    Check(
        launches("--options=rink.scoreboard.display=real"),
        "The display Reset Controls shows is not what the next playback takes");
    Check(
        launches("--options=rink.scoreboard.readings.layout=@rink"),
        "The arena layout Reset Controls shows is not what the next playback takes");
    Check(
        launches("--options=rink.scoreboard.scoreboard_scale=1"),
        "The scale Reset Controls shows is not what the next playback takes");
    Check(
        launches("--options=rink.scoreboard.flip_horizontal=false") &&
            launches("--options=rink.scoreboard.flip_vertical=false"),
        "The flips Reset Controls shows are not what the next playback takes");
    Check(
        launches("--options=rink.scoreboard.position=upper-left"),
        "The position Reset Controls shows is not what the next playback takes");
    // The baseline keeps a run's readings. An exported job is told so, and so is a Play that writes an archive;
    // a Play that writes none keeps none, which is what this game saved, and is told nothing.
    {
      bool publishes = false;
      for (const char* archive :
           {"outputToggle_archive-file",
            "outputToggle_archive-program-4k",
            "outputToggle_archive-program-mobile",
            "outputToggle_archive-stitched"})
        publishes = publishes || Find<QCheckBox>(window, archive)->isChecked();
      const QStringList kept = {"--options=rink.scoreboard.readings.record=true"};
      Check(
          keeps_timeline->isChecked() && HStreamWindowTestAccess::jobArgs(window).filter("readings.record") == kept &&
              HStreamWindowTestAccess::args(window).filter("readings.record") == (publishes ? kept : QStringList{}),
          "The timeline choice Reset Controls shows is not what the next playback takes");
    }
    // With every other control back at what the game saved, the position alone is a change to save and to launch
    // with. A position the operator picks is saved at once, so only Reset Controls leaves one that is not.
    display->setCurrentIndex(display->findData("both"));
    layout->setCurrentIndex(layout->findData("eagles"));
    scale->setValue(1.5);
    horizontal->setChecked(true);
    vertical->setChecked(true);
    rate->setValue(30);
    keeps_timeline->setChecked(false);
    // A job exported with the graphic shown carries its display, its layout and its two teams whatever was saved,
    // because it can run on a host with other account defaults. Those are no change of this game's.
    const auto changed_board = [&](const QStringList& arguments) {
      QStringList changed;
      for (const QString& argument : launched_board(arguments))
        if (!argument.startsWith("--options=rink.scoreboard.display=") &&
            !argument.startsWith("--options=rink.scoreboard.readings.layout=") &&
            !argument.startsWith("--options=rink.scoreboard.teams."))
          changed << argument;
      return changed;
    };
    Check(
        save->isEnabled() &&
            launched_board(HStreamWindowTestAccess::args(window)) ==
                QStringList{"--options=rink.scoreboard.position=upper-left"} &&
            changed_board(HStreamWindowTestAccess::jobArgs(window)) ==
                QStringList{"--options=rink.scoreboard.position=upper-left"},
        "The position Reset Controls shows is not a change to save, or is not the only one left");
    // A position picked now is saved at once, as any pick is, and nothing is left to save or to launch with.
    Check(
        QTest::qWaitFor([&] { return !HStreamWindowTestAccess::layoutProbeRunning(window); }),
        "The scoreboard's frame was never checked");
    position->setCurrentIndex(position->findData("upper-center"));
    Check(
        YAML::LoadFile(reset_path.toStdString())["rink"]["scoreboard"]["position"].as<std::string>("") ==
                "upper-center" &&
            !save->isEnabled() && launched_board(HStreamWindowTestAccess::args(window)).isEmpty(),
        "A position picked after Reset Controls was not saved at once, or left a change behind");
    // The reload also reads the baseline's scoreboard camera, which is off. The game's camera is no control of
    // the row: Select scoreboard stays off while a game plays whose board comes from its own camera, where the
    // cropper opens no selector.
    Check(
        HStreamWindowTestAccess::selectOfferedDuringPlayback(window),
        "Select scoreboard was not offered while a game without a scoreboard camera played");
    select_and_check("board-camera");
    Check(
        !HStreamWindowTestAccess::selectOfferedDuringPlayback(window),
        "Select scoreboard was offered for a game whose board comes from its own camera");
    reset_controls->click();
    Check(
        !HStreamWindowTestAccess::selectOfferedDuringPlayback(window),
        "Reset Controls took the baseline's scoreboard camera, which is off, for the game's");
    game->setCurrentIndex(game->findText("one"));
    Check(!manage->isEnabled(), "A new game inherited the previous game's ready state");
    Check(
        QTest::qWaitFor(
            [&] { return !manage->isEnabled() && manage->toolTip().contains("calibrat", Qt::CaseInsensitive); }),
        "Missing stitching calibration had no actionable tooltip");
    // A game without recordings has no frame rate.
    Check(rate->maximum() == 1000 && rate->value() == 3, "A game without recordings bounded the readings a second");
    QHelpEvent hover(QEvent::ToolTip, manage->rect().center(), manage->mapToGlobal(manage->rect().center()));
    QApplication::sendEvent(manage, &hover);
    Check(QToolTip::text() == manage->toolTip(), "Disabled Manage control did not display its prerequisite on hover");
    QToolTip::hideText();
    Check(scale->value() == 1.7, "Native scale alias must win within the game layer");
    Check(HStreamWindowTestAccess::scaleDisabledDuringPlayback(window), "Scale must be disabled during playback");
    Check(!horizontal->isChecked() && vertical->isChecked(), "Game scoreboard flips did not load independently");
    Check(
        display->currentData() == "real" && layout->currentData() == "@rink",
        "Legacy preset did not inherit real board and disabled readings");
    Check(HStreamWindowTestAccess::editActiveBoard(window), "Scoreboard editor lost pause ownership or frame identity");
    Check(layout->currentData() == "managed:paused-scoreboard", "The saved layout did not become the game selection");
    layout->setCurrentIndex(layout->findData("@rink"));
    display->setCurrentIndex(display->findData("both"));
    Check(!HStreamWindowTestAccess::save(window), "Generated graphics require a layout");
    layout->setCurrentIndex(layout->findData("custom"));
    path->setText("relative.json");
    Check(!HStreamWindowTestAccess::save(window), "A relative custom layout was accepted");
    path->setText("/recordings/A,B=C %.json");
    Check(
        HStreamWindowTestAccess::args(window).contains(
            "--options=rink.scoreboard.readings.layout=file:///recordings/A%2CB%3DC%20%25.json"),
        "Draft layout lost special characters on its way to the runner");
    Check(
        HStreamWindowTestAccess::args(window).contains("--options=rink.scoreboard.display=both"),
        "Display draft missing from Play");
    horizontal->click();
    vertical->click();
    const auto args = HStreamWindowTestAccess::args(window);
    Check(
        args.contains("--options=rink.scoreboard.flip_horizontal=true") &&
            args.contains("--options=rink.scoreboard.flip_vertical=false"),
        "Draft scoreboard flips missing from Play");
    scale->setValue(.75);
    // One notch of a wheel over the readings a second, either way, changes nothing: the row has no pane to
    // scroll, so the gesture is consumed. The value could step both ways.
    rate->setValue(5);
    const auto turn_wheel = [&](int notch) {
      QWheelEvent turn(
          QPointF(1, 1),
          rate->mapToGlobal(QPoint(1, 1)),
          QPoint(),
          QPoint(0, notch),
          Qt::NoButton,
          Qt::NoModifier,
          Qt::NoScrollPhase,
          false);
      turn.ignore();
      QApplication::sendEvent(rate, &turn);
      return rate->value() == 5 && turn.isAccepted();
    };
    for (const int notch : {120, -120})
      Check(turn_wheel(notch), "A wheel changed the readings a second or was not consumed");
    {
      // With a pane above it that can move, the same notch scrolls that pane, down and back up, and still
      // changes nothing. The window is that pane's content here.
      const bool filled = window.autoFillBackground();
      QScrollArea pane;
      pane.setWidget(&window);
      pane.resize(640, 360);
      pane.show();
      QApplication::processEvents();
      auto* bar = pane.verticalScrollBar();
      bool scrolled = bar->value() == bar->minimum() && bar->maximum() > bar->minimum();
      for (const int notch : {-120, 120}) {
        const int before = bar->value();
        scrolled = scrolled && turn_wheel(notch) && (notch < 0 ? bar->value() > before : bar->value() < before);
      }
      // The window is the test's own: the pane gives it back before it goes.
      pane.takeWidget();
      window.setAutoFillBackground(filled);
      Check(scrolled, "A wheel over the readings a second changed them or did not scroll the pane above it");
    }
    rate->setValue(3);
    QWheelEvent wheel(
        QPointF(1, 1), QPointF(1, 1), QPoint(), QPoint(0, 120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(scale, &wheel);
    Check(scale->value() == .75, "Wheel changed scoreboard scale");
    QApplication::sendEvent(layout, &wheel);
    Check(layout->currentData() == "custom", "Wheel changed the scoreboard layout");
    Check(save->isEnabled(), "Scale edit did not mark preset dirty");
    Check(
        HStreamWindowTestAccess::args(window).contains("--options=rink.scoreboard.scoreboard_scale=0.75"),
        "Draft scale did not reach the next playback");
    Check(HStreamWindowTestAccess::save(window), "Could not save scale");
    const auto saved = YAML::LoadFile(config_path.toStdString());
    Check(saved["rink"]["scoreboard"]["scoreboard_scale"].as<double>() == .75, "Scale did not persist");
    Check(
        !saved["pipeline"]["hmplaycropper"]["private-properties"]["scoreboard-scale"].IsDefined(),
        "Saved scale kept a conflicting alias");
    Check(
        !saved["rink"]["scoreboard"]["readings"]["per_second"].IsDefined(),
        "Save wrote readings a second that nobody changed");
    HStreamWindowTestAccess::reload(window);
    Check(scale->value() == .75, "Saved scale did not reload");
    Check(
        display->currentData() == "both" && path->text() == "/recordings/A,B=C %.json" && !path->isHidden(),
        "Custom layout and display did not survive Save and reload");
    Check(horizontal->isChecked() && !vertical->isChecked(), "Saved scoreboard flips did not reload");
    // A draft of the readings a second goes to the next playback and to an exported job as an option, until
    // Save Preset writes it.
    const auto rate_option = [&] {
      return HStreamWindowTestAccess::args(window).filter("rink.scoreboard.readings.per_second");
    };
    Check(!save->isEnabled() && rate_option().isEmpty(), "A loaded game has changes to save or to launch with");
    rate->setValue(5);
    Check(save->isEnabled(), "A draft of the readings a second did not mark the preset changed");
    Check(
        rate_option() == QStringList{"--options=rink.scoreboard.readings.per_second=5"} &&
            HStreamWindowTestAccess::jobArgs(window).contains("--options=rink.scoreboard.readings.per_second=5"),
        "A draft of the readings a second did not reach the next playback or an exported job");
    Check(HStreamWindowTestAccess::save(window), "Could not save the readings a second");
    Check(
        YAML::LoadFile(config_path.toStdString())["rink"]["scoreboard"]["readings"]["per_second"].as<int>(0) == 5,
        "The readings a second did not persist");
    Check(!save->isEnabled() && rate_option().isEmpty(), "Saved readings a second still count as a change");
    HStreamWindowTestAccess::reload(window);
    Check(rate->value() == 5 && rate_option().isEmpty(), "Saved readings a second did not reload");
    // Whether the next playback keeps its readings as a timeline: a draft goes to the next playback and to an
    // exported job as an option, until Save Preset writes it.
    auto* timeline = Find<QCheckBox>(window, "scoreboardTimelineCheck");
    const auto timeline_option = [&] {
      return HStreamWindowTestAccess::args(window).filter("rink.scoreboard.readings.record");
    };
    // A timeline goes with a run's archives, and Highlights reads it with the archive of its run. A Play that
    // writes no archive keeps none, also where it records telemetry; an exported job always encodes.
    const QStringList archives = {
        "outputToggle_archive-file",
        "outputToggle_archive-program-4k",
        "outputToggle_archive-program-mobile",
        "outputToggle_archive-stitched"};
    const QStringList without_archive = {"", "telemetry"};
    auto* telemetry = Find<QCheckBox>(window, "drivegptCsvCheck");
    const auto publish = [&](const QString& output) {
      for (const auto& name : archives)
        Find<QCheckBox>(window, name.toUtf8().constData())->setChecked(name == output);
      telemetry->setChecked(output == "telemetry");
    };
    const auto job_option = [&] {
      return HStreamWindowTestAccess::jobArgs(window).filter("rink.scoreboard.readings.record");
    };
    const auto which = [](const char* message, const QString& output) {
      return (QByteArray(message) + ": " + (output.isEmpty() ? QByteArray("no output") : output.toUtf8()));
    };
    const QStringList keep = {"--options=rink.scoreboard.readings.record=true"};
    const QStringList drop = {"--options=rink.scoreboard.readings.record=false"};
    // The baseline keeps a run's readings: a game that saved no choice shows the box checked, and a Play that
    // writes an archive is given no option, since the run's own baseline keeps them.
    publish("outputToggle_archive-file");
    const QString help = timeline->toolTip();
    Check(
        timeline->isChecked() && timeline->isEnabled() && rate->isEnabled() && timeline_option().isEmpty() &&
            job_option().isEmpty() && help.contains("Highlights finds the game's goals"),
        "A game that saved no choice does not keep the baseline's timeline, or launches with an option");
    Check(
        !YAML::LoadFile(config_path.toStdString())["rink"]["scoreboard"]["readings"]["record"].IsDefined(),
        "Save wrote a choice to keep the timeline that nobody made");
    // With no archive output enabled the box is disabled, keeps its state and says what to enable; the Play is
    // told to keep none, and an exported job nothing.
    for (const QString& output : without_archive) {
      publish(output);
      Check(
          !timeline->isEnabled() && timeline->isChecked() && rate->isEnabled() &&
              timeline->toolTip() == kTimelineNeedsArchive && timeline_option() == drop && job_option().isEmpty(),
          which("A Play that writes no archive left the box enabled, or was left the baseline's timeline", output)
              .constData());
    }
    // Each archive enables it again, with its help.
    for (const QString& output : archives) {
      publish(output);
      Check(
          timeline->isEnabled() && timeline->isChecked() && timeline->toolTip() == help && timeline_option().isEmpty(),
          which("An archive output did not enable the box again", output).constData());
    }
    // A draft to keep none reaches the next playback and an exported job as an option, until Save Preset writes it.
    publish("outputToggle_archive-file");
    timeline->setChecked(false);
    Check(save->isEnabled(), "A draft to keep no timeline did not mark the preset changed");
    for (const QString& output : archives + without_archive) {
      publish(output);
      Check(
          timeline_option() == drop,
          which("A draft to keep no timeline did not reach the next playback", output).constData());
    }
    // A job that exports Program is told too. One of the stitched archive alone runs no Program, and takes none of
    // the scoreboard's options.
    publish("outputToggle_archive-file");
    Check(job_option() == drop, "A draft to keep no timeline did not reach an exported job");
    Check(HStreamWindowTestAccess::save(window), "Could not save the choice to keep no timeline");
    Check(
        !YAML::LoadFile(config_path.toStdString())["rink"]["scoreboard"]["readings"]["record"].as<bool>(true),
        "The choice to keep no timeline did not persist");
    Check(
        !save->isEnabled() && timeline_option().isEmpty() && job_option().isEmpty(),
        "A saved choice to keep no timeline still counts as a change");
    HStreamWindowTestAccess::reload(window);
    Check(!timeline->isChecked() && timeline_option().isEmpty(), "The saved choice to keep no timeline did not reload");
    // A draft to keep one, in a game that saved that it keeps none: an exported job is asked for it, and a Play
    // only where it writes an archive.
    timeline->setChecked(true);
    Check(save->isEnabled(), "A draft to keep the timeline did not mark the preset changed");
    for (const QString& output : without_archive) {
      publish(output);
      Check(
          timeline_option().isEmpty() && job_option() == keep,
          which("A Play that writes no archive was asked for a timeline, or an exported job was not", output)
              .constData());
    }
    for (const QString& output : archives) {
      publish(output);
      Check(
          timeline_option() == keep,
          which("A draft to keep the timeline did not reach a Play that writes an archive", output).constData());
    }
    publish("outputToggle_archive-file");
    Check(HStreamWindowTestAccess::save(window), "Could not save the choice to keep the timeline");
    Check(
        YAML::LoadFile(config_path.toStdString())["rink"]["scoreboard"]["readings"]["record"].as<bool>(false),
        "The choice to keep the timeline did not persist");
    Check(
        !save->isEnabled() && timeline_option().isEmpty(),
        "A saved choice to keep the timeline still counts as a change");
    HStreamWindowTestAccess::reload(window);
    Check(timeline->isChecked() && timeline_option().isEmpty(), "The saved choice to keep the timeline did not reload");
    // The game saved the choice, and a Play that writes no archive still keeps none: it is told so.
    for (const QString& output : without_archive) {
      publish(output);
      Check(
          timeline->isChecked() && !timeline->isEnabled() && timeline_option() == drop && job_option().isEmpty(),
          which("A Play that writes no archive kept a timeline the game saved", output).constData());
    }
    publish("outputToggle_archive-file");
    Check(timeline_option().isEmpty(), "A Play that writes an archive did not take the game's saved choice");
    // A saved value that is no boolean does not load: the window names the key, as the reader does.
    {
      const QByteArray good = Read(config_path);
      const QString refusal = "could not load saved camera controls: rink.scoreboard.readings.record must be a boolean";
      for (const char* saved : {"sometimes", "2", "[true]"}) {
        auto odd = YAML::Load(good.toStdString());
        odd["rink"]["scoreboard"]["readings"]["record"] = YAML::Load(saved);
        Write(config_path, QByteArray::fromStdString(YAML::Dump(odd)));
        const auto refusals = window.logText().count(refusal);
        HStreamWindowTestAccess::reload(window);
        Check(window.logText().count(refusal) - refusals == 1, "A saved choice that is no boolean was taken for one");
      }
      Write(config_path, good);
      HStreamWindowTestAccess::reload(window);
      Check(timeline->isChecked(), "The saved choice did not load again");
    }
    timeline->setChecked(false);
    Check(
        save->isEnabled() && timeline_option() == QStringList{"--options=rink.scoreboard.readings.record=false"},
        "A draft to keep no timeline did not reach the next playback");
    Check(HStreamWindowTestAccess::save(window), "Could not save the choice to keep no timeline");
    HStreamWindowTestAccess::reload(window);
    Check(!timeline->isChecked() && timeline_option().isEmpty(), "The saved choice to keep no timeline did not reload");
    auto imported = YAML::Clone(saved);
    for (const auto& name : {QString("local-arena"), QString("file:///recordings/A%2CB.json")}) {
      imported["rink"]["scoreboard"]["readings"]["layout"] = name.toStdString();
      Write(config_path, QByteArray::fromStdString(YAML::Dump(imported)));
      HStreamWindowTestAccess::reload(window);
      Check(
          layout->currentData() == "custom" &&
              (name == "local-arena" ? path->text().endsWith("/scoreboard-layouts/local-arena.json")
                                     : path->text() == "/recordings/A,B.json"),
          "Could not edit an existing native scoreboard layout");
      Check(
          HStreamWindowTestAccess::jobArgs(window).contains("--options=rink.scoreboard.readings.layout=" + name),
          "Exporting an imported layout lost its installed identifier or encoded custom path");
      Check(
          HStreamWindowTestAccess::save(window) &&
              YAML::LoadFile(config_path.toStdString())["rink"]["scoreboard"]["readings"]["layout"].as<std::string>() ==
                  name.toStdString(),
          "Saving another setting rewrote an imported layout");
    }
    imported["rink"]["scoreboard"]["readings"]["layout"] = "file:eagles";
    const auto invalid_uri = QByteArray::fromStdString(YAML::Dump(imported));
    Write(config_path, invalid_uri);
    HStreamWindowTestAccess::reload(window);
    Check(
        !HStreamWindowTestAccess::save(window) && Read(config_path) == invalid_uri,
        "A relative file URI was treated as a bundled layout");
    layout->setCurrentIndex(layout->findData("eagles"));
    Check(save->isEnabled() && HStreamWindowTestAccess::save(window), "Choosing Eagles did not repair file:eagles");
    HStreamWindowTestAccess::reload(window);
    Check(layout->currentData() == "eagles", "Reopening the saved preset lost the repaired layout");
    auto with_polygon = YAML::Clone(saved);
    const auto polygon = YAML::Load("[[10,10],[30,10],[30,20],[10,20]]");
    with_polygon["rink"]["scoreboard"]["perspective_polygon"] = polygon;
    with_polygon["rink"]["stitched_output_generation"] = "unchanged-scoreboard-canvas";
    Write(config_path, QByteArray::fromStdString(YAML::Dump(with_polygon)));
    HStreamWindowTestAccess::reload(window);
    scale->setValue(2);
    Check(HStreamWindowTestAccess::save(window), "Could not save scale with existing corners");
    const auto retained = YAML::LoadFile(config_path.toStdString());
    Check(
        YAML::Dump(retained["rink"]["scoreboard"]["perspective_polygon"]) == YAML::Dump(polygon) &&
            retained["rink"]["stitched_output_generation"].as<std::string>() == "unchanged-scoreboard-canvas",
        "Scale changed selected source corners or their generation");
    game->setCurrentIndex(game->findText("two"));
    Check(!horizontal->isChecked() && !vertical->isChecked(), "Scoreboard flips leaked into another game");
    Check(scale->value() == 1, "Game scale leaked into another game");
    Check(rate->value() == 3, "Readings a second leaked into another game");
    Check(QTest::qWaitFor([&] { return rate->maximum() == 25; }), "Lost the recording's frame rate");
    {
      // A saved value above the recording's frame rate stays as saved, and the range holds it: loading a game
      // changes nothing. Saving a value within the frame rate brings the range back to it.
      const auto two_path = root.filePath("games/two/_hockeymon/config.yaml");
      auto two = YAML::LoadFile(two_path.toStdString());
      two["rink"]["scoreboard"]["readings"]["per_second"] = 240;
      Write(two_path, QByteArray::fromStdString(YAML::Dump(two)));
      HStreamWindowTestAccess::reload(window);
      Check(
          rate->value() == 240 && rate->maximum() == 240 && !save->isEnabled() &&
              HStreamWindowTestAccess::args(window).filter("readings.per_second").isEmpty(),
          "Loading a value above the recording's frame rate changed it");
      Check(
          QTest::qWaitFor([&] { return !HStreamWindowTestAccess::layoutProbeRunning(window); }),
          "The scoreboard's frame was never checked");
      QApplication::processEvents();
      Check(rate->value() == 240 && rate->maximum() == 240, "The frame rate lowered a saved value above it");
      rate->setValue(10);
      Check(HStreamWindowTestAccess::save(window) && rate->maximum() == 25, "The range kept a value no longer saved");
      // A saved number the reader would refuse does not load: the window names the key and the numbers it takes,
      // as the reader does, and shows the baseline's. Digits with anything beside them are such a number, a
      // newline after them included. The reader's bound itself loads, and widens the range as any saved value does.
      const QString refusal =
          "could not load saved camera controls: rink.scoreboard.readings.per_second must be a whole number from 1 "
          "to 1000";
      two = YAML::LoadFile(two_path.toStdString());
      const auto load = [&](const char* saved) {
        two["rink"]["scoreboard"]["readings"]["per_second"] = saved;
        Write(two_path, QByteArray::fromStdString(YAML::Dump(two)));
        const auto refusals = window.logText().count(refusal);
        HStreamWindowTestAccess::reload(window);
        return window.logText().count(refusal) - refusals;
      };
      for (const char* refused : {"0", "1001", "2.5", "ten", "+5", " 5", "5 ", "5\n"})
        Check(load(refused) == 1 && rate->value() == 3, "A saved number the reader would refuse was loaded");
      Check(
          load("1000") == 0 && rate->value() == 1000 && rate->maximum() == 1000 && !save->isEnabled(),
          "The most readings a second the reader takes did not load");
      Check(load("10") == 0 && rate->value() == 10 && rate->maximum() == 25, "Lost the saved readings a second");
    }
    Check(
        layout->currentData() == "@rink" && path->text().isEmpty() && display->currentData() == "real",
        "Readings leaked into another game");
    // A global rink choice follows the current rink draft. Explicit Off survives reloading this game.
    const auto catalogPath = root.filePath(".config/hstream-ui/scoreboard-layouts.json");
    Check(QDir().mkpath(QFileInfo(catalogPath).absolutePath()), "Cannot make catalog directory");
    Write(
        catalogPath,
        R"({"version":1,"layouts":{"vallco":{"schema":"hstream-scoreboard-layout-v1","name":"Vallco","size":[24,44],"fields":{"period":{"number":{"digits":[[0,0,24,44]]}}}},"sharks-ice":{"schema":"hstream-scoreboard-layout-v1","name":"sharks-ice","size":[24,44],"fields":{"period":{"number":{"digits":[[0,0,24,44]]}}}},"sharks-ice-copy":{"schema":"hstream-scoreboard-layout-v1","name":"Sharks Ice","size":[24,44],"fields":{"period":{"number":{"digits":[[0,0,24,44]]}}}}},"rinks":{"sharks-ice":"eagles"}})");
    HStreamWindowTestAccess::reload(window);
    auto* rink = Find<QComboBox>(window, "stitchRinkConfigurationCombo");
    rink->setCurrentIndex(rink->findData("sharks-ice"));
    Check(layout->currentText().contains("eagles", Qt::CaseInsensitive), "Rink default did not follow the draft rink");
    // The rink's row names its layout by the text that layout's own row has in the list, as the browser does: a
    // personal layout's name, with "(personal)" where a bundled layout has that name too, and a bundled layout's
    // label, Eagles for eagles.json. A reference no layout in the list has is shown as it is. The last
    // assignment is the one the catalog began with.
    const auto rinkRow = [&](const QByteArray& reference) {
      QFile file(catalogPath);
      Check(file.open(QIODevice::ReadOnly), "Cannot read the layout catalog");
      const auto catalog = file.readAll();
      file.close();
      const auto layouts = catalog.left(catalog.indexOf(R"("rinks":)"));
      Write(catalogPath, layouts + R"("rinks":{"sharks-ice":")" + reference + "\"}}");
      HStreamWindowTestAccess::reload(window);
      rink->setCurrentIndex(rink->findData("sharks-ice"));
      display->setCurrentIndex(display->findData("both"));
      const auto job = HStreamWindowTestAccess::jobArgs(window);
      Check(
          job.contains("--options=rink.scoreboard.display=both") &&
              job.contains("--options=rink.scoreboard.readings.layout=" + QString::fromLatin1(reference)),
          "Graphic job kept @rink instead of the rink's installed or personal layout reference");
      display->setCurrentIndex(display->findData("real"));
      return layout->currentText();
    };
    Check(rinkRow("old-arena") == "Rink default · old-arena", "A rink default that is not installed lost its name");
    Check(
        rinkRow("managed:vallco") == "Rink default · Vallco (personal)",
        "A personal rink default is not named as its own row is");
    Check(rinkRow("eagles") == "Rink default · Eagles", "A bundled rink default is not named as its own row is");
    layout->setCurrentIndex(layout->findData(""));
    Check(HStreamWindowTestAccess::save(window), "Could not save explicit readings off");
    HStreamWindowTestAccess::reload(window);
    Check(layout->currentData().toString().isEmpty(), "Explicit Off incorrectly inherited the rink");
    const auto factoryVallco = layout->findData("vallco");
    Check(factoryVallco >= 0 && layout->itemText(factoryVallco) == "Vallco", "Vallco factory layout unavailable");
    const auto factoryBlaine = layout->findData("blaine-super-rink-1");
    Check(
        factoryBlaine >= 0 && layout->itemText(factoryBlaine) == "Blaine Super Rink #1",
        "Blaine Super Rink #1 factory layout unavailable");
    const auto factoryAllSeasons = layout->findData("all-seasons-red");
    Check(
        factoryAllSeasons >= 0 && layout->itemText(factoryAllSeasons) == "All Seasons Red",
        "All Seasons Red factory layout unavailable");
    // A library that saved a layout as "sharks-ice" before a package shipped Sharks Ice under that identifier
    // keeps it beside the factory layout. The two names differ, so neither needs a mark; a personal layout
    // that has the factory layout's name gets one.
    const auto factorySharks = layout->findData("sharks-ice"), factoryFremont = layout->findData("sharks-ice-fremont");
    // By identifier, which the browser's list follows: by file name sharks-ice.json comes second.
    Check(
        factorySharks >= 0 && layout->itemText(factorySharks) == "Sharks Ice" && factoryFremont == factorySharks + 1 &&
            layout->itemText(factoryFremont) == "Sharks Ice Fremont",
        "The Sharks Ice factory layouts are unavailable or out of order");
    const auto ownSharks = layout->findData("managed:sharks-ice"),
               namedSharks = layout->findData("managed:sharks-ice-copy");
    Check(
        ownSharks > factoryFremont && layout->itemText(ownSharks) == "sharks-ice" && namedSharks > factoryFremont &&
            layout->itemText(namedSharks) == "Sharks Ice (personal)",
        "A factory layout hid or renamed the personal layout saved under its identifier");
    // A game that saves either Sharks Ice entry has that entry, whichever of these four it had stored: that entry,
    // the other one, Off or a third layout. The twelve saves put each of the two entries over each of the four, and
    // Off and the third layout over each entry; they begin and end at Off. The first pass never loads the game
    // again and the second does after every save, so each of the twelve is made once over what Save Preset itself
    // kept and once over what a load found: the first save of the first pass follows the load above, and the first
    // of the second pass the last save of the first. Before a save Save Preset is enabled exactly when the picked
    // entry is not the stored one, and the layout options Play is given are then the picked entry alone and
    // otherwise none; after it Save Preset is disabled.
    const std::pair<QString, QString> own{"managed:sharks-ice", "sharks-ice"}, factory{"sharks-ice", "Sharks Ice"},
        other{"vallco", "Vallco"}, off{"", "Readings off"};
    const auto twoConfig = root.filePath("games/two/_hockeymon/config.yaml").toStdString();
    const QString layoutOption = "--options=rink.scoreboard.readings.layout=";
    QString stored; // Off, saved and loaded again above.
    for (const bool reload : {false, true}) {
      for (const auto& [choice, label] :
           {own, own, factory, factory, other, factory, own, other, own, off, factory, off}) {
        layout->setCurrentIndex(layout->findData(choice));
        Check(
            save->isEnabled() == (choice != stored) &&
                HStreamWindowTestAccess::args(window).filter(layoutOption) ==
                    (choice != stored ? QStringList{layoutOption + choice} : QStringList{}),
            "Save Preset or Play did not tell the picked scoreboard layout entry from the stored one");
        const bool saved = HStreamWindowTestAccess::save(window);
        const auto written = YAML::LoadFile(twoConfig)["rink"]["scoreboard"]["readings"]["layout"];
        Check(
            saved &&
                (choice.isEmpty() ? written.IsNull() : written.IsScalar() && written.Scalar() == choice.toStdString()),
            "Save Preset stored another scoreboard layout entry than the picked one");
        Check(
            !save->isEnabled() && layout->currentData() == choice && layout->currentText() == label,
            "Save Preset did not keep the scoreboard layout entry it had just stored");
        stored = choice;
        if (!reload)
          continue;
        HStreamWindowTestAccess::reload(window);
        Check(
            !save->isEnabled() && layout->currentData() == choice && layout->currentText() == label,
            "A reload showed another scoreboard layout entry than the stored one");
      }
    }
    layout->setCurrentIndex(layout->findData("managed:vallco"));
    Check(
        layout->currentText() == "Vallco (personal)" && HStreamWindowTestAccess::save(window),
        "Could not select a managed game override");
    HStreamWindowTestAccess::reload(window);
    Check(
        layout->currentData() == "managed:vallco" && layout->currentText() == "Vallco (personal)",
        "Managed game override did not survive reload");
    const auto effectiveRoot = root.filePath("installed/configs");
    Check(QDir().mkpath(effectiveRoot + "/scoreboard-layouts"), "Cannot create installed layouts");
    Write(
        effectiveRoot + "/scoreboard-layouts/vallco.json",
        R"({"schema":"hstream-scoreboard-layout-v1","name":"Vallco North","size":[24,44],"fields":{"period":{"number":{"digits":[[0,0,24,44]]}}}})");
    const auto originalRoot = HStreamWindowTestAccess::replaceConfigRoot(window, effectiveRoot);
    Check(
        layout->itemText(layout->findData("vallco")) == "Vallco North" && layout->findData("blaine-super-rink-1") < 0 &&
            layout->currentData() == "managed:vallco" && layout->currentText() == "Vallco",
        "The installed layout list lost a local name, a deletion or the selected personal layout");
    layout->setCurrentIndex(layout->findData("vallco"));
    bool reloaded = false;
    QTimer::singleShot(0, &window, [&] {
      auto* editor = qobject_cast<QDialog*>(QApplication::activeModalWidget());
      if (!editor)
        return;
      QDir dir(effectiveRoot + "/scoreboard-layouts");
      reloaded = dir.rename("vallco.json", "north.json");
      editor->findChild<QPushButton*>("layoutReload")->click();
      editor->reject();
    });
    HStreamWindowTestAccess::openLayoutEditor(window);
    Check(
        reloaded && layout->findData("north") >= 0 && layout->currentData() == "vallco" &&
            layout->currentText().contains("unavailable"),
        "Dismissing the reloaded editor lost the pending Program selection or the newly installed arena");
    HStreamWindowTestAccess::replaceConfigRoot(window, originalRoot);
    HStreamWindowTestAccess::defaults(window);
    Check(
        !manage->isEnabled() && manage->toolTip().contains("Select a game"),
        "Defaults did not explain the required game");
    layout->setCurrentIndex(layout->findData("eagles"));
    display->setCurrentIndex(display->findData("generated"));
    vertical->click();
    scale->setValue(2);
    // Defaults select no recording: the readings a second go up to the reader's bound.
    Check(rate->value() == 3 && rate->maximum() == 1000 && rate->isEnabled(), "Defaults bounded the readings a second");
    // The Defaults editor launches nothing: its box edits the default whatever the outputs are.
    publish("");
    Check(
        timeline->isEnabled() && timeline->toolTip() == help,
        "Defaults disabled the timeline box for want of an archive output");
    rate->setValue(4);
    Check(HStreamWindowTestAccess::save(window), "Could not save default scale");
    Check(
        YAML::LoadFile(
            root.filePath(".config/hstream-ui/defaults.yaml").toStdString())["rink"]["scoreboard"]["scoreboard_scale"]
                .as<double>() == 2,
        "Default scale did not persist");
    const auto default_readings = YAML::LoadFile(
        root.filePath(".config/hstream-ui/defaults.yaml").toStdString())["rink"]["scoreboard"]["readings"];
    Check(default_readings["per_second"].as<int>(0) == 4, "Default readings a second did not persist");
    HStreamWindowTestAccess::reset(window);
    Check(rate->value() == 3, "Reset did not restore the baseline's readings a second");
    Check(
        layout->currentData() == "@rink" && display->currentData() == "real",
        "Reset did not restore baseline scoreboard settings");
    Check(!vertical->isChecked(), "Reset did not restore baseline orientation");
    Check(scale->value() == 1 && HStreamWindowTestAccess::save(window), "Reset did not restore baseline scale");
    const auto reset = YAML::LoadFile(root.filePath(".config/hstream-ui/defaults.yaml").toStdString());
    Check(reset.IsMap() && reset.size() == 0, "Reset left a scale override");
    HStreamWindow python_window(nullptr, hm::ui::BackendOptions{"hockeymon", "/bin/true", {}});
    Check(
        !Find<QComboBox>(python_window, "scoreboardDisplayCombo")->isEnabled() &&
            !Find<QComboBox>(python_window, "scoreboardLayoutCombo")->isEnabled() &&
            !Find<QSpinBox>(python_window, "scoreboardReadingRateSpin")->isEnabled() &&
            !Find<QCheckBox>(python_window, "scoreboardTimelineCheck")->isEnabled() &&
            !Find<QPushButton>(python_window, "scoreboardTeamsButton")->isEnabled(),
        "The Python Program backend exposed native-only scoreboard artwork controls");
    {
      // The timeline's box is disabled there with the layout choice, which that backend does not take. An archive
      // output does not enable it, and it keeps its help: only a box that waits for an archive output says so.
      auto* python_timeline = Find<QCheckBox>(python_window, "scoreboardTimelineCheck");
      Find<QCheckBox>(python_window, "outputToggle_archive-file")->setChecked(true);
      Check(
          !python_timeline->isEnabled() && python_timeline->toolTip().contains("Highlights finds the game's goals"),
          "An archive output enabled the timeline's box where the layout choice is disabled, or took its help");
      Find<QCheckBox>(python_window, "outputToggle_archive-file")->setChecked(false);
    }
    {
      // That backend takes none of the readings' settings: the number Reset Controls shows there is neither a
      // change to save nor an option of the next playback, and Save Preset leaves the saved number.
      auto* python_game = Find<QComboBox>(python_window, "gameSelector");
      auto* python_rate = Find<QSpinBox>(python_window, "scoreboardReadingRateSpin");
      auto* python_save = Find<QPushButton>(python_window, "savePresetButton");
      python_game->setCurrentIndex(python_game->findText("teams"));
      auto* python_teams = Find<QPushButton>(python_window, "scoreboardTeamsButton");
      Check(
          !python_teams->isHidden() && !python_teams->isEnabled() &&
              HStreamWindowTestAccess::args(python_window).filter("rink.scoreboard.teams.").isEmpty(),
          "A generated scoreboard on the Python backend enabled or launched team settings");
      python_game->setCurrentIndex(python_game->findText("locked"));
      Check(
          python_rate->value() == 30 && !python_save->isEnabled(), "The Python backend did not load the saved number");
      Find<QPushButton>(python_window, "resetCameraButton")->click();
      Check(
          python_rate->value() == 3 && !python_rate->isEnabled() && !python_save->isEnabled() &&
              launched_rate(HStreamWindowTestAccess::args(python_window)).isEmpty() &&
              launched_rate(HStreamWindowTestAccess::jobArgs(python_window)).isEmpty(),
          "The Python backend took the readings a second Reset Controls shows for a change");
      Check(HStreamWindowTestAccess::save(python_window), "The Python backend could not save a preset");
      const auto kept = YAML::LoadFile(locked_path.toStdString());
      Check(
          kept["rink"]["scoreboard"]["readings"]["per_second"].as<int>(0) == 30,
          "The Python backend saved the readings a second Reset Controls shows");
    }
    {
      // The account's readings a second are what Reset Controls puts in. Above the recording's frame rate they
      // come down to it at once, as a draft does and as in the browser: 240 a second are 60 for a recording at 60
      // frames a second. Save Preset keeps the number shown.
      Write(root.filePath(".config/hstream-ui/defaults.yaml"), "rink: {scoreboard: {readings: {per_second: 240}}}\n");
      HStreamWindow account;
      auto* account_game = Find<QComboBox>(account, "gameSelector");
      auto* account_rate = Find<QSpinBox>(account, "scoreboardReadingRateSpin");
      auto* account_save = Find<QPushButton>(account, "savePresetButton");
      account_game->setCurrentIndex(account_game->findText("reset"));
      Check(
          QTest::qWaitFor([&] { return account_rate->maximum() == 60; }) && account_rate->value() == 30 &&
              !account_save->isEnabled(),
          "A game's saved readings a second did not load beside the account's");
      Find<QPushButton>(account, "resetCameraButton")->click();
      Check(
          account_rate->value() == 60 && account_rate->maximum() == 60 && account_save->isEnabled() &&
              launched_rate(HStreamWindowTestAccess::args(account)) ==
                  QStringList{"--options=rink.scoreboard.readings.per_second=60"},
          "Reset Controls did not bring the account's readings a second down to the recording's frame rate");
      Check(HStreamWindowTestAccess::save(account), "Could not save the readings a second Reset Controls put in");
      Check(
          YAML::LoadFile(reset_path.toStdString())["rink"]["scoreboard"]["readings"]["per_second"].as<int>(0) == 60 &&
              !account_save->isEnabled() && launched_rate(HStreamWindowTestAccess::args(account)).isEmpty(),
          "Save Preset did not keep the readings a second Reset Controls put in");
      // It keeps the scoreboard's other controls as Reset Controls put them in, over what the game had saved, and
      // none of them is left to launch with.
      const auto kept = YAML::LoadFile(reset_path.toStdString())["rink"]["scoreboard"];
      Check(
          kept["display"].as<std::string>("") == "real" && kept["readings"]["layout"].as<std::string>("") == "@rink",
          "Save Preset did not keep the display and the arena layout Reset Controls put in");
      Check(
          kept["scoreboard_scale"].as<double>(0) == 1 && !kept["flip_horizontal"].as<bool>(true) &&
              !kept["flip_vertical"].as<bool>(true),
          "Save Preset did not keep the scale and the flips Reset Controls put in");
      // A Play that writes no archive is told to keep no timeline whatever the game saved: that is no change of
      // the game's left to launch with.
      bool account_archives = false;
      for (const char* archive :
           {"outputToggle_archive-file",
            "outputToggle_archive-program-4k",
            "outputToggle_archive-program-mobile",
            "outputToggle_archive-stitched"})
        account_archives = account_archives || Find<QCheckBox>(account, archive)->isChecked();
      Check(
          kept["position"].as<std::string>("") == "upper-left" &&
              launched_board(HStreamWindowTestAccess::args(account)) ==
                  (account_archives ? QStringList{} : QStringList{"--options=rink.scoreboard.readings.record=false"}),
          "Save Preset did not keep the position Reset Controls put in");
    }
    {
      // The account's defaults are read when a window is built. A number there that the reader would refuse stops
      // the desktop where it starts, and the key's name and the numbers it takes are all it then shows.
      Write(root.filePath(".config/hstream-ui/defaults.yaml"), "rink: {scoreboard: {readings: {per_second: 5000}}}\n");
      QString refusal;
      try {
        HStreamWindow refused;
      } catch (const std::exception& error) {
        refusal = QString::fromUtf8(error.what());
      }
      Check(
          refusal == "rink.scoreboard.readings.per_second must be a whole number from 1 to 1000",
          "The account's readings a second that the reader would refuse did not stop the desktop by the key's name");
    }
    const auto artifacts = qEnvironmentVariable("HSTREAM_SCOREBOARD_ARTIFACTS");
    if (!artifacts.isEmpty()) {
      window.resize(1600, 1000);
      window.show();
      QApplication::processEvents();
      QDir().mkpath(artifacts);
      Check(window.grab().save(artifacts + "/qt-after.png"), "Cannot capture scoreboard controls");
    }
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
