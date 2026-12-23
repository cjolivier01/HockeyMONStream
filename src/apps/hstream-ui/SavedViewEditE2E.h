#pragma once

// The desktop's saved-view edit case (docs/hstream-ui-e2e-testing.md): one edit of the
// Stitched controls' Projection and Rink tabs, Save Preset and Play, on a real game with
// the real runner of either GPU backend. Every change goes through the control an operator
// uses. The case decides nothing about the calibration: it writes down what the window
// said and did, and its caller compares the game's files before and after.
#include <yaml-cpp/yaml.h>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTimer>
#include <QtTest/QTest>
#include <QtWidgets/QAbstractButton>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDialog>
#include <QtWidgets/QDoubleSpinBox>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QTabWidget>
#include <array>
#include <cmath>
#include <functional>
#include <iostream>
#include <string>
#include "src/apps/hstream-ui/HStreamWindow.h"

namespace saved_view_edit_e2e {

// What the suite lends the case: its click and Play helpers, which know how the window
// polls the game's admission, and the state the window does not publish.
struct Hooks {
  std::function<void(QAbstractButton*)> click;
  std::function<bool(QAbstractButton*)> play;
  // Opens the tabs and scrolls to a control; false where it stays clipped or disabled.
  std::function<bool(QWidget*)> reveal;
  std::function<bool()> idle;
  std::function<qint64()> position_ns;
  std::function<bool()> retired;
};

// The plan is a YAML map. Every key is optional but `play`:
//   name: text                       copied into the result
//   expect_status: complete          the saved calibration status the case must start from
//   edit:                            applied in this order
//     reset_controls: true           Reset Controls
//     projection: cylindrical        Panorama projection, by its saved name
//     parameters: [100, 0, 0]        the projection's parameters, in the tab's order
//     auto_fov: false                Fit panorama to camera coverage
//     horizontal_fov: 150            Panorama horizontal FOV
//     auto_canvas: true              Auto projection canvas
//     auto_crop: true                Auto crop to ice and scoreboard
//     max_width: 1536                Max stitched width, 0 for Auto
//     rink: tv-dublin                Rink, by its id; an empty text is No rink default
//     rink_defaults: true            Reset to rink defaults
//     pitch: -1.25                   Rink pitch
//     roll: 0.5                      Rink roll
//     leveling: [yaw, pitch, roll]   Level rink: posts, the three angles typed, Preview, Use angles
//     crop: {mode: manual, trims: [10, 12, 20, 25]}   Adjust crop: mode auto, full or manual; the trims
//                                    are percent of the left, right, top and bottom edges
//     mask_time: inherit             Ice mask frame: inherit, auto, or a time for Custom time
//   save: true                       Save Preset after the edit
//   play: stitch-calibration         the run mode Play starts in, or none
//   render: true                     keep Render video checked, on a host with a display
//   play_ms: 1000                    recorded time that has to go by once the run plays
//   stop_at: text                    press Stop calibration when the run's log holds this text; the run then
//                                    ends as stopped-in-calibration, or as stop-reported-as-failure where
//                                    the window logs a failed calibration after the stop
//   timeout_ms: 600000
//   expect_save / expect_play        the outcome the case must report, or it fails
// It writes, into the new directory HSTREAM_UI_E2E_ARTIFACT_DIR names: config-before.yaml,
// config-after-save.yaml, config-after-play.yaml, window.log and result.json. It edits the game
// it is given, so it wants the game's root named in HM_GAME_DIR, and it reads a genuine
// calibration, so it refuses HSTREAM_UI_E2E_PREPARE_GAME.
inline bool Run(HStreamWindow* window, const QString& game_id, const Hooks& hooks) {
  const QString plan_path = qEnvironmentVariable("HSTREAM_UI_E2E_VIEW_EDIT");
  const QString output = qEnvironmentVariable("HSTREAM_UI_E2E_ARTIFACT_DIR");
  QStringList problems;
  // A problem ends the case as failed. The suite's own run also asks for some on purpose, so the
  // line names the case and not a failed check.
  const auto problem = [&](const QString& text) {
    problems << text;
    std::cerr << "Saved-view edit: " << text.toStdString() << '\n';
    return false;
  };
  if (output.isEmpty() || QFileInfo::exists(output) || !QDir().mkpath(output))
    return problem("A saved-view edit needs a new evidence directory in HSTREAM_UI_E2E_ARTIFACT_DIR");
  const auto write = [&](const QString& name, const QByteArray& bytes) {
    QFile file(QDir(output).filePath(name));
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(bytes) == bytes.size();
  };
  QJsonObject result{{"game", game_id}, {"save", "not-requested"}, {"play", "not-requested"}};
  // The window's log: the complete one an opt-in run keeps, or the visible one, which drops
  // its oldest lines. A place in it is therefore remembered by the text that ends there.
  const auto log_text = [&] {
    const QString complete = window->completeLogText();
    return complete.isEmpty() ? window->logText() : complete;
  };
  const auto log_mark = [&] { return log_text().right(400); };
  const auto log_since = [&](const QString& mark) {
    const QString log = log_text();
    const qsizetype at = mark.isEmpty() ? -1 : log.lastIndexOf(mark);
    return at < 0 ? log : log.mid(at + mark.size());
  };
  // The game's private configuration, once the window has loaded the game.
  QString config_path;
  const auto keep_config = [&](const QString& name) { return QFile::copy(config_path, QDir(output).filePath(name)); };
  const auto finish = [&](bool passed) {
    result["problems"] = QJsonArray::fromStringList(problems);
    result["passed"] = passed && problems.isEmpty();
    write("window.log", log_text().toUtf8());
    write("result.json", QJsonDocument(result).toJson());
    return passed && problems.isEmpty();
  };
  // The case edits, saves and reframes the game it is given. Without HM_GAME_DIR the window's
  // root is the account's own, and a prepared game is no longer the one that was calibrated.
  if (qEnvironmentVariableIsEmpty("HM_GAME_DIR")) {
    problem("A saved-view edit needs a private game root in HM_GAME_DIR");
    return finish(false);
  }
  if (qEnvironmentVariableIsSet("HSTREAM_UI_E2E_PREPARE_GAME")) {
    problem("A saved-view edit reads a genuine calibration and cannot use HSTREAM_UI_E2E_PREPARE_GAME");
    return finish(false);
  }
  YAML::Node loaded;
  try {
    loaded = YAML::LoadFile(plan_path.toStdString());
  } catch (const std::exception& error) {
    problem(QString("Cannot read the plan %1: %2").arg(plan_path, error.what()));
    return finish(false);
  }
  // Read through a const node: a key the plan leaves out stays out.
  const YAML::Node plan = loaded;
  const auto text = [&](const YAML::Node& node, const QString& fallback = {}) {
    return node && node.IsScalar() ? QString::fromStdString(node.as<std::string>()) : fallback;
  };
  const QString play_mode = plan.IsMap() ? text(plan["play"]) : QString();
  if (play_mode != "none" && play_mode != "program" && play_mode != "stitch-calibration") {
    problem("The plan must be a map whose play is none, program or stitch-calibration");
    return finish(false);
  }
  result["name"] = text(plan["name"]);
  // The plan's own scalars, read before anything is touched: a malformed one is a problem of
  // the plan and not an exception that ends the process.
  bool save_requested = true, render_requested = false;
  int play_ms = 1000, timeout_ms = 600000;
  try {
    if (plan["save"])
      save_requested = plan["save"].as<bool>();
    if (plan["render"])
      render_requested = plan["render"].as<bool>();
    if (plan["play_ms"])
      play_ms = plan["play_ms"].as<int>();
    if (plan["timeout_ms"])
      timeout_ms = plan["timeout_ms"].as<int>();
  } catch (const std::exception& error) {
    problem(QString("The plan is malformed: %1").arg(error.what()));
    return finish(false);
  }

  const auto find = [&](const char* name) {
    auto* widget = window->findChild<QWidget*>(name);
    if (!widget)
      problem(QString("The window has no control %1").arg(name));
    return widget;
  };
  auto* game = qobject_cast<QLineEdit*>(find("gameIdEdit"));
  auto* load = qobject_cast<QPushButton*>(find("createGameButton"));
  auto* save = qobject_cast<QPushButton*>(find("savePresetButton"));
  auto* start = qobject_cast<QPushButton*>(find("startPipelineButton"));
  auto* stop = qobject_cast<QPushButton*>(find("stopPipelineButton"));
  auto* mode = qobject_cast<QComboBox*>(find("runModeCombo"));
  auto* render = qobject_cast<QCheckBox*>(find("renderVideoCheck"));
  auto* tabs = qobject_cast<QTabWidget*>(find("previewTabs"));
  if (!game || !load || !save || !start || !stop || !mode || !render || !tabs)
    return finish(false);

  // A dialog nobody asked for would block the case in its exec(). It is written down and
  // dismissed. The progress dialog and the one a step is driving are left alone.
  QString driven_dialog;
  QStringList unexpected;
  QTimer watchdog;
  QObject::connect(&watchdog, &QTimer::timeout, window, [&]() {
    for (QWidget* top : QApplication::topLevelWidgets()) {
      auto* dialog = qobject_cast<QDialog*>(top);
      if (!dialog || !dialog->isVisible())
        continue;
      const QString name = dialog->objectName();
      if (name == "stitchCalibrationDialog" || name == "stopPublicationDialog" ||
          (!driven_dialog.isEmpty() && name == driven_dialog))
        continue;
      QString entry = name.isEmpty() ? dialog->windowTitle() : name;
      if (auto* box = qobject_cast<QMessageBox*>(dialog))
        entry += ": " + box->text();
      unexpected << entry;
      std::cerr << "Dismissed a dialog the plan did not ask for: " << entry.toStdString() << '\n';
      dialog->reject();
    }
  });
  watchdog.start(100);

  game->setText(game_id);
  hooks.click(load);
  if (!QTest::qWaitFor([&] { return hooks.idle() && start->isEnabled(); }, 120000)) {
    problem(
        "The game's own operations did not retire after loading; the window's state is " + window->pipelineStateText());
    return finish(false);
  }
  // Loading starts readers of the window's own that hold the calibration for a moment.
  QTest::qWait(1500);
  config_path = QDir(window->gameDirectoryText()).filePath("_hockeymon/config.yaml");
  const auto saved_status = [&] {
    try {
      const auto config = YAML::LoadFile(config_path.toStdString());
      return QString::fromStdString(config["hstream_ui"]["stitching_calibration"]["status"].as<std::string>(""));
    } catch (const std::exception&) {
      return QString();
    }
  };
  const QString expected_status = text(plan["expect_status"], "complete");
  result["status_before"] = saved_status();
  if (saved_status() != expected_status) {
    problem(QString("The saved calibration is %1, and the plan starts from %2").arg(saved_status(), expected_status));
    return finish(false);
  }
  keep_config("config-before.yaml");

  // An operator's edit: the control is on screen and enabled, or there is no edit. The
  // window disables its controls for a poll interval when its look at the game's admission
  // finds the lock taken by one of its own readers, and an operator waits that out. Where
  // the suite's own way to a control gives up, on a window too small to show the whole
  // field for instance, its pages are selected directly and the result says so.
  QJsonObject reached;
  const auto control = [&](const char* name) -> QWidget* {
    auto* widget = find(name);
    if (!widget)
      return nullptr;
    bool shown = hooks.reveal(widget);
    if (!shown && !widget->isHidden()) {
      if (auto* drawer = window->findChild<QAbstractButton*>("stitchedControlsToggle");
          drawer && drawer->isCheckable() && !drawer->isChecked())
        drawer->click();
      QList<QTabWidget*> pages;
      for (auto* parent = widget->parentWidget(); parent; parent = parent->parentWidget())
        if (auto* page = qobject_cast<QTabWidget*>(parent))
          pages.prepend(page);
      for (auto* page : pages)
        for (int index = 0; index < page->count(); ++index)
          if (page->widget(index)->isAncestorOf(widget))
            page->setCurrentIndex(index);
      QApplication::processEvents();
      if (widget->isVisible() && !widget->isEnabled() && QTest::qWaitFor([&] { return widget->isEnabled(); }, 15000))
        shown = hooks.reveal(widget);
    }
    reached[name] = shown;
    if (!widget->isVisible() || !widget->isEnabled()) {
      problem(QString("%1 is %2").arg(name, widget->isVisible() ? "disabled" : "not shown"));
      return nullptr;
    }
    return widget;
  };
  const auto set_check = [&](const char* name, bool value) {
    auto* check = qobject_cast<QCheckBox*>(control(name));
    if (check)
      check->setChecked(value);
    return check != nullptr;
  };
  const auto set_number = [&](const char* name, double value) {
    QWidget* widget = control(name);
    if (auto* spin = qobject_cast<QDoubleSpinBox*>(widget)) {
      if (value < spin->minimum() || value > spin->maximum())
        return problem(QString("%1 does not take %2: its range is %3 to %4")
                           .arg(name)
                           .arg(value)
                           .arg(spin->minimum())
                           .arg(spin->maximum()));
      spin->setValue(value);
      return true;
    }
    if (auto* spin = qobject_cast<QSpinBox*>(widget)) {
      spin->setValue(static_cast<int>(std::lround(value)));
      return true;
    }
    return false;
  };
  const auto set_choice = [&](const char* name, const QString& data) {
    auto* combo = qobject_cast<QComboBox*>(control(name));
    if (!combo)
      return false;
    const int index = combo->findData(data);
    if (index < 0)
      return problem(QString("%1 offers no %2").arg(name, data.isEmpty() ? "empty choice" : data));
    combo->setCurrentIndex(index);
    return true;
  };
  const auto press = [&](const char* name) {
    auto* button = qobject_cast<QAbstractButton*>(control(name));
    if (button)
      hooks.click(button);
    return button != nullptr;
  };
  bool edited = true;
  try {
    // A plan without an edit only saves and plays: its keys are then all absent.
    const YAML::Node edit = plan["edit"] ? plan["edit"] : YAML::Node(YAML::NodeType::Map);
    if (!edit.IsMap())
      edited = problem("The plan's edit must be a map");
    if (edited && edit["reset_controls"] && edit["reset_controls"].as<bool>())
      edited = press("resetCameraButton");
    if (edited && edit["projection"])
      edited = set_choice("stitchProjectionCombo", text(edit["projection"]));
    if (edited && edit["parameters"]) {
      const std::array<const char*, 3> spins{
          "generalPaniniCompressionSpin", "generalPaniniTopSqueezeSpin", "generalPaniniBottomSqueezeSpin"};
      const std::array<const char*, 3> checks{
          "projectionParameter1Check", "projectionParameter2Check", "projectionParameter3Check"};
      if (!edit["parameters"].IsSequence() || edit["parameters"].size() > spins.size())
        edited = problem("The plan's parameters must be a list of at most three numbers");
      for (size_t index = 0; edited && index < edit["parameters"].size(); ++index) {
        const double value = edit["parameters"][index].as<double>();
        // A switch such as Biplane's rounded corners is shown as a checkbox over the same value.
        auto* check = window->findChild<QCheckBox*>(checks[index]);
        edited = check && !check->isHidden() ? set_check(checks[index], value != 0) : set_number(spins[index], value);
      }
    }
    if (edited && edit["auto_fov"])
      edited = set_check("projectionAutoFovCheck", edit["auto_fov"].as<bool>());
    if (edited && edit["horizontal_fov"])
      edited = set_number("projectionHorizontalFovSpin", edit["horizontal_fov"].as<double>());
    if (edited && edit["auto_canvas"])
      edited = set_check("projectionAutoCanvasCheck", edit["auto_canvas"].as<bool>());
    if (edited && edit["auto_crop"])
      edited = set_check("projectionAutoCropCheck", edit["auto_crop"].as<bool>());
    if (edited && edit["max_width"])
      edited = set_number("stitchMaxOutputWidthSpin", edit["max_width"].as<double>());
    if (edited && edit["rink"])
      edited = set_choice("stitchRinkConfigurationCombo", text(edit["rink"]));
    if (edited && edit["rink_defaults"] && edit["rink_defaults"].as<bool>())
      edited = press("resetRinkLevelingButton");
    if (edited && edit["pitch"])
      edited = set_number("rinkPitchSpin", edit["pitch"].as<double>());
    if (edited && edit["roll"])
      edited = set_number("rinkRollSpin", edit["roll"].as<double>());
    if (edited && edit["leveling"]) {
      const auto angles = edit["leveling"].as<std::array<double, 3>>();
      auto* level = qobject_cast<QAbstractButton*>(control("selectRinkLevelingButton"));
      bool accepted = false;
      QString refusal;
      // The dialog takes a snapshot of the calibration when it opens and says to try again
      // where the window's own readers hold it: a few attempts, as an operator would make,
      // and ten minutes for all of them.
      QElapsedTimer allowed;
      allowed.start();
      for (int attempt = 0; level && !accepted && attempt < 10 && allowed.elapsed() < 600000; ++attempt) {
        if (!QTest::qWaitFor([&] { return level->isEnabled(); }, 20000))
          break;
        refusal.clear();
        bool retry = false;
        QElapsedTimer waited;
        waited.start();
        qint64 acted_at = 0;
        QTimer poll;
        QObject::connect(&poll, &QTimer::timeout, window, [&]() {
          auto* dialog = window->findChild<QDialog*>("rinkLevelingDialog");
          if (!dialog || !dialog->isVisible())
            return;
          auto* status = dialog->findChild<QLabel*>("rinkLevelingStatus");
          const QString said = status ? status->text() : QString();
          if (said.contains("being updated") || said.contains("reopen", Qt::CaseInsensitive)) {
            refusal = said;
            retry = true;
            dialog->reject();
            return;
          }
          // A dialog that takes no step for two minutes will not take the next one either, and
          // one whose preview fails offers Next again for as long as it is asked.
          if (waited.elapsed() - acted_at > 120000 || allowed.elapsed() > 600000) {
            refusal = said.isEmpty() ? QString("the dialog stopped taking steps") : said;
            dialog->reject();
            return;
          }
          // Typed angles preview without marks only under the posts method.
          if (auto* posts = dialog->findChild<QCheckBox*>("markRinkPostsCheck");
              posts && posts->isEnabled() && !posts->isChecked()) {
            posts->click();
            acted_at = waited.elapsed();
            return;
          }
          const std::array<const char*, 3> names{"rinkLevelingYaw", "rinkLevelingPitch", "rinkLevelingRoll"};
          bool entered = true;
          for (size_t index = 0; index < names.size(); ++index) {
            auto* spin = dialog->findChild<QDoubleSpinBox*>(names[index]);
            if (!spin || !spin->isEnabled())
              return;
            if (std::abs(spin->value() - angles[index]) > 0.0005) {
              spin->setValue(angles[index]);
              acted_at = waited.elapsed();
              entered = false;
            }
          }
          auto* accept = dialog->findChild<QPushButton*>("acceptRinkLevelingButton");
          auto* next = dialog->findChild<QPushButton*>("nextRinkLevelingButton");
          auto* pages = dialog->findChild<QTabWidget*>("rinkLevelingTabs");
          if (!entered || !accept || !next || !pages)
            return;
          // Use angles enables once the dialog has rendered its own preview of them. It closes
          // the dialog, or the dialog says why it cannot, which the next look reads.
          if (accept->isEnabled()) {
            accept->click();
            accepted = !dialog->isVisible();
            acted_at = waited.elapsed();
          } else if (next->isEnabled() && pages->currentIndex() != 2) {
            next->click();
            acted_at = waited.elapsed();
          }
        });
        driven_dialog = "rinkLevelingDialog";
        poll.start(20);
        hooks.click(level);
        poll.stop();
        driven_dialog.clear();
        if (!accepted && !retry)
          break;
        if (!accepted)
          QTest::qWait(500);
      }
      edited = level && (accepted || problem("Level rink did not take the typed angles: " + refusal));
    }
    if (edited && edit["crop"]) {
      const QString crop_mode = text(edit["crop"]["mode"]);
      std::array<double, 4> trims{};
      if (crop_mode == "manual")
        trims = edit["crop"]["trims"].as<std::array<double, 4>>();
      auto* button = qobject_cast<QAbstractButton*>(control("projectionCropButton"));
      bool accepted = false;
      // The editor refuses while the still preview's worker holds the calibration, and asks
      // to be reopened: a few attempts, as an operator would make, and ten minutes for all.
      QElapsedTimer allowed;
      allowed.start();
      for (int attempt = 0; button && !accepted && attempt < 10 && allowed.elapsed() < 600000; ++attempt) {
        if (!QTest::qWaitFor([&] { return button->isEnabled(); }, 20000))
          break;
        bool adjusted = false;
        QTimer poll;
        QObject::connect(&poll, &QTimer::timeout, window, [&]() {
          auto* dialog = window->findChild<QDialog*>("projectionCropDialog");
          if (!dialog || !dialog->isVisible())
            return;
          auto* status = dialog->findChild<QLabel*>("projectionCropStatus");
          auto* accept = dialog->findChild<QPushButton*>("acceptProjectionCropButton");
          auto* blend = dialog->findChild<QCheckBox*>("projectionCropBlendPreview");
          auto* choice = dialog->findChild<QComboBox*>("projectionCropMode");
          if (!status || !accept || !blend || !choice || choice->findData(crop_mode) < 0 ||
              allowed.elapsed() > 600000 || status->text().startsWith("Stitching calibration is being updated")) {
            dialog->reject();
            return;
          }
          // Use crop waits for the rendered preview and for Auto's estimate. The seam choice
          // is offered once both are in; until then Use crop can be sensitive for a moment.
          if (!blend->isEnabled() || !accept->isEnabled())
            return;
          if (!adjusted) {
            choice->setCurrentIndex(choice->findData(crop_mode));
            if (crop_mode == "manual") {
              auto* keep_width = dialog->findChild<QCheckBox*>("projectionCropKeepWidth");
              if (keep_width)
                keep_width->setChecked(false);
              const std::array<const char*, 4> edges{
                  "projectionCropLeft", "projectionCropRight", "projectionCropTop", "projectionCropBottom"};
              for (size_t edge = 0; edge < edges.size(); ++edge)
                if (auto* spin = dialog->findChild<QDoubleSpinBox*>(edges[edge]))
                  spin->setValue(trims[edge]);
            }
            adjusted = true;
            return;
          }
          accept->click();
          accepted = !dialog->isVisible();
          if (!accepted)
            dialog->reject();
        });
        driven_dialog = "projectionCropDialog";
        poll.start(20);
        hooks.click(button);
        poll.stop();
        driven_dialog.clear();
        if (!accepted)
          QTest::qWait(250);
      }
      edited = button && (accepted || problem("Adjust crop did not take the " + crop_mode + " crop"));
    }
    if (edited && edit["mask_time"]) {
      const QString time = text(edit["mask_time"]);
      const bool custom = time != "inherit" && time != "auto";
      edited = set_choice("rinkMaskTimeModeCombo", custom ? "custom" : time);
      if (edited && custom) {
        auto* field = qobject_cast<QLineEdit*>(control("rinkMaskTimeEdit"));
        if (field)
          field->setText(time);
        edited = field != nullptr;
      }
    }
  } catch (const std::exception& error) {
    edited = problem(QString("The plan's edit is malformed: %1").arg(error.what()));
  }
  QApplication::processEvents();
  result["edited"] = edited;
  result["reached"] = reached;
  // What the controls hold once the edit is in, read from the widgets themselves.
  QJsonObject controls;
  for (const char* name : {"stitchProjectionCombo", "stitchRinkConfigurationCombo", "rinkMaskTimeModeCombo"})
    if (auto* combo = window->findChild<QComboBox*>(name))
      controls[name] = combo->currentData().toString();
  for (const char* name :
       {"projectionAutoFovCheck",
        "projectionAutoCanvasCheck",
        "projectionAutoCropCheck",
        "showCropDialogCheck",
        "showLevelingDialogCheck"})
    if (auto* check = window->findChild<QCheckBox*>(name))
      controls[name] = check->isChecked();
  for (const char* name :
       {"projectionHorizontalFovSpin",
        "rinkPitchSpin",
        "rinkRollSpin",
        "generalPaniniCompressionSpin",
        "generalPaniniTopSqueezeSpin",
        "generalPaniniBottomSqueezeSpin"})
    if (auto* spin = window->findChild<QDoubleSpinBox*>(name))
      controls[name] = spin->isHidden() ? QJsonValue() : QJsonValue(spin->value());
  if (auto* spin = window->findChild<QSpinBox*>("stitchMaxOutputWidthSpin"))
    controls["stitchMaxOutputWidthSpin"] = spin->value();
  if (auto* field = window->findChild<QLineEdit*>("rinkMaskTimeEdit"))
    controls["rinkMaskTimeEdit"] = field->text();
  result["controls"] = controls;
  if (!edited)
    return finish(false);

  const auto lines_since = [&](const QString& mark) {
    QJsonArray lines;
    for (const QString& line : log_since(mark).split('\n', Qt::SkipEmptyParts))
      lines.append(line);
    return lines;
  };
  if (save_requested) {
    const QString before = log_mark();
    // Save Preset is offered for a preset that differs from the saved one, and not while the
    // window's last look at the game's admission found its lock taken: the next poll offers it.
    if (!QTest::qWaitFor([&] { return save->isEnabled(); }, 15000)) {
      result["save"] = "nothing-to-save";
    } else {
      hooks.click(save);
      QApplication::processEvents();
      const QString log = log_since(before);
      result["save_log"] = lines_since(before);
      // A save the window refuses says why in its log and writes nothing.
      if (!log.contains("preset saved "))
        result["save"] = log.trimmed().isEmpty() ? "not-saved" : "refused";
      else if (log.contains("Saved view changes will reuse the existing stitching alignment"))
        result["save"] = "reframe";
      else
        result["save"] = "saved";
    }
  }
  result["status_after_save"] = saved_status();
  keep_config("config-after-save.yaml");
  // A save that changes the output geometry retires the ice mask and the stitched snapshot.
  result["files_after_save"] =
      QJsonArray::fromStringList(QFileInfo(config_path).dir().entryList(QDir::Files, QDir::Name));

  if (play_mode != "none") {
    const int mode_index = mode->findData(play_mode);
    if (mode_index < 0) {
      problem("The window offers no run mode " + play_mode);
      return finish(false);
    }
    // The run under test: no archive, no telemetry database, and a preview only where the plan asks.
    mode->setCurrentIndex(mode_index);
    render->setChecked(render_requested);
    tabs->setCurrentIndex(play_mode == "program" ? 0 : 1);
    for (auto* toggle : window->findChildren<QCheckBox*>())
      if (toggle->objectName().startsWith("outputToggle_") || toggle->objectName() == "drivegptCsvCheck")
        toggle->setChecked(false);
    if (!QTest::qWaitFor([&] { return hooks.idle() && start->isEnabled(); }, 120000)) {
      problem("Play was not offered after the save; the window's state is " + window->pipelineStateText());
      return finish(false);
    }
    const QString log_at_play = log_mark();
    const QString stop_at = text(plan["stop_at"]);
    driven_dialog = "gameOwnershipDialog";
    const bool clicked = hooks.play(start);
    driven_dialog.clear();
    QString outcome;
    QElapsedTimer timer;
    timer.start();
    // A Play the window refuses says why in its log and starts nothing.
    const auto refused = [&] {
      const QString log = log_since(log_at_play);
      return log.contains("pipeline not started") || log.contains("could not preserve the saved stitching alignment");
    };
    const auto running = [&] { return !hooks.retired() || window->pipelineStateText() != "STOPPED"; };
    if (!clicked || !QTest::qWaitFor([&] { return running() || refused(); }, 20000) || !running())
      outcome = "not-started";
    // The position the window held while a calibration was under way: not playback.
    qint64 settled_at = -1, calibrating_position = -1, first_position = -1, last_position = -1;
    bool stop_pressed = false;
    QString log_at_stop;
    while (outcome.isEmpty()) {
      QTest::qWait(50);
      const QString log = log_since(log_at_play);
      auto* progress = window->findChild<QDialog*>("stitchCalibrationDialog");
      const bool progress_shown = progress && progress->isVisible();
      const bool ended = window->pipelineStateText() == "STOPPED" && hooks.retired();
      if (stop_pressed) {
        // The run ends. A runner that reports the stop as a failed calibration makes the window
        // say so to the operator who pressed Stop: that is another outcome.
        if (ended)
          outcome = log_since(log_at_stop).contains("stitching calibration failed:") ? "stop-reported-as-failure"
                                                                                     : "stopped-in-calibration";
        else if (timer.elapsed() > timeout_ms)
          outcome = "timeout";
      } else if (log.contains("stitching calibration failed:")) {
        outcome = "calibration-failed";
      } else if (ended) {
        outcome = "ended";
      } else if (!stop_at.isEmpty() && log.contains(stop_at)) {
        log_at_stop = log_mark();
        auto* cancel = window->findChild<QPushButton*>("stitchCalibrationCancelButton");
        if (cancel && cancel->isVisible() && cancel->isEnabled()) {
          cancel->click();
          result["stopped_with"] = "stitchCalibrationCancelButton";
        } else {
          hooks.click(stop);
          result["stopped_with"] = "stopPipelineButton";
        }
        stop_pressed = true;
      } else if (timer.elapsed() > timeout_ms) {
        outcome = "timeout";
      } else {
        // The run plays once a calibration it needed, or one the runner found due, is over.
        // The position counts the recording played since this run's playback began, and a
        // calibration restarts that count: a position that is still the one held during the
        // calibration is not playback.
        const qint64 position = hooks.position_ns();
        const bool calibrated =
            log.contains("stitching calibration required:") || log.contains("HSTREAM_CALIBRATION stage=");
        // The window says when a calibration it was waiting for is complete. A runner that
        // reports one the window was not waiting for says itself when playback has restarted.
        const bool completed = log.contains("one-pass stitching calibration complete") ||
            log.contains("HSTREAM_CALIBRATION stage=playback-restart status=complete");
        if ((calibrated || progress_shown) && !completed) {
          calibrating_position = position;
          settled_at = first_position = last_position = -1;
          continue;
        }
        // The progress dialog stays up for a moment after the calibration is complete.
        if (progress_shown)
          continue;
        if (settled_at < 0)
          settled_at = timer.elapsed();
        if (position > 0 && position != calibrating_position) {
          if (first_position < 0)
            first_position = position;
          last_position = position;
        }
        if (last_position >= play_ms * 1000000LL)
          outcome = "played";
        else if (timer.elapsed() - settled_at > 120000)
          outcome = "no-progress";
      }
    }
    result["play"] = outcome;
    result["play_wall_ms"] = timer.elapsed();
    result["position_first_ns"] = QString::number(first_position);
    result["position_last_ns"] = QString::number(last_position);
    if (auto* acknowledge = window->findChild<QPushButton*>("stitchCalibrationOkButton");
        acknowledge && acknowledge->isVisible())
      acknowledge->click();
    if (window->pipelineStateText() != "STOPPED" || !hooks.retired())
      hooks.click(stop);
    const bool stopped =
        QTest::qWaitFor([&] { return window->pipelineStateText() == "STOPPED" && hooks.retired(); }, 120000);
    result["stopped"] = stopped;
    if (!stopped)
      problem("The run did not stop; the window's state is " + window->pipelineStateText());
    QJsonArray finished;
    for (const QString& line : log_since(log_at_play).split('\n', Qt::SkipEmptyParts))
      if (line.contains("pipeline finished exit=") || line.contains("pipeline not started") ||
          line.contains("stitching calibration failed:") || line.contains("could not preserve"))
        finished.append(line);
    result["play_log"] = finished;
    // The window releases the game a moment after its runner has gone.
    result["released"] = QTest::qWaitFor([&] { return hooks.idle(); }, 30000);
  }
  result["status_after_play"] = saved_status();
  keep_config("config-after-play.yaml");
  watchdog.stop();
  result["unexpected_dialogs"] = QJsonArray::fromStringList(unexpected);
  if (!unexpected.isEmpty())
    problem("The window opened a dialog the plan did not ask for: " + unexpected.join("; "));
  for (const char* key : {"save", "play"}) {
    const QString expected = text(plan[std::string("expect_") + key]);
    if (!expected.isEmpty() && result[key].toString() != expected)
      problem(QString("The plan expected %1 to be %2 and it was %3").arg(key, expected, result[key].toString()));
  }
  return finish(true);
}

} // namespace saved_view_edit_e2e
