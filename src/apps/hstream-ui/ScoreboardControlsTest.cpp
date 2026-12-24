#include "hstream/src/libs/media/TestMp4.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "src/apps/hstream-ui/HStreamWindow.h"
#include "src/apps/hstream-ui/ValueControlWheel.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>
#include <QtGui/QCursor>
#include <QtGui/QEnterEvent>
#include <QtGui/QHelpEvent>
#include <QtGui/QImage>
#include <QtGui/QWheelEvent>
#include <QtTest/QTest>
#include <QtWidgets/QApplication>
#include <QtWidgets/QDialog>
#include <QtWidgets/QToolTip>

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
    QTimer::singleShot(100, &window, closeEditor);
    window.handleProcessPauseOutput(QString("HSTREAM_PROCESS_PAUSE status=prepared generation=%1").arg(gen));
    ok &= QTest::qWaitFor([&] { return window.pending_process_resume_generation_ == gen && sawFrame; });
    window.handleProcessPauseOutput(QString("HSTREAM_PROCESS_PAUSE status=resumed generation=%1").arg(gen));
    // A normal Pause issued by the operator stays set when Manage closes.
    window.pauseOrResumePipeline();
    const auto manual = window.pending_process_pause_generation_;
    ok &= manual > gen && publish();
    window.handleProcessPauseOutput(QString("HSTREAM_PROCESS_PAUSE status=prepared generation=%1").arg(manual));
    sawFrame = false;
    QTimer::singleShot(100, &window, closeEditor);
    manage->click();
    ok &= sawFrame && window.pipeline_paused_ && window.pending_process_resume_generation_ == 0;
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
        !window.scoreboard_manage_layouts_->isEnabled() && !window.scoreboard_flips_[0].check->isEnabled() &&
        !window.scoreboard_flips_[1].check->isEnabled();
    process.kill();
    const bool stopped = process.waitForFinished(5000);
    window.pipeline_process_ = original;
    window.updateScoreboardControls();
    return disabled && stopped && window.scoreboard_scale_spin_->isEnabled() &&
        window.scoreboard_flips_[0].check->isEnabled() && window.scoreboard_flips_[1].check->isEnabled();
  }
};
namespace {
void Check(bool value, const char* message) {
  if (!value)
    throw std::runtime_error(message);
}
void Write(const QString& path, const QByteArray& text) {
  QFile file(path);
  Check(file.open(QIODevice::WriteOnly) && file.write(text) == text.size(), "Cannot write test configuration");
}
template <class T>
T* Find(HStreamWindow& window, const char* name) {
  auto* result = window.findChild<T*>(name);
  Check(result != nullptr, name);
  return result;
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
    QApplication app(argc, argv);
    install_value_control_wheel_guard();
    HStreamWindow window;
    auto* game = Find<QComboBox>(window, "gameSelector");
    auto* scale = Find<QDoubleSpinBox>(window, "scoreboardScaleSpin");
    auto* display = Find<QComboBox>(window, "scoreboardDisplayCombo");
    auto* layout = Find<QComboBox>(window, "scoreboardLayoutCombo");
    auto* path = Find<QLineEdit>(window, "scoreboardLayoutPath");
    auto* horizontal = Find<QCheckBox>(window, "scoreboardFlipHorizontal");
    auto* vertical = Find<QCheckBox>(window, "scoreboardFlipVertical");
    auto* save = Find<QPushButton>(window, "savePresetButton");
    auto* manage = Find<QPushButton>(window, "scoreboardManageLayouts");
    window.resize(1440, 900);
    window.show();
    game->setCurrentIndex(game->findText("two"));
    Check(QTest::qWaitFor([&] { return manage->isEnabled(); }), "Saved scoreboard frame did not enable Manage");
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
    game->setCurrentIndex(game->findText("one"));
    Check(!manage->isEnabled(), "A new game inherited the previous game's ready state");
    Check(
        QTest::qWaitFor(
            [&] { return !manage->isEnabled() && manage->toolTip().contains("calibrat", Qt::CaseInsensitive); }),
        "Missing stitching calibration had no actionable tooltip");
    QHelpEvent hover(QEvent::ToolTip, manage->rect().center(), manage->mapToGlobal(manage->rect().center()));
    QApplication::sendEvent(manage, &hover);
    Check(QToolTip::text() == manage->toolTip(), "Disabled Manage control did not display its prerequisite on hover");
    QToolTip::hideText();
    Check(scale->value() == 1.7, "Native scale alias must win within the game layer");
    Check(HStreamWindowTestAccess::scaleDisabledDuringPlayback(window), "Scale must be disabled during playback");
    Check(HStreamWindowTestAccess::editActiveBoard(window), "Scoreboard editor lost pause ownership or frame identity");
    Check(!horizontal->isChecked() && vertical->isChecked(), "Game scoreboard flips did not load independently");
    Check(
        display->currentData() == "real" && layout->currentData() == "@rink",
        "Legacy preset did not inherit real board and disabled readings");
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
    HStreamWindowTestAccess::reload(window);
    Check(scale->value() == .75, "Saved scale did not reload");
    Check(
        display->currentData() == "both" && path->text() == "/recordings/A,B=C %.json" && !path->isHidden(),
        "Custom layout and display did not survive Save and reload");
    Check(horizontal->isChecked() && !vertical->isChecked(), "Saved scoreboard flips did not reload");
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
          HStreamWindowTestAccess::save(window) &&
              YAML::LoadFile(config_path.toStdString())["rink"]["scoreboard"]["readings"]["layout"].as<std::string>() ==
                  name.toStdString(),
          "Saving another setting rewrote an imported layout");
    }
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
    layout->setCurrentIndex(layout->findData(""));
    Check(HStreamWindowTestAccess::save(window), "Could not save explicit readings off");
    HStreamWindowTestAccess::reload(window);
    Check(layout->currentData().toString().isEmpty(), "Explicit Off incorrectly inherited the rink");
    const auto factoryVallco = layout->findData("vallco");
    Check(factoryVallco >= 0 && layout->itemText(factoryVallco) == "Vallco", "Vallco factory layout unavailable");
    const auto factoryBlaine = layout->findData("blaine-super-rink-1");
    Check(factoryBlaine >= 0 && layout->itemText(factoryBlaine) == "Blaine Super Rink #1",
          "Blaine Super Rink #1 factory layout unavailable");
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
    Write(effectiveRoot + "/scoreboard-layouts/vallco.json",
          R"({"schema":"hstream-scoreboard-layout-v1","name":"Vallco North","size":[24,44],"fields":{"period":{"number":{"digits":[[0,0,24,44]]}}}})");
    const auto originalRoot = HStreamWindowTestAccess::replaceConfigRoot(window, effectiveRoot);
    Check(layout->itemText(layout->findData("vallco")) == "Vallco North" &&
              layout->findData("blaine-super-rink-1") < 0 && layout->currentData() == "managed:vallco" &&
              layout->currentText() == "Vallco",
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
    Check(reloaded && layout->findData("north") >= 0 && layout->currentData() == "vallco" &&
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
    Check(HStreamWindowTestAccess::save(window), "Could not save default scale");
    Check(
        YAML::LoadFile(
            root.filePath(".config/hstream-ui/defaults.yaml").toStdString())["rink"]["scoreboard"]["scoreboard_scale"]
                .as<double>() == 2,
        "Default scale did not persist");
    HStreamWindowTestAccess::reset(window);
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
            !Find<QComboBox>(python_window, "scoreboardLayoutCombo")->isEnabled(),
        "The Python Program backend exposed native-only scoreboard artwork controls");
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
