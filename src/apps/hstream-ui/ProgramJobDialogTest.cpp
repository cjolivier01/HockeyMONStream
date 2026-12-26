#include "src/apps/hstream-ui/ProgramJobDialog.h"
#include "src/apps/hstream-ui/HStreamWindow.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QTemporaryDir>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtCore/QUuid>
#include <QtGui/QTextBlock>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QLabel>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollBar>
#include <cstdlib>
#include <iostream>

namespace {
void check(bool value, const char* message) {
  if (!value) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}

void waitFor(const std::function<bool()>& condition) {
  QElapsedTimer elapsed;
  elapsed.start();
  while (!condition() && elapsed.elapsed() < 5000) {
    QCoreApplication::processEvents();
    QThread::msleep(5);
  }
  check(condition(), "Timed out waiting for the Program dialog");
}

void write(const QString& path, const QByteArray& bytes) {
  QFile file(path);
  check(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(), "Could not write fixture");
}
} // namespace

int main(int argc, char** argv) {
  QTemporaryDir temp;
  check(temp.isValid(), "Could not create a private fixture");
  qputenv("HOME", temp.path().toUtf8());
  qputenv("XDG_CONFIG_HOME", temp.path().toUtf8());
  if (qEnvironmentVariableIsEmpty("DISPLAY"))
    qputenv("QT_QPA_PLATFORM", "offscreen");
  QApplication app(argc, argv);
  const QString game = temp.filePath("game");
  check(QDir().mkpath(game + "/_hockeymon"), "Could not create fixture game");
  write(game + "/_hockeymon/config.yaml", "game: {}\n");
  const QString launcher = temp.filePath("launcher");
  write(launcher, R"PY(#!/usr/bin/env python3
import json,sys,time
from pathlib import Path
root = Path(__file__).resolve().parent
cmd = sys.argv[1]
with (root/'calls').open('a') as log: print(cmd,file=log)
if cmd == 'program-options':
    if (root/'busy').exists():
        print(json.dumps({'error':'This recording has an active job'}),file=sys.stderr);sys.exit(2)
    if (root/'missing').exists():
        print(json.dumps({'error':'Set up your computers','setup_required':True}),file=sys.stderr);sys.exit(2)
    print(json.dumps({'profiles':[{'id':'gpu','label':'Arena GPUs','seconds':1800,'watch':True}]}))
elif cmd == 'program-submit':
    value=json.loads(Path(sys.argv[sys.argv.index('--request')+1]).read_text())
    (root/'submission').write_text(json.dumps(value))
    print(json.dumps({'workflow_id':value['id'],'epoch':1,'nodes':[{'state':'queued'}]}))
elif cmd == 'program-status' and (root/'cursor-fixture').exists():
    job=json.loads((root/'submission').read_text())['id']
    failing=(root/'cursor-polls-fail').exists()
    if failing and (root/'first-cursor').exists(): sys.exit(1)
    (root/'first-cursor').touch()
    ready=(root/'preceding-segment').exists()
    log={'source':'stream','start':'0' if ready else '10','end':'17',
         'text':('disk full\n' if ready else '')+'exit 1\n'}
    if not ready: log['pending_prefix']=True
    print(json.dumps({'workflow_id':job, 'epoch':0, 'owner_released':not failing,
                      'nodes':[{'state':'failed','attempts':[{'id':'attempt-one'}]}], 'runtime_log':log}))
elif cmd == 'program-status' and (root/'window-fixture').exists():
    submission=json.loads((root/'submission').read_text())
    assert Path(sys.argv[sys.argv.index('--game-dir')+1]) == root/'game'
    assert sys.argv[sys.argv.index('--workflow')+1] == submission['id']
    assert '--include-log' in sys.argv
    if (root/'status-fails').exists():
        (root/'status-failed').touch()
        sys.exit(1)
    if (root/'slow-read').exists():
        (root/'reading').touch()
        time.sleep(3)
    watching = (root/'endpoint').exists()
    cancelled = (root/'cancelled').exists() or (root/'report-terminal').exists()
    value={'workflow_id':submission['id'], 'epoch':7, 'watch':True, 'owner_acquired':True, 'owner_released':cancelled,
           'nodes':[{'state':'cancelled' if cancelled else ('running' if watching else 'queued'),
                     'attempts':[{'id':'attempt-one','details':{'scheduler_id':'2481'}}]}]}
    if not cancelled or (root/'report-terminal').exists():
        data=(root/'processing-log').read_bytes()
        if (root/'report-terminal').exists():
            data+=b'Final publication diagnostic\n'
        start=max(0,len(data)-65536)
        value['runtime_log']={'source':'attempt-one:file-generation','start':str(start),'end':str(len(data)),
                              'text':data[start:].decode()}
    if (root/'legacy-acquired').exists():
        value.pop('owner_acquired')
        value['nodes'][0]['state']='queued'
    if watching and not cancelled and not (root/'omit-preview').exists():
        value['preview']={'host':'fixture-compute','port':8412,'path':'/'+submission['id']+'/'}
    print(json.dumps(value))
elif cmd == 'cancel':
    assert sys.argv[sys.argv.index('--workflow')+1] == json.loads((root/'submission').read_text())['id']
    assert sys.argv[sys.argv.index('--epoch')+1] == '7'
    (root/'cancelled').touch()
    print('{}')
elif cmd == 'program-status':
    value=json.loads((root/'submission').read_text())
    if (root/'archived').exists():
        print(json.dumps({'workflow_id':value['id'],'archived':True}))
    else:
        print(json.dumps({'workflow_id':value['id'],'epoch':1,'nodes':[{'state':'queued'}]}))
else:
    print('{}')
)PY");
  check(
      QFile::setPermissions(launcher, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner),
      "Could not make the fixture executable");
  if (argc != 2)
    return 1;
  qputenv("HM_CONFIG_ROOT", QFileInfo(argv[1]).absolutePath().toUtf8());
  auto settings = YAML::LoadFile(argv[1]);
  settings["workflow"]["setup"]["registry_path"] = temp.filePath("registry").toStdString();
  settings["workflow"]["poll_interval_ms"] = 100;
  int saves = 0;
  {
    ProgramJobDialog dialog(
        ProgramJobDialog::Action::Submit,
        game,
        launcher,
        settings,
        false,
        false,
        [&saves] {
          ++saves;
          return QString();
        },
        nullptr);
    dialog.show();
    auto* submit = dialog.findChild<QPushButton*>("submitProgramJob");
    auto* watch = dialog.findChild<QCheckBox*>();
    waitFor([&] { return submit->isEnabled(); });
    check(
        !QFile::exists(temp.filePath("submission")) && !watch->isChecked(), "Opening queued a job or enabled preview");
    watch->setChecked(true);
    submit->click();
    waitFor([&] { return QFile::exists(temp.filePath("submission")) && submit->isHidden(); });
  }
  QFile payload(temp.filePath("submission"));
  check(payload.open(QIODevice::ReadOnly), "Submission wasn't retained");
  const auto request = QJsonDocument::fromJson(payload.readAll()).object();
  check(
      saves == 1 && request.value("watch").toBool() && request.value("profile").toString() == "gpu",
      "Submit did not freeze the selected profile and preview");
  {
    ProgramJobDialog dialog(ProgramJobDialog::Action::Status, game, launcher, settings, false, true, {}, nullptr);
    dialog.show();
    auto* cancel = dialog.findChild<QPushButton*>("cancelProgramJob");
    waitFor([&] { return cancel && cancel->isVisible(); });
    write(temp.filePath("archived"), "1");
    waitFor([&] { return !cancel->isVisible(); });
    QFile calls(temp.filePath("calls"));
    check(calls.open(QIODevice::ReadOnly), "Could not read monitor calls");
    const auto count = calls.readAll().count("program-status");
    QElapsedTimer elapsed;
    elapsed.start();
    waitFor([&] { return elapsed.elapsed() > 350; });
    calls.seek(0);
    check(calls.readAll().count("program-status") == count, "The archived monitor kept polling");
  }
  QFile calls(temp.filePath("calls"));
  check(
      calls.open(QIODevice::ReadOnly) && !calls.readAll().contains("cancel"), "Closing the monitor cancelled the job");
  write(temp.filePath("cursor-fixture"), "");
  for (const auto& outcome : {QString("recovered"), QString("missing"), QString("offline")}) {
    const bool visible_later = outcome == "recovered";
    QFile::remove(temp.filePath("first-cursor"));
    if (outcome == "offline")
      write(temp.filePath("cursor-polls-fail"), "");
    QFile::remove(temp.filePath("preceding-segment"));
    auto bounded = YAML::Clone(settings);
    bounded["workflow"]["command_timeout_seconds"] = 1;
    ProgramJobDialog dialog(ProgramJobDialog::Action::Status, game, launcher, bounded, false, false, {}, nullptr);
    bool observed = false;
    QString finalLog;
    dialog.monitor(request.value("id").toString(), [&](const QJsonObject& reply) {
      observed = true;
      finalLog = reply.value("runtime_log").toObject().value("text").toString();
    });
    waitFor([&] { return observed; });
    check(finalLog.isEmpty(), "Terminal observation advanced past the missing predecessor");
    if (visible_later)
      write(temp.filePath("preceding-segment"), "");
    waitFor([&] { return !finalLog.isEmpty(); });
    check(
        finalLog == (visible_later ? "disk full\nexit 1\n" : "exit 1\n"),
        "Terminal observation lost the preceding diagnostic or waited forever");
  }
  QFile::remove(temp.filePath("cursor-fixture"));
  write(temp.filePath("busy"), "1");
  {
    ProgramJobDialog busy(ProgramJobDialog::Action::Submit, game, launcher, settings, false, false, {}, nullptr);
    busy.show();
    waitFor([&] {
      for (auto* label : busy.findChildren<QLabel*>())
        if (label->text() == "This recording has an active job")
          return true;
      return false;
    });
    check(!busy.findChild<QDialog*>("workflowSetupDialog"), "A recording error opened cluster setup");
  }
  QFile::remove(temp.filePath("busy"));
  write(temp.filePath("missing"), "1");
  ProgramJobDialog first(ProgramJobDialog::Action::Submit, game, launcher, settings, false, false, {}, nullptr);
  first.show();
  bool opened = false;
  QTimer timer;
  QObject::connect(&timer, &QTimer::timeout, &first, [&] {
    auto* wizard = first.findChild<QDialog*>("workflowSetupDialog");
    if (wizard && wizard->isVisible()) {
      opened = true;
      wizard->reject();
    }
  });
  timer.start(20);
  waitFor([&] { return opened; });
  check(saves == 1, "Cancelling first-time setup submitted another job");
  first.hide();
  timer.stop();

  check(QDir().mkpath(temp.filePath("other/_hockeymon")) && QDir().mkpath(temp.filePath("scripts")), "Fixture roots");
  check(QFile::link(launcher, temp.filePath("scripts/hstream-workflow")), "Install fixture launcher");
  qputenv("HM_GAME_DIR", temp.path().toUtf8());
  qputenv("HSTREAM_UI_TEST_RUNNER", "/bin/false");
  qputenv("PATH", temp.filePath("scripts").toUtf8() + ":" + qgetenv("PATH"));
  write(
      temp.filePath("scripts/ssh"),
      "#!/bin/sh\nprintf '%s\\n' \"$@\" > \"$(dirname \"$0\")/../watch-args\"\nexec sleep 30\n");
  check(
      QFile::setPermissions(temp.filePath("scripts/ssh"), QFileDevice::ReadOwner | QFileDevice::ExeOwner),
      "Install fixture preview transport");
  check(QDir::setCurrent(temp.path()), "Select fixture launcher directory");
  write(game + "/_hockeymon/config.yaml", "workflow:\n  poll_interval_ms: 100\n");
  write(temp.filePath("other/_hockeymon/config.yaml"), "{}");
  write(temp.filePath("window-fixture"), "");
  QByteArray output;
  for (int i = 0; i < 350; ++i)
    output += "Processing frame " + QByteArray::number(i) + "\n";
  // The Program log does not wrap: a line wider than the window lets it move sideways.
  output += "Processing command " + QByteArray(2000, '-') + "\n";
  write(temp.filePath("processing-log"), output);
  write(temp.filePath("status-fails"), "");
  HStreamWindow window;
  window.show();
  window.openGame("game", false);
  auto* toolbar = window.findChild<QPushButton*>("submitProgramButton");
  auto* stop = window.findChild<QPushButton*>("stopPipelineButton");
  auto* log = window.findChild<QPlainTextEdit*>("slurmRuntimeLog");
  auto claim = [&](const QString& id, const std::string& token) {
    auto owner = hm::game_operation::LocalOwner("program-job", id.toStdString(), token);
    owner.workflow_directory = (game + "/_hockeymon/workflows/" + id).toStdString();
    auto lock = hm::game_operation::Lock::Acquire(game.toStdString());
    check(lock.ok() && (*lock)->Claim(owner).ok(), "Claim the fixture recording");
    return owner;
  };
  waitFor([&] { return QFileInfo::exists(temp.filePath("status-failed")); });
  auto owner = claim(request.value("id").toString(), "first-program-token");
  QFile::remove(temp.filePath("status-fails"));
  waitFor([&] { return stop->isEnabled() && toolbar->text() == "Program job status…" && !log->isHidden(); });
  check(log->toPlainText().contains("Processing frame 349"), "Queued game did not restore its processing log");
  toolbar->click();
  auto* monitor = window.findChild<QDialog*>("programJobDialog");
  check(monitor && monitor->isVisible(), "Queued job has no accessible monitor");
  monitor->findChild<QPushButton*>("closeProgramJob")->click();
  write(temp.filePath("endpoint"), "");
  waitFor([&] { return toolbar->text() == "Watch Program"; });
  window.openGame("other", false);
  waitFor([&] { return !stop->isEnabled() && toolbar->text() == "Submit to Slurm…" && log->isHidden(); });
  window.openGame("game", false);
  waitFor([&] {
    return toolbar->text() == "Watch Program" && stop->isEnabled() && !log->isHidden() &&
        log->toPlainText().contains("Processing frame 349");
  });
  auto* bar = log->verticalScrollBar();
  check(bar->maximum() > 0 && bar->value() == bar->maximum(), "Reattached log did not open at its tail");
  auto* sideways = log->horizontalScrollBar();
  check(sideways->maximum() > 0 && sideways->value() == 0, "Reattached log did not open at its left edge");
  // The reader goes up to the wide line and halfway along it while the newest
  // lines are short. A wider and a narrower window leave the reader there.
  for (int i = 0; i < 60; ++i)
    output += "Later frame " + QByteArray::number(i) + "\n";
  write(temp.filePath("processing-log"), output);
  waitFor([&] { return log->toPlainText().contains("Later frame 59"); });
  bar->setValue(350);
  const int halfway = sideways->maximum() / 2;
  sideways->setValue(halfway);
  const auto reading = [&] {
    QCoreApplication::processEvents();
    return sideways->value() == halfway &&
        log->cursorForPosition({2, 2}).block().text().startsWith("Processing command");
  };
  check(halfway > 0 && reading(), "Fixture needs the reader halfway along the wide line");
  const QSize size = window.size();
  window.resize(size.width() + 150, size.height());
  check(
      window.width() == size.width() + 150 && reading(), "A wider window moved the Program log off the reader's place");
  window.resize(size);
  check(window.size() == size && reading(), "A narrower window moved the Program log off the reader's place");
  sideways->setValue(0);
  bar->setValue(bar->maximum());
  bar->setValue(0);
  output += "Selected game still running\n";
  write(temp.filePath("processing-log"), output);
  waitFor([&] { return log->toPlainText().contains("Selected game still running"); });
  check(bar->value() == 0, "Polling moved the reader away from earlier output");
  toolbar->click();
  waitFor([&] { return QFileInfo::exists(temp.filePath("watch-args")); });
  QFile watch_args(temp.filePath("watch-args"));
  check(
      watch_args.open(QIODevice::ReadOnly) && watch_args.readAll().contains("fixture-compute"),
      "Watch did not use the controller's verified endpoint");
  auto tunnelPid = [&]() -> qint64 {
    for (auto* process : window.findChildren<QProcess*>())
      if (QFileInfo(process->program()).fileName() == "ssh" && process->state() == QProcess::Running)
        return process->processId();
    return 0;
  };
  waitFor([&] { return tunnelPid() > 0; });
  const auto tunnel = tunnelPid();
  write(temp.filePath("omit-preview"), "");
  output += "Transient preview observation\n";
  write(temp.filePath("processing-log"), output);
  waitFor([&] { return log->toPlainText().contains("Transient preview observation"); });
  check(tunnelPid() == tunnel, "An inconclusive same-attempt poll disconnected the preview");
  window.findChild<QPushButton*>("clearLogButton")->click();
  check(log->toPlainText().isEmpty(), "Clear did not reset the visible Program log");
  output += "Transient preview observation\n";
  write(temp.filePath("processing-log"), output);
  waitFor([&] { return !log->toPlainText().isEmpty(); });
  check(log->toPlainText() == "Transient preview observation\n", "Clear replayed older repeated Program output");
  QFile::remove(temp.filePath("omit-preview"));
  for (auto* child : window.findChildren<QDialog*>())
    if (child->objectName() == "programJobDialog" && child->isVisible())
      child->close();
  check(!QFileInfo::exists(temp.filePath("cancelled")), "Closing or switching games cancelled the Slurm job");
  {
    auto lock = hm::game_operation::Lock::Acquire(game.toStdString());
    check(
        lock.ok() && (*lock)->Recover(owner.token, owner.revision, true, "fixture recovery").ok(),
        "Explicitly release the prior fixture");
  }
  waitFor([&] { return !stop->isEnabled() && toolbar->text() == "Submit to Slurm…"; });
  check(!log->isHidden(), "Releasing the claim hid an attached Program log before terminal status");
  write(temp.filePath("report-terminal"), "");
  waitFor([&] { return !log->isHidden() && log->toPlainText().contains("Final publication diagnostic"); });
  QFile::remove(temp.filePath("report-terminal"));
  write(temp.filePath("legacy-acquired"), "");
  window.openGame("other", false);
  window.openGame("game", false);
  waitFor([&] {
    for (auto* dialog : window.findChildren<QDialog*>("programJobDialog"))
      for (auto* label : dialog->findChildren<QLabel*>())
        if (label->text().startsWith("queued · Slurm job 2481"))
          return true;
    return false;
  });
  check(
      !stop->isEnabled() && window.findChild<QPushButton*>("startPipelineButton")->isEnabled(),
      "A saved registry binding blocked Play after force release");
  QFile::remove(temp.filePath("legacy-acquired"));
  auto replacement = request;
  const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
  replacement["id"] = id;
  write(temp.filePath("submission"), QJsonDocument(replacement).toJson());
  owner = claim(id, "replacement-program-token");
  waitFor([&] { return stop->isEnabled() && toolbar->text() == "Watch Program"; });
  write(temp.filePath("slow-read"), "");
  waitFor([&] { return QFileInfo::exists(temp.filePath("reading")); });
  stop->click();
  waitFor([&] { return window.findChild<QMessageBox*>() != nullptr; });
  window.findChild<QMessageBox*>()->button(QMessageBox::Yes)->click();
  window.openGame("other", false);
  waitFor([&] {
    return QFileInfo::exists(temp.filePath("cancelled")) && !stop->isEnabled() && toolbar->text() == "Submit to Slurm…";
  });

  // A submission that plans the camera over a recording beside rink-aware framing is refused by the window's own
  // check, with its reason in the dialog, and nothing is submitted.
  auto* mode = window.findChild<QComboBox*>("runModeCombo");
  auto* source = window.findChild<QComboBox*>("telemetryReplayMode");
  auto* database = window.findChild<QComboBox*>("telemetryReplayDatabase");
  auto* planned = window.findChild<QCheckBox*>("lookAheadCameraCheck");
  auto* framing = window.findChild<QCheckBox*>("rinkFramingEnable");
  auto* archive = window.findChild<QCheckBox*>("outputToggle_archive-file");
  check(mode && source && database && planned && framing && archive, "The window has no planned-camera controls");
  write(temp.filePath("other/recorded.db"), "");
  QFile::remove(temp.filePath("submission"));
  QFile::remove(temp.filePath("missing"));
  const QString both = "The look-ahead camera and rink-aware framing both decide the Program frame";
  const auto submit_through_the_dialog = [&] {
    QString said;
    bool pressed = false;
    QElapsedTimer waited;
    waited.start();
    QTimer driver;
    QObject::connect(&driver, &QTimer::timeout, [&] {
      for (auto* dialog : window.findChildren<QDialog*>("programJobDialog")) {
        if (!dialog->isVisible())
          continue;
        auto* submit = dialog->findChild<QPushButton*>("submitProgramJob");
        const bool offered = submit && submit->isVisible() && submit->isEnabled();
        if (!offered && waited.elapsed() < 20000)
          continue;
        if (offered && !pressed) {
          pressed = true;
          submit->click();
          for (auto* label : dialog->findChildren<QLabel*>())
            said += label->text() + "\n";
        }
        dialog->reject();
      }
    });
    driver.start(20);
    toolbar->click();
    driver.stop();
    check(pressed, "The Program dialog never offered Submit");
    return said;
  };
  mode->setCurrentIndex(mode->findData("program"));
  archive->setChecked(true);
  source->setCurrentIndex(source->findData("tracks"));
  database->setEditText("recorded.db");
  planned->setChecked(true);
  framing->setChecked(true);
  const QString refused = submit_through_the_dialog();
  check(
      refused.contains(both) && !QFile::exists(temp.filePath("submission")),
      "A Program submission planned a camera beside rink-aware framing");
  // With another observation source the box keeps its state and plans nothing: the refusal is not the planned
  // camera's.
  source->setCurrentIndex(source->findData("off"));
  const QString unplanned = submit_through_the_dialog();
  check(
      planned->isChecked() && !unplanned.contains(both) && !unplanned.isEmpty(),
      "A camera that is not planned was refused as a planned one");
}
