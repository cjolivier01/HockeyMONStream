#pragma once

#include <yaml-cpp/yaml.h>
#include <QtCore/QJsonObject>
#include <QtCore/QString>
#include <QtWidgets/QDialog>

#include <memory>

QString scoreboardLayoutTool(const QString& development_root);
QJsonObject scoreboardLayoutCatalog(const QString& tool, QString* error);

class ScoreboardLayoutDialog final : public QDialog {
 public:
  ScoreboardLayoutDialog(
      QString tool,
      QString installed_layouts,
      QString selected,
      QString rink,
      QString game,
      YAML::Node scoreboard,
      QWidget* parent = nullptr);
  ~ScoreboardLayoutDialog() override;
  QString selection() const;
  bool changedRinkDefault() const;
  void addBoardImages(const QStringList& files);
  void reject() override;

 private:
  struct Editor;
  std::unique_ptr<Editor> editor_;
};
