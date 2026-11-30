#pragma once

#include <yaml-cpp/yaml.h>
#include <QtCore/QElapsedTimer>
#include <QtCore/QJsonObject>
#include <QtCore/QProcess>
#include <QtCore/QTimer>
#include <QtWidgets/QDialog>
#include <functional>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;

class ProgramJobDialog : public QDialog {
 public:
  enum class Action { Submit, Status, Settings };
  ProgramJobDialog(
      Action action,
      const QString& game,
      const QString& launcher,
      const YAML::Node& settings,
      bool game_registry,
      bool preview,
      std::function<QString()> save_recipe,
      QWidget* parent,
      QString gpu_memory_profile = {});
  ~ProgramJobDialog() override;

  static QString savedWorkflow(const QString& game);
  void monitor(const QString& workflow, std::function<void(const QJsonObject&)> changed);
  void detach();
  const QString& workflow() const {
    return workflow_;
  }
  bool canCancel() const;
  bool canWatch() const {
    return active_ && !endpoint_.isEmpty();
  }
  bool active() const {
    return active_;
  }
  void retryDiscovery();
  bool requiresGameClaim() const {
    return requires_game_claim_;
  }
  bool supportsRuntimeLog() const {
    return include_log_;
  }
  void cancelJob();
  void watch();

 private:
  using Reply = std::function<void(QJsonObject, QString)>;
  void call(QStringList arguments, Reply reply);
  void loadOptions(bool recover, bool resume = false);
  bool configure(const QString& finish);
  void submit();
  void refresh();
  void stopWatching();
  void showState(QJsonObject value);
  bool waitingForLogPrefix() const;
  Action action_;
  QString game_, launcher_, registry_, suggested_, workflow_;
  YAML::Node settings_;
  bool game_registry_, requested_preview_;
  QString gpu_memory_profile_;
  std::function<QString()> save_recipe_;
  QLabel* message_;
  QComboBox* computers_;
  QCheckBox* preview_;
  QPushButton *submit_, *watch_, *cancel_, *settings_button_;
  QTimer poll_;
  QProcess* command_{nullptr};
  QProcess* tunnel_{nullptr};
  QJsonObject endpoint_;
  QJsonObject incomplete_log_status_;
  QElapsedTimer prefix_wait_;
  int epoch_{0};
  bool active_{false};
  bool include_log_{false};
  bool detached_{false};
  bool retry_discovery_{false};
  bool mutating_{false};
  bool confirming_cancel_{false};
  bool requires_game_claim_{false};
  QString preview_attempt_;
  std::function<void(const QJsonObject&)> changed_;
};
