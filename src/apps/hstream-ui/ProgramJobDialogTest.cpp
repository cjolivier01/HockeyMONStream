#include "src/apps/hstream-ui/ProgramJobDialog.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QTemporaryDir>
#include <QtCore/QThread>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QLabel>
#include <QtWidgets/QPushButton>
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
import json,sys
from pathlib import Path
root = Path(__file__).parent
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
}
