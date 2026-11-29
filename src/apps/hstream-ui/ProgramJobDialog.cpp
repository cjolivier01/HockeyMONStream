#include "src/apps/hstream-ui/ProgramJobDialog.h"

#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/TransactionState.h"
#include "src/apps/hstream-ui/ActionIcons.h"
#include "src/apps/hstream-ui/ClusterPreferences.h"
#include "src/apps/hstream-ui/WorkflowSetupDialog.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QSettings>
#include <QtCore/QStandardPaths>
#include <QtCore/QTemporaryFile>
#include <QtCore/QUuid>
#include <QtGui/QDesktopServices>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkProxy>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QTcpServer>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QLabel>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QVBoxLayout>
#include <utility>

namespace {
QString preferences() {
  return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation))
      .filePath("hstream-ui/settings.ini");
}
QString binding(const QString& game) {
  return "cluster/job/" + QString::fromLatin1(QUrl::toPercentEncoding(game));
}
} // namespace

ProgramJobDialog::ProgramJobDialog(
    Action action,
    const QString& game,
    const QString& launcher,
    const YAML::Node& settings,
    bool game_registry,
    bool preview,
    std::function<QString()> save_recipe,
    QWidget* parent,
    QString gpu_memory_profile)
    : QDialog(parent),
      action_(action),
      game_(game),
      launcher_(launcher),
      settings_(YAML::Clone(settings)),
      game_registry_(game_registry),
      requested_preview_(preview),
      gpu_memory_profile_(std::move(gpu_memory_profile)),
      save_recipe_(std::move(save_recipe)) {
  const auto flow = settings_["workflow"];
  if (flow["registry"].IsScalar())
    registry_ = QString::fromStdString(flow["registry"].as<std::string>());
  suggested_ = QString::fromStdString(flow["setup"]["registry_path"].as<std::string>());
  if (suggested_.startsWith("~/"))
    suggested_.replace(0, 1, QDir::homePath());
  if (registry_.isEmpty())
    registry_ = suggested_;
  setObjectName("programJobDialog");
  setWindowTitle("Slurm Program job");
  auto* layout = new QVBoxLayout(this);
  message_ = new QLabel("Checking your computers…", this);
  message_->setTextFormat(Qt::PlainText);
  message_->setWordWrap(true);
  message_->setMinimumWidth(370);
  layout->addWidget(message_);
  computers_ = new QComboBox(this);
  computers_->setAccessibleName("Computers for this job");
  layout->addWidget(computers_);
  preview_ = new QCheckBox("Allow a live Program preview", this);
  preview_->setChecked(preview);
  connect(preview_, &QCheckBox::clicked, this, [this](bool checked) { requested_preview_ = checked; });
  layout->addWidget(preview_);
  const auto button = [&](ActionIcon icon, const QString& label, const char* name) {
    auto* item = new QPushButton(action_icon(icon), label, this);
    item->setObjectName(name);
    layout->addWidget(item);
    return item;
  };
  submit_ = button(ActionIcon::Running, "Submit to Slurm", "submitProgramJob");
  watch_ = button(ActionIcon::Play, "Watch Program", "watchProgramJob");
  cancel_ = button(ActionIcon::Stop, "Cancel job", "cancelProgramJob");
  settings_button_ = button(ActionIcon::Network, "Cluster settings…", "configureProgramCluster");
  auto* close = button(ActionIcon::Close, "Close", "closeProgramJob");
  connect(close, &QPushButton::clicked, this, &QDialog::reject);
  connect(submit_, &QPushButton::clicked, this, [this] { submit(); });
  connect(watch_, &QPushButton::clicked, this, [this] { watch(); });
  connect(settings_button_, &QPushButton::clicked, this, [this] {
    if (configure({}) && workflow_.isEmpty())
      loadOptions(false);
  });
  connect(cancel_, &QPushButton::clicked, this, &ProgramJobDialog::cancelJob);
  connect(computers_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] {
    const bool enabled = computers_->currentData(Qt::UserRole + 1).toBool();
    preview_->setEnabled(enabled);
    preview_->setChecked(enabled && requested_preview_);
    preview_->setToolTip(enabled ? QString() : QString("These computers support file-only jobs."));
  });
  submit_->setEnabled(false);
  watch_->hide();
  cancel_->hide();
  poll_.setInterval(flow["poll_interval_ms"].as<int>());
  connect(&poll_, &QTimer::timeout, this, [this] {
    if (!command_)
      refresh();
  });
  QTimer::singleShot(0, this, [this] {
    if (detached_)
      return;
    if (action_ == Action::Settings) {
      configure({});
      accept();
      return;
    }
    if (action_ == Action::Status) {
      const auto saved = QSettings(preferences(), QSettings::IniFormat).value(binding(game_)).toMap();
      if (!saved.isEmpty() && (workflow_.isEmpty() || saved.value("workflow").toString() == workflow_)) {
        registry_ = saved.value("registry").toString();
      }
      computers_->hide();
      preview_->hide();
      submit_->hide();
      refresh();
      return;
    }
    loadOptions(true);
  });
}

QString ProgramJobDialog::savedWorkflow(const QString& game) {
  return QSettings(preferences(), QSettings::IniFormat).value(binding(game)).toMap().value("workflow").toString();
}

void ProgramJobDialog::monitor(const QString& workflow, std::function<void(const QJsonObject&)> changed) {
  workflow_ = workflow;
  include_log_ = true;
  changed_ = std::move(changed);
}

void ProgramJobDialog::retryDiscovery() {
  retry_discovery_ = true;
  requires_game_claim_ = true;
  if (!active_ && !poll_.isActive())
    poll_.start();
}

void ProgramJobDialog::detach() {
  detached_ = true;
  changed_ = {};
  poll_.stop();
  hide();
  stopWatching();
  // A confirmed submit or cancel can finish even if the user switches games.
  if (!mutating_)
    deleteLater();
}

bool ProgramJobDialog::canCancel() const {
  return active_ && !cancel_->isHidden() && !confirming_cancel_ && !mutating_;
}

void ProgramJobDialog::cancelJob() {
  if (!canCancel() || detached_)
    return;
  const QString id = workflow_;
  const int epoch = epoch_;
  confirming_cancel_ = true;
  auto* question = new QMessageBox(
      QMessageBox::Question,
      "Cancel Program job",
      "Stop processing " + QFileInfo(game_).fileName() + " on Slurm?",
      QMessageBox::Yes | QMessageBox::No,
      isVisible() ? static_cast<QWidget*>(this) : parentWidget());
  question->setDefaultButton(QMessageBox::No);
  question->setAttribute(Qt::WA_DeleteOnClose);
  connect(this, &QObject::destroyed, question, &QWidget::close);
  connect(question, &QMessageBox::finished, this, [this, id, epoch](int answer) {
    confirming_cancel_ = false;
    if (answer != QMessageBox::Yes || detached_)
      return;
    if (!canCancel() || workflow_ != id || epoch_ != epoch)
      return;
    // Only a status read can be in flight here. Dispatch the confirmed write
    // now so that a subsequent game switch cannot discard it with that read.
    if (auto* read = std::exchange(command_, nullptr)) {
      read->disconnect(this);
      connect(read, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), read, &QObject::deleteLater);
      read->kill();
    }
    call({"cancel", "--workflow", id, "--epoch", QString::number(epoch)}, [this](QJsonObject, QString error) {
      if (!error.isEmpty()) {
        show();
        message_->setText(error);
        poll_.start();
      } else
        refresh();
    });
  });
  question->open();
}

ProgramJobDialog::~ProgramJobDialog() {
  stopWatching();
  for (auto* process : findChildren<QProcess*>(QString(), Qt::FindDirectChildrenOnly)) {
    process->disconnect(this);
    if (process->state() != QProcess::NotRunning) {
      process->kill();
      process->waitForFinished();
    }
  }
}

void ProgramJobDialog::call(QStringList arguments, Reply reply) {
  if (command_)
    return;
  auto* process = new QProcess(this);
  command_ = process;
  mutating_ = arguments.first() == "cancel" || arguments.first() == "program-submit";
  arguments << "--registry" << registry_;
  const auto finish = [this, process, reply](QString failure) {
    if (command_ != process)
      return;
    command_ = nullptr;
    mutating_ = false;
    if (detached_) {
      deleteLater();
      return;
    }
    auto result = QJsonDocument::fromJson(process->readAllStandardOutput());
    const auto diagnostics = process->readAllStandardError();
    if (failure.isEmpty() &&
        (process->exitStatus() != QProcess::NormalExit || process->exitCode() != 0 || !result.isObject())) {
      result = QJsonDocument::fromJson(diagnostics);
      failure = result.object().value("error").toString();
      if (failure.isEmpty())
        failure = QString::fromUtf8(diagnostics.right(2048)).trimmed();
      if (failure.isEmpty())
        failure = "The cluster command did not return a result.";
    }
    process->deleteLater();
    reply(result.object(), failure);
  };
  connect(process, &QProcess::errorOccurred, this, [process, finish](QProcess::ProcessError error) {
    if (error == QProcess::FailedToStart)
      finish(process->errorString());
  });
  connect(
      process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this, [finish](int, QProcess::ExitStatus) {
        finish({});
      });
  QTimer::singleShot(settings_["workflow"]["command_timeout_seconds"].as<int>() * 1000, process, [process] {
    if (process->state() != QProcess::NotRunning)
      process->kill();
  });
  process->start(launcher_, arguments);
}

bool ProgramJobDialog::configure(const QString& finish) {
  WorkflowSetupDialog setup(
      launcher_,
      registry_,
      game_,
      QProcessEnvironment::systemEnvironment(),
      settings_,
      this,
      finish.isEmpty() ? QString("Finish settings") : finish);
  if (setup.exec() != QDialog::Accepted)
    return false;
  const auto selected = QFileInfo(setup.selectedRegistry()).canonicalFilePath();
  if (selected.isEmpty())
    return false;
  try {
    if (game_registry_ && registry_ != selected) {
      // An explicit game override takes precedence when this recording is reopened.
      auto lock = hm::stitching::GameConfigTransactionLock::Acquire(game_.toStdString());
      if (!lock.ok())
        throw std::runtime_error(lock.status().ToString());
      const auto raw = hm::stitching::read_bounded_regular_file_no_follow(
          (game_ + "/_hockeymon/config.yaml").toStdString(), 4 * 1024 * 1024, "Program settings");
      if (!raw.ok())
        throw std::runtime_error(raw.status().ToString());
      auto config = YAML::Load(*raw);
      config["workflow"]["registry"] = selected.toStdString();
      const auto saved = hm::stitching::publish_game_config(game_.toStdString(), YAML::Dump(config));
      if (!saved.ok())
        throw std::runtime_error(saved.ToString());
    }
    RememberCluster(selected);
    registry_ = selected;
    return true;
  } catch (const std::exception& error) {
    QMessageBox::warning(this, "Cluster settings", QString::fromUtf8(error.what()));
    return false;
  }
}

void ProgramJobDialog::loadOptions(bool recover, bool resume) {
  submit_->setEnabled(false);
  call({"program-options", "--game-dir", game_}, [this, recover, resume](QJsonObject value, QString error) {
    if (!error.isEmpty()) {
      message_->setText(error);
      if (!value.value("setup_required").toBool())
        return;
      if (recover && !game_registry_ && registry_ != suggested_ && QFileInfo::exists(suggested_ + "/config.json")) {
        const auto original = registry_;
        registry_ = suggested_;
        call({"program-options", "--game-dir", game_}, [this, original](QJsonObject candidate, QString recovery_error) {
          if (!recovery_error.isEmpty() && !candidate.value("setup_required").toBool()) {
            registry_ = original;
            message_->setText(recovery_error);
            return;
          }
          if (recovery_error.isEmpty() &&
              QMessageBox::question(
                  this,
                  "Use saved computers",
                  "Use the computers from your working cluster setup?",
                  QMessageBox::Yes | QMessageBox::No) == QMessageBox::Yes) {
            try {
              RememberCluster(registry_);
            } catch (const std::exception& e) {
              message_->setText(e.what());
              return;
            }
            loadOptions(false);
          } else {
            registry_ = original;
            if (configure("Finish and submit"))
              loadOptions(false, true);
          }
        });
      } else if (recover && configure("Finish and submit")) {
        loadOptions(false, true);
      }
      return;
    }
    const auto active = value.value("active").toObject();
    if (!active.isEmpty()) {
      showState(active);
      return;
    }
    computers_->clear();
    for (const auto item : value.value("profiles").toArray()) {
      const auto p = item.toObject();
      computers_->addItem(
          p.value("label").toString() + QString(" · %1 min").arg((p.value("seconds").toInt() + 59) / 60),
          p.value("id").toString());
      computers_->setItemData(computers_->count() - 1, p.value("watch").toBool(), Qt::UserRole + 1);
    }
    if (!computers_->count()) {
      message_->setText("Choose computers in Cluster settings.");
      return;
    }
    const auto selected =
        QSettings(preferences(), QSettings::IniFormat).value("cluster/profile/" + registry_).toString();
    const auto index = computers_->findData(selected);
    if (index >= 0)
      computers_->setCurrentIndex(index);
    preview_->setEnabled(computers_->currentData(Qt::UserRole + 1).toBool());
    preview_->setChecked(preview_->isEnabled() && requested_preview_);
    submit_->setEnabled(true);
    const bool file_only = requested_preview_ && !preview_->isEnabled();
    message_->setText(
        file_only
            ? "These computers can create an archive without a live preview. Submit to continue or choose other computers."
            : "Choose the computers for this game.");
    if (resume && !file_only && (index >= 0 || computers_->count() == 1))
      submit();
  });
}

void ProgramJobDialog::submit() {
  if (command_ || !workflow_.isEmpty() || !submit_->isEnabled())
    return;
  try {
    const QString error = save_recipe_();
    if (!error.isEmpty()) {
      message_->setText(error);
      return;
    }
    const auto contents = hm::stitching::read_bounded_regular_file_no_follow(
        (game_ + "/_hockeymon/config.yaml").toStdString(), 4 * 1024 * 1024, "Program settings");
    if (!contents.ok())
      throw std::runtime_error(contents.status().ToString());
    const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto key = computers_->currentData().toString();
    const auto bytes =
        QJsonDocument(
            QJsonObject{
                {"id", id},
                {"profile", key},
                {"watch", preview_->isEnabled() && preview_->isChecked()},
                {"gpu_memory_profile", gpu_memory_profile_},
                {"output_work_dir", qEnvironmentVariable("HM_OUTPUT_WORK_DIR")},
                {"settings_sha256",
                 QString::fromLatin1(
                     QCryptographicHash::hash(QByteArray::fromStdString(*contents), QCryptographicHash::Sha256)
                         .toHex())},
                {"user_config_snapshot", WorkflowUserSnapshot()}})
            .toJson(QJsonDocument::Compact);
    auto request = std::make_shared<QTemporaryFile>(QDir::tempPath() + "/hstream-program-XXXXXX.json");
    if (!request->open() || request->write(bytes) != bytes.size() || !request->flush())
      throw std::runtime_error("Could not save the job request");
    request->close();
    QSettings saved(preferences(), QSettings::IniFormat);
    saved.setValue(binding(game_), QVariantMap{{"workflow", id}, {"registry", registry_}});
    saved.setValue("cluster/profile/" + registry_, key);
    saved.sync();
    if (saved.status() != QSettings::NoError)
      throw std::runtime_error("Could not remember the job for reconnection");
    workflow_ = id;
    active_ = true;
    if (changed_)
      changed_({});
    submit_->setEnabled(false);
    settings_button_->setEnabled(false);
    computers_->hide();
    preview_->hide();
    message_->setText("Submitting Program job…");
    call(
        {"program-submit", "--game-dir", game_, "--request", request->fileName()},
        [this, request](QJsonObject value, QString failure) {
          if (failure.isEmpty()) {
            showState(value);
          } else if (value.value("submission") == "rejected" && value.value("workflow_id").toString() == workflow_) {
            auto saved = QSettings(preferences(), QSettings::IniFormat);
            if (saved.value(binding(game_)).toMap().value("workflow").toString() == workflow_)
              saved.remove(binding(game_));
            workflow_.clear();
            active_ = false;
            if (changed_)
              changed_({});
            computers_->show();
            preview_->show();
            preview_->setEnabled(computers_->currentData(Qt::UserRole + 1).toBool());
            submit_->setEnabled(true);
            settings_button_->setEnabled(true);
            message_->setText(failure);
          } else {
            message_->setText(failure + "\nChecking whether the job was accepted…");
            poll_.start();
          }
        });
  } catch (const std::exception& error) {
    message_->setText(QString::fromUtf8(error.what()));
  }
}

void ProgramJobDialog::refresh() {
  QStringList args{"program-status", "--game-dir", game_};
  if (!workflow_.isEmpty())
    args << "--workflow" << workflow_;
  if (include_log_)
    args << "--include-log";
  call(args, [this](QJsonObject value, QString error) {
    // A running workflow can be pinned to a controller installed before log tails.
    if (include_log_ && error.contains("unrecognized arguments: --include-log")) {
      include_log_ = false;
      refresh();
      return;
    }
    if (!error.isEmpty()) {
      message_->setText(error);
      if (!incomplete_log_status_.isEmpty() && !waitingForLogPrefix()) {
        const auto fallback = std::exchange(incomplete_log_status_, {});
        if (changed_)
          changed_(fallback);
        if (!active_) {
          poll_.stop();
          return;
        }
      }
      if (active_ || (action_ == Action::Submit && !workflow_.isEmpty()) || retry_discovery_ || waitingForLogPrefix())
        poll_.start();
      return;
    }
    if (value.isEmpty() || value.value("archived").toBool() || value.value("absent").toBool()) {
      active_ = false;
      incomplete_log_status_ = {};
      endpoint_ = {};
      requires_game_claim_ = false;
      stopWatching();
      watch_->hide();
      cancel_->hide();
      if (changed_)
        changed_({});
    }
    if (value.value("archived").toBool()) {
      poll_.stop();
      if (action_ == Action::Submit)
        workflow_.clear();
      settings_button_->setEnabled(true);
      message_->setText("This job was archived because its recording history was unavailable.");
      if (action_ == Action::Submit) {
        computers_->show();
        preview_->show();
        submit_->show();
        loadOptions(false);
      }
      return;
    }
    if (value.value("absent").toBool()) {
      poll_.stop();
      if (action_ == Action::Submit)
        workflow_.clear();
      settings_button_->setEnabled(true);
      if (action_ == Action::Submit) {
        computers_->show();
        preview_->show();
        submit_->show();
        preview_->setEnabled(computers_->currentData(Qt::UserRole + 1).toBool());
        submit_->setEnabled(true);
        message_->setText("The cluster has no record of this submission. You can submit again.");
      } else
        message_->setText("This Program job is no longer registered.");
      return;
    }
    if (value.isEmpty()) {
      poll_.stop();
      message_->setText("No Program jobs have been submitted for this game.");
      return;
    }
    showState(value);
  });
}

bool ProgramJobDialog::waitingForLogPrefix() const {
  return !incomplete_log_status_.isEmpty() &&
      !prefix_wait_.hasExpired(settings_["workflow"]["command_timeout_seconds"].as<int>() * 1000LL);
}

void ProgramJobDialog::showState(QJsonObject value) {
  const auto id_from_status = value.value("workflow_id").toString();
  if (id_from_status.isEmpty() || (!workflow_.isEmpty() && workflow_ != id_from_status))
    return;
  const auto nodes = value.value("nodes").toArray();
  if (nodes.isEmpty())
    return;
  workflow_ = id_from_status;
  epoch_ = value.value("epoch").toInt();
  const auto node = nodes.first().toObject();
  const auto attempts = node.value("attempts").toArray();
  const auto details = attempts.isEmpty() ? QJsonObject{} : attempts.last().toObject().value("details").toObject();
  QString status = node.value("state").toString();
  const auto id = details.value("scheduler_id").toString();
  if (!id.isEmpty())
    status += " · Slurm job " + id;
  const auto reason =
      value.value("controller_error").toObject().value("error").toString(node.value("reason").toString());
  message_->setText(status + "\n" + reason);
  const bool released = value.value("owner_released").toBool();
  active_ = !released;
  const bool cancelling = value.value("cancellation_pending").toBool() || value.value("cancel_requested").toBool();
  cancel_->setVisible(!released && !cancelling);
  const auto state = node.value("state").toString();
  const auto attempt = attempts.isEmpty() ? QString() : attempts.last().toObject().value("id").toString();
  requires_game_claim_ |= value.value("owner_acquired").toBool(!attempts.isEmpty() || state == "running");
  const auto endpoint = value.value("preview").toObject();
  const bool viewing = !released && !cancelling && state == "running";
  if (!viewing || preview_attempt_ != attempt || (!endpoint.isEmpty() && endpoint_ != endpoint)) {
    stopWatching();
    endpoint_ = {};
  }
  const auto log = value.value("runtime_log").toObject();
  const bool incomplete = log.value("pending_prefix").toBool();
  if (preview_attempt_ != attempt || (!log.isEmpty() && !incomplete))
    incomplete_log_status_ = {};
  if (incomplete) {
    const auto previous = incomplete_log_status_.value("runtime_log").toObject();
    if (previous.isEmpty() || previous.value("source") != log.value("source"))
      prefix_wait_.start();
    incomplete_log_status_ = value;
  } else if (log.isEmpty() && !incomplete_log_status_.isEmpty()) {
    const auto last = incomplete_log_status_.value("runtime_log");
    incomplete_log_status_ = value;
    incomplete_log_status_["runtime_log"] = last;
  }
  // Keep the reader's cursor until NFS exposes the previous segment. A terminal
  // job gets the same bounded retry and can still show its verified final bytes.
  const bool waiting = waitingForLogPrefix();
  if (waiting)
    value.remove("runtime_log");
  else if (log.isEmpty() && !incomplete_log_status_.isEmpty())
    value["runtime_log"] = incomplete_log_status_.value("runtime_log");
  preview_attempt_ = attempt;
  // An atomic worker-state update can hide the endpoint for this poll.
  // Keep an established tunnel until the attempt changes or stops.
  if (viewing && (!endpoint.isEmpty() || !tunnel_))
    endpoint_ = endpoint;
  watch_->setVisible(canWatch());
  settings_button_->setEnabled(released);
  computers_->hide();
  preview_->hide();
  submit_->hide();
  if (released)
    stopWatching();
  if (released && !waiting)
    poll_.stop();
  else if (!poll_.isActive())
    poll_.start();
  if (changed_)
    changed_(value);
}

void ProgramJobDialog::stopWatching() {
  if (tunnel_) {
    auto* process = tunnel_;
    tunnel_ = nullptr;
    process->disconnect(this);
    process->kill();
    process->waitForFinished(1000);
    process->deleteLater();
  }
}

void ProgramJobDialog::watch() {
  if (!canWatch())
    return;
  if (tunnel_) {
    const auto url = tunnel_->property("previewUrl").toUrl();
    if (tunnel_->property("ready").toBool() && !QDesktopServices::openUrl(url))
      message_->setText("Could not open the browser preview.");
    return;
  }
  // Ask the OS for an available local port. SSH must bind it successfully and the
  // exact run-specific page must answer before any URL is handed to the browser.
  QTcpServer reservation;
  if (!reservation.listen(QHostAddress::LocalHost, 0)) {
    message_->setText(reservation.errorString());
    return;
  }
  const auto local = reservation.serverPort();
  const auto remote = endpoint_.value("port").toInt();
  const auto host = endpoint_.value("host").toString();
  const auto path = endpoint_.value("path").toString();
  reservation.close();
  auto* process = new QProcess(this);
  tunnel_ = process;
  watch_->setEnabled(false);
  auto* manager = new QNetworkAccessManager(process);
  manager->setProxy(QNetworkProxy::NoProxy);
  auto* check = new QTimer(process);
  check->setInterval(200);
  const QUrl url(QString("http://127.0.0.1:%1%2").arg(local).arg(path));
  process->setProperty("previewUrl", url);
  connect(check, &QTimer::timeout, process, [this, manager, url, process, check] {
    check->stop();
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(2000);
    auto* reply = manager->get(request);
    connect(reply, &QNetworkReply::finished, process, [this, url, process, reply, check] {
      reply->deleteLater();
      if (tunnel_ != process)
        return;
      if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200 &&
          reply->readAll().contains("HStream WebRTC Preview")) {
        process->setProperty("ready", true);
        if (!QDesktopServices::openUrl(url))
          message_->setText("Could not open the browser preview.");
        watch_->setEnabled(true);
      } else if (process->state() != QProcess::NotRunning)
        check->start();
    });
  });
  connect(process, &QProcess::started, check, qOverload<>(&QTimer::start));
  connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
    if (error == QProcess::FailedToStart && tunnel_ == process) {
      tunnel_ = nullptr;
      process->deleteLater();
      message_->setText("Cannot start the SSH connection: " + process->errorString());
      watch_->setEnabled(true);
    }
  });
  connect(
      process,
      qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
      this,
      [this, process](int, QProcess::ExitStatus) {
        if (tunnel_ != process)
          return;
        tunnel_ = nullptr;
        watch_->setEnabled(true);
        message_->setText(
            "Preview connection closed. " + QString::fromUtf8(process->readAllStandardError().right(1000)));
        process->deleteLater();
      });
  QTimer::singleShot(settings_["workflow"]["command_timeout_seconds"].as<int>() * 1000, process, [this, process] {
    if (tunnel_ == process && !process->property("ready").toBool())
      process->kill();
  });
  process->start(
      "ssh",
      {"-N",
       "-T",
       "-oBatchMode=yes",
       "-oExitOnForwardFailure=yes",
       "-L",
       QString("127.0.0.1:%1:127.0.0.1:%2").arg(local).arg(remote),
       "--",
       host});
}
