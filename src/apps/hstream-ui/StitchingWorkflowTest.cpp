#include "src/apps/hstream-ui/StitchingWorkflow.h"
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/GameOperationOwner.h"
#include "src/apps/hstream-ui/StitchingExperimentDialog.h"
#include "src/apps/hstream-ui/ValueControlWheel.h"
#include "src/apps/hstream-ui/WorkflowSetupDialog.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QEventLoop>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QPointer>
#include <QtCore/QSaveFile>
#include <QtCore/QStringList>
#include <QtCore/QTemporaryDir>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtCore/QUuid>
#include <QtGui/QKeyEvent>
#include <QtGui/QMouseEvent>
#include <QtGui/QRegion>
#include <QtGui/QWheelEvent>
#include <QtGui/QWindow>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDialog>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QTabBar>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QTableWidget>
#include <QtWidgets/QToolButton>
#include <QtWidgets/QVBoxLayout>

#include <unistd.h>
#include <algorithm>
#include <csignal>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char* message) {
  if (!condition)
    throw std::runtime_error(message);
}
void write(const QString& path, const QByteArray& bytes) {
  QSaveFile file(path);
  require(file.open(QIODevice::WriteOnly), "Cannot open fixture file");
  require(file.write(bytes) == bytes.size() && file.commit(), "Cannot publish fixture file");
}
QJsonObject read(const QString& path) {
  QFile file(path);
  require(file.open(QIODevice::ReadOnly), "Cannot read fixture");
  return QJsonDocument::fromJson(file.readAll()).object();
}
bool wait(const std::function<bool()>& predicate, int maximum = 5000) {
  QElapsedTimer timer;
  timer.start();
  while (timer.elapsed() < maximum) {
    QApplication::processEvents();
    if (predicate())
      return true;
    QThread::msleep(10);
  }
  return false;
}
template <typename T>
T* widget(QWidget& parent, const char* name) {
  auto* result = parent.findChild<T*>(name);
  require(result != nullptr, name);
  return result;
}
QJsonObject profiles() {
  QJsonArray operations{
      "experiment-create",
      "experiment-baseline",
      "experiment-scan",
      "experiment-materialize",
      "experiment-reuse-selection",
      "experiment-run"};
  QJsonObject cpu{
      {"id", "cpu"},
      {"executor", "local"},
      {"capabilities", QJsonArray{"experiment-create", "experiment-reuse-selection"}},
      {"resources", QJsonObject{{"gpus", 0}}}};
  QJsonObject gpu{
      {"id", "gpu"},
      {"label", "RTX4090 / RTX5090"},
      {"executor", "slurm"},
      {"capabilities", operations},
      {"runtime", QJsonObject{{"storage_namespace", "test"}}},
      {"resources", QJsonObject{{"gpus", 1}, {"gres", "gpu:rtx5090:1"}}}};
  return {{"admission_profile", "cpu"}, {"profiles", QJsonArray{cpu, gpu}}};
}
StitchingExperimentCatalog catalog(const StitchingExperimentStore& store) {
  StitchingExperimentCatalog result;
  for (int index = 1; index <= 4; ++index) {
    StoredStitchingExperiment row;
    row.workspace.root = store.directory / "sessions/session";
    row.workspace.game_id = "candidate-" + std::to_string(index);
    row.workspace.game_directory = row.workspace.root / row.workspace.game_id;
    row.workspace.invalidation_id = "generation-" + std::to_string(index);
    row.workspace.settings = {100, 3, "00:00:00", std::nullopt};
    row.sequence = index;
    row.state = "queued";
    row.source_config_revision = std::string(64, 'a');
    if (index == 1)
      row.requires_ice_mask = true;
    if (index == 2 || index == 3) {
      row.baseline_workspace_key = "sessions/session/candidate-1";
      row.selection_owner_workspace_key = "sessions/session/candidate-2";
    }
    result.experiments.push_back(row);
  }
  return result;
}
QJsonObject stage(const QJsonObject& plan, const QString& kind, const QString& candidate) {
  for (const auto& value : plan.value("stages").toArray()) {
    const auto node = value.toObject();
    if (node.value("kind") == kind && node.value("candidate_id").toString().endsWith(candidate))
      return node;
  }
  return {};
}
void plans(const StitchingExperimentStore& store) {
  auto rows = catalog(store);
  const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
  auto plan = BuildStitchingWorkflowPlan(store, rows, profiles(), "gpu", 3, id);
  require(plan.ok(), "Player graph compilation failed");
  const auto base = stage(*plan, "experiment-baseline", "candidate-1");
  const auto scan = stage(*plan, "experiment-scan", "candidate-2");
  const auto materialize = stage(*plan, "experiment-materialize", "candidate-2");
  const auto sibling_selection = stage(*plan, "experiment-reuse-selection", "candidate-3");
  const auto owner_solve = stage(*plan, "experiment-run", "candidate-2");
  const auto sibling_solve = stage(*plan, "experiment-run", "candidate-3");
  const auto ordinary = stage(*plan, "experiment-run", "candidate-4");
  require(base.value("label") == "Initial calibration · #1", "Initial calibration label is unclear");
  require(scan.value("label") == "Find player-rich frames · #2", "Player search label is unclear");
  require(materialize.value("label") == "Extract selected frames · #2", "Frame extraction label is unclear");
  require(owner_solve.value("label") == "Calibrate · 100 CP · #2", "Calibration omitted its control-point limit");
  require(sibling_selection.value("label") == "Use shared frames (CPU) · #3", "Shared frame copy label is unclear");
  require(scan.value("dependencies").toArray().contains(base.value("id")), "Scan did not wait for baseline");
  require(materialize.value("dependencies").toArray().contains(scan.value("id")), "Frames did not wait for scan");
  require(
      owner_solve.value("dependencies").toArray().contains(materialize.value("id")),
      "Owner solve did not wait for materialized frames");
  require(
      sibling_selection.value("dependencies").toArray().contains(materialize.value("id")),
      "Sibling did not reuse materialized frames");
  require(
      !sibling_selection.value("dependencies").toArray().contains(owner_solve.value("id")),
      "Sibling incorrectly waits for owner matching");
  require(
      sibling_solve.value("dependencies").toArray().contains(sibling_selection.value("id")),
      "Sibling solve lacks private reuse stage");
  require(ordinary.value("dependencies").toArray().size() == 1, "Ordinary candidate acquired player dependencies");
  require(sibling_selection.value("profile_id") == "cpu", "Metadata stage requested GPU profile");
  require(
      plan->value("runtime_identity").toObject().value("user_config_snapshot").isObject(),
      "User defaults were not frozen");
  rows.experiments[3].saved_selection_fingerprint = std::string(64, 'b');
  rows.experiments[3].selection_fingerprint = rows.experiments[3].saved_selection_fingerprint;
  const auto retained_queue = BuildStitchingWorkflowPlan(store, rows, profiles(), "gpu", 3, id);
  require(
      retained_queue.ok() &&
          stage(*retained_queue, "experiment-create", "candidate-4")
              .value("label")
              .toString()
              .startsWith("Set up retained frames (CPU)") &&
          retained_queue->value("stages").toArray().size() == plan->value("stages").toArray().size() &&
          stage(*retained_queue, "experiment-run", "candidate-4") == ordinary &&
          stage(*retained_queue, "experiment-scan", "candidate-4").isEmpty(),
      "Queued saved frames must be labeled retained without changing the solve plan or adding a scan");
  rows.experiments[0].state = "complete";
  rows.experiments[1].selection_fingerprint = "frozen";
  plan = BuildStitchingWorkflowPlan(store, rows, profiles(), "gpu", 3, id);
  require(
      plan.ok() && stage(*plan, "experiment-scan", "candidate-2").isEmpty(), "Frozen selection triggered another scan");
  rows.experiments[1].workspace.settings.manual_control_points = "manual.yaml";
  plan = BuildStitchingWorkflowPlan(store, rows, profiles(), "gpu", 3, id);
  require(
      stage(*plan, "experiment-create", "candidate-2")
              .value("inputs")
              .toObject()
              .value("workspace")
              .toObject()
              .value("settings")
              .toObject()
              .value("manual_control_points") == "manual.yaml",
      "Manual correspondences were dropped");
  rows.experiments[1].state = "frozen";
  rows.experiments[1].workflow_id = "older-workflow";
  rows.experiments[1].selection_workspace = rows.experiments[1].workspace;
  rows.experiments[1].selection_workspace->root =
      store.game_directory / "_hockeymon/workflows/older-workflow/attempts/attempt/work";
  rows.experiments[1].selection_workspace->game_directory =
      rows.experiments[1].selection_workspace->root / rows.experiments[1].selection_workspace->game_id;
  plan = BuildStitchingWorkflowPlan(store, rows, profiles(), "gpu", 3, id);
  require(
      plan.ok() && stage(*plan, "experiment-materialize", "candidate-2").isEmpty(),
      "Verified retained frames reserved another GPU materialization");
  require(
      stage(*plan, "experiment-run", "candidate-2").isEmpty(),
      "Old workflow candidate was re-admitted instead of explicitly retried");
  const auto retained = stage(*plan, "experiment-create", "candidate-2");
  require(
      retained.value("label").toString().startsWith("Set up retained frames (CPU)") &&
          !retained.value("inputs").toObject().contains("catalog_key"),
      "Retained input source acquired new catalog ownership");
  // A completed sibling can be the published frame source after its original
  // batch retires. Its catalog key and its adopted result path are different.
  auto completed = rows;
  auto& sibling = completed.experiments[2];
  sibling.state = "complete";
  sibling.workflow_id = "older-workflow";
  sibling.selection_fingerprint = "frozen";
  sibling.result_workspace = sibling.workspace;
  sibling.result_workspace->root =
      store.game_directory / "_hockeymon/workflows/older-workflow/attempts/solve/work/candidate";
  sibling.result_workspace->game_directory = sibling.result_workspace->root / sibling.workspace.game_id;
  auto& variant = completed.experiments[3];
  variant.selection_owner_workspace_key = "sessions/session/candidate-3";
  variant.selection_fingerprint.clear();
  variant.saved_selection_fingerprint.clear();
  variant.source_config_revision = std::string(64, 'c');
  variant.workspace.settings.control_points = 500;
  variant.workspace.settings.control_point_matcher = "akaze-hamming";
  variant.workspace.settings.control_point_filtering = hm::stitching::ControlPointFiltering{false, true};
  const auto next = BuildStitchingWorkflowPlan(store, completed, profiles(), "gpu", 3, id);
  require(next.ok() && next->value("stages").toArray().size() == 4, "Retained sibling should require only one solve");
  const auto frames = stage(*next, "experiment-create", "candidate-3");
  const auto copy = stage(*next, "experiment-reuse-selection", "candidate-4");
  const auto solve = stage(*next, "experiment-run", "candidate-4");
  require(
      frames.value("inputs").toObject().value("workspace").toObject().value("game_directory").toString() ==
              QString::fromStdString(sibling.result_workspace->game_directory.string()) &&
          copy.value("dependencies").toArray().contains(frames.value("id")) &&
          solve.value("dependencies").toArray().contains(copy.value("id")),
      "The variant must reuse the adopted sibling result and keep its own solve");
  const auto settings = stage(*next, "experiment-create", "candidate-4")
                            .value("inputs")
                            .toObject()
                            .value("workspace")
                            .toObject()
                            .value("settings")
                            .toObject();
  require(
      settings.value("control_points") == 500 && settings.value("control_point_matcher") == "akaze-hamming" &&
          settings.value("control_point_filtering").toObject() ==
              QJsonObject{{"epipolar_ransac", false}, {"homography_consistency", true}},
      "Reusing a frame set must preserve the new candidate's AKAZE settings");
  rows.experiments[1].selection_workspace.reset();
  rows.experiments[1].selection_fingerprint.clear();
  rows.experiments[1].baseline_workspace_key = "missing";
  require(!BuildStitchingWorkflowPlan(store, rows, profiles(), "gpu", 3, id).ok(), "Missing prerequisite was admitted");
}

constexpr const char* kController = R"PY(#!/usr/bin/python3
import json,os,signal,sys,time
from pathlib import Path
root=Path(os.environ['WORKFLOW_TEST_ROOT']); args=sys.argv[1:]; operation=args[0]
def option(name): return args[args.index(name)+1]
with (root/'calls').open('a') as f: f.write(operation+'\n')
if (root/'legacy-profile').exists():
 print('Slurm profiles need a pinned runtime.worker; requalify legacy interpreter profiles',file=sys.stderr); raise SystemExit(2)
if operation=='profiles': value=json.loads((root/'profiles.json').read_text())
elif operation=='submit':
 plan=json.loads(Path(option('--plan')).read_text())
 while (root/'hold-submit').exists(): time.sleep(.01)
 if (root/'reject-submit').exists():
  print(json.dumps(dict(error='Resource profile changed before admission',submission='rejected',workflow_id=plan['workflow_id'])),file=sys.stderr); raise SystemExit(2)
 (root/'submitted.json').write_text(json.dumps(plan))
 nodes=[]
 for index,node in enumerate(plan['stages']):
  node=dict(node); node.update(state='running' if index==0 else 'waiting',reason='Waiting for verified prerequisite',result=None)
  node['attempts']=[dict(id='attempt-current',epoch=0,state='running',details={'scheduler_id':'31','host':'compute-a','reason':'Resources'})] if index==0 else []
  nodes.append(node)
 value=dict(workflow_id=plan['workflow_id'],state='running',owner_released=False,epoch=0,revision=1,nodes=nodes,limits=plan['limits'])
 temporary=root/('state-'+str(os.getpid())+'.json'); temporary.write_text(json.dumps(value)); temporary.replace(root/'state.json')
 mode=(root/'submit-response-mode').read_text() if (root/'submit-response-mode').exists() else ''
 if mode=='timeout': time.sleep(60)
 if mode=='empty': raise SystemExit(0)
 if mode=='malformed': print('{invalid'); raise SystemExit(0)
 if mode=='crashed': os.kill(os.getpid(),signal.SIGKILL)
 if (root/'lose-submit-response').exists():
  if not (root/'skip-submit-status-failures').exists(): (root/'status-unavailable').write_text('2')
  print('Submission response unavailable',file=sys.stderr); raise SystemExit(1)
elif operation=='export':
 plan=json.loads(Path(option('--plan')).read_text()); destination=Path(option('--output')); destination.write_text('#!/bin/sh\n'); destination.with_suffix('.json').write_text(json.dumps(plan)); value={'script':str(destination),'workflow_id':plan['workflow_id']}
elif operation=='status':
 while (root/'hold-status-response').exists(): time.sleep(.01)
 time.sleep(.03)
 unavailable=root/'status-unavailable'
 if unavailable.exists() and int(unavailable.read_text())>0:
  unavailable.write_text(str(int(unavailable.read_text())-1)); print('Workflow registration temporarily unavailable',file=sys.stderr); raise SystemExit(1)
 state=root/('state-'+option('--workflow')+'.json')
 value=json.loads((state if state.exists() else root/'state.json').read_text())
 if (root/'status-override.json').exists(): value=json.loads((root/'status-override.json').read_text())
elif operation in ('cancel','retry'):
 if operation=='retry':
  while (root/'hold-retry').exists(): time.sleep(.01)
  if (root/'reject-retry').exists():
   print('Retry rejected by fixture controller',file=sys.stderr); raise SystemExit(1)
 value=json.loads((root/'state.json').read_text()); assert int(option('--epoch'))==value['epoch']
 if operation=='cancel':
  if (root/'reject-cancel').exists():
   print('Cancellation rejected by fixture controller',file=sys.stderr); raise SystemExit(1)
  value['state']='cancelled'; value['cancel_requested']=True; value['owner_released']=not (root/'hold-owner-release').exists()
  for node in value['nodes']: node['state']='cancelled'
 else:
  value['epoch']+=1; value['state']='running'; value['owner_released']=False; value.pop('cancel_requested',None)
  ids=[args[i+1] for i,arg in enumerate(args) if arg=='--stage']
  (root/'retry-stages.json').write_text(json.dumps({'ids':ids,'candidates':[args[i+1] for i,arg in enumerate(args) if arg=='--candidate']}))
  for node in value['nodes']:
   if node['id'] not in ids: continue
   node['state']='running'
   node['attempts'].append(dict(id='attempt-retry',epoch=value['epoch'],state='running',details={}))
 temporary=root/('state-'+str(os.getpid())+'.json'); temporary.write_text(json.dumps(value)); temporary.replace(root/'state.json')
 if operation=='cancel' and (root/'lose-cancel-response').exists():
  print('Cancellation response unavailable',file=sys.stderr); raise SystemExit(1)
 if operation=='retry' and (root/'lose-retry-response').exists():
  if (root/'retry-status-unavailable').exists(): (root/'status-unavailable').write_text('1000')
  print('Retry response unavailable',file=sys.stderr); raise SystemExit(1)
 if operation=='retry' and (root/'retry-response-mode').exists():
  (root/'status-unavailable').write_text('1000')
  if (root/'retry-response-mode').read_text()=='missing-nodes': value.pop('nodes')
  else: value['revision']-=1
elif operation=='log':
 value=dict(text=option('--stage')+' '+option('--attempt')+' retained log')
 if (root/'log.txt').exists(): value['text']+='\n'+(root/'log.txt').read_text()
 if (root/'hold-log-response').exists() and option('--attempt')=='attempt-current':
  (root/'log-request-started').write_text(option('--stage'))
  while (root/'hold-log-response').exists(): time.sleep(.01)
else: raise SystemExit(9)
print(json.dumps(value))
)PY";
void profileResponseBounds(const QString& root, YAML::Node baseline) {
  baseline["workflow"]["registry"] = root.toStdString();
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert("WORKFLOW_TEST_ROOT", root);
  for (const int megabytes : {6, 9}) {
    auto catalog = profiles();
    catalog.insert("fixture_padding", QString(megabytes * 1024 * 1024, 'x'));
    write(root + "/profiles.json", QJsonDocument(catalog).toJson(QJsonDocument::Compact));
    StitchingWorkflow pane(root + "/game", root, environment, baseline, nullptr);
    bool rejected = false;
    pane.message = [&](const QString&, bool error, const QString&) { rejected = error; };
    auto* selector = widget<QComboBox>(pane, "stitchWorkflowProfile");
    if (megabytes < 8) {
      require(wait([&] { return selector->count() == 2 || rejected; }), "Large profile catalog did not finish loading");
      require(!rejected && selector->count() == 2, "Valid profile catalog between 4 and 8 MiB was rejected");
    } else {
      require(wait([&] { return rejected; }), "Profile catalog above 8 MiB was not rejected");
      require(selector->count() == 1 && !selector->isEnabled(), "Oversized profile catalog enabled managed execution");
    }
  }
  write(root + "/profiles.json", QJsonDocument(profiles()).toJson());
}

void unconfiguredWorkflowExplainsHowToEnable(YAML::Node baseline) {
  baseline["workflow"]["registry"] = YAML::Node(YAML::NodeType::Null);
  StitchingWorkflow pane("/tmp/game", "/tmp", QProcessEnvironment::systemEnvironment(), baseline, nullptr);
  auto* selector = widget<QComboBox>(pane, "stitchWorkflowProfile");
  auto* configure = widget<QPushButton>(pane, "configureStitchWorkflowButton");
  auto* availability = widget<QLabel>(pane, "stitchWorkflowAvailability");
  require(wait([&] { return !availability->text().isEmpty(); }), "Unconfigured workflow did not explain its state");
  require(!selector->isEnabled() && configure->isEnabled(), "Unconfigured workflow did not expose setup action");
  require(
      availability->text().contains("unavailable") && availability->toolTip().contains("Set up my cluster") &&
          availability->toolTip().contains("Dagster/Slurm"),
      "Unconfigured workflow did not explain how to enable distributed execution");
}

void setupAssistant(const QString& root, YAML::Node baseline) {
  const auto launcher = root + "/setup-helper";
  write(launcher, R"PY(#!/usr/bin/env python3
import json, pathlib, sys
r=json.loads(pathlib.Path(sys.argv[-1]).read_text())
root=pathlib.Path(__file__).parent
state=root/'setup-progress.json'
p=json.loads(state.read_text()) if state.exists() else {'revision':'saved','has_build':False,'build_current':False,'applied':False,'installed':False}
def reply(value):
 state.write_text(json.dumps(p))
 print(json.dumps({**value,'progress':p}))
if r['action']=='discover':
 if r['server']=='unreachable':
  print(json.dumps({'error':json.dumps({'error':'Could not connect. Check the main server name.'})}), file=sys.stderr)
  sys.exit(2)
 print(json.dumps({'checks':[{'name':'Server connection','ok':True,'message':'Connected to ripper'}], 'installed_runtime':str(root/'installed'), 'machines':[{'name':'mini','gpu':'gpu:rtx5090:1','partition':'gpu*','state':'idle'}]}))
elif r['action']=='save':
 p['revision']='saved'
 (root/'saved-setup.json').write_text(json.dumps(r))
 reply({'revision':'saved','draft':r['draft']})
elif r['action'] in ('load','import'): reply({'revision':p['revision'],'draft':json.loads((root/'saved-setup.json').read_text())['draft']})
elif r['action']=='build':
 p.update(has_build=True,build_current=True,revision='repaired')
 d=r['draft']
 d['registry']=str(root/'shared-registry')
 assert r['shared_registry'].startswith('/')
 for profile in d['profiles'].values(): profile['runtime_root']=str(root/'installed')
 (root/'saved-setup.json').write_text(json.dumps({**r,'draft':d}))
 reply({'generation':'built','message':'Created shared settings outside machine-local storage. Recovered the installed programs in /opt/hstream. HStream is prepared on shared storage for every selected computer. Registry built. Test a sample recording on each chosen computer before applying it.','draft':d,'revision':'repaired'})
elif r['action'] in ('test-status','start-test','cancel-test'):
 phase=root/'setup-test-phase'
 if r['action']=='start-test': phase.write_text('running')
 if r['action']=='cancel-test': phase.write_text('canceled')
 stage=phase.read_text() if phase.exists() else 'not-tested'
 row={'profile':'gpu-1','node':'mini','state':stage,'passed':stage=='passed'}
 if stage!='not-tested': row.update(status={'state':stage},finished=stage!='running')
 reply({'tests':[row],'tested':stage=='passed','current':True})
elif r['action']=='activate':
 p.update(applied=True,installed=True)
 reply({'applied':True})
elif r['action']=='inspect': reply({'ready':not (root/'setup-controller-stopped').exists(),'checks':[]})
else: reply({'message':'Fixture step complete'})
)PY");
  QFile::setPermissions(launcher, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
  WorkflowSetupDialog dialog(
      launcher,
      root + "/settings",
      root + "/recordings/game",
      QProcessEnvironment::systemEnvironment(),
      baseline,
      nullptr);
  dialog.show();
  auto* server = widget<QLineEdit>(dialog, "workflowSetupServer");
  auto* discover = widget<QPushButton>(dialog, "workflowSetupDiscover");
  auto* computers = widget<QComboBox>(dialog, "workflowSetupComputers");
  auto* rows = widget<QTableWidget>(dialog, "workflowSetupProfiles");
  auto* save = widget<QPushButton>(dialog, "workflowSetupSave");
  auto* use = widget<QPushButton>(dialog, "workflowSetupUse");
  auto* use_installed = widget<QPushButton>(dialog, "workflowSetupUseInstalled");
  auto* runtime = widget<QLineEdit>(dialog, "workflowSetupRuntime");
  auto* build = widget<QPushButton>(dialog, "workflowSetupBuild");
  auto* test = widget<QPushButton>(dialog, "workflowSetupTest");
  auto* resume = widget<QPushButton>(dialog, "workflowSetupResume");
  auto* stop_test = widget<QPushButton>(dialog, "workflowSetupStopTest");
  auto* apply = widget<QPushButton>(dialog, "workflowSetupApply");
  auto* start = widget<QPushButton>(dialog, "workflowSetupStart");
  require(
      !test->isEnabled() && !apply->isEnabled() && !start->isEnabled() && !stop_test->isEnabled(),
      "A new setup offered actions before their prerequisites");
  require(!test->toolTip().isEmpty(), "A disabled setup action has no explanation");
  // Resume and Stop test say what they wait for, as the actions around them do.
  require(
      !resume->isEnabled() && resume->toolTip() == "Save the main server choice and build the registry first.",
      "A new setup's Resume did not say what it waits for");
  require(
      stop_test->toolTip() == "Save the main server choice first.",
      "A new setup's Stop test did not say what it waits for");
  runtime->setText(root + "/old-release");
  require(!use_installed->isEnabled(), "An installation was offered before discovery");
  auto* next = widget<QPushButton>(dialog, "workflowSetupContinue");
  auto* pages = widget<QStackedWidget>(dialog, "workflowSetupPages");
  require(
      pages->currentIndex() == 0 && !rows->isVisible() && !test->isVisible(),
      "Setup exposed later steps on its first screen");
  server->setText("ripper");
  next->click();
  require(
      wait([&] { return discover->isEnabled() && computers->currentText().contains("mini"); }),
      "Discovery did not offer the returned computer");
  require(runtime->text() == root + "/old-release", "Discovery silently changed the saved installation");
  require(use_installed->isEnabled(), "Discovery did not offer the installed main-server programs");
  QPushButton* add = nullptr;
  for (auto* button : dialog.findChildren<QPushButton*>()) {
    require(!button->icon().isNull(), "A cluster setup action has no icon");
    if (button->text() == "Add selected computer")
      add = button;
  }
  require(add != nullptr, "Missing add-computer action");
  require(pages->currentIndex() == 1 && !next->isEnabled(), "Computer choices did not wait for a selection");
  auto* machine_list = widget<QListWidget>(dialog, "workflowSetupMachineList");
  machine_list->item(0)->setCheckState(Qt::Checked);
  require(rows->rowCount() == 1 && rows->item(0, 2)->text() == "mini", "Adding a discovered computer lost its name");
  require(
      rows->item(0, 3)->text() == "gpu" && rows->item(0, 4)->text() == "gpu:1",
      "Discovered Slurm choices were not filled in");
  const auto compute_runtime = rows->item(0, 9)->text();
  use_installed->click();
  require(runtime->text() == root + "/installed", "Using the installed programs did not change the draft");
  require(rows->item(0, 9)->text() == compute_runtime, "Main-server repair changed a compute profile");
  require(!use->isEnabled(), "Finding the installation enabled an untested cluster");
  require(!QFileInfo::exists(root + "/saved-setup.json"), "Repairing the installation silently saved the draft");
  auto* roots = widget<QPlainTextEdit>(dialog, "workflowSetupRecordings");
  roots->setPlainText(root + "/recordings\n" + root + "/more-recordings");
  save->click();
  require(
      wait([&] { return save->isEnabled() && QFileInfo::exists(root + "/saved-setup.json"); }),
      "Setup draft was not saved");
  require(
      read(root + "/saved-setup.json").value("draft").toObject().value("game_roots").toArray().size() == 2,
      "Saving dropped a recording folder");
  require(
      read(root + "/saved-setup.json").value("draft").toObject().value("controller_runtime").toString() ==
          root + "/installed",
      "Saving lost the repaired main-server installation");
  require(!use->isEnabled(), "Saving an untested draft enabled execution");
  widget<QLineEdit>(dialog, "workflowSetupFolder")->setText(root + "/another-registry");
  save->click();
  require(
      wait([&] {
        return save->isEnabled() &&
            read(root + "/saved-setup.json").value("registry").toString() == root + "/another-registry";
      }),
      "Saving in a new registry did not finish");
  require(
      read(root + "/saved-setup.json").value("revision").isNull(),
      "New registry inherited the previous folder's revision");
  next->click();
  require(
      wait([&] { return pages->currentIndex() == 2 && !test->isVisible(); }), "Prepare screen leaked test controls");
  next->click();
  require(wait([&] { return test->isEnabled() && pages->currentIndex() == 3; }), "Building did not advance to testing");
  require(
      rows->item(0, 9)->text() == root + "/installed", "Building did not refresh the repaired compute installation");
  require(!apply->isEnabled() && !start->isEnabled(), "Building offered Apply or Start before tests");
  const auto screenshot = qEnvironmentVariable("HSTREAM_WORKFLOW_SETUP_SCREENSHOT");
  if (!screenshot.isEmpty()) {
    dialog.resize(820, 660);
    QCoreApplication::processEvents();
    require(dialog.grab().save(screenshot), "Cannot capture cluster setup");
  }
  widget<QPushButton>(dialog, "workflowSetupRecover")->click();
  require(wait([&] { return resume->isEnabled(); }), "Recovery did not offer saved test status");
  require(!test->isEnabled() && !apply->isEnabled(), "Recovery assumed old tests were ready");
  resume->click();
  require(wait([&] { return test->isEnabled(); }), "Checking saved tests did not restore the next action");
  test->click();
  require(wait([&] { return stop_test->isEnabled() && !resume->isEnabled(); }), "An active test did not offer Stop");
  require(
      wait([&] {
        return resume->toolTip() == "Test progress updates automatically." &&
            stop_test->toolTip() == "Stop the unfinished check; passed checks are kept.";
      }),
      "An active test's Resume and Stop test did not say what they do");
  require(
      !test->isEnabled() && !apply->isEnabled() && !build->isEnabled(), "An active test offered conflicting actions");
  write(root + "/setup-test-phase", "passed");
  require(wait([&] { return apply->isEnabled(); }), "Passing all tests did not enable Apply");
  require(!test->isEnabled() && !stop_test->isEnabled(), "Finished tests still offered Test or Stop");
  require(
      stop_test->toolTip() == "There is no unfinished test to stop.",
      "Stop test did not say why finished tests leave it nothing to stop");
  const auto label = rows->item(0, 1)->text();
  rows->item(0, 1)->setText("Edited after testing");
  require(!apply->isEnabled(), "Editing a tested profile left Apply enabled");
  rows->item(0, 1)->setText(label);
  require(apply->isEnabled(), "Restoring the tested choices did not restore Apply");
  apply->click();
  require(wait([&] { return start->isEnabled(); }), "Applying did not enable Start controller");
  require(!apply->isEnabled(), "Applied settings still offered Apply");
  start->click();
  require(
      wait([&] { return discover->isEnabled() && !start->isEnabled(); }), "A started controller still offered Start");
  write(root + "/setup-controller-stopped", "stopped");
  widget<QPushButton>(dialog, "workflowSetupCheck")->click();
  require(wait([&] { return start->isEnabled(); }), "A failed readiness check left Start disabled");
  require(!use->isEnabled(), "A failed readiness check left Use this cluster enabled");
  require(
      !widget<QLabel>(dialog, "workflowSetupNext")->text().isEmpty(),
      "A failed readiness check did not explain how to restart");
  server->setText("unreachable");
  require(!use_installed->isEnabled(), "Changing servers retained the old installation suggestion");
  discover->click();
  auto* results = widget<QPlainTextEdit>(dialog, "workflowSetupResults");
  require(
      wait([&] { return discover->isEnabled() && results->toPlainText().contains("Could not connect."); }),
      "Connection failure was not displayed");
  require(!results->toPlainText().contains("{\"error\""), "Setup displayed a nested JSON error");
  require(!use_installed->isEnabled(), "A failed connection reenabled the stale installation");
  dialog.close();
}

void setupWizardSequence(const QString& root, YAML::Node baseline, const QString& outcome) {
  const QString directory = root + "/wizard-" + outcome;
  require(QDir().mkpath(directory), "Cannot create wizard fixture");
  const QString launcher = directory + "/helper";
  write(launcher, R"PY(#!/usr/bin/env python3
import json, pathlib, sys, time
r=json.loads(pathlib.Path(sys.argv[-1]).read_text())
root=pathlib.Path(__file__).parent
mode=root.name.removeprefix('wizard-')
path=root/'state.json'
s=json.loads(path.read_text()) if path.exists() else {'progress':{'revision':'saved','has_build':False,'build_current':False,'applied':False,'installed':False},'phases':{},'calls':[]}
s['calls'].append(r)
p=s['progress']; phases=s['phases']; action=r['action']
error=None
if action=='discover':
 value={'checks':[{'name':'Server connection','ok':True,'message':'Connected'}], 'machines':[{'name':name,'gpu':'gpu:1','partition':'gpu','state':'idle'} for name in ('mini','stubby')]}
elif action=='save':
 s['draft']=r['draft']; value={'draft':s['draft'],'revision':p['revision']}
elif action=='build':
 if mode=='old-helper' and not s.get('upgraded'):
  s['upgraded']=True; path.write_text(json.dumps(s)); print(json.dumps({'error':'The installed HStream on ripper is too old to read current stitching experiments. Run make deploy NODES=ripper,mini,stubby, then click Prepare computers again.'}),file=sys.stderr); sys.exit(1)
 if mode=='progress-resume':
  sys.stderr.write('HSTREAM_SETUP_PRO'); sys.stderr.flush(); time.sleep(.05)
  sys.stderr.write('GRESS '+json.dumps({'message':'stubby: checking installed programs…'})+'\n'); sys.stderr.flush()
  while not (root/'preparation-seen').exists(): time.sleep(.01)
 p.update(has_build=True,build_current=True)
 value={'draft':s['draft'],'revision':p['revision']}
elif action in ('load','import'):
 value={'draft':s['draft'],'revision':p['revision']}
elif action in ('test-status','start-test','cancel-test'):
 if action=='test-status' and (root/'hold-status').exists():
  (root/'status-started').write_text('started')
  while (root/'hold-status').exists(): time.sleep(.01)
 if action=='test-status':
  if mode=='lost-status' and 'running' in phases.values() and not s.get('lost_status'):
   s['lost_status']=True; error='Connection lost while checking test progress.'
  for node,phase in list(phases.items()):
   if phase=='running' and mode=='recovered-failure' and not s.get('recovered_seen'):
    s['recovered_seen']=True; continue
   if phase=='running' and mode=='progress-resume' and node=='stubby' and not (root/'resume-test').exists(): continue
   if phase=='running' and mode not in ('cancel','recovered-cancel') and not error: phases[node]='failed' if mode in ('failure','recovered-failure') and node=='mini' else ('deferred' if mode=='busy' and node=='stubby' else 'passed')
 if action=='start-test':
  phases[r['node']]='running'
  if mode=='busy':
   assert r['all_computers'] is True
   phases.update(mini='running',stubby='running')
  if mode=='lost-start' and not s.get('lost'):
   s['lost']=True; error='Connection lost. The submitted test may still be running.'
 if action=='cancel-test':
  phases.update({node:'cancelled' for node,phase in phases.items() if phase=='running'})
 rows=[]
 for key,profile in s['draft']['profiles'].items():
  for node in profile['nodes']:
   phase=phases.get(node,'not-tested')
   row={'profile':key,'node':node,'state':phase,'passed':phase=='passed','ready':phase in ('passed','deferred')}
   if phase!='not-tested': row.update(status={'state':phase},finished=phase!='running')
   if phase=='failed': row['next']='Look for players in the video failed: The GPU ran out of available memory.\nWait for other GPU work on this computer to finish, then test again.'
   rows.append(row)
 value={'tests':rows,'tested':all(row['ready'] for row in rows),'current':True}
 if mode=='progress-resume':
  value['test_progress']={'summary':'mini: Passed\nCheck 2 of 2 · computer 2 of 2 · stubby · GPU\n1 of 2 checks passed · 1 remaining', 'current':'Check 2 of 2 · computer 2 of 2 · stubby · GPU\nWaiting for Slurm to make stubby available · (Resources)', 'next':'Check 2 of 2 · stubby · GPU'}
elif action=='activate':
 assert set(phases.values())==({'passed','deferred'} if mode=='busy' else {'passed'})
 p.update(applied=True,installed=True); value={'applied':True}
elif action=='inspect': value={'ready':True,'checks':[]}
else: value={}
path.write_text(json.dumps(s))
if error:
 print(json.dumps({'error':error}),file=sys.stderr); sys.exit(2)
print(json.dumps({**value,'progress':p}))
)PY");
  QFile::setPermissions(launcher, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
  baseline["workflow"]["poll_interval_ms"] = 100;
  WorkflowSetupDialog dialog(
      launcher,
      directory + "/registry",
      directory + "/recordings/game",
      QProcessEnvironment::systemEnvironment(),
      baseline,
      nullptr);
  dialog.show();
  auto capture = [&](const QString& name) {
    if (outcome != "success" || qEnvironmentVariable("HSTREAM_WORKFLOW_SETUP_SCREENSHOT").isEmpty())
      return;
    QCoreApplication::processEvents();
    require(dialog.grab().save("/tmp/wizard-qt-" + name + ".png"), "Cannot capture wizard step");
  };
  capture("1-connect");
  auto* next = widget<QPushButton>(dialog, "workflowSetupContinue");
  auto* pages = widget<QStackedWidget>(dialog, "workflowSetupPages");
  auto* back = widget<QPushButton>(dialog, "workflowSetupBack");
  auto* problem = widget<QLabel>(dialog, "workflowSetupProblem");
  widget<QLineEdit>(dialog, "workflowSetupServer")->setText("ripper");
  next->click();
  require(
      wait([&] { return pages->currentIndex() == 1 && next->text() == "Continue"; }),
      "Wizard did not finish discovery");
  auto* machines = widget<QListWidget>(dialog, "workflowSetupMachineList");
  require(machines->count() == 2 && !next->isEnabled(), "Wizard did not require an explicit computer choice");
  machines->item(0)->setCheckState(Qt::Checked);
  machines->item(1)->setCheckState(Qt::Checked);
  auto* pool = widget<QTableWidget>(dialog, "workflowSetupProfiles");
  require(
      pool->rowCount() == 1 && pool->item(0, 0)->text() == "gpu" &&
          pool->item(0, 1)->text() == "Any qualified GPU" && pool->item(0, 4)->text() == "gpu:1" &&
          pool->item(0, 2)->text().contains("mini") && pool->item(0, 2)->text().contains("stubby"),
      "Basic computer choices did not share one generic GPU pool");
  capture("2-computers");
  next->click();
  require(wait([&] { return pages->currentIndex() == 2; }), "Wizard did not show preparation");
  capture("3-prepare");
  next->click();
  if (outcome == "old-helper") {
    require(
        wait([&] { return next->isEnabled() && problem->text().contains("make deploy NODES=ripper,mini,stubby"); }),
        "Old helper did not show the deployment command");
    require(pages->currentIndex() == 2, "An incompatible helper advanced to computer testing");
    next->click();
  }
  if (outcome == "progress-resume") {
    require(
        wait([&] {
          return widget<QPlainTextEdit>(dialog, "workflowSetupPreparationLog")
              ->toPlainText()
              .contains("stubby: checking installed programs…");
        }),
        "Preparation activity was buffered until completion");
    require(pages->currentIndex() == 2 && !next->isEnabled(), "Preparation advanced before helper completion");
    if (!qEnvironmentVariable("HSTREAM_WORKFLOW_SETUP_SCREENSHOT").isEmpty())
      dialog.grab().save("/tmp/wizard-qt-preparation-progress.png");
    write(directory + "/preparation-seen", "seen");
  }
  require(wait([&] { return pages->currentIndex() == 3 && next->isEnabled(); }), "Wizard did not finish preparation");
  capture("4-test");
  auto calls = [&] { return read(directory + "/state.json").value("calls").toArray(); };
  auto starts = [&] {
    QStringList result;
    for (const auto& item : calls())
      if (item.toObject().value("action").toString() == "start-test")
        result << item.toObject().value("node").toString();
    return result;
  };
  require(starts().isEmpty(), "Preparing silently started tests");
  if (outcome == "success") {
    widget<QComboBox>(dialog, "workflowSetupComputers")->clear();
    widget<QPushButton>(dialog, "workflowSetupRecover")->click();
    require(
        wait([&] { return next->isEnabled() && next->text() == "Continue the test"; }),
        "Recovery did not return to the unfinished test step");
    require(starts().isEmpty(), "Recovering silently started tests");
    back->click();
    back->click();
    auto* table = widget<QTableWidget>(dialog, "workflowSetupProfiles");
    auto profileValues = [&] {
      QStringList rows;
      for (int row = 0; row < table->rowCount(); ++row) {
        QStringList cells;
        for (int column = 0; column < table->columnCount(); ++column)
          cells << table->item(row, column)->text();
        rows << cells.join('|');
      }
      rows.sort();
      return rows;
    };
    const auto before = profileValues();
    machines->item(0)->setCheckState(Qt::Unchecked);
    machines->item(1)->setCheckState(Qt::Unchecked);
    QCoreApplication::processEvents();
    require(machines->count() == 2 && !next->isEnabled(), "Recovered computer choices disappeared");
    machines->item(0)->setCheckState(Qt::Checked);
    machines->item(1)->setCheckState(Qt::Checked);
    require(profileValues() == before && next->isEnabled(), "Reselecting lost the saved computer settings");
    next->click();
    require(wait([&] { return pages->currentIndex() == 2 && next->isEnabled(); }), "Choices did not save");
    next->click();
    require(wait([&] { return pages->currentIndex() == 3 && next->isEnabled(); }), "Saved progress did not resume");
  }
  if (outcome == "recovered-cancel" || outcome == "recovered-failure") {
    auto state = read(directory + "/state.json");
    state.insert("phases", QJsonObject{{"mini", "running"}});
    write(directory + "/state.json", QJsonDocument(state).toJson());
  }
  if (outcome == "recovered-terminal") {
    auto state = read(directory + "/state.json");
    state.insert("phases", QJsonObject{{"mini", "failed"}});
    write(directory + "/state.json", QJsonDocument(state).toJson());
    widget<QPushButton>(dialog, "workflowSetupRecover")->click();
    require(
        wait([&] { return next->isEnabled() && next->text() == "Continue the test"; }),
        "Terminal recovery did not offer a status check");
  }
  const auto previous_snapshot = qgetenv("HSTREAM_USER_CONFIG_SNAPSHOT");
  const bool had_snapshot = qEnvironmentVariableIsSet("HSTREAM_USER_CONFIG_SNAPSHOT");
  if (outcome == "snapshot-error")
    qputenv("HSTREAM_USER_CONFIG_SNAPSHOT", (directory + "/missing-snapshot.json").toUtf8());
  if (outcome == "cancel-before-start")
    write(directory + "/hold-status", "hold");
  next->click();
  if (outcome == "snapshot-error") {
    require(
        wait([&] { return next->isEnabled() && problem->text().contains("Cannot open frozen user configuration"); }),
        "Invalid Defaults did not stop testing with a visible error");
    const int count = calls().size();
    for (int i = 0; i < 20; ++i) {
      QCoreApplication::processEvents();
      QThread::msleep(20);
    }
    require(calls().size() == count && starts().isEmpty(), "Invalid Defaults repeatedly retried testing");
    if (had_snapshot)
      qputenv("HSTREAM_USER_CONFIG_SNAPSHOT", previous_snapshot);
    else
      qunsetenv("HSTREAM_USER_CONFIG_SNAPSHOT");
    dialog.close();
    return;
  }
  if (outcome == "lost-status") {
    require(
        wait([&] { return next->isEnabled() && problem->text().contains("checking test progress"); }),
        "Lost progress disabled primary recovery");
    next->click();
  }
  if (outcome == "recovered-cancel") {
    auto* stop = widget<QPushButton>(dialog, "workflowSetupStopTest");
    require(wait([&] { return stop->isEnabled(); }), "Recovered test did not offer advanced Stop");
    stop->click();
    require(wait([&] { return next->isEnabled(); }), "Advanced Stop did not finish cleanup");
    for (int i = 0; i < 20; ++i) {
      QCoreApplication::processEvents();
      QThread::msleep(20);
    }
    require(starts().isEmpty(), "Advanced Stop restarted a recovered test");
    dialog.close();
    return;
  }
  if (outcome == "cancel-before-start") {
    require(wait([&] { return QFileInfo::exists(directory + "/status-started"); }), "Status did not start");
    widget<QPushButton>(dialog, "workflowSetupCancelChecks")->click();
    QFile::remove(directory + "/hold-status");
    require(wait([&] { return next->isEnabled(); }), "Pending status cancellation did not finish");
    require(starts().isEmpty(), "Stop during status still submitted a test");
    dialog.close();
    return;
  }
  if (outcome == "lost-start") {
    require(
        wait([&] { return next->isEnabled() && problem->text().contains("may still be running"); }),
        "Lost admission did not offer recovery");
    next->click();
  }
  if (outcome == "progress-resume") {
    auto* stop = widget<QPushButton>(dialog, "workflowSetupStopTest");
    auto* resume = widget<QPushButton>(dialog, "workflowSetupResume");
    require(
        wait([&] {
          return starts().size() == 2 &&
              widget<QLabel>(dialog, "workflowSetupTestSummary")->text().contains("mini: Passed");
        }),
        "Second check never appeared");
    for (int i = 0; i < 30; ++i) {
      QCoreApplication::processEvents();
      require(stop->isEnabled() && !resume->isEnabled(), "Polling flickered the Stop or Resume state");
      QThread::msleep(20);
    }
    require(
        widget<QLabel>(dialog, "workflowSetupNext")->text().contains("Waiting for Slurm"), "Scheduler wait was hidden");
    if (!qEnvironmentVariable("HSTREAM_WORKFLOW_SETUP_SCREENSHOT").isEmpty())
      dialog.grab().save("/tmp/wizard-qt-test-progress.png");
    stop->click();
    require(wait([&] { return next->isEnabled(); }), "Stop did not finish cleanup");
    write(directory + "/resume-test", "resume");
    next->click();
    require(wait([&] { return pages->currentIndex() == 4 && next->isEnabled(); }), "Stopped checks did not resume");
    require(starts() == QStringList({"mini", "stubby", "stubby"}), "Continue repeated the passed computer");
    dialog.close();
    return;
  }
  if (outcome == "cancel") {
    auto* stop = widget<QPushButton>(dialog, "workflowSetupCancelChecks");
    require(wait([&] { return starts().size() == 1 && stop->isVisible(); }), "Test did not offer Stop");
    require(!back->isEnabled(), "Back allowed edits during a test");
    stop->click();
    require(wait([&] { return next->isEnabled(); }), "Stopping did not finish cleanup");
    for (int i = 0; i < 20; ++i) {
      QCoreApplication::processEvents();
      QThread::msleep(20);
    }
    require(starts() == QStringList{"mini"}, "Stop launched the next computer");
  } else if (outcome == "failure" || outcome == "recovered-failure" || outcome == "recovered-terminal") {
    require(
        wait([&] { return next->isEnabled() && problem->text().contains("mini did not pass"); }),
        "Failed test did not explain the stopped sequence");
    require(
        problem->text().contains("Look for players in the video failed: The GPU ran out of available memory.") &&
            problem->text().contains("Wait for other GPU work"),
        "Failed or recovered test hid the stage, cause or recovery action");
    require(
        widget<QLabel>(dialog, "workflowSetupNext")->text().contains("Read the test problem above"),
        "Failed test instruction incorrectly returned to choosing a recording");
    for (int i = 0; i < 20; ++i) {
      QCoreApplication::processEvents();
      QThread::msleep(20);
    }
    require(
        starts() == (outcome.startsWith("recovered-") ? QStringList{} : QStringList{"mini"}),
        "Failure automatically retried or advanced");
    if (outcome == "recovered-terminal") {
      next->click();
      require(
          wait([&] { return pages->currentIndex() == 4 && next->isEnabled(); }),
          "Explicit retry did not continue after recovering a failure");
      require(starts() == QStringList({"mini", "stubby"}), "Explicit retry repeated or skipped computers");
    }
  } else {
    require(
        wait([&] { return pages->currentIndex() == 4 && next->isEnabled(); }), "One click did not test all computers");
    require(
        starts() == (outcome == "busy" ? QStringList{"mini"} : QStringList{"mini", "stubby"}),
        "Test sequence repeated or skipped a computer");
    if (outcome == "busy")
      require(
          widget<QLabel>(dialog, "workflowSetupTestSummary")->text().contains("GPU check deferred"),
          "Busy GPU was reported as passed");
    require(
        !read(directory + "/state.json").value("progress").toObject().value("applied").toBool(),
        "Tests silently activated the cluster");
    capture("5-enable");
    next->click();
    require(
        wait([&] { return next->text() == "Use these computers" && next->isEnabled(); }),
        "Enable did not apply, start and inspect the cluster");
    const auto history = calls();
    require(
        history[history.size() - 3].toObject().value("action") == "activate" &&
            history[history.size() - 2].toObject().value("action") == "start-service" &&
            history.last().toObject().value("action") == "inspect",
        "Enable commands ran out of order");
    capture("6-ready");
    next->click();
    require(
        dialog.result() == QDialog::Accepted && dialog.selectedRegistry() == directory + "/registry",
        "Finish did not select the tested registry");
  }
  dialog.close();
}

void ui(const QString& root, const StitchingExperimentStore& store, YAML::Node baseline) {
  QDir().mkpath(root + "/scripts");
  write(root + "/scripts/hstream-workflow", kController);
  QFile::setPermissions(
      root + "/scripts/hstream-workflow", QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
  write(root + "/profiles.json", QJsonDocument(profiles()).toJson());
  baseline["workflow"]["registry"] = root.toStdString();
  baseline["workflow"]["poll_interval_ms"] = 100;
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert("WORKFLOW_TEST_ROOT", root);
  QWidget shell;
  auto* layout = new QVBoxLayout(&shell);
  auto* outer = new QScrollArea(&shell);
  outer->setWidgetResizable(true);
  layout->addWidget(outer);
  auto* content = new QWidget(outer);
  auto* content_layout = new QVBoxLayout(content);
  content_layout->setAlignment(Qt::AlignTop);
  outer->setWidget(content);
  auto* pane = new StitchingWorkflow(
      QString::fromStdString(store.game_directory.string()), root, environment, baseline, content);
  content_layout->addWidget(pane);
  content->setMinimumHeight(900);
  pane->setEditingEnabled(true, true);
  shell.resize(700, 650);
  shell.show();
  auto* profiles_control = widget<QComboBox>(*pane, "stitchWorkflowProfile");
  require(wait([&] { return profiles_control->count() == 2; }), "Profiles were not loaded asynchronously");
  require(!pane->selected(), "Managed execution silently replaced Current runner");
  profiles_control->setCurrentIndex(1);
  require(profiles_control->currentText() == "RTX4090 / RTX5090 (slurm)", "Profile ignored its readable label");
  auto* parallel = widget<QSpinBox>(*pane, "stitchWorkflowParallel");
  parallel->setValue(3);
  int ticks = 0;
  QTimer responsive;
  QObject::connect(&responsive, &QTimer::timeout, &shell, [&] { ++ticks; });
  responsive.start(10);
  const auto old_profile = profiles_control->currentIndex();
  outer->verticalScrollBar()->setValue(0);
  QWheelEvent wheel(
      QPointF(4, 4),
      QPointF(profiles_control->mapToGlobal(QPoint(4, 4))),
      QPoint(),
      QPoint(0, -120),
      Qt::NoButton,
      Qt::NoModifier,
      Qt::NoScrollPhase,
      false);
  QApplication::sendEvent(profiles_control, &wheel);
  require(
      profiles_control->currentIndex() == old_profile && outer->verticalScrollBar()->value() > 0,
      "Workflow profile wheel changed value or failed to scroll pane");
  outer->verticalScrollBar()->setValue(0);
  // The oversized container above exists only to exercise wheel routing.
  // Return to the available viewport for monitoring and resize checks.
  content->setMinimumHeight(0);
  content_layout->setAlignment(Qt::Alignment{});
  bool exported = false;
  QString export_message;
  QString shown_message;
  bool shown_error = false;
  pane->message = [&](const QString& message, bool error, const QString& replaces) {
    if (!replaces.isEmpty() && shown_message != replaces)
      return;
    shown_message = message;
    shown_error = error;
    if (!error && message.startsWith("Exported batch:")) {
      exported = true;
      export_message = message;
    }
  };
  const auto exported_path = root + "/exported-batch.sh";
  QTimer::singleShot(20, pane, [exported_path] {
    for (auto* top : QApplication::topLevelWidgets())
      if (auto* dialog = qobject_cast<QFileDialog*>(top)) {
        dialog->setDirectory(QFileInfo(exported_path).absolutePath());
        dialog->selectFile(QFileInfo(exported_path).fileName());
        QMetaObject::invokeMethod(dialog, "accept", Qt::QueuedConnection);
      }
  });
  pane->exportBatch(store, catalog(store));
  require(wait([&] { return exported; }), "Export did not return an executable batch destination");
  require(!QFileInfo::exists(root + "/submitted.json"), "Export unexpectedly submitted compute");
  require(
      QFileInfo::exists(export_message.mid(QString("Exported batch: ").size())),
      "Export response did not identify the created file");
  write(root + "/reject-submit", "rejected");
  pane->start(store, catalog(store));
  require(
      wait([&] { return !pane->busy() && !pane->active(); }),
      "Definite submission rejection retained active ownership");
  require(pane->workflowId().isEmpty() && profiles_control->isEnabled(), "Rejected submission did not restore editing");
  require(!QFileInfo::exists(root + "/submitted.json"), "Rejected submission created compute intent");
  QFile::remove(root + "/reject-submit");
  require(
      QFile::rename(root + "/scripts/hstream-workflow", root + "/scripts/controller-away"),
      "Cannot hide fixture launcher");
  pane->start(store, catalog(store));
  require(
      wait([&] { return !pane->busy() && !pane->active(); }), "Failed-to-start controller retained active ownership");
  require(pane->workflowId().isEmpty(), "Failed-to-start controller retained workflow identity");
  require(
      QFile::rename(root + "/scripts/controller-away", root + "/scripts/hstream-workflow"),
      "Cannot restore fixture launcher");
  write(root + "/lose-submit-response", "lost");
  pane->start(store, catalog(store));
  require(
      wait([&] { return QFileInfo::exists(root + "/submitted.json") && pane->hasSelection(); }),
      "Accepted workflow with lost submit response and unavailable first status was not polled to recovery");
  require(
      read(root + "/state.json").value("workflow_id") == pane->workflowId(),
      "Submission recovery changed the intended workflow identity");
  require(pane->active() && ticks > 1, "Workflow request blocked Qt event processing");
  require(
      !shown_error && shown_message.startsWith("Workflow status recovered."),
      "Recovered submission left its stale error visible");
  const auto submitted = read(root + "/submitted.json");
  require(
      submitted.value("limits").toObject().value("max_parallel").toInt() == 3,
      "Concurrency selection was not submitted");
  auto* stages = widget<QComboBox>(*pane, "stitchWorkflowStage");
  auto* attempts = widget<QComboBox>(*pane, "stitchWorkflowAttempt");
  require(stages->isEnabled() && stages->count() > 4, "Running stage selection is disabled");
  auto* graph_scroll = widget<QScrollArea>(*pane, "stitchWorkflowGraphScroll");
  auto* monitor_scroll = widget<QScrollArea>(*pane, "stitchWorkflowMonitorScroll");
  const auto graph_nodes = submitted.value("stages").toArray();
  auto* graph = widget<QWidget>(*pane, "stitchWorkflowGraph");
  const auto check_graph = [&] {
    require(graph_scroll->horizontalScrollBar()->maximum() == 0, "Workflow still requires horizontal traversal");
    const auto buttons = graph->findChildren<QPushButton*>();
    require(buttons.size() == graph_nodes.size(), "Responsive graph lost a diagnostic stage");
    for (const auto& value : graph_nodes) {
      const auto node = value.toObject();
      auto* button = widget<QPushButton>(*graph, qPrintable("stitchWorkflowNode_" + node.value("id").toString()));
      require(
          button->geometry().left() >= 0 && button->geometry().right() < graph->width(),
          "Workflow stage extends beyond the pane");
      require(
          button->toolTip().contains("Prerequisites:") && button->toolTip().contains("Used by:"),
          "Workflow stage tooltip lost dependency explanations");
      for (const auto& dependency : node.value("dependencies").toArray()) {
        auto* parent = widget<QPushButton>(*graph, qPrintable("stitchWorkflowNode_" + dependency.toString()));
        require(parent->geometry().bottom() < button->geometry().top(), "Dependency no longer flows top to bottom");
      }
      for (auto* peer : buttons)
        require(peer == button || !peer->geometry().intersects(button->geometry()), "Responsive stages overlap");
    }
  };
  require(wait([&] { return graph_scroll->horizontalScrollBar()->maximum() == 0; }), "Graph did not fit its pane");
  check_graph();
  const auto original_state = read(root + "/state.json");
  const auto original_palette = QApplication::palette();
  const auto first_id = graph_nodes[0].toObject().value("id").toString();
  const auto first_button = [&] { return widget<QPushButton>(*graph, qPrintable("stitchWorkflowNode_" + first_id)); };
  for (const bool dark : {false, true}) {
    auto colors = original_palette;
    colors.setColor(QPalette::Button, dark ? QColor("#242a32") : QColor("#eeeeee"));
    colors.setColor(QPalette::ButtonText, dark ? Qt::white : Qt::black);
    QApplication::setPalette(colors);
    for (const auto& [status, border] : std::vector<std::pair<QString, QColor>>{
             {"running", QColor("#68b8f0")},
             {"succeeded", QColor("#71ba8c")},
             {"reused", QColor("#71ba8c")},
             {"failed", QColor("#ec939b")},
             {"recovery", QColor("#ec939b")},
             {"waiting", colors.color(QPalette::Mid)}}) {
      auto snapshot = original_state;
      auto entries = snapshot.value("nodes").toArray();
      auto entry = entries[0].toObject();
      entry.insert("state", status);
      entries[0] = entry;
      snapshot.insert("nodes", entries);
      write(root + "/state.json", QJsonDocument(snapshot).toJson());
      require(
          wait([&] { return first_button()->accessibleName().endsWith(" · " + status); }),
          "Graph did not announce the updated stage state");
      for (const bool selected : {false, true}) {
        stages->setCurrentIndex(selected ? 0 : 1);
        auto* button = first_button();
        const auto image = button->grab().toImage();
        require(
            image.pixelColor(12, 7) == colors.color(QPalette::Button) &&
                button->palette().color(QPalette::ButtonText) == colors.color(QPalette::ButtonText),
            "State icon must preserve the theme's neutral node fill and readable text");
        require(button->isChecked() == selected, "Status icon lost the independent selection marker");
        require(!button->icon().isNull() && button->text().endsWith(status), "Status icon hid accessible state text");
        if (status != "waiting") {
          const QColor expected_border = selected ? QColor("#ffd166") : border;
          bool marked = false;
          for (int x = 6; x < image.width() - 6; ++x)
            marked |= image.pixelColor(x, 1) == expected_border;
          require(marked, "Status icon changed the existing state border or selection marker");
          require(button->iconSize() == QSize(20, 20), "Workflow status glyph must be readable at 20 pixels");
          const auto glyph = button->icon().pixmap(20, 20).toImage();
          const QColor expected_color(status == "failed" || status == "recovery" ? "#d64545" : "#229954");
          bool colored = false;
          for (int y = 0; y < glyph.height(); ++y)
            for (int x = 0; x < glyph.width(); ++x) {
              const auto pixel = glyph.pixelColor(x, y);
              colored |= pixel.alpha() > 200 && pixel.red() == expected_color.red() &&
                  pixel.green() == expected_color.green() && pixel.blue() == expected_color.blue();
            }
          require(colored, "Workflow status glyph lost its green completion/running or red failure color");
        }
        const auto screenshots = qEnvironmentVariable("HSTREAM_WORKFLOW_STATUS_SCREENSHOT_DIR");
        if (selected && !screenshots.isEmpty())
          require(
              shell.grab().save(screenshots + "/" + (dark ? "dark-" : "light-") + status + ".png"),
              "Could not capture themed workflow state");
      }
    }
  }
  QApplication::setPalette(original_palette);
  write(root + "/state.json", QJsonDocument(original_state).toJson());
  require(
      wait([&] { return first_button()->accessibleName().endsWith(" · running"); }), "Running state was not restored");
  stages->setCurrentIndex(0);
  QApplication::processEvents();
  graph_scroll->verticalScrollBar()->setValue(std::min(7, graph_scroll->verticalScrollBar()->maximum()));
  const auto selected_stage = stages->currentData();
  const auto selected_attempt = attempts->currentData();
  const int scroll_position = graph_scroll->verticalScrollBar()->value();
  const QSize graph_size = graph->size();
  std::vector<std::pair<QPointer<QPushButton>, QRect>> node_geometry;
  for (auto* button : graph->findChildren<QPushButton*>())
    node_geometry.emplace_back(button, button->geometry());
  const auto unchanged_graph = [&] {
    require(
        graph->size() == graph_size && graph_scroll->verticalScrollBar()->value() == scroll_position &&
            stages->currentData() == selected_stage && attempts->currentData() == selected_attempt,
        "Running animation changed graph dimensions, scrolling or diagnostic selection");
    for (const auto& [button, geometry] : node_geometry)
      require(button && button->geometry() == geometry, "Running animation rebuilt or moved a workflow node");
  };
  const auto observe_icon = [&](bool animated) {
    const auto initial = first_button()->icon().pixmap(20, 20).toImage();
    bool changed = false;
    QElapsedTimer elapsed;
    elapsed.start();
    require(
        wait([&] {
          unchanged_graph();
          changed |= first_button()->icon().pixmap(20, 20).toImage() != initial;
          return elapsed.elapsed() >= 400;
        }),
        "Workflow icon observation stalled");
    require(changed == animated, "Running status must animate only while its graph is visible");
  };
  auto* animation = widget<QTimer>(*graph, "stitchWorkflowAnimation");
  require(animation->isActive(), "Visible running workflow did not start its animation timer");
  observe_icon(true);
  graph->hide();
  QApplication::processEvents();
  require(!animation->isActive(), "Hidden workflow graph kept its animation timer active");
  observe_icon(false);
  graph->show();
  QApplication::processEvents();
  require(animation->isActive(), "Showing a running workflow did not resume its animation timer");
  observe_icon(true);
  graph_scroll->verticalScrollBar()->setValue(0);
  for (const QString status : {"succeeded", "failed"}) {
    auto snapshot = original_state;
    auto entries = snapshot.value("nodes").toArray();
    auto entry = entries[0].toObject();
    entry.insert("state", status);
    entries[0] = entry;
    snapshot.insert("nodes", entries);
    write(root + "/state.json", QJsonDocument(snapshot).toJson());
    require(
        wait([&] { return first_button()->accessibleName().endsWith(" · " + status); }),
        "Terminal workflow icon did not arrive");
    require(!animation->isActive(), "Workflow with only terminal or waiting stages kept animating");
    const auto terminal_icon = first_button()->icon().pixmap(20, 20).toImage();
    QElapsedTimer elapsed;
    elapsed.start();
    require(
        wait([&] {
          require(
              first_button()->icon().pixmap(20, 20).toImage() == terminal_icon,
              "Completed or failed workflow node kept animating");
          return elapsed.elapsed() >= 400;
        }),
        "Terminal workflow icon observation stalled");
  }
  // A finished stage prints how long its worker ran, taken from the attempt
  // that ended it. Each case differs from the one before it, so every card
  // text below belongs to the snapshot just written.
  struct WorkTime {
    QString state, attempt_state;
    QJsonValue elapsed;
    QString status;
  };
  const auto show_work_time = [&](const WorkTime& value) {
    auto snapshot = original_state;
    auto entries = snapshot.value("nodes").toArray();
    auto entry = entries[0].toObject();
    entry.insert("state", value.state);
    QJsonObject details{{"host", "compute-a"}};
    if (!value.elapsed.isUndefined())
      details.insert("elapsed_ms", value.elapsed);
    // An older attempt never speaks for the stage. An empty attempt state
    // stands for a stage with no attempt at all.
    entry.insert(
        "attempts",
        value.attempt_state.isEmpty()
            ? QJsonArray{}
            : QJsonArray{
                  QJsonObject{
                      {"id", "attempt-older"},
                      {"epoch", 0},
                      {"state", "failed"},
                      {"details", QJsonObject{{"elapsed_ms", 1000}}}},
                  QJsonObject{
                      {"id", "attempt-current"}, {"epoch", 0}, {"state", value.attempt_state}, {"details", details}}});
    entries[0] = entry;
    snapshot.insert("nodes", entries);
    write(root + "/state.json", QJsonDocument(snapshot).toJson());
    // Wait first: the message names what the card says once the wait is over.
    const bool announced = wait([&] { return first_button()->accessibleName().endsWith(" · " + value.status); });
    require(
        announced, qPrintable("Stage did not announce \"" + value.status + "\": " + first_button()->accessibleName()));
    return first_button();
  };
  for (const auto& value : std::vector<WorkTime>{
           {"succeeded", "succeeded", 188620, "succeeded · 3m 09s"},
           {"running", "running", 188620, "running"},
           {"failed", "failed", 7249, "failed · 7.2 s"},
           {"succeeded", "failed", 188620, "succeeded"},
           {"unavailable", "unavailable", 0, "unavailable · 0.0 s"},
           {"succeeded", "succeeded", -1, "succeeded"},
           {"unavailable", "unavailable", 3750000, "unavailable · 1h 03m"},
           {"succeeded", "succeeded", 1.5, "succeeded"},
           {"succeeded", "succeeded", 59950, "succeeded · 1m 00s"},
           {"succeeded", "succeeded", "188620", "succeeded"},
           {"failed", "failed", 59949, "failed · 59.9 s"},
           {"succeeded", "succeeded", QJsonValue(QJsonValue::Undefined), "succeeded"},
           {"succeeded", "succeeded", 188620, "succeeded · 3m 09s"},
           {"waiting", "succeeded", 188620, "waiting"},
           {"succeeded", "succeeded", 188620, "succeeded · 3m 09s"},
           {"reused", "reused", 188620, "reused"},
           {"succeeded", "succeeded", 188620, "succeeded · 3m 09s"},
           {"cancelled", "cancelled", 188620, "cancelled"},
           {"succeeded", "succeeded", 188620, "succeeded · 3m 09s"},
           {"blocked", "failed", 188620, "blocked"},
           {"succeeded", "succeeded", 188620, "succeeded · 3m 09s"},
           // 2^53: past the whole numbers a JSON reader is sure to keep exact.
           {"succeeded", "succeeded", 9007199254740992.0, "succeeded"},
           {"succeeded", "succeeded", 188620, "succeeded · 3m 09s"},
           {"succeeded", "", QJsonValue(QJsonValue::Undefined), "succeeded"}}) {
    auto* button = show_work_time(value);
    const bool timed = value.status != value.state;
    const auto duration = value.status.mid(value.state.size() + 3);
    require(
        button->text().endsWith("\n" + value.status) || button->text().endsWith("\n" + value.state + "\n" + duration),
        qPrintable("Stage card does not end with its state and run time: " + button->text()));
    require(
        button->toolTip().contains("Ran for " + duration + "; time waiting in the queue is not counted.") == timed &&
            button->toolTip().contains("Ran for") == timed,
        qPrintable("Stage tooltip misreports its run time: " + button->toolTip()));
  }
  if (const auto screenshots = qEnvironmentVariable("HSTREAM_WORKFLOW_STATUS_SCREENSHOT_DIR"); !screenshots.isEmpty()) {
    // A batch part-way through, for the picture in a change description: every
    // stage before the calibrations has ended, one calibration has failed and
    // the rest are running.
    auto snapshot = original_state;
    auto entries = snapshot.value("nodes").toArray();
    int calibrations = 0;
    QString failed;
    for (int index = 0; index < entries.size(); ++index) {
      auto entry = entries[index].toObject();
      const auto kind = entry.value("kind").toString();
      QString state = "succeeded";
      int elapsed = kind == "experiment-create"  ? 2140 + 890 * index
          : kind == "experiment-baseline"        ? 254280
          : kind == "experiment-scan"            ? 133160
          : kind == "experiment-materialize"     ? 103120
          : kind == "experiment-reuse-selection" ? 18300
                                                 : 188230;
      if (kind == "experiment-run" && ++calibrations == 2) {
        state = "failed";
        elapsed = 41210;
        failed = entry.value("id").toString();
      } else if (kind == "experiment-run" && calibrations > 2) {
        state = "running";
        elapsed = -1;
      }
      QJsonObject details{{"host", "compute-a"}};
      if (elapsed >= 0)
        details.insert("elapsed_ms", elapsed);
      entry.insert("state", state);
      entry.insert(
          "attempts",
          QJsonArray{QJsonObject{{"id", "attempt-current"}, {"epoch", 0}, {"state", state}, {"details", details}}});
      entries[index] = entry;
    }
    snapshot.insert("nodes", entries);
    write(root + "/state.json", QJsonDocument(snapshot).toJson());
    require(
        wait([&] {
          auto* button = graph->findChild<QPushButton*>("stitchWorkflowNode_" + failed);
          return button && button->accessibleName().contains(" · failed");
        }),
        "The pictured batch did not arrive");
    require(graph->grab().save(screenshots + "/work-time.png"), "Could not capture finished stages' run times");
  }
  // The time stays beside the state where the card has room for both, so a
  // stage that finishes does not move the graph, and takes its own line where
  // it does not. Two font sizes make each case certain at any card width.
  const auto original_font = QApplication::font();
  for (const bool roomy : {true, false}) {
    auto font = original_font;
    font.setPixelSize(roomy ? 7 : 22);
    QApplication::setFont(font);
    auto* running = show_work_time({"running", "running", QJsonValue(QJsonValue::Undefined), "running"});
    require(running->font().pixelSize() == font.pixelSize(), "Workflow stage cards ignored the application font");
    const int running_lines = running->text().count('\n');
    auto* button = show_work_time({"unavailable", "unavailable", 3599499, "unavailable · 59m 59s"});
    const int area = button->width() - 70;
    require(
        (button->fontMetrics().horizontalAdvance("unavailable · 59m 59s") <= area) == roomy,
        "The font sizes chosen for this check no longer decide whether a run time fits its card");
    require(
        button->text().endsWith(roomy ? "\nunavailable · 59m 59s" : "\nunavailable\n59m 59s"),
        qPrintable("Run time is on the wrong line for its card: " + button->text()));
    require(
        button->text().count('\n') == running_lines + (roomy ? 0 : 1),
        "A run time that fits beside the state must not add a line to the card");
    if (!roomy)
      for (const auto* line : {"unavailable", "59m 59s"})
        require(button->fontMetrics().horizontalAdvance(line) <= area, "A wrapped run time still overflows its card");
  }
  QApplication::setFont(original_font);
  write(root + "/state.json", QJsonDocument(original_state).toJson());
  require(
      wait([&] { return first_button()->accessibleName().endsWith(" · running"); }), "Running state was not restored");
  const auto shared = stage(submitted, "experiment-materialize", "candidate-2");
  auto* shared_button = widget<QPushButton>(*graph, qPrintable("stitchWorkflowNode_" + shared.value("id").toString()));
  shared_button->click();
  require(
      stages->currentData().toString() == shared.value("id").toString(),
      "Clicking shared frames did not select its diagnostic stage");
  const auto description = widget<QPlainTextEdit>(*pane, "stitchWorkflowDetails")->toPlainText();
  require(
      description.contains("Find player-rich frames") && description.contains("Use shared frames (CPU)") &&
          description.contains("Calibrate · 100 CP"),
      "Shared parent details did not explain its fan-out");
  auto legacy = read(root + "/state.json");
  auto legacy_nodes = legacy.value("nodes").toArray();
  for (int index = 0; index < legacy_nodes.size(); ++index) {
    auto node = legacy_nodes[index].toObject();
    if (node.value("id") == shared.value("id")) {
      node.insert("label", "Materialize · 27");
      legacy_nodes[index] = node;
    }
  }
  legacy.insert("nodes", legacy_nodes);
  write(root + "/state.json", QJsonDocument(legacy).toJson());
  require(
      wait([&] { return stages->currentText().startsWith("Extract selected frames · #27"); }),
      "A sealed legacy plan still displays internal stage jargon");
  require(read(root + "/state.json") == legacy, "Display relabeling modified the sealed snapshot");
  auto* expand = widget<QPushButton>(*pane, "expandStitchWorkflowButton");
  expand->click();
  auto* expanded = widget<QDialog>(*pane, "stitchWorkflowExpandedWindow");
  require(
      wait([&] { return expanded->isVisible() && graph_scroll->viewport()->width() > 800; }),
      "Expand workflow did not provide a wide live monitor");
  require(
      expanded->windowFlags().testFlag(Qt::WindowMaximizeButtonHint) && expanded->isSizeGripEnabled(),
      "Expanded workflow cannot maximize or resize");
  check_graph();
  require(animation->isActive(), "Expanded workflow lost its running animation");
  require(stages->currentData().toString() == shared.value("id").toString(), "Expanding workflow lost stage selection");
  const int expanded_height = graph_scroll->viewport()->height();
  expanded->resize(expanded->width(), expanded->height() + 150);
  require(
      wait([&] { return graph_scroll->viewport()->height() >= expanded_height + 100; }),
      "Expanded workflow did not give extra height to the graph");
  const auto expanded_screenshot = qEnvironmentVariable("HSTREAM_WORKFLOW_EXPANDED_SCREENSHOT");
  if (!expanded_screenshot.isEmpty())
    require(expanded->grab().save(expanded_screenshot), "Could not capture expanded workflow");
  expand->click();
  require(
      wait([&] { return !pane->findChild<QDialog*>("stitchWorkflowExpandedWindow"); }),
      "Restore workflow left its detached window open");
  require(
      stages->currentData().toString() == shared.value("id").toString() && graph_scroll->window() == &shell,
      "Restore workflow lost selection or detached the monitor");
  expand->click();
  widget<QDialog>(*pane, "stitchWorkflowExpandedWindow")->close();
  require(wait([&] { return graph_scroll->window() == &shell; }), "Closing expanded workflow did not restore it");
  stages->setCurrentIndex(0);
  require(
      wait([&] { return graph_scroll->viewport()->height() > 150; }), "Workflow graph left spare pane space unused");
  const int graph_height = graph_scroll->viewport()->height();
  shell.resize(700, 850);
  require(
      wait([&] { return graph_scroll->viewport()->height() >= graph_height + 150; }),
      "Growing the workflow pane did not grow the graph viewport");
  shell.resize(460, 350);
  require(wait([&] { return graph_scroll->viewport()->width() < 450; }), "Graph did not shrink with the pane");
  check_graph();
  auto* retry_control = widget<QPushButton>(*pane, "retryStitchWorkflowStageButton");
  require(
      wait([&] { return monitor_scroll->verticalScrollBar()->maximum() > 0; }), "Small monitor cannot scroll controls");
  monitor_scroll->ensureWidgetVisible(retry_control);
  require(
      wait([&] {
        return monitor_scroll->viewport()->rect().contains(
            QRect(retry_control->mapTo(monitor_scroll->viewport(), QPoint()), retry_control->size()));
      }),
      "Small workflow pane left its retry control unreachable");
  shell.resize(700, 650);
  monitor_scroll->verticalScrollBar()->setValue(0);
  auto* detail_log = widget<QPlainTextEdit>(*pane, "stitchWorkflowDetails");
  auto* detail_scroll = detail_log->verticalScrollBar();
  auto detail_state = read(root + "/state.json");
  auto detail_nodes = detail_state.value("nodes").toArray();
  auto detail_node = detail_nodes[0].toObject();
  QString reason;
  for (int line = 0; line < 100; ++line)
    reason += QString("Diagnostic line %1\n").arg(line);
  const auto update_details = [&](const QString& line) {
    reason += line;
    detail_node.insert("reason", reason);
    detail_nodes[0] = detail_node;
    detail_state.insert("nodes", detail_nodes);
    write(root + "/state.json", QJsonDocument(detail_state).toJson());
    require(wait([&] { return detail_log->toPlainText().contains(line); }), "Workflow detail poll did not arrive");
  };
  update_details("Initial diagnostic tail\n");
  require(
      detail_scroll->maximum() > 0 && detail_scroll->value() == detail_scroll->maximum(),
      "Workflow details did not follow the newest diagnostic");
  update_details("Next diagnostic tail\n");
  require(detail_scroll->value() == detail_scroll->maximum(), "Workflow detail append reset scrolling");
  QWheelEvent detail_wheel(
      QPointF(4, 4),
      QPointF(detail_log->viewport()->mapToGlobal(QPoint(4, 4))),
      QPoint(),
      QPoint(0, 120),
      Qt::NoButton,
      Qt::NoModifier,
      Qt::NoScrollPhase,
      false);
  QApplication::sendEvent(detail_log->viewport(), &detail_wheel);
  require(detail_scroll->value() < detail_scroll->maximum(), "Workflow details ignored wheel scrollback");
  detail_scroll->setValue(20);
  update_details("Diagnostic while reading\n");
  require(detail_scroll->value() == 20, "Workflow detail append moved the reader");
  QTextCursor detail_selection(detail_log->document());
  detail_selection.setPosition(10);
  detail_selection.setPosition(20, QTextCursor::KeepAnchor);
  detail_log->setTextCursor(detail_selection);
  detail_scroll->setValue(20);
  QElapsedTimer detail_poll;
  detail_poll.start();
  require(wait([&] { return detail_poll.elapsed() > 400; }), "Workflow detail polling stalled");
  require(
      detail_log->textCursor().selectedText() == detail_selection.selectedText() && detail_scroll->value() == 20,
      "Unchanged workflow details erased selection or reset scrolling");
  detail_scroll->setValue(detail_scroll->maximum());
  update_details("Diagnostic following again\n");
  require(detail_scroll->value() == detail_scroll->maximum(), "Workflow details did not resume following");
  detail_node.insert("state", "failed");
  update_details("Calibration failed: inspect retained output\n");
  stages->setCurrentIndex(1);
  auto* node_log = widget<QToolButton>(*graph, qPrintable("stitchWorkflowNodeLog_" + first_id));
  require(!node_log->icon().isNull(), "Workflow node log action has no icon");
  node_log->click();
  require(stages->currentData().toString() == first_id, "Node log opened another stage's diagnostics");
  auto* log_window = widget<QDialog>(*pane, "stitchWorkflowLogWindow");
  require(
      wait([&] {
        return widget<QPlainTextEdit>(*pane, "stitchWorkflowLog")->toPlainText().contains("Calibration failed:");
      }),
      "Node log action lost the failure reason");
  require(
      log_window->isVisible() && log_window->isSizeGripEnabled() &&
          log_window->windowFlags().testFlag(Qt::WindowMaximizeButtonHint),
      "Workflow node log must stay open in a resizable window");
  detail_poll.restart();
  require(wait([&] { return detail_poll.elapsed() > 400; }), "Node log polling stalled");
  require(log_window->isVisible(), "Workflow polling dismissed the node log");
  write(root + "/state.json", QJsonDocument(original_state).toJson());
  pane->showLog();
  require(
      wait([&] {
        auto* log = pane->findChild<QPlainTextEdit*>("stitchWorkflowLog");
        return log && log->toPlainText().contains("attempt-current retained log");
      }),
      "Running attempt log was not available");
  auto* log = widget<QPlainTextEdit>(*pane, "stitchWorkflowLog");
  auto* log_scroll = log->verticalScrollBar();
  QByteArray output;
  for (int line = 0; line < 200; ++line)
    output += "Workflow output " + QByteArray::number(line) + '\n';
  const auto update_log = [&](const QByteArray& marker) {
    output += marker;
    write(root + "/log.txt", output);
    require(wait([&] { return log->toPlainText().endsWith(QString::fromUtf8(marker)); }), "Log poll did not arrive");
  };
  update_log("Initial tail\n");
  require(
      log_scroll->maximum() > 0 && log_scroll->value() == log_scroll->maximum(), "Workflow log did not open at tail");
  update_log("Job started\n[stderr] Decoder detail\n**PERF: 42 fps\nWARNING: frame late\nlibpng error: IDAT CRC\n");
  const auto color = [&](const QString& sample) {
    const auto cursor = log->document()->find(sample);
    require(!cursor.isNull(), "Stage output lost text");
    return cursor.charFormat().foreground().color();
  };
  require(
      color("Decoder detail") != color("Job started") && color("WARNING: frame late") != color("Decoder detail") &&
          color("libpng error") != color("WARNING: frame late") && color("**PERF:") != color("Job started"),
      "Stage log lost its stream or severity colors");
  output += "\x1b[34mFirst ANSI line\nSecond ANSI line";
  write(root + "/log.txt", output);
  require(wait([&] { return log->toPlainText().endsWith("Second ANSI line"); }), "Multiline ANSI did not arrive");
  const QColor blue = log->palette().color(QPalette::Base).lightness() < 128 ? QColor("#81a1c1") : QColor("#1d4ed8");
  require(color("First ANSI line") == blue && color("Second ANSI line") == blue, "Multiline color was lost");
  update_log(" continued\nThird ANSI line");
  require(color("continued") == blue && color("Third ANSI line") == blue, "Appended log lost its active color");
  output += "\x1b[0m\n";
  const auto log_screenshot = qEnvironmentVariable("HSTREAM_WORKFLOW_LOG_SCREENSHOT");
  if (!log_screenshot.isEmpty())
    require(log_window->grab().save(log_screenshot), "Could not capture persistent node log");
  update_log("New tail\n");
  require(log_scroll->value() == log_scroll->maximum(), "Workflow polling lost tail following");
  log_scroll->setValue(30);
  const int reading_position = log_scroll->value();
  update_log("While reading history\n");
  require(log_scroll->value() == reading_position, "Workflow polling moved the reader's scroll position");
  QTextCursor selection(log->document());
  selection.setPosition(10);
  selection.setPosition(20, QTextCursor::KeepAnchor);
  log->setTextCursor(selection);
  log_scroll->setValue(reading_position);
  QElapsedTimer unchanged;
  unchanged.start();
  require(wait([&] { return unchanged.elapsed() > 400; }), "Unchanged log polling stalled");
  require(log->textCursor().selectedText() == selection.selectedText(), "Unchanged polling erased log selection");
  require(log_scroll->value() == reading_position, "Unchanged polling reset the scrollbar");
  log_scroll->setValue(log_scroll->maximum());
  update_log("Following again\n");
  require(log_scroll->value() == log_scroll->maximum(), "Returning to the bottom did not resume following");
  log->window()->resize(600, 300);
  QApplication::processEvents();
  require(log_scroll->value() == log_scroll->maximum(), "Resizing the workflow log lost the tail");
  output = output.mid(output.indexOf("Workflow output 100"));
  update_log("Rotated tail\n");
  require(log_scroll->value() == log_scroll->maximum(), "Replacing a bounded log tail reset scrolling");
  log_scroll->setValue(15);
  stages->setCurrentIndex((stages->currentIndex() + 1) % stages->count());
  require(wait([&] { return log->toPlainText().startsWith("No attempt log"); }), "Stage change did not update the log");
  stages->setCurrentIndex(0);
  require(wait([&] { return log->toPlainText().endsWith("Rotated tail\n"); }), "Stage log was not restored");
  require(log_scroll->value() == log_scroll->maximum(), "Selecting an attempt did not start at its tail");
  QFile::remove(root + "/log.txt");
  write(root + "/hold-log-response", "hold");
  require(wait([&] { return QFileInfo::exists(root + "/log-request-started"); }), "Log request was not held");
  auto pending_state = read(root + "/state.json");
  auto pending_nodes = pending_state.value("nodes").toArray();
  auto other_node = pending_nodes[1].toObject();
  other_node.insert("reason", "Diagnostics for the newly selected stage");
  other_node.insert("attempts", QJsonArray{QJsonObject{{"id", "attempt-other"}, {"epoch", 0}, {"state", "failed"}}});
  pending_nodes[1] = other_node;
  pending_state.insert("nodes", pending_nodes);
  write(root + "/state.json", QJsonDocument(pending_state).toJson());
  stages->setCurrentIndex(1);
  require(
      wait([&] { return attempts->currentData().toString() == "attempt-other"; }), "Other attempt was not observed");
  require(
      log->window()->windowTitle().contains(other_node.value("label").toString()) &&
          log->toPlainText().contains("Diagnostics for the newly selected stage") &&
          (log->toPlainText().endsWith("Loading attempt log…") ||
           log->toPlainText().endsWith("attempt-other retained log")) &&
          !log->toPlainText().contains("attempt-current retained log"),
      "Stage selection displayed the previous log under a new title while its request was pending");
  require(
      wait([&] { return log->toPlainText().endsWith("attempt-other retained log"); }),
      "An outstanding request for the old attempt blocked the new stage log");
  QFile::remove(root + "/hold-log-response");
  require(
      !log->toPlainText().contains("attempt-current retained log"), "Late response replaced the selected stage log");
  QFile::remove(root + "/log-request-started");
  write(root + "/state.json", QJsonDocument(original_state).toJson());
  stages->setCurrentIndex(0);
  require(
      wait([&] { return log->toPlainText().endsWith("attempt-current retained log"); }),
      "Original log was not restored");
  QJsonObject state = read(root + "/state.json");
  state.insert("state", "failed");
  auto nodes = state.value("nodes").toArray();
  auto node = nodes[0].toObject();
  node.insert("state", "failed");
  auto history = node.value("attempts").toArray();
  auto old = history[0].toObject();
  old.insert("state", "failed");
  history[0] = old;
  node.insert("attempts", history);
  nodes[0] = node;
  state.insert("nodes", nodes);
  write(root + "/state.json", QJsonDocument(state).toJson());
  auto* retry = widget<QPushButton>(*pane, "retryStitchWorkflowStageButton");
  state.insert("owner_released", false);
  write(root + "/state.json", QJsonDocument(state).toJson());
  require(
      wait([&] {
        return widget<QPlainTextEdit>(*pane, "stitchWorkflowDetails")->toPlainText().contains("State: failed");
      }),
      "Terminal stage was not observed");
  require(pane->active() && !retry->isEnabled(), "Terminal stage bypassed pending ownership release");
  state.insert("owner_released", true);
  write(root + "/state.json", QJsonDocument(state).toJson());
  require(wait([&] { return retry->isEnabled(); }), "Failed selected stage cannot retry");
  for (auto* button : pane->findChildren<QPushButton*>())
    require(!button->icon().isNull(), "Workflow action has no icon");
  retry->click();
  require(
      wait([&] { return attempts->count() == 2 && pane->active(); }),
      "Retry did not retain history and start a new epoch");
  attempts->setCurrentIndex(0);
  require(
      wait([&] {
        return widget<QPlainTextEdit>(*pane, "stitchWorkflowLog")
            ->toPlainText()
            .contains("attempt-current retained log");
      }),
      "Old attempt log selection was lost");
  widget<QToolButton>(*graph, qPrintable("stitchWorkflowNodeLog_" + first_id))->click();
  require(
      wait([&] { return log->toPlainText().contains("attempt-retry retained log"); }),
      "Reopening the document icon kept an earlier attempt");
  const auto id = pane->workflowId();
  const auto screenshot = qEnvironmentVariable("HSTREAM_WORKFLOW_SCREENSHOT");
  if (!screenshot.isEmpty())
    require(shell.grab().save(screenshot), "Could not capture workflow pane screenshot");
  delete pane;
  QApplication::processEvents();
  QFile calls(root + "/calls");
  require(calls.open(QIODevice::ReadOnly), "Cannot read calls");
  require(!calls.readAll().contains("cancel"), "Closing workflow pane cancelled compute");
  calls.close();
  pane = new StitchingWorkflow(
      QString::fromStdString(store.game_directory.string()), root, environment, baseline, content);
  content_layout->addWidget(pane);
  pane->attach(id);
  require(wait([&] { return pane->hasSelection(); }), "Reopening did not restore workflow status");
  require(
      wait([&] {
        return widget<QComboBox>(*pane, "stitchWorkflowProfile")->currentData().toString() == "gpu" &&
            widget<QSpinBox>(*pane, "stitchWorkflowParallel")->value() == 3;
      }),
      "Reopening did not restore the frozen profile and parallel limit");
  pane->cancel();
  require(
      wait([&] { return !pane->active() && !pane->busy(); }), "Explicit cancellation did not use the current epoch");
  delete pane;
}
void retryFailedStages(const QString& root, YAML::Node baseline) {
  auto state = read(root + "/state.json");
  auto nodes = state.value("nodes").toArray();
  const QStringList states{"succeeded", "failed", "unavailable", "blocked", "cancelled"};
  for (int index = 0; index < nodes.size(); ++index) {
    auto node = nodes[index].toObject();
    node.insert("state", states[std::min(index, int(states.size()) - 1)]);
    nodes[index] = node;
  }
  state.insert("state", "failed");
  state.insert("owner_released", false);
  state.insert("nodes", nodes);
  write(root + "/state.json", QJsonDocument(state).toJson());
  baseline["workflow"]["registry"] = root.toStdString();
  baseline["workflow"]["poll_interval_ms"] = 100;
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert("WORKFLOW_TEST_ROOT", root);
  StitchingWorkflow pane(root + "/game", root, environment, baseline, nullptr);
  pane.attach(state.value("workflow_id").toString());
  auto* retry = widget<QPushButton>(pane, "retryStitchWorkflowStageButton");
  auto* retry_failed = widget<QPushButton>(pane, "retryFailedStitchWorkflowButton");
  auto* stages = widget<QComboBox>(pane, "stitchWorkflowStage");
  require(wait([&] { return stages->count() == nodes.size(); }), "Bulk retry fixture did not attach");
  require(!retry_failed->isEnabled(), "Bulk retry bypassed pending cleanup");
  state.insert("owner_released", true);
  write(root + "/state.json", QJsonDocument(state).toJson());
  require(wait([&] { return retry_failed->isEnabled(); }), "Bulk retry requires a failed stage selection");
  require(!retry->isEnabled(), "Successful selected stage became retryable");
  require(!retry_failed->icon().isNull(), "Bulk retry has no action icon");
  pane.setEditingEnabled(false, false);
  require(!retry_failed->isEnabled(), "Bulk retry ignored the dialog editing fence");
  pane.setEditingEnabled(true, false);
  write(root + "/lose-retry-response", "lost");
  QFile calls(root + "/calls");
  require(calls.open(QIODevice::ReadOnly), "Cannot inspect retry calls");
  const int before = calls.readAll().count("retry\n");
  calls.close();
  retry_failed->click();
  require(!retry_failed->isEnabled() && !retry->isEnabled(), "In-flight retry allowed another request");
  retry_failed->click();
  require(wait([&] { return !pane.busy() && pane.active(); }), "Lost bulk retry response was not reconciled");
  QFile::remove(root + "/lose-retry-response");
  require(calls.open(QIODevice::ReadOnly), "Cannot inspect completed retry calls");
  require(calls.readAll().count("retry\n") == before + 1, "Bulk retry submitted more than one request");
  const auto ids = read(root + "/retry-stages.json").value("ids").toArray();
  require(
      ids == QJsonArray{nodes[1].toObject().value("id"), nodes[2].toObject().value("id")},
      "Bulk retry did not select exactly the failed and unavailable stages");
  const auto retried = read(root + "/state.json");
  require(retried.value("epoch").toInt() == state.value("epoch").toInt() + 1, "Bulk retry split workflow epochs");
  require(retried.value("limits") == state.value("limits"), "Bulk retry changed the parallel stage limit");
  require(retried.value("nodes").toArray()[0] == nodes[0], "Bulk retry changed a successful stage");
  require(!retry_failed->isEnabled(), "Running workflow enabled bulk retry");
}

void restartRetainedBatch(const QString& root, const StitchingExperimentStore& store, YAML::Node baseline) {
  auto state = read(root + "/state.json");
  auto rows = catalog(store);
  rows.experiments.resize(1);
  auto& row = rows.experiments.front();
  row.state = "failed";
  row.failure = "Interrupted calibration";
  row.workflow_id = state.value("workflow_id").toString().toStdString();
  const auto key =
      QString::fromStdString(row.workspace.game_directory.lexically_relative(store.directory).generic_string());
  QJsonArray nodes;
  const QStringList states{"succeeded", "failed", "cancelled", "failed"};
  for (int index = 0; index < states.size(); ++index) {
    nodes.append(
        QJsonObject{
            {"id", QString("restart-%1").arg(index)},
            {"candidate_id", index == 3 ? "removed" : key},
            {"kind", "experiment-run"},
            {"label", QString("Stage %1").arg(index)},
            {"state", states[index]},
            {"dependencies", QJsonArray{}},
            {"attempts", QJsonArray{}},
            {"reason", ""}});
  }
  state.insert("nodes", nodes);
  state.insert("state", "failed");
  state.insert("owner_released", true);
  write(root + "/state.json", QJsonDocument(state).toJson());
  require(QDir().mkpath(QString::fromStdString(store.directory.string())), "Cannot prepare restart catalog");
  baseline["workflow"]["registry"] = root.toStdString();
  baseline["workflow"]["poll_interval_ms"] = 100;
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert("WORKFLOW_TEST_ROOT", root);
  StitchingWorkflow pane(root + "/game", root, environment, baseline, nullptr);
  pane.setCandidates({key});
  pane.attach(state.value("workflow_id").toString(), false);
  require(
      wait([&] { return widget<QComboBox>(pane, "stitchWorkflowStage")->count() == 4; }),
      "Restart fixture did not attach");
  pane.start(store, rows);
  bool stopped = false;
  pane.cancel([&](bool result) { stopped = result; });
  require(stopped && !pane.active(), "Stopping history lookup retained the restart queue");
  require(
      read(root + "/state.json").value("epoch") == state.value("epoch"), "Stopping history lookup submitted a retry");
  pane.start(store, rows);
  require(
      wait([&] { return read(root + "/state.json").value("epoch").toInt() > state.value("epoch").toInt(); }),
      "Start did not retry retained failures");
  const auto retried = read(root + "/retry-stages.json");
  require(
      retried.value("ids").toArray() == QJsonArray{"restart-1", "restart-2"},
      "Restart included a success or removed candidate");
  require(retried.value("candidates").toArray() == QJsonArray{key}, "Restart did not scope catalog ownership");
  auto current = read(root + "/state.json");
  require(current.value("nodes").toArray()[0] == nodes[0], "Restart changed a successful prerequisite");
  current.insert("state", "succeeded");
  current.insert("owner_released", true);
  QJsonArray completed;
  for (int index = 0; index < 3; ++index) {
    auto node = current.value("nodes").toArray()[index].toObject();
    node.insert("state", "succeeded");
    completed.append(node);
  }
  current.insert("nodes", completed);
  write(root + "/state.json", QJsonDocument(current).toJson());
  require(wait([&] { return !pane.active() && !pane.busy(); }), "Completed restart did not release the dialog");
}

int controllerCalls(const QString& root, const QByteArray& operation) {
  QFile calls(root + "/calls");
  require(calls.open(QIODevice::ReadOnly), "Cannot inspect controller calls");
  return calls.readAll().count(operation + "\n");
}

void publishSnapshot(const QString& path, const QJsonObject& value) {
  QSaveFile file(path);
  const auto bytes = QJsonDocument(value).toJson();
  require(
      file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit(),
      "Cannot atomically publish controller fixture status");
}

void dialogSubmissionRecovery(const QString& root) {
  const QString screenshots = qEnvironmentVariable("HSTREAM_WORKFLOW_RECOVERY_SCREENSHOT_DIR");
  require(screenshots.isEmpty() || QDir().mkpath(screenshots), "Cannot prepare submission recovery screenshots");
  for (const QString scenario :
       {"timeout",
        "empty",
        "malformed",
        "crashed",
        "wrong-workflow",
        "older-status",
        "failed",
        "controller-warning",
        "controller-error",
        "cancel-error",
        "controller-warning-unrelated",
        "cleanup",
        "unrelated-error",
        "rejected",
        "launch-failure"}) {
    std::cout << "Submission response scenario: " << scenario.toStdString() << std::endl;
    const QString fixture = root + "/response-" + scenario;
    const QString game = fixture + "/game";
    const QString launcher = fixture + "/scripts/hstream-workflow";
    require(
        QDir().mkpath(fixture + "/scripts") && QDir().mkpath(game + "/_hockeymon"), "Cannot prepare response fixture");
    write(launcher, kController);
    require(
        QFile::setPermissions(launcher, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner),
        "Cannot make response fixture executable");
    write(fixture + "/profiles.json", QJsonDocument(profiles()).toJson());
    write(
        game + "/_hockeymon/config.yaml",
        ("game:\n  videos:\n    left: [left.mp4]\n    right: [right.mp4]\nworkflow:\n  registry: " + fixture +
         "\n  poll_interval_ms: 100\n  command_timeout_seconds: 1\n")
            .toUtf8());
    write(game + "/left.mp4", "left");
    write(game + "/right.mp4", "right");
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert("WORKFLOW_TEST_ROOT", fixture);
    StitchingExperimentDialog dialog(
        game, "/bin/false", fixture, game + "/_hockeymon/config.yaml", environment, 100, 1, "00:00:00");
    dialog.show();
    auto* workflow = static_cast<StitchingWorkflow*>(widget<QWidget>(dialog, "stitchingWorkflowPane"));
    auto* profile = widget<QComboBox>(dialog, "stitchWorkflowProfile");
    auto* start = widget<QPushButton>(dialog, "startStitchExperimentBatchButton");
    auto* status = widget<QLabel>(dialog, "stitchExperimentStatus");
    auto* stages = widget<QComboBox>(dialog, "stitchWorkflowStage");
    const auto is_error = [&] { return status->styleSheet().contains("#b42318"); };
    QJsonObject observed;
    QStringList notices;
    const auto message = workflow->message;
    workflow->message = [&](const QString& value, bool error, const QString& replaces) {
      notices << value;
      message(value, error, replaces);
    };
    const auto snapshot_changed = workflow->snapshotChanged;
    workflow->snapshotChanged = [&](const QJsonObject& value) {
      observed = value;
      snapshot_changed(value);
    };
    widget<QPushButton>(dialog, "addStitchExperimentsToBatchButton")->click();
    require(
        wait([&] { return start->isEnabled() && profile->count() == 2; }),
        "Response fixture did not prepare one candidate");
    require(
        widget<QTableWidget>(dialog, "stitchExperimentCandidates")->rowCount() == 1,
        "Response fixture needs one candidate");
    profile->setCurrentIndex(1);
    const bool definite = scenario == "rejected" || scenario == "launch-failure";
    if (scenario == "launch-failure")
      require(
          QFile::setPermissions(launcher, QFileDevice::ReadOwner | QFileDevice::WriteOwner),
          "Cannot model a controller launch failure");
    else if (scenario == "rejected")
      write(fixture + "/reject-submit", "rejected");
    else {
      write(fixture + "/hold-status-response", "held");
      write(
          fixture + "/submit-response-mode",
          (scenario == "timeout" || scenario == "malformed" || scenario == "crashed" ? scenario : QString("empty"))
              .toUtf8());
    }
    QElapsedTimer submission;
    submission.start();
    start->click();
    if (definite) {
      require(
          wait([&] { return !workflow->busy() && !workflow->active() && is_error(); }),
          "Definite submission failure did not remain visible or release admission");
      const QString failure = status->text();
      require(
          failure.contains(
              scenario == "rejected" ? "Resource profile changed" : "Could not start the workflow command") &&
              workflow->workflowId().isEmpty(),
          "Definite rejection and launch failure lost their distinct diagnostics");
      QElapsedTimer retained;
      retained.start();
      require(wait([&] { return retained.elapsed() >= 250; }), "Cannot observe retained submission failure");
      require(
          status->text() == failure && is_error() && controllerCalls(fixture, "status") == 0 &&
              controllerCalls(fixture, "submit") == (scenario == "rejected" ? 1 : 0) &&
              controllerCalls(fixture, "cancel") == 0,
          "Definite submission failure was cleared, polled, resubmitted or cancelled");
      continue;
    }
    const QString diagnostic = scenario == "timeout" ? "timed out after 1 seconds"
        : scenario == "malformed"                    ? "invalid response"
        : scenario == "crashed"                      ? "stopped unexpectedly"
                                                     : "empty response";
    require(
        wait([&] { return is_error() && status->text().contains(diagnostic) && !workflow->busy(); }),
        "Submission response failure did not show its distinct diagnostic in the dialog");
    require(
        status->text().contains("Do not start it again") && workflow->active() && !start->isEnabled() &&
            observed.isEmpty(),
        "An uncertain submission was treated as rejected or resolved before exact status arrived");
    if (scenario == "timeout") {
      require(submission.elapsed() >= 800, "Timeout fixture did not exercise the configured command timer");
      if (!screenshots.isEmpty())
        require(
            dialog.grab().save(screenshots + "/submission-timeout-unconfirmed.png"), "Cannot capture pending timeout");
    }
    auto current = read(fixture + "/state.json");
    require(
        current.value("workflow_id") == workflow->workflowId(), "Response recovery changed the intended workflow ID");
    const auto set_state = [&](QJsonObject& value, const QString& state, bool released) {
      value.insert("state", state);
      value.insert("owner_released", released);
      auto nodes = value.value("nodes").toArray();
      for (int index = 0; index < nodes.size(); ++index) {
        auto node = nodes[index].toObject();
        node.insert("state", state == "queued" ? "waiting" : state);
        nodes[index] = node;
      }
      value.insert("nodes", nodes);
    };
    if (scenario == "timeout" || scenario == "cleanup")
      set_state(current, "succeeded", scenario == "timeout");
    else if (scenario == "failed")
      set_state(current, "failed", true);
    else if (scenario == "empty")
      set_state(current, "queued", false);
    const QString controller_key = scenario.startsWith("controller-warning") ? "controller_warning"
        : scenario == "controller-error" || scenario == "failed"             ? "controller_error"
        : scenario == "cancel-error"                                         ? "cancel_error"
                                                                             : "";
    const QString controller_detail = controller_key == "controller_warning" ? "Controller heartbeat is unavailable."
        : controller_key == "cancel_error" ? "Cancellation could not confirm ownership."
                                           : "Controller could not reconcile its state.";
    if (!controller_key.isEmpty()) {
      current.insert(controller_key, QJsonObject{{"error", controller_detail}});
      if (controller_key == "controller_warning") {
        set_state(current, "queued", false);
        current.insert("controller_online", false);
      }
    }
    if (scenario == "older-status") {
      current.insert("epoch", 2);
      current.insert("revision", 5);
    }
    publishSnapshot(fixture + "/state.json", current);
    if (scenario == "wrong-workflow") {
      auto wrong = current;
      wrong.insert("workflow_id", "unrelated-workflow");
      set_state(wrong, "succeeded", true);
      publishSnapshot(fixture + "/status-override.json", wrong);
    }
    const QString unrelated = "Preview output could not be opened; check the selected display.";
    if (scenario == "unrelated-error") {
      workflow->message(unrelated, true, {});
      write(fixture + "/status-unavailable", "1000");
    }
    QFile::remove(fixture + "/hold-status-response");
    if (scenario == "unrelated-error") {
      require(
          wait([&] {
            return std::any_of(notices.begin(), notices.end(), [](const QString& value) {
              return value.startsWith("Workflow status is temporarily unavailable:");
            });
          }),
          "Unrelated-error fixture did not observe a failed status poll");
      require(
          status->text() == unrelated && is_error() && observed.isEmpty(),
          "A repeated response warning overwrote a newer unrelated dialog error");
      QFile::remove(fixture + "/status-unavailable");
    }
    if (scenario == "wrong-workflow") {
      require(
          wait([&] { return status->text().startsWith("Waiting for current status of this workflow."); }),
          "A different workflow response did not remain unresolved");
      require(
          observed.isEmpty() && stages->count() == 0 && is_error() && workflow->active() && !start->isEnabled(),
          "A different workflow response rendered success or prematurely released submission admission");
      QFile::remove(fixture + "/status-override.json");
    }
    require(wait([&] { return observed == current; }), "Current exact workflow status did not recover the submission");
    if (scenario == "unrelated-error")
      require(status->text() == unrelated && is_error(), "Status recovery overwrote a newer unrelated dialog error");
    else if (scenario == "failed")
      require(
          status->text().startsWith("Workflow confirmed: failed.") && is_error() &&
              status->text().contains("open its log") && !workflow->active(),
          "Recovered failed work was presented as a successful response recovery");
    else if (scenario == "timeout" || scenario == "cleanup") {
      require(
          !is_error() && status->text().startsWith("Workflow confirmed: succeeded.") &&
              (scenario == "cleanup" ? status->text().contains("Waiting for resource cleanup.") &&
                       !status->text().contains("ready to preview") && workflow->active()
                                     : status->text().contains("ready to preview") && !workflow->active()),
          "Recovered success either retained its transport error or claimed readiness before cleanup");
      if (scenario == "timeout" && !screenshots.isEmpty())
        require(
            dialog.grab().save(screenshots + "/submission-timeout-recovered.png"), "Cannot capture recovered success");
      if (scenario == "cleanup") {
        current.insert("owner_released", true);
        current.insert("revision", current.value("revision").toInt() + 1);
        publishSnapshot(fixture + "/state.json", current);
        require(
            wait([&] {
              return observed == current && !workflow->active() && !is_error() &&
                  status->text().contains("ready to preview") &&
                  !status->text().contains("Waiting for resource cleanup");
            }),
            "Verified cleanup release left its earlier waiting message visible");
      }
    } else if (!controller_key.isEmpty())
      require(
          is_error() && status->text().startsWith("Workflow status recovered.") &&
              status->text().contains(controller_detail) && workflow->active(),
          "Recovered controller diagnostics were not shown as errors in the actual dialog");
    else
      require(
          !is_error() && status->text().startsWith("Workflow status recovered.") && workflow->active(),
          "Recovered queued or running work left a stale red submission warning");
    if (!controller_key.isEmpty()) {
      require(
          is_error() && status->text().contains(controller_detail), "Recovery dropped an active controller diagnostic");
      if (scenario == "controller-warning-unrelated")
        workflow->message(unrelated, true, {});
      current.remove(controller_key);
      current.remove("controller_online");
      current.insert("revision", current.value("revision").toInt() + 1);
      publishSnapshot(fixture + "/state.json", current);
      require(wait([&] { return observed == current; }), "Healthy status after a controller diagnostic did not arrive");
      if (scenario == "controller-warning-unrelated")
        require(
            status->text() == unrelated && is_error(),
            "Clearing a controller diagnostic overwrote a newer unrelated dialog error");
      else if (scenario == "failed")
        require(
            is_error() && status->text().startsWith("Workflow confirmed: failed.") &&
                !status->text().contains(controller_detail),
            "A cleared controller diagnostic concealed terminal failure or retained its obsolete detail");
      else
        require(
            !is_error() && status->text().startsWith("Workflow status recovered.") &&
                !status->text().contains(controller_detail),
            "Healthy controller status left its previous red recovered notice visible");
    }
    if (scenario == "older-status") {
      for (const bool older_epoch : {true, false}) {
        auto stale = current;
        stale.insert("epoch", older_epoch ? 1 : 2);
        stale.insert("revision", older_epoch ? 6 : 4);
        set_state(stale, "succeeded", true);
        const QString retained_stage = stages->currentText();
        publishSnapshot(fixture + "/status-override.json", stale);
        require(
            wait([&] { return status->text().startsWith("Waiting for current status of this workflow."); }),
            "Regressing status did not remain unresolved");
        require(
            observed == current && stages->currentText() == retained_stage && is_error() && workflow->active() &&
                !start->isEnabled(),
            "A lower epoch or revision replaced current state or admitted new work");
        QFile::remove(fixture + "/status-override.json");
        require(
            wait([&] { return !is_error() && status->text().startsWith("Workflow status recovered."); }),
            "Fresh status did not clear the stale-response warning");
      }
    }
    const int polls = controllerCalls(fixture, "status");
    require(
        wait([&] { return controllerCalls(fixture, "status") >= polls + 2; }), "Recovered workflow stopped polling");
    require(
        controllerCalls(fixture, "submit") == 1 && controllerCalls(fixture, "cancel") == 0,
        "Response recovery duplicated submission or sent unsolicited cancellation");
  }
}

void closeWorkflow(StitchingExperimentDialog& dialog, const QString& route, bool cancel, bool expect_prompt = true) {
  bool prompted = false;
  bool safe_default = false;
  QTimer::singleShot(0, &dialog, [&] {
    if (auto* prompt = dialog.findChild<QMessageBox*>("stitchExperimentWorkflowCloseGuard")) {
      prompted = true;
      auto* stop = prompt->findChild<QPushButton*>("stitchExperimentCloseWorkflowCancel");
      auto* keep = prompt->findChild<QPushButton*>("stitchExperimentCloseWorkflowKeep");
      safe_default = stop && keep && prompt->defaultButton() == keep && prompt->escapeButton() == keep &&
          !stop->icon().isNull() && !keep->icon().isNull();
      const auto screenshots = qEnvironmentVariable("HSTREAM_WORKFLOW_CLOSE_SCREENSHOT_DIR");
      if (!screenshots.isEmpty())
        prompt->grab().save(screenshots + "/close-confirmation.png");
      if (safe_default)
        (cancel ? stop : keep)->click();
      else
        prompt->reject();
    }
  });
  if (route == "button")
    widget<QPushButton>(dialog, "closeStitchExperimentButton")->click();
  else if (route == "window")
    dialog.windowHandle()->close();
  else {
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(&dialog, &escape);
  }
  QApplication::processEvents();
  require(
      expect_prompt ? prompted && safe_default : !prompted,
      "Workflow Close must confirm cancellation once with Keep as default, then retain the pending cleanup");
}

void waitForDeleted(QPointer<StitchingExperimentDialog>& dialog) {
  if (!dialog)
    return;
  // A real loop delivers DeferredDelete as HStreamWindow's show() does; a
  // processEvents-only polling loop cannot prove WA_DeleteOnClose behavior.
  QEventLoop closed;
  QTimer timeout;
  timeout.setSingleShot(true);
  QObject::connect(&timeout, &QTimer::timeout, &closed, &QEventLoop::quit);
  QObject::connect(dialog, &QObject::destroyed, &closed, &QEventLoop::quit);
  timeout.start(5000);
  closed.exec();
  require(
      dialog.isNull(), "Finished workflow close did not delete the dialog; reopening would strand its Close action");
}

void dialogCancelLifecycle(
    const QString& root,
    const QString& game,
    const QString& runner,
    const QProcessEnvironment& environment) {
  auto running = read(root + "/state.json");
  running.insert("state", "running");
  running.insert("owner_released", false);
  running.remove("cancel_requested");
  auto initial_owner = hm::game_operation::Inspect(game.toStdString());
  require(initial_owner.ok() && initial_owner->has_value(), "Cancellation fixture requires durable workflow ownership");
  auto remote = **initial_owner;
  QMainWindow owner;
  auto* main_action = new QPushButton("Main window action", &owner);
  owner.setCentralWidget(main_action);
  owner.resize(800, 600);
  owner.show();
  int main_actions = 0;
  QObject::connect(main_action, &QPushButton::clicked, &owner, [&] { ++main_actions; });
  int reopen_count = 0;
  for (const QString scenario :
       {"button",
        "window",
        "escape",
        "cancel-error",
        "lost-cancel-response",
        "recovery",
        "status-unavailable",
        "cleanup-recovery",
        "cleanup-error",
        "controller-error",
        "controller-offline",
        "button"}) {
    std::cout << "Workflow close scenario: " << scenario.toStdString() << std::endl;
    require(!owner.findChild<QDialog*>("stitchingExperimentDialog"), "Reopen found a previously closing dialog");
    if (reopen_count) {
      auto lock = hm::game_operation::Lock::Acquire(game.toStdString());
      require(lock.ok() && (*lock)->Claim(remote).ok(), "Cannot claim the next isolated workflow fixture");
    }
    running.insert("epoch", reopen_count);
    running.insert("state", scenario == "recovery" ? "recovery" : "running");
    write(root + "/state.json", QJsonDocument(running).toJson());
    write(root + "/hold-owner-release", "held");
    const int cancellations = controllerCalls(root, "cancel");
    const int retries = controllerCalls(root, "retry");
    bool saw_release = false;
    bool retry_enabled_at_release = false;
    QPointer<StitchingExperimentDialog> dialog = new StitchingExperimentDialog(
        game, runner, root, game + "/_hockeymon/config.yaml", environment, 100, 1, "00:00:00", &owner);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowModality(Qt::WindowModal);
    dialog->show();
    require(
        wait([&] {
          return widget<QComboBox>(*dialog, "stitchWorkflowStage")->count() > 4 &&
              widget<QPushButton>(*dialog, "cancelStitchExperimentsButton")->isEnabled();
        }),
        "Parent-owned monitor did not attach to the running workflow");
    require(QApplication::activeModalWidget() == dialog, "Fixture must exercise the real modal parent relationship");
    widget<QComboBox>(*dialog, "stitchWorkflowStage")->setCurrentIndex(0);
    auto* workflow = static_cast<StitchingWorkflow*>(widget<QWidget>(*dialog, "stitchingWorkflowPane"));
    bool saw_stale_monitoring_error = false;
    const auto message = workflow->message;
    workflow->message = [&, message](const QString& value, bool error, const QString& replaces) {
      if (error && value.startsWith("Workflow status is temporarily unavailable:") && !replaces.isEmpty() &&
          replaces != widget<QLabel>(*dialog, "stitchExperimentStatus")->text())
        saw_stale_monitoring_error = true;
      message(value, error, replaces);
    };
    const auto snapshot_changed = workflow->snapshotChanged;
    workflow->snapshotChanged = [&, snapshot_changed](const QJsonObject& value) {
      snapshot_changed(value);
      if (value.value("owner_released").toBool()) {
        saw_release = true;
        auto* retry = widget<QPushButton>(*dialog, "retryStitchWorkflowStageButton");
        retry_enabled_at_release |= retry->isEnabled();
        retry->click();
      }
    };
    const QString route = scenario == "window" || scenario == "escape" ? scenario : "button";
    closeWorkflow(*dialog, route, false);
    require(
        dialog && dialog->isVisible() && controllerCalls(root, "cancel") == cancellations,
        "Keeping the workflow running closed its dialog or sent cancellation");
    QPointer<QDialog> expanded;
    if (reopen_count % 2 == 0) {
      widget<QPushButton>(*dialog, "expandStitchWorkflowButton")->click();
      expanded = widget<QDialog>(*dialog, "stitchWorkflowExpandedWindow");
      require(wait([&] { return expanded && expanded->isVisible(); }), "Expanded monitor did not open");
    }
    int finished = 0;
    QObject::connect(dialog, &QDialog::finished, &owner, [&](int) { ++finished; });
    const bool retry = scenario == "cancel-error" || scenario == "lost-cancel-response";
    if (retry)
      write(root + (scenario == "cancel-error" ? "/reject-cancel" : "/lose-cancel-response"), "reject");
    if (scenario == "status-unavailable") {
      // Close replaces this notice with its cleanup wait. The successful cancel
      // response retains a transient notice until ownership is released, so the
      // next real status failure carries a now-stale presentation replacement.
      write(root + "/status-unavailable", "1000");
      require(
          wait([&] {
            return widget<QLabel>(*dialog, "stitchExperimentStatus")
                ->text()
                .startsWith("Workflow status is temporarily unavailable:");
          }),
          "Cannot seed a monitoring notice before closing");
    }
    closeWorkflow(*dialog, route, true);
    if (retry) {
      require(
          wait([&] {
            return widget<QLabel>(*dialog, "stitchExperimentStatus")
                ->text()
                .contains(scenario == "cancel-error" ? "Cancellation rejected" : "Cancellation response unavailable");
          }),
          "Cancellation failure was not reported for explicit retry");
      require(dialog->isVisible() && finished == 0, "Cancellation failure silently closed the dialog");
      QFile::remove(root + "/reject-cancel");
      QFile::remove(root + "/lose-cancel-response");
      closeWorkflow(*dialog, route, true);
    }
    int expected_cancellations = cancellations + (retry ? 2 : 1);
    // The controller writes its state before the response arrives. Inject
    // post-cancellation failures only after the command callback completes.
    require(
        wait([&] {
          return !workflow->busy() && controllerCalls(root, "cancel") == expected_cancellations &&
              read(root + "/state.json").value("cancel_requested").toBool();
        }),
        "Confirmed close did not request workflow cancellation");
    if (scenario == "status-unavailable" || scenario == "cleanup-recovery" || scenario == "cleanup-error" ||
        scenario == "controller-error" || scenario == "controller-offline") {
      QString expected_error;
      if (scenario == "status-unavailable") {
        require(
            wait([&] { return saw_stale_monitoring_error; }),
            "Cleanup monitoring did not deliver an error with a stale notice replacement");
        expected_error = "Workflow cleanup is not confirmed; the window stays open. Close can retry.";
      } else {
        auto stalled = read(root + "/state.json");
        if (scenario == "cleanup-recovery")
          stalled.insert("state", "recovery");
        else if (scenario == "controller-error") {
          expected_error = "Fixture controller could not reconcile ownership release";
          stalled.insert("controller_error", QJsonObject{{"error", expected_error}});
        } else if (scenario == "controller-offline") {
          expected_error = "Fixture controller heartbeat unavailable";
          stalled.insert("controller_online", false);
          stalled.insert("controller_warning", QJsonObject{{"error", expected_error}});
        } else
          stalled.insert("cancel_error", QJsonObject{{"error", "Fixture cleanup could not confirm resource release"}});
        write(root + "/state.json", QJsonDocument(stalled).toJson());
      }
      const bool retry_available = wait([&] {
        return widget<QPushButton>(*dialog, "closeStitchExperimentButton")->isEnabled() &&
            widget<QPushButton>(*dialog, "cancelStitchExperimentsButton")->isEnabled() &&
            (expected_error.isEmpty() ||
             widget<QLabel>(*dialog, "stitchExperimentStatus")->text().contains(expected_error));
      });
      if (!retry_available)
        std::cerr << "Close recovery scenario " << scenario.toStdString() << ": "
                  << widget<QLabel>(*dialog, "stitchExperimentStatus")->text().toStdString() << '\n'
                  << "Close enabled=" << widget<QPushButton>(*dialog, "closeStitchExperimentButton")->isEnabled()
                  << " Cancel enabled=" << widget<QPushButton>(*dialog, "cancelStitchExperimentsButton")->isEnabled()
                  << " Workflow busy=" << workflow->busy() << " active=" << workflow->active() << '\n'
                  << QJsonDocument(read(root + "/state.json")).toJson(QJsonDocument::Compact).toStdString() << '\n';
      const auto screenshots = qEnvironmentVariable("HSTREAM_WORKFLOW_CLOSE_FAILURE_SCREENSHOT_DIR");
      if (scenario == "status-unavailable" && !screenshots.isEmpty()) {
        require(QDir().mkpath(screenshots), "Cannot prepare close failure screenshots");
        require(
            dialog->grab().save(screenshots + (retry_available ? "/after.png" : "/before.png")),
            "Cannot capture monitoring failure during close");
      }
      require(
          retry_available,
          "Monitoring or cleanup failure stranded the pending close instead of allowing explicit cancellation retry");
      require(
          dialog->isVisible() && finished == 0 && controllerCalls(root, "cancel") == expected_cancellations,
          "Monitoring recovery dismissed the dialog or retried cancellation without an explicit action");
      QFile::remove(root + "/status-unavailable");
      auto recovered = read(root + "/state.json");
      recovered.insert("state", "cancelled");
      recovered.remove("cancel_error");
      recovered.remove("controller_error");
      recovered.remove("controller_warning");
      recovered.remove("controller_online");
      write(root + "/state.json", QJsonDocument(recovered).toJson());
      closeWorkflow(*dialog, route, true);
      ++expected_cancellations;
      require(
          wait([&] { return controllerCalls(root, "cancel") == expected_cancellations; }),
          "Explicit close retry did not reach the recovered cancellation controller");
    }
    const int polls = controllerCalls(root, "status");
    require(wait([&] { return controllerCalls(root, "status") >= polls + 3; }), "Cleanup monitoring stopped");
    require(
        dialog && dialog->isVisible() && finished == 0 && QApplication::activeModalWidget() == dialog &&
            controllerCalls(root, "cancel") == expected_cancellations,
        "Terminal cancellation closed before owner release or repeatedly sent cancellation");
    closeWorkflow(*dialog, route, false, false);
    require(controllerCalls(root, "cancel") == expected_cancellations, "Repeated Close resent pending cancellation");
    const auto retained_owner = hm::game_operation::Inspect(game.toStdString());
    require(
        retained_owner.ok() && retained_owner->has_value() && (**retained_owner).token == remote.token,
        "Closing bypassed the workflow's retained cleanup ownership");
    auto terminal = read(root + "/state.json");
    terminal.remove("owner_released");
    write(root + "/state.json", QJsonDocument(terminal).toJson());
    const int missing_release_polls = controllerCalls(root, "status");
    require(
        wait([&] { return controllerCalls(root, "status") >= missing_release_polls + 2; }) && dialog->isVisible(),
        "Missing release attestation was treated as completed cleanup");
    const auto screenshots = qEnvironmentVariable("HSTREAM_WORKFLOW_CLOSE_SCREENSHOT_DIR");
    if (!screenshots.isEmpty() && !expanded)
      require(dialog->grab().save(screenshots + "/waiting-for-cleanup.png"), "Cannot capture cleanup wait");
    {
      auto lock = hm::game_operation::Lock::Acquire(game.toStdString());
      require(lock.ok() && (*lock)->Release(remote.token, remote.revision, true).ok(), "Cannot finish fixture cleanup");
    }
    QFile::remove(root + "/hold-owner-release");
    terminal.insert("owner_released", true);
    write(root + "/state.json", QJsonDocument(terminal).toJson());
    waitForDeleted(dialog);
    require(expanded.isNull() && finished == 1, "Cancellation close left an expanded window or duplicated completion");
    require(!QApplication::activeModalWidget(), "Completed cancellation left the main window modal-blocked");
    main_action->click();
    require(main_actions == ++reopen_count, "Main window controls did not return after verified cancellation");
    require(controllerCalls(root, "cancel") == expected_cancellations, "Final cleanup resubmitted cancellation");
    require(
        saw_release && !retry_enabled_at_release && controllerCalls(root, "retry") == retries &&
            read(root + "/state.json").value("epoch").toInt() == reopen_count - 1,
        "Deferred close briefly enabled Retry or admitted a new epoch after cleanup released the workflow");
  }
}

void dialogCloseDuringSubmission(const QString& root) {
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert("WORKFLOW_TEST_ROOT", root);
  QMainWindow owner;
  owner.resize(800, 600);
  owner.show();
  for (const QString scenario : {"accepted", "lost-response", "rejected"}) {
    const QString game = root + "/close-during-submit-" + scenario;
    QDir().mkpath(game + "/_hockeymon");
    write(
        game + "/_hockeymon/config.yaml",
        ("game:\n  videos:\n    left: [left.mp4]\n    right: [right.mp4]\nworkflow:\n  registry: " + root +
         "\n  poll_interval_ms: 100\n")
            .toUtf8());
    write(game + "/left.mp4", "left");
    write(game + "/right.mp4", "right");
    QFile::remove(root + "/lose-submit-response");
    QFile::remove(root + "/skip-submit-status-failures");
    QFile::remove(root + "/reject-submit");
    QFile::remove(root + "/status-unavailable");
    write(root + "/hold-submit", "held");
    write(root + "/hold-owner-release", "held");
    if (scenario != "accepted")
      write(root + (scenario == "rejected" ? "/reject-submit" : "/lose-submit-response"), "fixture");
    if (scenario == "lost-response")
      write(root + "/skip-submit-status-failures", "fixture");
    const int submissions = controllerCalls(root, "submit");
    const int cancellations = controllerCalls(root, "cancel");
    QPointer<StitchingExperimentDialog> dialog = new StitchingExperimentDialog(
        game, "/bin/false", root, game + "/_hockeymon/config.yaml", environment, 100, 1, "00:00:00", &owner);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowModality(Qt::WindowModal);
    dialog->show();
    auto* profile = widget<QComboBox>(*dialog, "stitchWorkflowProfile");
    auto* start = widget<QPushButton>(*dialog, "startStitchExperimentBatchButton");
    widget<QPushButton>(*dialog, "addStitchExperimentsToBatchButton")->click();
    require(
        wait([&] { return start->isEnabled() && profile->count() == 2; }),
        "Pending submission fixture did not prepare");
    profile->setCurrentIndex(1);
    start->click();
    require(
        wait([&] { return controllerCalls(root, "submit") == submissions + 1; }), "Submission was not held in flight");
    closeWorkflow(*dialog, "button", true);
    QElapsedTimer held;
    held.start();
    require(wait([&] { return held.elapsed() >= 150; }), "Pending submission observation stalled");
    require(
        dialog && dialog->isVisible() && controllerCalls(root, "cancel") == cancellations,
        "Close raced cancellation against an unresolved submission or disappeared before admission resolved");
    QFile::remove(root + "/hold-submit");
    if (scenario != "rejected") {
      require(
          wait([&] {
            return controllerCalls(root, "cancel") == cancellations + 1 &&
                read(root + "/state.json").value("cancel_requested").toBool();
          }),
          "Pending Close lost its cancellation intent after submission acceptance or response loss");
      require(dialog && dialog->isVisible(), "Accepted submission closed before cancellation cleanup");
      auto terminal = read(root + "/state.json");
      terminal.insert("owner_released", true);
      write(root + "/state.json", QJsonDocument(terminal).toJson());
    }
    waitForDeleted(dialog);
    require(
        controllerCalls(root, "submit") == submissions + 1 &&
            controllerCalls(root, "cancel") == cancellations + (scenario == "rejected" ? 0 : 1),
        "Close resubmitted compute, duplicated cancellation or cancelled a definitely rejected submission");
    require(!QApplication::activeModalWidget(), "Resolved submission close kept the main window modal-blocked");
    QFile::remove(root + "/hold-owner-release");
  }
  QFile::remove(root + "/lose-submit-response");
  QFile::remove(root + "/skip-submit-status-failures");
  QFile::remove(root + "/reject-submit");
  QFile::remove(root + "/status-unavailable");
}

void dialogCloseDuringRetry(const QString& root) {
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert("WORKFLOW_TEST_ROOT", root);
  const QString launcher = root + "/scripts/hstream-workflow";
  const auto launcher_permissions = QFile::permissions(launcher);
  QMainWindow owner;
  owner.resize(800, 600);
  owner.show();
  for (const QString scenario :
       {"accepted",
        "lost-response",
        "lost-response-status-unavailable",
        "missing-nodes",
        "older-revision",
        "rejected",
        "launch-failure"}) {
    std::cout << "Workflow retry-close scenario: " << scenario.toStdString() << std::endl;
    const bool accepted = scenario != "rejected" && scenario != "launch-failure";
    const bool launch_failure = scenario == "launch-failure";
    const bool invalid_response = scenario == "missing-nodes" || scenario == "older-revision";
    for (const QString flag :
         {"hold-retry",
          "reject-retry",
          "lose-retry-response",
          "retry-status-unavailable",
          "retry-response-mode",
          "status-unavailable"})
      QFile::remove(root + "/" + flag);
    const QString game = root + "/close-during-retry-" + scenario;
    QDir().mkpath(game + "/_hockeymon");
    write(
        game + "/_hockeymon/config.yaml",
        ("game:\n  videos:\n    left: [left.mp4]\n    right: [right.mp4]\nworkflow:\n  registry: " + root +
         "\n  poll_interval_ms: 100\n")
            .toUtf8());
    write(game + "/left.mp4", "left");
    write(game + "/right.mp4", "right");
    QPointer<StitchingExperimentDialog> dialog = new StitchingExperimentDialog(
        game, "/bin/false", root, game + "/_hockeymon/config.yaml", environment, 100, 1, "00:00:00", &owner);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowModality(Qt::WindowModal);
    dialog->show();
    auto* profile = widget<QComboBox>(*dialog, "stitchWorkflowProfile");
    auto* start = widget<QPushButton>(*dialog, "startStitchExperimentBatchButton");
    auto* retry = widget<QPushButton>(*dialog, "retryStitchWorkflowStageButton");
    auto* stage = widget<QComboBox>(*dialog, "stitchWorkflowStage");
    auto* workflow = static_cast<StitchingWorkflow*>(widget<QWidget>(*dialog, "stitchingWorkflowPane"));
    widget<QPushButton>(*dialog, "addStitchExperimentsToBatchButton")->click();
    require(wait([&] { return start->isEnabled() && profile->count() == 2; }), "Retry-close fixture did not prepare");
    profile->setCurrentIndex(1);
    start->click();
    require(
        wait([&] { return !workflow->busy() && workflow->active() && stage->count() > 0; }),
        "Retry-close fixture did not submit its initial workflow");
    const int submissions = controllerCalls(root, "submit");
    auto terminal = read(root + "/state.json");
    terminal.insert("state", "failed");
    terminal.insert("owner_released", true);
    auto nodes = terminal.value("nodes").toArray();
    auto failed = nodes[0].toObject();
    failed.insert("state", "failed");
    nodes[0] = failed;
    terminal.insert("nodes", nodes);
    write(root + "/state.json", QJsonDocument(terminal).toJson());
    stage->setCurrentIndex(0);
    require(
        wait([&] { return retry->isEnabled() && !workflow->active(); }),
        "Released terminal epoch did not enable Retry");
    const int previous_epoch = terminal.value("epoch").toInt();
    const int retries = controllerCalls(root, "retry");
    const int cancellations = controllerCalls(root, "cancel");
    write(root + "/hold-owner-release", "held");
    write(root + "/hold-retry", "held");
    if (scenario.startsWith("lost-response"))
      write(root + "/lose-retry-response", "fixture");
    if (scenario == "lost-response-status-unavailable")
      write(root + "/retry-status-unavailable", "fixture");
    if (invalid_response)
      write(root + "/retry-response-mode", scenario.toUtf8());
    if (scenario == "rejected")
      write(root + "/reject-retry", "fixture");
    if (launch_failure)
      require(
          QFile::setPermissions(launcher, QFileDevice::ReadOwner | QFileDevice::WriteOwner),
          "Cannot prevent the Retry client from starting");
    retry->click();
    if (!launch_failure)
      require(
          wait([&] { return workflow->busy() && controllerCalls(root, "retry") == retries + 1; }),
          "Retry request was not held in flight");
    closeWorkflow(*dialog, "button", true, workflow->active() || workflow->busy());
    if (!launch_failure) {
      QElapsedTimer held;
      held.start();
      require(wait([&] { return held.elapsed() >= 150; }), "Pending Retry observation stalled");
      require(
          dialog && dialog->isVisible() && QApplication::activeModalWidget() == dialog &&
              controllerCalls(root, "cancel") == cancellations &&
              read(root + "/state.json").value("epoch").toInt() == previous_epoch,
          "Close used the previous epoch's release or cancelled before Retry resolved");
    }
    const int status_before_resolution = controllerCalls(root, "status");
    QFile::remove(root + "/hold-retry");
    if (scenario == "lost-response-status-unavailable" || invalid_response) {
      require(
          wait([&] { return !dialog || controllerCalls(root, "status") >= status_before_resolution + 2; }),
          "Lost Retry response did not reconcile through fresh status requests");
      require(
          dialog && dialog->isVisible() && QApplication::activeModalWidget() == dialog && workflow->active() &&
              workflow->busy() && !retry->isEnabled() && !start->isEnabled() &&
              controllerCalls(root, "cancel") == cancellations &&
              read(root + "/state.json").value("epoch").toInt() == previous_epoch + 1 &&
              !read(root + "/state.json").value("owner_released").toBool(),
          "Uncertain Retry closed from the prior release or cancelled a stale epoch while status was unavailable");
      QFile::remove(root + "/status-unavailable");
    }
    if (accepted) {
      require(
          wait([&] {
            return !dialog ||
                (!workflow->busy() && controllerCalls(root, "cancel") == cancellations + 1 &&
                 read(root + "/state.json").value("cancel_requested").toBool());
          }),
          "Close did not cancel the accepted Retry after response or status reconciliation");
      require(dialog && dialog->isVisible(), "Accepted Retry closed using the previous epoch's release");
      terminal = read(root + "/state.json");
      require(
          terminal.value("epoch").toInt() == previous_epoch + 1 && !terminal.value("owner_released").toBool(),
          "Retry cancellation did not retain the new epoch's cleanup ownership");
      const int cancellation_polls = controllerCalls(root, "status");
      require(
          wait([&] { return controllerCalls(root, "status") >= cancellation_polls + 2; }) && dialog->isVisible(),
          "Retry cancellation closed before explicit owner release");
      terminal.insert("owner_released", true);
      write(root + "/state.json", QJsonDocument(terminal).toJson());
    }
    waitForDeleted(dialog);
    require(QFile::setPermissions(launcher, launcher_permissions), "Cannot restore the fixture controller");
    require(
        controllerCalls(root, "submit") == submissions &&
            controllerCalls(root, "retry") == retries + (launch_failure ? 0 : 1) &&
            controllerCalls(root, "cancel") == cancellations + (accepted ? 1 : 0) &&
            read(root + "/state.json").value("epoch").toInt() == previous_epoch + (accepted ? 1 : 0),
        "Retry-close duplicated a request, cancelled an unaccepted Retry or lost its new epoch");
    require(
        scenario != "rejected" || controllerCalls(root, "status") > status_before_resolution,
        "Rejected Retry closed without a fresh status response confirming the prior epoch still owns no work");
    require(!QApplication::activeModalWidget(), "Resolved Retry kept the main window modal-blocked");
    QFile::remove(root + "/hold-owner-release");
  }
  for (const QString flag :
       {"hold-retry",
        "reject-retry",
        "lose-retry-response",
        "retry-status-unavailable",
        "retry-response-mode",
        "status-unavailable"})
    QFile::remove(root + "/" + flag);
}

void dialogOwnership(const QString& root) {
  const auto status_calls = [&] {
    QFile calls(root + "/calls");
    require(calls.open(QIODevice::ReadOnly), "Cannot inspect workflow polling");
    return calls.readAll().count("status\n");
  };
  const auto retain_preview_tab = [&](StitchingExperimentDialog& current) {
    auto* tabs = widget<QTabWidget>(current, "stitchExperimentViewTabs");
    tabs->setCurrentIndex(0);
    const int initial_calls = status_calls();
    require(wait([&] { return status_calls() >= initial_calls + 3; }), "Workflow did not continue polling");
    require(tabs->currentIndex() == 0, "Workflow polling repeatedly stole the selected preview tab");
    require(
        !widget<QTimer>(current, "stitchWorkflowAnimation")->isActive(),
        "Preview tab left the hidden workflow's animation timer active during polling");
  };
  const auto game = root + "/dialog-game";
  QDir().mkpath(game + "/_hockeymon");
  write(
      game + "/_hockeymon/config.yaml",
      ("game:\n  videos:\n    left: [left.mp4]\n    right: [right.mp4]\nworkflow:\n  registry: " + root +
       "\n  poll_interval_ms: 100\n")
          .toUtf8());
  write(game + "/left.mp4", "left");
  write(game + "/right.mp4", "right");
  const auto runner = root + "/runner.sh";
  write(runner, "#!/bin/sh\nsleep 30\n");
  QFile::setPermissions(runner, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert("WORKFLOW_TEST_ROOT", root);
  StitchingExperimentDialog dialog(
      game, runner, root, game + "/_hockeymon/config.yaml", environment, 100, 1, "00:00:00");
  dialog.show();
  auto* tabs = widget<QTabWidget>(dialog, "stitchExperimentViewTabs");
  auto* rows = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
  auto* add = widget<QPushButton>(dialog, "addStitchExperimentsToBatchButton");
  auto* start = widget<QPushButton>(dialog, "startStitchExperimentBatchButton");
  auto* cancel = widget<QPushButton>(dialog, "cancelStitchExperimentsButton");
  auto main = hm::game_operation::LocalOwner("pipeline", "test-main", "test-main-token");
  {
    auto lock = hm::game_operation::Lock::Acquire(game.toStdString());
    require(lock.ok(), "Cannot lock fixture game");
    require((*lock)->Claim(main).ok(), "Cannot claim main operation");
  }
  add->click();
  require(rows->rowCount() == 0, "Main-owned game acquired queued experiment rows");
  {
    auto lock = hm::game_operation::Lock::Acquire(game.toStdString());
    require((*lock)->Release(main.token, main.revision, true).ok(), "Cannot release fixture main owner");
  }
  add->click();
  require(wait([&] { return start->isEnabled(); }), "Preparing candidate did not complete");
  start->click();
  require(tabs->currentIndex() == 1, "Local batch start did not open its Workflow tab");
  require(
      wait([&] {
        auto value = hm::game_operation::Inspect(game.toStdString());
        return cancel->isEnabled() && value.ok() && value->has_value() && (**value).kind == "experiment";
      }),
      "Local batch has no durable game ownership");
  {
    auto lock = hm::game_operation::Lock::Acquire(game.toStdString());
    require(!(*lock)->Claim(main).ok(), "Main playback bypassed active experiment ownership");
  }
  cancel->click();
  require(
      wait(
          [&] {
            auto value = hm::game_operation::Inspect(game.toStdString());
            return !cancel->isEnabled() && value.ok() && !value->has_value();
          },
          10000),
      "Cancelled batch released controls before descendant cleanup or never retired owner");
  widget<QLineEdit>(dialog, "stitchExperimentFrameCounts")->setText("3");
  widget<QLineEdit>(dialog, "stitchExperimentControlPoints")->setText("100,150");
  widget<QCheckBox>(dialog, "stitchExperimentPreferPlayerFrames")->setChecked(true);
  add->click();
  require(wait([&] { return start->isEnabled(); }), "Player workflow candidates were not prepared");
  auto* profile = widget<QComboBox>(dialog, "stitchWorkflowProfile");
  require(wait([&] { return profile->count() == 2; }), "Dialog did not load execution profiles");
  profile->setCurrentIndex(1);
  tabs->setCurrentIndex(0);
  start->click();
  require(tabs->currentIndex() == 1, "Distributed batch start did not open its Workflow tab");
  require(
      wait([&] { return widget<QComboBox>(dialog, "stitchWorkflowStage")->count() > 4 && cancel->isEnabled(); }),
      "Dialog did not submit a dependency graph");
  require(
      widget<QComboBox>(dialog, "stitchWorkflowStage")->currentText().startsWith("Calibrate"),
      "Selected row did not select its solve stage");
  require(
      rows->isEnabled() && widget<QPushButton>(dialog, "viewStitchExperimentRunnerLogButton")->isEnabled(),
      "Running workflow blocked stage inspection");
  auto* stage_control = widget<QComboBox>(dialog, "stitchWorkflowStage");
  stage_control->setCurrentIndex(0);
  const auto selected_stage = stage_control->currentData();
  auto* video = widget<QWidget>(dialog, "stitchExperimentVideo");
  const WId target = video->winId();
  retain_preview_tab(dialog);
  require(
      stage_control->currentData() == selected_stage && video->winId() == target,
      "Polling another tab lost workflow stage selection or replaced the preview target");
  for (const int index : {0, 1}) {
    tabs->setCurrentIndex(index);
    for (const auto modifiers : {Qt::NoModifier, Qt::ControlModifier}) {
      QWheelEvent wheel(
          QPointF(4, 4),
          QPointF(tabs->tabBar()->mapToGlobal(QPoint(4, 4))),
          QPoint(0, -20),
          QPoint(0, -120),
          Qt::NoButton,
          modifiers,
          Qt::NoScrollPhase,
          false);
      QApplication::sendEvent(tabs->tabBar(), &wheel);
      require(tabs->currentIndex() == index, "Wheel input changed the experiment view tab");
    }
  }
  auto* dialog_graph = widget<QScrollArea>(dialog, "stitchWorkflowGraphScroll");
  widget<QPushButton>(dialog, "expandStitchWorkflowButton")->click();
  require(wait([&] { return dialog_graph->window() != &dialog; }), "Workflow did not open its expanded monitor");
  tabs->setCurrentIndex(0);
  require(
      wait([&] {
        return !dialog.findChild<QDialog*>("stitchWorkflowExpandedWindow") && dialog_graph->window() == &dialog;
      }),
      "Changing to preview left a detached workflow monitor open");
  tabs->setCurrentIndex(1);
  require(stage_control->currentData() == selected_stage, "Restoring Workflow lost the inspected stage");
  auto* raw_log = widget<QPlainTextEdit>(dialog, "stitchExperimentLog");
  require(raw_log->toPlainText().isEmpty() && raw_log->isHidden(), "Empty local output must not crowd managed stages");
  require(
      wait([&] { return dialog_graph->viewport()->height() >= 180; }),
      "Managed Workflow did not use the empty process log's space for its graph");
  raw_log->appendPlainText("Retained local runner output");
  require(wait([&] { return raw_log->isVisible(); }), "Managed Workflow hid nonempty local runner output");
  raw_log->clear();
  require(wait([&] { return raw_log->isHidden(); }), "Clearing managed local output did not restore graph space");
  const QSize initial_size = dialog.size();
  const int initial_graph_height = dialog_graph->viewport()->height();
  dialog.resize(initial_size.width(), initial_size.height() + 400);
  const bool graph_grew = wait([&] { return dialog_graph->viewport()->height() >= initial_graph_height + 50; });
  std::cout << "Dialog height " << initial_size.height() << " -> " << dialog.height() << "; workflow graph "
            << initial_graph_height << " -> " << dialog_graph->viewport()->height() << '\n';
  const auto large_screenshot = qEnvironmentVariable("HSTREAM_WORKFLOW_DIALOG_SCREENSHOT");
  if (!large_screenshot.isEmpty())
    require(dialog.grab().save(large_screenshot + ".large.png"), "Could not capture enlarged workflow dialog");
  require(graph_grew, "Resizing Stitching Experiments did not allocate more space to its workflow graph");
  const int enlarged_graph_height = dialog_graph->viewport()->height();
  dialog.resize(initial_size);
  require(
      wait([&] { return dialog_graph->viewport()->height() < enlarged_graph_height; }),
      "Restoring the dialog size did not restore its workflow viewport");
  dialog.resize(960, 680);
  QApplication::processEvents();
  auto* dialog_monitor = widget<QScrollArea>(dialog, "stitchWorkflowMonitorScroll");
  auto* dialog_retry = widget<QPushButton>(dialog, "retryStitchWorkflowStageButton");
  dialog_monitor->ensureWidgetVisible(dialog_retry);
  require(
      wait([&] { return QRegion(dialog_retry->rect()).subtracted(dialog_retry->visibleRegion()).isEmpty(); }),
      "The smallest experiment dialog clipped its workflow retry control");
  const int compact_monitor_height = dialog_monitor->height();
  dialog.resize(initial_size);
  require(
      wait([&] { return dialog_monitor->height() > compact_monitor_height; }),
      "Restoring the normal dialog size did not expand its workflow monitor");
  dialog_monitor->verticalScrollBar()->setValue(0);
  const auto screenshot = qEnvironmentVariable("HSTREAM_WORKFLOW_DIALOG_SCREENSHOT");
  if (!screenshot.isEmpty())
    require(dialog.grab().save(screenshot), "Could not capture distributed experiment dialog");
  QFile before(root + "/calls");
  require(before.open(QIODevice::ReadOnly), "Cannot read controller calls");
  const auto calls = before.readAll();
  before.close();
  const auto running_snapshot = read(root + "/state.json");
  closeWorkflow(dialog, "button", true);
  require(wait([&] { return !dialog.isVisible(); }), "Confirmed workflow cancellation did not close the dialog");
  QFile after(root + "/calls");
  require(after.open(QIODevice::ReadOnly), "Cannot reread controller calls");
  require(after.readAll().count("cancel") == calls.count("cancel") + 1, "Confirmed Close did not cancel exactly once");
  write(root + "/state.json", QJsonDocument(running_snapshot).toJson());
  // Real submission owns the game durably. Reopening must use advisory config
  // reads, not attempt transaction recovery through the mutation admission gate.
  auto store = OpenStitchingExperimentStore(game.toStdString());
  require(store.ok(), "Cannot reopen workflow ownership store");
  auto saved = LoadStitchingExperimentStore(*store);
  require(saved.ok(), "Cannot read workflow ownership fixture rows");
  const auto id = read(root + "/state.json").value("workflow_id").toString().toStdString();
  auto remote = hm::game_operation::LocalOwner("workflow", id, "remote-workflow-token");
  remote.workflow_directory = (store->game_directory / "_hockeymon/workflows" / id).string();
  {
    auto lock = hm::game_operation::Lock::Acquire(store->game_directory);
    require(lock.ok() && (*lock)->Claim(remote).ok(), "Cannot bind remote ownership fixture");
  }
  const auto index_path = QString::fromStdString((store->directory / "index.yaml").string());
  QFile index(index_path);
  require(index.open(QIODevice::ReadOnly), "Cannot snapshot unbound catalog");
  const auto unbound_index = index.readAll();
  index.close();
  for (const bool unreadable_catalog : {false, true}) {
    if (unreadable_catalog)
      write(index_path, "[invalid catalog\n");
    StitchingExperimentDialog reopened(
        game, runner, root, game + "/_hockeymon/config.yaml", environment, 100, 1, "00:00:00");
    reopened.show();
    require(
        wait([&] {
          return widget<QComboBox>(reopened, "stitchWorkflowStage")->count() > 4 &&
              widget<QPushButton>(reopened, "cancelStitchExperimentsButton")->isEnabled();
        }),
        "Durable owner did not restore monitoring before catalog binding or with unreadable retained data");
    require(
        widget<QTabWidget>(reopened, "stitchExperimentViewTabs")->currentIndex() == 1,
        "Attaching an active workflow must open its Workflow tab");
    retain_preview_tab(reopened);
    require(
        !widget<QPushButton>(reopened, "addStitchExperimentsToBatchButton")->isEnabled() &&
            !widget<QPushButton>(reopened, "startStitchExperimentBatchButton")->isEnabled(),
        "Unbound workflow monitoring permitted a conflicting batch");
    closeWorkflow(reopened, "button", false);
    require(reopened.isVisible(), "Declining cancellation closed an unbound owner monitor");
  }
  write(index_path, unbound_index);
  hm::game_operation::RegisterAuthorization(store->game_directory, remote.token);
  for (auto& row : saved->experiments) {
    row.workflow_id = id;
    row.workflow_directory = remote.workflow_directory;
    row.workflow_active = true;
    require(SaveStitchingExperiment(*store, row).ok(), "Cannot bind remote catalog fixture");
  }
  hm::game_operation::ForgetAuthorization(store->game_directory, remote.token);
  QFile main_config(game + "/_hockeymon/config.yaml");
  require(main_config.open(QIODevice::ReadOnly), "Cannot snapshot main config");
  const auto before_reopen = main_config.readAll();
  main_config.close();
  {
    StitchingExperimentDialog reopened(
        game, runner, root, game + "/_hockeymon/config.yaml", environment, 100, 1, "00:00:00");
    reopened.show();
    auto* reopened_tabs = widget<QTabWidget>(reopened, "stitchExperimentViewTabs");
    const QPoint preview_tab = reopened_tabs->tabBar()->tabRect(0).center();
    for (const auto event : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
      QMouseEvent click(
          event,
          preview_tab,
          reopened_tabs->tabBar()->mapToGlobal(preview_tab),
          Qt::LeftButton,
          event == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,
          Qt::NoModifier);
      QApplication::sendEvent(reopened_tabs->tabBar(), &click);
    }
    require(
        wait([&] {
          return widget<QComboBox>(reopened, "stitchWorkflowStage")->count() > 4 &&
              widget<QPushButton>(reopened, "cancelStitchExperimentsButton")->isEnabled();
        }),
        "Workflow-owned game did not reopen and attach to running stages");
    require(
        reopened_tabs->currentIndex() == 0,
        "First workflow status overrode the user's Preview choice during attachment");
    retain_preview_tab(reopened);
    const auto owner = hm::game_operation::Inspect(store->game_directory);
    require(
        owner.ok() && owner->has_value() && (**owner).id == id && (**owner).revision == remote.revision,
        "Read-only reopen changed durable workflow admission");
    require(
        main_config.open(QIODevice::ReadOnly) && main_config.readAll() == before_reopen,
        "Read-only workflow reopen rewrote the main configuration");
    closeWorkflow(reopened, "button", false);
    require(reopened.isVisible(), "Declining cancellation closed the reopened monitor");
  }
  dialogCancelLifecycle(root, game, runner, environment);
}

void dialogHistoricalWorkflow(const QString& root) {
  const QString failure = "Slurm profiles need a pinned runtime.worker; requalify legacy interpreter profiles";
  for (const QString route : {"button", "window", "escape"}) {
    const auto fixture = root + "/history-" + route;
    const auto game = fixture + "/game";
    require(
        QDir().mkpath(fixture + "/scripts") && QDir().mkpath(game + "/_hockeymon"), "Cannot create history fixture");
    write(fixture + "/scripts/hstream-workflow", kController);
    QFile::setPermissions(
        fixture + "/scripts/hstream-workflow",
        QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    write(fixture + "/profiles.json", QJsonDocument(profiles()).toJson());
    write(
        game + "/_hockeymon/config.yaml",
        ("game:\n  videos:\n    left: [left.mp4]\n    right: [right.mp4]\nworkflow:\n  registry: " + fixture +
         "\n  poll_interval_ms: 100\n")
            .toUtf8());
    write(game + "/left.mp4", "left");
    write(game + "/right.mp4", "right");
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert("WORKFLOW_TEST_ROOT", fixture);
    {
      StitchingExperimentDialog queued(
          game, "/bin/false", fixture, game + "/_hockeymon/config.yaml", environment, 100, 1, "00:00:00");
      queued.show();
      widget<QPushButton>(queued, "addStitchExperimentsToBatchButton")->click();
      require(
          wait([&] { return widget<QPushButton>(queued, "startStitchExperimentBatchButton")->isEnabled(); }),
          "Cannot prepare historical experiment");
      queued.reject();
      require(wait([&] { return !queued.isVisible(); }), "Cannot close history preparation");
    }
    const auto store = OpenStitchingExperimentStore(game.toStdString());
    require(store.ok(), "Cannot open historical experiments");
    auto catalog = LoadStitchingExperimentStore(*store);
    require(catalog.ok() && catalog->experiments.size() == 1, "Missing historical experiment");
    auto row = catalog->experiments.front();
    row.workflow_id = "finished-history";
    row.workflow_directory = store->game_directory / "_hockeymon/workflows" / row.workflow_id;
    row.workflow_active = false;
    row.state = "failed";
    row.failure = "Retained result";
    auto completed_owner = hm::game_operation::LocalOwner("workflow", row.workflow_id, "history-token");
    completed_owner.workflow_directory = row.workflow_directory.string();
    {
      auto lock = hm::game_operation::Lock::Acquire(store->game_directory);
      require(lock.ok() && (*lock)->Claim(completed_owner).ok(), "Cannot claim history fixture");
    }
    hm::game_operation::RegisterAuthorization(store->game_directory, completed_owner.token);
    const auto saved = SaveStitchingExperiment(*store, row);
    if (!saved.ok())
      std::cerr << saved << '\n';
    require(saved.ok(), "Cannot save inactive workflow history");
    {
      auto lock = hm::game_operation::Lock::Acquire(store->game_directory);
      require(
          lock.ok() && (*lock)->Release(completed_owner.token, completed_owner.revision, true).ok(),
          "Cannot retire history fixture");
    }
    hm::game_operation::ForgetAuthorization(store->game_directory, completed_owner.token);
    auto owner = hm::game_operation::LocalOwner("pipeline", "old-pipeline", "old-pipeline-token");
    owner.process_id = 0;
    {
      auto lock = hm::game_operation::Lock::Acquire(store->game_directory);
      require(lock.ok() && (*lock)->Claim(owner).ok(), "Cannot retain unrelated pipeline owner");
    }
    write(fixture + "/legacy-profile", "legacy");
    QMainWindow parent;
    parent.setCentralWidget(new QPushButton("Main window remains available", &parent));
    parent.resize(800, 600);
    parent.show();
    QPointer<StitchingExperimentDialog> dialog = new StitchingExperimentDialog(
        game, "/bin/false", fixture, game + "/_hockeymon/config.yaml", environment, 100, 1, "00:00:00", &parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowModality(Qt::WindowModal);
    dialog->show();
    require(
        wait([&] { return widget<QLabel>(*dialog, "stitchExperimentStatus")->text().contains(failure); }),
        "Historical profile error was not displayed");
    const auto screenshots = qEnvironmentVariable("HSTREAM_WORKFLOW_HISTORY_SCREENSHOT_DIR");
    if (!screenshots.isEmpty()) {
      QDir().mkpath(screenshots);
      require(dialog->grab().save(screenshots + "/history-" + route + ".png"), "Cannot capture history dialog");
    }
    closeWorkflow(*dialog, route, false, false);
    require(
        wait([&] { return !dialog || !dialog->isVisible(); }),
        "Inactive history with unavailable status prevented closing");
    waitForDeleted(dialog);
    require(!QApplication::activeModalWidget() && parent.isEnabled(), "History close left the main window blocked");
    if (!screenshots.isEmpty())
      require(parent.grab().save(screenshots + "/closed-" + route + ".png"), "Cannot capture closed history dialog");
    require(controllerCalls(fixture, "cancel") == 0, "Closing inactive history sent cancellation");
    const auto retained = hm::game_operation::Inspect(store->game_directory);
    require(
        retained.ok() && retained->has_value() && (**retained).token == owner.token,
        "Closing history released unrelated game ownership");
    const auto after = LoadStitchingExperimentStore(*store);
    require(
        after.ok() && after->experiments.size() == 1 && after->experiments.front().revision == row.revision,
        "Closing history changed retained experiments");
    {
      auto lock = hm::game_operation::Lock::Acquire(store->game_directory);
      require(
          lock.ok() && (*lock)->Release(owner.token, owner.revision, true).ok() && (*lock)->Claim(completed_owner).ok(),
          "Cannot model a current workflow owner over inactive history");
    }
    StitchingExperimentDialog current(
        game, "/bin/false", fixture, game + "/_hockeymon/config.yaml", environment, 100, 1, "00:00:00");
    current.show();
    require(
        wait([&] { return widget<QLabel>(current, "stitchExperimentStatus")->text().contains(failure); }),
        "Current workflow did not expose its monitoring failure");
    auto* workflow = static_cast<StitchingWorkflow*>(widget<QWidget>(current, "stitchingWorkflowPane"));
    require(workflow->active(), "Inactive catalog flags overrode current workflow ownership");
    closeWorkflow(current, route, false);
    require(
        current.isVisible() && controllerCalls(fixture, "cancel") == 0,
        "Current workflow closed without confirmed cancellation");
  }
}

void dialogLatestWorkflow(const QString& root) {
  const QString fixture = root + "/latest-workflow", game = fixture + "/game";
  require(
      QDir().mkpath(fixture + "/scripts") && QDir().mkpath(game + "/_hockeymon"),
      "Cannot prepare latest workflow fixture");
  write(fixture + "/scripts/hstream-workflow", kController);
  require(
      QFile::setPermissions(
          fixture + "/scripts/hstream-workflow",
          QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner),
      "Cannot make latest workflow controller executable");
  write(fixture + "/profiles.json", QJsonDocument(profiles()).toJson());
  write(
      game + "/_hockeymon/config.yaml",
      ("game:\n  videos:\n    left: [left.mp4]\n    right: [right.mp4]\nworkflow:\n  registry: " + fixture +
       "\n  poll_interval_ms: 100\n")
          .toUtf8());
  write(game + "/left.mp4", "left");
  write(game + "/right.mp4", "right");
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert("WORKFLOW_TEST_ROOT", fixture);
  {
    StitchingExperimentDialog queued(
        game, "/bin/false", fixture, game + "/_hockeymon/config.yaml", environment, 100, 1, "00:00:00");
    queued.show();
    widget<QLineEdit>(queued, "stitchExperimentControlPoints")->setText("100, 200");
    widget<QPushButton>(queued, "addStitchExperimentsToBatchButton")->click();
    require(
        wait([&] { return widget<QPushButton>(queued, "startStitchExperimentBatchButton")->isEnabled(); }),
        "Cannot prepare two retained batches");
    queued.reject();
    require(wait([&] { return !queued.isVisible(); }), "Cannot close queued batch fixture");
  }
  const auto store = OpenStitchingExperimentStore(game.toStdString());
  require(store.ok(), "Cannot open latest workflow store");
  auto catalog = LoadStitchingExperimentStore(*store);
  require(catalog.ok() && catalog->experiments.size() == 2, "Expected two retained experiments");
  for (size_t index = 0; index < catalog->experiments.size(); ++index) {
    auto& row = catalog->experiments[index];
    row.workflow_id = index == 0 ? "first-batch" : "latest-batch";
    row.workflow_directory = store->game_directory / "_hockeymon/workflows" / row.workflow_id;
    row.state = "failed";
    row.failure = "Calibration needs retry";
    row.workflow_active = false;
    auto owner = hm::game_operation::LocalOwner("workflow", row.workflow_id, "token-" + row.workflow_id);
    owner.workflow_directory = row.workflow_directory.string();
    {
      auto lock = hm::game_operation::Lock::Acquire(store->game_directory);
      require(lock.ok() && (*lock)->Claim(owner).ok(), "Cannot claim historical batch");
    }
    hm::game_operation::RegisterAuthorization(store->game_directory, owner.token);
    require(SaveStitchingExperiment(*store, row).ok(), "Cannot persist historical batch");
    {
      auto lock = hm::game_operation::Lock::Acquire(store->game_directory);
      require(lock.ok() && (*lock)->Release(owner.token, owner.revision, true).ok(), "Cannot retire historical batch");
    }
    hm::game_operation::ForgetAuthorization(store->game_directory, owner.token);
  }
  const auto& latest = catalog->experiments.back();
  const QString key =
      QString::fromStdString(latest.workspace.game_directory.lexically_relative(store->directory).generic_string());
  QJsonObject node{
      {"id", "latest-solve"},
      {"kind", "experiment-run"},
      {"label", "Calibrate · 200 CP · #2"},
      {"profile_id", "gpu"},
      {"candidate_id", key},
      {"state", "failed"},
      {"dependencies", QJsonArray{}},
      {"attempts", QJsonArray{QJsonObject{{"id", "latest-attempt"}, {"epoch", 0}, {"state", "failed"}}}}};
  publishSnapshot(
      fixture + "/state.json",
      {{"workflow_id", "latest-batch"},
       {"state", "failed"},
       {"owner_released", true},
       {"epoch", 0},
       {"revision", 1},
       {"limits", QJsonObject{{"max_parallel", 2}}},
       {"nodes", QJsonArray{node}}});
  auto first = read(fixture + "/state.json");
  first.insert("workflow_id", "first-batch");
  node.insert("id", "first-solve");
  node.insert("label", "Calibrate · 100 CP · #1");
  node.insert(
      "candidate_id",
      QString::fromStdString(
          catalog->experiments.front().workspace.game_directory.lexically_relative(store->directory).generic_string()));
  first.insert("nodes", QJsonArray{node});
  publishSnapshot(fixture + "/state-first-batch.json", first);
  StitchingExperimentDialog reopened(
      game, "/bin/false", fixture, game + "/_hockeymon/config.yaml", environment, 100, 1, "00:00:00");
  reopened.show();
  auto* workflow = static_cast<StitchingWorkflow*>(widget<QWidget>(reopened, "stitchingWorkflowPane"));
  auto* table = widget<QTableWidget>(reopened, "stitchExperimentCandidates");
  table->selectRow(1);
  const QString screenshots = qEnvironmentVariable("HSTREAM_WORKFLOW_LATEST_SCREENSHOT_DIR");
  if (!screenshots.isEmpty()) {
    require(QDir().mkpath(screenshots), "Cannot prepare latest workflow screenshots");
    widget<QTabWidget>(reopened, "stitchExperimentViewTabs")->setCurrentIndex(1);
    require(
        wait([&] { return widget<QComboBox>(reopened, "stitchWorkflowStage")->count() > 0; }),
        "Latest workflow screenshot did not reach monitoring");
    require(
        reopened.grab().save(screenshots + (workflow->workflowId() == "latest-batch" ? "/after.png" : "/before.png")),
        "Cannot capture latest workflow history");
  }
  require(workflow->workflowId() == "latest-batch", "Reopening selected the oldest batch instead of the latest batch");
  auto* retry = widget<QPushButton>(reopened, "retryStitchWorkflowStageButton");
  require(
      wait([&] { return workflow->hasSelection() && retry->isEnabled(); }),
      "Latest failed batch did not restore its stage and retry control");
  workflow->showLog();
  require(
      wait([&] {
        return widget<QPlainTextEdit>(reopened, "stitchWorkflowLog")
            ->toPlainText()
            .contains("latest-solve latest-attempt retained log");
      }),
      "Latest batch log was unavailable after reopening");
  retry->click();
  require(wait([&] { return workflow->active() && !workflow->busy(); }), "Latest batch could not be retried");
  require(
      controllerCalls(fixture, "retry") == 1 && workflow->workflowId() == "latest-batch",
      "Retry did not target the latest retained batch");
}

void killedExperimentGuard(const QString& root) {
  const auto game = root + "/lost-guard-game";
  QDir().mkpath(game + "/_hockeymon");
  write(game + "/_hockeymon/config.yaml", "game:\n  videos:\n    left: [left.mp4]\n    right: [right.mp4]\n");
  write(game + "/left.mp4", "left");
  write(game + "/right.mp4", "right");
  const auto runner = root + "/lost-guard-runner";
  const auto worker_identity = root + "/lost-guard-worker.pid";
  write(runner, "#!/bin/sh\nprintf '%s %s\\n' \"$$\" \"$PPID\" > \"$HSTREAM_TEST_WORKER_IDENTITY\"\nexec sleep 30\n");
  QFile::setPermissions(runner, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert("HSTREAM_TEST_WORKER_IDENTITY", worker_identity);
  StitchingExperimentDialog dialog(
      game, runner, root, game + "/_hockeymon/config.yaml", environment, 100, 1, "00:00:00");
  dialog.show();
  auto* add = widget<QPushButton>(dialog, "addStitchExperimentsToBatchButton");
  auto* start = widget<QPushButton>(dialog, "startStitchExperimentBatchButton");
  auto* cancel = widget<QPushButton>(dialog, "cancelStitchExperimentsButton");
  add->click();
  require(wait([&] { return start->isEnabled(); }), "Cannot prepare lost-guard experiment");
  start->click();
  const auto store = OpenStitchingExperimentStore(game.toStdString());
  require(store.ok(), "Cannot inspect lost-guard experiment store");
  int64_t process = 0;
  require(
      wait([&] {
        auto catalog = LoadStitchingExperimentStore(*store);
        if (catalog.ok() && !catalog->experiments.empty())
          process = catalog->experiments.front().process_session_id;
        return process > 0 && cancel->isEnabled();
      }),
      "Guard process ownership was not durably recorded");
  const auto owned = hm::game_operation::Inspect(game.toStdString());
  require(owned.ok() && owned->has_value(), "Lost-guard fixture has no game admission");
  // Jetson kernels may omit /proc/<pid>/task/<pid>/children. The test-owned
  // runner reports its identity directly, including its exact guard parent.
  QFile identity(worker_identity);
  pid_t worker = 0;
  require(
      wait([&] {
        if (!identity.open(QIODevice::ReadOnly))
          return false;
        const auto fields = identity.readAll().trimmed().split(' ');
        identity.close();
        if (fields.size() != 2 || fields[1].toLongLong() != process)
          return false;
        worker = static_cast<pid_t>(fields[0].toLongLong());
        return worker > 0 && ::getpgid(worker) == worker;
      }),
      "Cannot identify exact test-owned worker group");
  // The guard stays outside the worker group. Killing only the guard must
  // retain admission; stopping its exact worker cannot replace missing proof.
  require(::kill(-static_cast<pid_t>(process), SIGKILL) == 0, "Cannot kill test-owned guard session");
  require(wait([&] { return !cancel->isEnabled(); }, 10000), "Lost guard did not finish its fenced UI cleanup");
  const auto retained = hm::game_operation::Inspect(game.toStdString());
  require(::kill(-worker, SIGKILL) == 0, "Cannot stop exact lost-guard worker group");
  require(
      retained.ok() && retained->has_value() && (**retained).token == (**owned).token,
      "Killed experiment guard released durable admission");
  require(
      !add->isEnabled() && !start->isEnabled() &&
          !widget<QPushButton>(dialog, "removeStitchExperimentFromBatchButton")->isEnabled() &&
          !widget<QPushButton>(dialog, "applyStitchExperimentButton")->isEnabled(),
      "Missing experiment receipt permitted new work, removal or publication");
}

} // namespace
int main(int argc, char** argv) {
  QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
  QApplication app(argc, argv);
  install_value_control_wheel_guard();
  try {
    QTemporaryDir temporary;
    require(temporary.isValid(), "No fixture directory");
    qputenv("HOME", temporary.path().toUtf8());
    qputenv("HSTREAM_JOB_MANAGED_RUNTIME", "1");
    auto baseline = hm::baseline_config::load();
    require(baseline.ok(), "Cannot load baseline");
    if (qEnvironmentVariableIntValue("HSTREAM_WORKFLOW_CLOSE_ONLY") != 0) {
      require(QDir().mkpath(temporary.path() + "/scripts"), "Cannot prepare close workflow fixture");
      write(temporary.path() + "/scripts/hstream-workflow", kController);
      require(
          QFile::setPermissions(
              temporary.path() + "/scripts/hstream-workflow",
              QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner),
          "Cannot make close workflow controller executable");
      write(temporary.path() + "/profiles.json", QJsonDocument(profiles()).toJson());
      dialogOwnership(temporary.path());
      std::cout << "Workflow ownership, close failures and explicit cancellation retry passed\n";
      return 0;
    }
    if (qEnvironmentVariableIntValue("HSTREAM_WORKFLOW_LATEST_ONLY") != 0) {
      dialogLatestWorkflow(temporary.path());
      std::cout << "Latest retained workflow restores stages, logs and retries\n";
      return 0;
    }
    if (qEnvironmentVariableIntValue("HSTREAM_WORKFLOW_HISTORY_ONLY") != 0) {
      dialogHistoricalWorkflow(temporary.path());
      dialogLatestWorkflow(temporary.path());
      std::cout << "Inactive workflow history closes through button, window and Escape with unavailable monitoring\n";
      return 0;
    }
    if (qEnvironmentVariableIntValue("HSTREAM_WORKFLOW_RECOVERY_ONLY") != 0) {
      dialogSubmissionRecovery(temporary.path());
      std::cout << "Workflow submission diagnostics and dialog recovery passed\n";
      return 0;
    }
    if (qEnvironmentVariableIntValue("HSTREAM_WORKFLOW_SETUP_ONLY") != 0) {
      setupAssistant(temporary.path(), YAML::Clone(baseline->values));
      for (const auto& outcome :
           {"success",
            "busy",
            "old-helper",
            "failure",
            "cancel",
            "lost-start",
            "cancel-before-start",
            "lost-status",
            "snapshot-error",
            "recovered-cancel",
            "recovered-failure",
            "recovered-terminal",
            "progress-resume"})
        setupWizardSequence(temporary.path(), YAML::Clone(baseline->values), outcome);
      std::cout << "Cluster setup wizard checks passed\n";
      return 0;
    }
    StitchingExperimentStore store;
    store.game_directory = temporary.path().toStdString() + "/game";
    store.directory = store.game_directory / "_hockeymon/stitching-experiments";
    plans(store);
    unconfiguredWorkflowExplainsHowToEnable(YAML::Clone(baseline->values));
    setupAssistant(temporary.path(), YAML::Clone(baseline->values));
    for (const auto& outcome :
         {"success",
          "busy",
          "failure",
          "cancel",
          "lost-start",
          "cancel-before-start",
          "lost-status",
          "snapshot-error",
          "recovered-cancel",
          "recovered-failure",
          "recovered-terminal",
          "progress-resume"})
      setupWizardSequence(temporary.path(), YAML::Clone(baseline->values), outcome);
    ui(temporary.path(), store, YAML::Clone(baseline->values));
    retryFailedStages(temporary.path(), YAML::Clone(baseline->values));
    restartRetainedBatch(temporary.path(), store, YAML::Clone(baseline->values));
    profileResponseBounds(temporary.path(), YAML::Clone(baseline->values));
    dialogOwnership(temporary.path());
    dialogCloseDuringSubmission(temporary.path());
    dialogCloseDuringRetry(temporary.path());
    dialogSubmissionRecovery(temporary.path());
    dialogHistoricalWorkflow(temporary.path());
    dialogLatestWorkflow(temporary.path());
    killedExperimentGuard(temporary.path());
    std::cout
        << "Workflow DAG, async UI, retry/log history, wheel routing, close confirmation and verified cancellation passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
  }
}
