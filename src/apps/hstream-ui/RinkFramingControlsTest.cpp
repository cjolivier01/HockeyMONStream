#include "src/apps/hstream-ui/RinkFramingControls.h"

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QTemporaryDir>
#include <QtTest/QTest>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QLabel>
#include <QtWidgets/QPushButton>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <iostream>
#include <thread>

namespace {
bool cancelledReadinessRetainsArtifactOwnership() {
  QTemporaryDir game;
  QDir().mkpath(game.filePath("_hockeymon"));
  std::atomic<bool> locked{false}, cancelled_seen{false}, release{false};
  std::atomic<int> checks{0};
  RinkFramingControls controls(nullptr, [&](const QString& path, const std::function<bool()>& cancelled) {
    ++checks;
    const auto lock_path = (path + "/_hockeymon/.hstream-stitch.lock").toLocal8Bit();
    const int descriptor = ::open(lock_path.constData(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (descriptor < 0 || ::flock(descriptor, LOCK_EX) != 0) {
      if (descriptor >= 0)
        ::close(descriptor);
      return absl::InternalError("The readiness fixture could not own its artifact lock");
    }
    locked = true;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!release && std::chrono::steady_clock::now() < deadline) {
      if (cancelled())
        cancelled_seen = true;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ::flock(descriptor, LOCK_UN);
    ::close(descriptor);
    return absl::CancelledError("The held readiness check retired");
  });
  int retirements = 0;
  controls.setReadinessCallback([&] { ++retirements; });
  auto wait = [](const std::function<bool()>& condition) {
    QElapsedTimer timer;
    timer.start();
    while (!condition() && timer.elapsed() < 5000)
      QTest::qWait(10);
    return condition();
  };
  int heartbeats = 0;
  QTimer heartbeat;
  heartbeat.setInterval(1);
  QObject::connect(&heartbeat, &QTimer::timeout, [&] { ++heartbeats; });
  heartbeat.start();
  controls.setGameDirectory(game.path());
  bool ok = wait([&] { return locked.load(); });
  auto* enable = controls.findChild<QCheckBox*>("rinkFramingEnable");
  ok &= enable && !enable->isChecked() && controls.validateForRun().isEmpty();
  controls.setCheckingSuspended(true);
  ok &= wait([&] { return cancelled_seen.load(); });
  const bool launch_deferred = controls.isCheckingForRun();
  const auto lock_path = game.filePath("_hockeymon/.hstream-stitch.lock").toLocal8Bit();
  const int launcher = ::open(lock_path.constData(), O_RDWR | O_CLOEXEC);
  const bool lock_contended =
      launcher >= 0 && ::flock(launcher, LOCK_EX | LOCK_NB) != 0 && (errno == EWOULDBLOCK || errno == EAGAIN);
  if (!launch_deferred || !lock_contended)
    std::cerr << "Cancelled map readiness still owns the artifact lock; launch must remain deferred even with "
                 "rink framing off\n";
  ok &= launch_deferred && lock_contended && retirements == 0 && heartbeats > 1;
  release = true;
  ok &= wait([&] { return retirements == 1; });
  const bool lock_released = launcher >= 0 && ::flock(launcher, LOCK_EX | LOCK_NB) == 0;
  ok &= lock_released && !controls.isCheckingForRun() && checks == 1;
  if (launcher >= 0) {
    ::flock(launcher, LOCK_UN);
    ::close(launcher);
  }
  std::cout << "Readiness ownership: cancelled=" << cancelled_seen << " launch_deferred=" << launch_deferred
            << " lock_contended=" << lock_contended << " retirements=" << retirements
            << " lock_released=" << lock_released << " heartbeats=" << heartbeats << '\n';
  return ok;
}
} // namespace

int main(int argc, char** argv) {
  QApplication application(argc, argv);
  if (argc == 4 && QString(argv[1]) == "--inspect-game") {
    RinkFramingControls controls;
    controls.resize(680, 380);
    controls.show();
    controls.setGameDirectory(QString::fromLocal8Bit(argv[2]));
    auto* enable = controls.findChild<QCheckBox*>("rinkFramingEnable");
    auto* status = controls.findChild<QLabel*>("rinkFramingStatus");
    QElapsedTimer timer;
    timer.start();
    while (!enable->isEnabled() && timer.elapsed() < 30000)
      QTest::qWait(20);
    if (!enable->isEnabled()) {
      std::cerr << status->text().toStdString() << '\n';
      return 1;
    }
    enable->setChecked(true);
    const QString prefix = QString::fromLocal8Bit(argv[3]);
    QTest::qWait(20);
    if (!controls.grab().save(prefix + "-ready.png"))
      return 1;
    QTemporaryDir missing_map;
    controls.setGameDirectory(missing_map.path());
    timer.restart();
    while (status->text().contains("Checking") && timer.elapsed() < 30000)
      QTest::qWait(20);
    if (enable->isEnabled() || controls.validateForRun().isEmpty() || status->text().contains("Checking") ||
        !controls.grab().save(prefix + "-blocked.png"))
      return 1;
    controls.findChild<QPushButton*>("rinkFramingTurnOff")->click();
    QTest::qWait(20);
    return !enable->isChecked() && controls.validateForRun().isEmpty() && controls.grab().save(prefix + "-disabled.png")
        ? 0
        : 1;
  }
  if (!cancelledReadinessRetainsArtifactOwnership())
    return 1;
  QTemporaryDir map_directory;
  if (!QDir().mkpath(map_directory.filePath("_hockeymon")))
    return 1;
  std::atomic<int> checks{0};
  std::atomic<bool> contended{false};
  RinkFramingControls controls(nullptr, [&](const QString& path, const std::function<bool()>& cancelled) {
    ++checks;
    if (contended)
      return absl::UnavailableError("Calibration is in use");
    QFile file(path + "/_hockeymon/rink-map.yaml");
    if (!file.open(QIODevice::ReadOnly))
      return absl::FailedPreconditionError("Save a reviewed rink map");
    return file.readAll() == "ready" ? absl::OkStatus() : absl::FailedPreconditionError("The rink map is partial");
  });
  auto wait = [](const std::function<bool()>& condition) {
    QElapsedTimer timer;
    timer.start();
    while (!condition() && timer.elapsed() < 5000)
      QTest::qWait(10);
    return condition();
  };
  // "Check map again" checks a saved map against the game's completed
  // calibration: without one the button is disabled and says what to do first.
  {
    QTemporaryDir game;
    RinkFramingControls plain;
    auto* check = plain.findChild<QPushButton*>("rinkFramingCheckMap");
    const QString reason = "Complete and save stitching calibration before checking its rink map.";
    const auto save_settings = [&](const QByteArray& text) {
      QFile file(game.filePath("_hockeymon/config.yaml"));
      return QDir().mkpath(game.filePath("_hockeymon")) && file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
          file.write(text) == text.size();
    };
    bool follows = check && !check->isEnabled() && check->toolTip() == reason;
    plain.setGameDirectory(game.path());
    follows = follows && !check->isEnabled() && check->toolTip() == reason;
    follows = follows && save_settings("hstream_ui: {stitching_calibration: {status: pending, stale_from: canvas}}\n");
    plain.refreshCheckAvailability();
    follows = follows && !check->isEnabled() && check->toolTip() == reason;
    follows = follows && save_settings("hstream_ui: {stitching_calibration: {status: complete}}\n");
    plain.refreshCheckAvailability();
    follows = follows && check->isEnabled() && check->toolTip().isEmpty();
    follows =
        follows && save_settings("hstream_ui: {stitching_calibration: {status: pending, stale_from: rink-mask}}\n");
    plain.refreshCheckAvailability();
    follows = follows && check->isEnabled() && check->toolTip().isEmpty();
    // The settings file is one of the files the widget watches for its map.
    follows = follows && save_settings("hstream_ui: {stitching_calibration: {control_points: 450}}\n") &&
        wait([&] { return !check->isEnabled(); }) && check->toolTip() == reason;
    follows = follows && save_settings("hstream_ui: {stitching_calibration: {status: complete}}\n") &&
        wait([&] { return check->isEnabled(); });
    plain.setGameDirectory(QString());
    follows = follows && !check->isEnabled() && check->toolTip() == reason;
    if (!follows) {
      std::cerr << "Check map again must follow the game's saved calibration\n";
      return 1;
    }
  }
  // Use the real loader for an absent map: a background readiness check must
  // not acquire/create calibration locks just to report that no map was saved.
  {
    QTemporaryDir empty_game;
    RinkFramingControls absent;
    absent.setGameDirectory(empty_game.path());
    if (!wait([&] {
          return absent.findChild<QLabel*>("rinkFramingStatus")->text().contains("Save a reviewed rink map");
        }) ||
        QFile::exists(empty_game.filePath("_hockeymon/.hstream-stitch.lock"))) {
      std::cerr << "Missing-map readiness must not enter a calibration artifact transaction\n";
      return 1;
    }
  }
  // The real idle reader shares game admission. A contended stitch lock
  // keeps required framing pending until the map itself can be inspected.
  {
    QTemporaryDir game;
    const QString state = game.filePath("_hockeymon/");
    QDir().mkpath(state);
    QFile map(state + "rink-map.yaml");
    if (!map.open(QIODevice::WriteOnly) || map.write("{}") != 2)
      return 1;
    map.close();
    QFile admission(state + ".game-operation.lock");
    QFile artifact(state + ".hstream-stitch.lock");
    if (!admission.open(QIODevice::ReadWrite) || ::flock(admission.handle(), LOCK_SH) != 0 ||
        !artifact.open(QIODevice::ReadWrite) || ::flock(artifact.handle(), LOCK_EX) != 0)
      return 1;
    int checks_finished = 0;
    RinkFramingControls reader;
    reader.setReadinessCallback([&] { ++checks_finished; });
    reader.findChild<QCheckBox*>("rinkFramingEnable")->setChecked(true);
    reader.setGameDirectory(game.path());
    if (!wait([&] { return checks_finished >= 2; }) || !reader.isCheckingForRun() || reader.needsRecoveryForRun()) {
      std::cerr << "A busy calibration must keep required map validation pending for Play\n";
      return 1;
    }
    artifact.close();
    if (!wait([&] { return !reader.isCheckingForRun(); }) || reader.validateForRun().isEmpty() ||
        reader.needsRecoveryForRun()) {
      std::cerr << "The shared admission reader must allow the malformed map check to finish\n";
      return 1;
    }
    for (const auto* name : {".hstream-stitch-recovery-pending", ".hstream-rink-recovery-pending"}) {
      QFile pending(state + name);
      if (!pending.open(QIODevice::WriteOnly))
        return 1;
      pending.close();
      reader.checkMap(true);
      if (!wait([&] { return reader.needsRecoveryForRun(); }) || reader.isCheckingForRun() || !pending.exists()) {
        std::cerr << "Only an explicit operation may recover the saved calibration journal\n";
        return 1;
      }
      if (!pending.remove())
        return 1;
    }
    QFile pending(state + ".hstream-stitch-recovery-pending");
    if (!pending.open(QIODevice::WriteOnly))
      return 1;
    pending.close();
    reader.checkMap(true);
    if (!wait([&] { return reader.needsRecoveryForRun(); }))
      return 1;
    const auto finished_before_recovery = checks_finished;
    reader.recoverForRun();
    if (!wait([&] { return checks_finished >= finished_before_recovery + 2; }) ||
        !reader.isRecoveringForRun() || !pending.exists()) {
      std::cerr << "Play must retain its recovering read through contention from another observer\n";
      return 1;
    }
    admission.close();
    if (!wait([&] { return !reader.isRecoveringForRun() && !reader.isCheckingForRun(); }) || pending.exists() ||
        reader.validateForRun().isEmpty()) {
      std::cerr << "Releasing the observer must let Play recover and then enforce the actual map error\n";
      return 1;
    }
  }
  auto* enable = controls.findChild<QCheckBox*>("rinkFramingEnable");
  auto* anticipate = controls.findChild<QCheckBox*>("rinkFramingAnticipate");
  auto* goals = controls.findChild<QCheckBox*>("rinkFramingGoals");
  auto* zoom = controls.findChild<QCheckBox*>("rinkFramingZoom");
  const QString prefix = "--options=pipeline.ds-playtracker.private-properties.";
  bool ok = !enable->isChecked() && anticipate->isChecked() && !anticipate->isEnabled() && !goals->isChecked() &&
      !zoom->isChecked() && !controls.isDirty() && controls.arguments().contains(prefix + "rink-camera-enable=0");
  ok &= !enable->isEnabled();
  controls.setGameDirectory(map_directory.path());
  ok &= wait([&] { return controls.findChild<QLabel*>("rinkFramingStatus")->text().contains("Save a reviewed"); });
  enable->setChecked(true);
  ok &= !controls.validateForRun().isEmpty() && enable->isChecked() && !enable->isEnabled();
  controls.findChild<QPushButton*>("rinkFramingTurnOff")->click();
  ok &= !enable->isChecked() && controls.validateForRun().isEmpty();
  auto saveMap = [&](const QByteArray& value) {
    QFile file(map_directory.filePath("_hockeymon/rink-map.yaml"));
    return file.open(QIODevice::WriteOnly) && file.write(value) == value.size();
  };
  ok &= saveMap("ready") && wait([&] { return enable->isEnabled(); });
  YAML::Node empty(YAML::NodeType::Map), user, game;
  user["pipeline"]["ds-playtracker"]["private-properties"]["rink-camera-enable"] = true;
  game["pipeline"]["ds-playtracker"]["private-properties"]["rink-camera-enable"] = 0;
  controls.loadConfig(empty, user, game);
  ok &= !enable->isChecked() && !controls.isDirty();
  enable->setChecked(true);
  ok &= anticipate->isEnabled() && anticipate->isChecked() && !goals->isChecked() && !zoom->isChecked() &&
      controls.isDirty() && controls.arguments().contains(prefix + "rink-camera-enable=1") &&
      controls.arguments().contains(prefix + "rink-camera-frame-goals=0") &&
      controls.arguments().contains(prefix + "rink-camera-adaptive-zoom=0");
  controls.applyChanges(game);
  ok &= game["pipeline"]["ds-playtracker"]["private-properties"]["rink-camera-enable"].as<int>() == 1;
  controls.loadConfig(empty, user, game);
  ok &= !controls.isDirty() && enable->isChecked();
  anticipate->setChecked(false);
  ok &= !controls.validateForRun().isEmpty();
  anticipate->setChecked(true);
  ok &= controls.validateForRun().isEmpty();
  contended = true;
  const int before_contention = checks;
  controls.checkMap(true);
  ok &= wait([&] { return checks >= before_contention + 2; }) && controls.isCheckingForRun();
  contended = false;
  ok &= wait([&] { return !controls.isCheckingForRun(); }) && controls.validateForRun().isEmpty();
  controls.setCheckingSuspended(true);
  controls.setCheckingSuspended(false);
  ok &= enable->isEnabled() && !controls.isCheckingForRun() && controls.validateForRun().isEmpty();
  ok &= !controls.validateSavedSettings(YAML::Node(YAML::NodeType::Map)).isEmpty();
  auto settings = YAML::Load("hstream_ui: {stitching_calibration: {status: complete}}");
  ok &= controls.validateSavedSettings(settings).isEmpty();
  settings["hstream_ui"]["stitching_calibration"]["stale_from"] = "canvas";
  ok &= !controls.validateSavedSettings(settings).isEmpty();
  // The authoritative identity can change independently of every other file.
  {
    QFile identity(map_directory.filePath("_hockeymon/stitching_generation_id"));
    ok &= identity.open(QIODevice::WriteOnly) && identity.write("new identity") > 0;
  }
  ok &= !controls.validateForRun().isEmpty() && !enable->isEnabled();
  ok &= wait([&] { return enable->isEnabled(); });
  // Play rechecks file identity even before the filesystem notification arrives.
  ok &= saveMap("partial");
  ok &= !controls.validateForRun().isEmpty() && !enable->isEnabled() && enable->isChecked();
  ok &= wait([&] { return controls.findChild<QLabel*>("rinkFramingStatus")->text().contains("partial"); });
  const int checked = checks.load();
  {
    QFile unrelated(map_directory.filePath("output.mp4"));
    unrelated.open(QIODevice::WriteOnly);
    unrelated.write("output");
  }
  QTest::qWait(250);
  ok &= checks == checked;
  controls.setCheckingSuspended(true);
  ok &= saveMap("ready");
  QTest::qWait(250);
  ok &= checks == checked && !enable->isEnabled();
  controls.setCheckingSuspended(false);
  ok &= saveMap("ready") && wait([&] { return enable->isEnabled(); });
  controls.setGameDirectory(map_directory.filePath("missing"));
  ok &= !enable->isEnabled() && !controls.validateForRun().isEmpty();
  controls.resetToDefaults();
  ok &= controls.isDirty() && !enable->isChecked();
  if (!ok)
    std::cerr << "Rink framing defaults, precedence, persistence or exported arguments differ\n";
  return ok ? 0 : 1;
}
