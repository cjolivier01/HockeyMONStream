// The Stitched controls' Map renderer: stitching.canvas_renderer in the main window. It sits under
// the mapping backend, shows the resolved value, saves the canonical key, reaches the runner,
// follows its neighbours' enabled state from the moment a game loads and in each state that
// fences them (a run, a Play waiting to start, a game another operation owns), returns to the
// inherited value on Reset Controls, ignores the wheel, and never marks a saved calibration stale.
#include "src/apps/hstream-ui/HStreamWindow.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QProcess>
#include <QtCore/QTemporaryDir>
#include <QtCore/QThread>
#include <QtGui/QWheelEvent>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QTabWidget>

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <utility>

#include <yaml-cpp/yaml.h>

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/GameOperationOwner.h"

struct HStreamWindowTestAccess {
  static bool Save(HStreamWindow& window) {
    return window.savePreset();
  }
  static QStringList Arguments(HStreamWindow& window) {
    return window.pipelineArguments(true);
  }
  static QString LoadError(HStreamWindow& window) {
    return window.saved_control_config_load_error_;
  }
  // Reset Controls, as its button runs it.
  static void Reset(HStreamWindow& window) {
    window.resetCameraControls();
  }
  // A run that owns the pipeline, as the enabled-state rules see one.
  static void SetPipeline(HStreamWindow& window, QProcess* process) {
    window.pipeline_process_ = process;
    window.updateRunControls();
  }
  // A Play that waits for its start, as startPipeline leaves one while a saved rink map is checked.
  static void SetDeferredPlay(HStreamWindow& window, bool waiting) {
    window.deferred_play_requested_ = waiting;
    window.updateRunControls();
  }
  // One status poll: the window reads the game's owner again.
  static void Poll(HStreamWindow& window) {
    window.updateRunControls();
  }
};

namespace {
void Require(bool value, const char* message) {
  if (!value) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}
void Write(const QString& path, const QByteArray& bytes) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile file(path);
  Require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(), "Cannot write fixture");
}
template <class T>
T* Find(HStreamWindow& window, const char* name) {
  auto* widget = window.findChild<T*>(name);
  Require(widget != nullptr, name);
  return widget;
}
YAML::Node Saved(const QTemporaryDir& games, const char* game) {
  return YAML::LoadFile(games.filePath(QString(game) + "/_hockeymon/config.yaml").toStdString());
}
int Count(const QStringList& arguments, const QString& option) {
  return static_cast<int>(arguments.count(option));
}
// A widget's row and column in the grid that lays it out.
std::pair<int, int> Cell(QWidget* widget) {
  auto* grid = qobject_cast<QGridLayout*>(widget->parentWidget()->layout());
  Require(grid != nullptr && grid->indexOf(widget) >= 0, "The control must be laid out in its tab's grid");
  int row = -1, column = -1, row_span = 0, column_span = 0;
  grid->getItemPosition(grid->indexOf(widget), &row, &column, &row_span, &column_span);
  return {row, column};
}
} // namespace

int main(int argc, char** argv) {
  QTemporaryDir home;
  QTemporaryDir games;
  Require(home.isValid() && games.isValid(), "Cannot create isolated test directories");
  qputenv("HOME", home.path().toLocal8Bit());
  qputenv("XDG_CONFIG_HOME", home.filePath("settings").toLocal8Bit());
  qputenv("HM_GAME_DIR", games.path().toLocal8Bit());
  QApplication app(argc, argv);

  const auto baseline = hm::baseline_config::load();
  Require(baseline.ok(), "Cannot load bundled baseline");
  const QString shipped = QString::fromStdString(baseline->values["stitching"]["canvas_renderer"].as<std::string>(""));
  Require(shipped == "native", "The bundled baseline must name the native renderer");

  Write(games.filePath("plain/_hockeymon/config.yaml"), "{}\n");
  Write(games.filePath("hugin/_hockeymon/config.yaml"), "stitching: {canvas_renderer: hugin}\n");
  Write(games.filePath("unknown/_hockeymon/config.yaml"), "stitching: {canvas_renderer: enblend}\n");
  // Saved under an OpenCV mapping backend, which reaches neither renderer.
  Write(
      games.filePath("opencv/_hockeymon/config.yaml"),
      "stitching: {mapping_backend: opencv-magsac, run_autooptimizer: false}\n");
  // A completed calibration as the desktop records one, with the match selection it was solved
  // with: a completed game without one reads as the historical Legacy mode. Only the state
  // matters here: the renderer must leave it alone.
  Write(
      games.filePath("calibrated/_hockeymon/config.yaml"),
      "stitching: {mapping_backend: nona, run_autooptimizer: true, control_point_selection: quality-coverage}\n"
      "hstream_ui:\n"
      "  stitching_calibration:\n"
      "    status: complete\n"
      "    rink_mask_status: complete\n"
      "    control_points: 1500\n"
      "    frame_count: 4\n"
      "    invalidation_id: completed-solve\n");

  HStreamWindow window;
  window.resize(1280, 720);
  window.show();
  QApplication::processEvents();
  auto* selector = Find<QComboBox>(window, "gameSelector");
  auto* renderer = Find<QComboBox>(window, "canvasRendererCombo");
  auto* backend = Find<QComboBox>(window, "mappingBackendCombo");
  auto* label = Find<QLabel>(window, "canvasRendererLabel");
  auto* save = Find<QPushButton>(window, "savePresetButton");
  const auto select = [&](const char* game) {
    const int index = selector->findText(game);
    Require(index >= 0, game);
    selector->setCurrentIndex(index);
    QApplication::processEvents();
  };
  const auto option = [](const char* value) { return QString("--options=stitching.canvas_renderer=%1").arg(value); };
  // Pictures of the Alignment tab for a review, on request. They are of this fixture only and
  // decide nothing: HSTREAM_TEST_CANVAS_RENDERER_SCREENSHOTS names the directory.
  const QString pictures = qEnvironmentVariable("HSTREAM_TEST_CANVAS_RENDERER_SCREENSHOTS");
  const auto picture = [&](const char* name) {
    if (pictures.isEmpty())
      return;
    auto* previews = Find<QTabWidget>(window, "previewTabs");
    for (int index = 0; index < previews->count(); ++index)
      if (previews->tabText(index).contains("Stitched"))
        previews->setCurrentIndex(index);
    Find<QTabWidget>(window, "stitchedControlTabs")
        ->setCurrentWidget(Find<QScrollArea>(window, "stitchingAlignmentScrollArea"));
    QApplication::processEvents();
    Require(
        QDir().mkpath(pictures) &&
            Find<QWidget>(window, "stitchingAlignmentTab")->grab().save(QDir(pictures).filePath(name)),
        "Cannot save the requested Alignment tab picture");
  };

  // The two renderers, with the labels the browser copies from here.
  Require(
      renderer->count() == 2 && renderer->itemData(0) == "native" && renderer->itemText(0) == "Built-in" &&
          renderer->itemData(1) == "hugin" && renderer->itemText(1) == "Hugin (nona + enblend)" &&
          label->text() == "Map renderer" && label->buddy() == renderer && !renderer->toolTip().isEmpty(),
      "The Map renderer control must offer Built-in and Hugin under its label");
  // Its row: directly under the mapping backend and above the autooptimizer, label in front.
  {
    const auto [backend_row, backend_column] = Cell(backend);
    Require(
        Cell(renderer) == std::pair{backend_row + 1, backend_column} &&
            Cell(label) == std::pair{backend_row + 1, Cell(Find<QLabel>(window, "mappingBackendLabel")).second} &&
            Cell(Find<QCheckBox>(window, "runAutooptimizerCheck")).first == backend_row + 2,
        "The Map renderer row must sit between the mapping backend and the autooptimizer");
  }

  // The resolved value: the baseline's for a game that names none, the game's own otherwise.
  select("plain");
  Require(
      renderer->currentData() == shipped && !save->isEnabled() &&
          Count(HStreamWindowTestAccess::Arguments(window), option("native")) == 1,
      "A game without the setting must show the baseline renderer, clean, and send it to the runner once");
  picture("alignment-built-in.png");
  select("hugin");
  Require(
      renderer->currentData() == "hugin" && !save->isEnabled() &&
          Count(HStreamWindowTestAccess::Arguments(window), option("hugin")) == 1 &&
          Count(HStreamWindowTestAccess::Arguments(window), option("native")) == 0,
      "A game that names the Hugin tools must show them and send them to the runner");
  picture("alignment-hugin.png");

  // A draft reaches the runner before it is saved; Save Preset writes the canonical key.
  select("plain");
  renderer->setCurrentIndex(renderer->findData("hugin"));
  Require(
      save->isEnabled() && Count(HStreamWindowTestAccess::Arguments(window), option("hugin")) == 1,
      "Choosing another renderer must mark the preset dirty and reach the next run");
  Require(HStreamWindowTestAccess::Save(window) && !save->isEnabled(), "The renderer must save with the preset");
  Require(
      Saved(games, "plain")["stitching"]["canvas_renderer"].as<std::string>("") == "hugin",
      "Save Preset must write stitching.canvas_renderer");
  select("hugin");
  select("plain");
  Require(renderer->currentData() == "hugin" && !save->isEnabled(), "The saved renderer must reload");
  renderer->setCurrentIndex(renderer->findData("native"));
  Require(HStreamWindowTestAccess::Save(window), "The renderer must save back to Built-in");
  Require(
      Saved(games, "plain")["stitching"]["canvas_renderer"].as<std::string>("") == "native",
      "Save Preset must write the Built-in renderer by its canonical name");

  // A calibrated game stays calibrated: the renderer is no calibration input. The first save
  // changes nothing and gives the state a save of this fixture leaves; the second changes only
  // the renderer.
  select("calibrated");
  Require(renderer->currentData() == shipped, "The calibrated fixture must start on the baseline renderer");
  Require(HStreamWindowTestAccess::Save(window), "The calibrated fixture must save unchanged");
  const std::string calibrated = YAML::Dump(Saved(games, "calibrated")["hstream_ui"]["stitching_calibration"]);
  renderer->setCurrentIndex(renderer->findData("hugin"));
  Require(save->isEnabled() && HStreamWindowTestAccess::Save(window), "The calibrated game must save its renderer");
  {
    const auto saved = Saved(games, "calibrated");
    const auto calibration = saved["hstream_ui"]["stitching_calibration"];
    if (YAML::Dump(calibration) != calibrated)
      std::cerr << "before:\n" << calibrated << "\nafter:\n" << YAML::Dump(calibration) << '\n';
    Require(
        saved["stitching"]["canvas_renderer"].as<std::string>("") == "hugin" &&
            calibration["status"].as<std::string>("") == "complete" &&
            calibration["invalidation_id"].as<std::string>("") == "completed-solve" && !calibration["stale_from"] &&
            YAML::Dump(calibration) == calibrated,
        "Changing only the renderer must leave a completed calibration complete, with its owner");
  }

  // A wheel over it changes nothing and scrolls the Alignment pane instead.
  select("plain");
  {
    // The Stitched controls are laid out with their preview tab; show it so the pane has a size.
    auto* previews = Find<QTabWidget>(window, "previewTabs");
    for (int index = 0; index < previews->count(); ++index)
      if (previews->tabText(index).contains("Stitched"))
        previews->setCurrentIndex(index);
    auto* tabs = Find<QTabWidget>(window, "stitchedControlTabs");
    auto* pane = Find<QScrollArea>(window, "stitchingAlignmentScrollArea");
    tabs->setCurrentWidget(pane);
    pane->setMaximumHeight(140);
    QApplication::processEvents();
    Require(pane->isVisible() && renderer->isVisible(), "The Alignment pane and the renderer must be on screen");
    QScrollBar* scroll = pane->verticalScrollBar();
    scroll->setValue(scroll->minimum());
    pane->ensureWidgetVisible(renderer, 0, 0);
    QApplication::processEvents();
    Require(scroll->maximum() > scroll->minimum(), "The Alignment pane must have somewhere to scroll");
    const int position = scroll->value();
    Require(position < scroll->maximum(), "The fixture must leave room to scroll down");
    const int before = renderer->currentIndex();
    const QString draft = renderer->currentData().toString();
    for (const int delta : {-120, 120}) {
      QWheelEvent wheel(
          renderer->rect().center(),
          renderer->mapToGlobal(renderer->rect().center()),
          QPoint(),
          QPoint(0, delta),
          Qt::NoButton,
          Qt::NoModifier,
          Qt::ScrollUpdate,
          false);
      QApplication::sendEvent(renderer, &wheel);
      QApplication::processEvents();
      Require(
          renderer->currentIndex() == before && renderer->currentData().toString() == draft && !save->isEnabled(),
          "A wheel gesture over the renderer must not change it");
      if (delta < 0)
        Require(scroll->value() > position, "The wheel over the renderer must scroll the Alignment pane");
    }
    pane->setMaximumHeight(QWIDGETSIZE_MAX);
  }

  // The idle state, as a status poll gives it. A poll that finds the game's admission lock taken
  // reports the game busy ("Checking game ownership") and fences the next-run inputs until the
  // next poll, and the window's own background reads take that lock now and then. Poll again
  // until the mapping backend is free, so that a check of the idle state reads that state.
  const auto idle = [&] {
    for (int attempt = 0; attempt < 100 && !backend->isEnabled(); ++attempt) {
      QThread::msleep(20);
      HStreamWindowTestAccess::Poll(window);
    }
    return backend->isEnabled();
  };

  // Enabled with its neighbour the mapping backend, and only for the backend that reads it.
  Require(backend->currentData() == "nona" && idle() && renderer->isEnabled(), "Idle NONA enables it");
  backend->setCurrentIndex(backend->findData("opencv-magsac"));
  Require(!renderer->isEnabled(), "An OpenCV mapping backend never renders with it, so the control is disabled");
  picture("alignment-opencv-backend.png");
  backend->setCurrentIndex(backend->findData("nona"));
  Require(idle() && renderer->isEnabled(), "Returning to NONA enables it again");
  {
    QProcess running;
    running.start("sleep", {"30"});
    Require(running.waitForStarted(5000), "Cannot start the stand-in pipeline process");
    HStreamWindowTestAccess::SetPipeline(window, &running);
    const bool both_disabled = !backend->isEnabled() && !renderer->isEnabled();
    HStreamWindowTestAccess::SetPipeline(window, nullptr);
    running.kill();
    running.waitForFinished(5000);
    Require(both_disabled, "A run that owns the pipeline disables the renderer with the mapping backend");
    Require(idle() && renderer->isEnabled(), "Both are enabled again once the run is gone");
  }

  // So does a Play that is waiting to start.
  {
    HStreamWindowTestAccess::SetDeferredPlay(window, true);
    const bool fenced = !backend->isEnabled() && !renderer->isEnabled();
    picture("alignment-play-waiting.png");
    HStreamWindowTestAccess::SetDeferredPlay(window, false);
    Require(fenced, "A Play waiting to start disables the renderer with the mapping backend");
    Require(idle() && renderer->isEnabled(), "Both are enabled again once Play no longer waits");
  }

  // And so does a game another operation owns, such as another window or an exported job.
  {
    const std::filesystem::path game = games.filePath("plain").toStdString();
    const auto token = hm::game_operation::NewToken();
    Require(token.ok(), "Cannot make an operation token");
    auto owner = hm::game_operation::LocalOwner("pipeline", "another-window", *token);
    {
      const auto lock = hm::game_operation::Lock::Acquire(game);
      Require(lock.ok() && (*lock)->Claim(owner).ok(), "Cannot claim the game for another operation");
    }
    HStreamWindowTestAccess::Poll(window);
    const bool fenced = !backend->isEnabled() && !renderer->isEnabled();
    picture("alignment-game-owned-elsewhere.png");
    {
      const auto lock = hm::game_operation::Lock::Acquire(game);
      Require(lock.ok() && (*lock)->Release(*token, owner.revision, true).ok(), "Cannot release the game");
    }
    HStreamWindowTestAccess::Poll(window);
    Require(fenced, "A game another operation owns disables the renderer with the mapping backend");
    Require(idle() && renderer->isEnabled(), "Both are enabled again once the game is released");
  }

  // The renderer is also refreshed between status polls, when the mapping backend changes. Reset
  // Controls returns an OpenCV game to NONA here while Play waits, and that must not enable the
  // renderer while the mapping backend itself is still fenced.
  select("opencv");
  Require(backend->currentData() == "opencv-magsac" && idle(), "The OpenCV fixture must load idle");
  {
    HStreamWindowTestAccess::SetDeferredPlay(window, true);
    HStreamWindowTestAccess::Reset(window);
    const bool reset_to_nona = backend->currentData() == "nona";
    const bool still_fenced = !backend->isEnabled() && !renderer->isEnabled();
    HStreamWindowTestAccess::SetDeferredPlay(window, false);
    Require(reset_to_nona, "Reset Controls must return the OpenCV fixture to the NONA backend");
    Require(still_fenced, "A mapping backend change while Play waits must leave the renderer disabled with it");
    Require(idle() && renderer->isEnabled(), "Both are enabled again once Play no longer waits");
  }
  select("plain");

  // The same holds from the moment a game is loaded: the load sets the mapping backend with its
  // signal blocked, and the renderer must not wait for the next status poll to follow it. No poll
  // is asked for here, so the second check is against the mapping backend as the load left it.
  select("opencv");
  Require(
      backend->currentData() == "opencv-magsac" && !renderer->isEnabled(),
      "Loading a game saved under an OpenCV backend must disable the renderer at once");
  select("plain");
  Require(
      backend->currentData() == "nona" && renderer->isEnabled() == backend->isEnabled(),
      "Loading a NONA game after it must give the renderer the mapping backend's state at once");

  // Reset Controls returns it to the inherited value, and leaves it alone while a run owns the
  // pipeline, as it leaves the mapping backend.
  select("hugin");
  Require(renderer->currentData() == "hugin" && !save->isEnabled(), "The Hugin fixture must reload clean");
  HStreamWindowTestAccess::Reset(window);
  Require(
      renderer->currentData() == shipped && save->isEnabled(),
      "Reset Controls must return the renderer to the inherited value and mark the preset dirty");
  select("plain");
  select("hugin");
  {
    QProcess running;
    running.start("sleep", {"30"});
    Require(running.waitForStarted(5000), "Cannot start the stand-in pipeline process");
    HStreamWindowTestAccess::SetPipeline(window, &running);
    HStreamWindowTestAccess::Reset(window);
    const bool kept = renderer->currentData() == "hugin";
    HStreamWindowTestAccess::SetPipeline(window, nullptr);
    running.kill();
    running.waitForFinished(5000);
    Require(kept, "Reset Controls during a run must keep the renderer the next run was given");
  }

  // A value that is neither renderer is a configuration error for the desktop too: the game does
  // not load, and it can be neither saved nor played until config.yaml is corrected.
  select("unknown");
  Require(
      HStreamWindowTestAccess::LoadError(window).contains("stitching.canvas_renderer must be \"native\" or \"hugin\""),
      "An unknown renderer must fail the game's settings by name");
  Require(!HStreamWindowTestAccess::Save(window), "A game with an unknown renderer must not save over it");
  Require(
      Saved(games, "unknown")["stitching"]["canvas_renderer"].as<std::string>("") == "enblend",
      "A refused save must leave the game's config as it was");
  return 0;
}
