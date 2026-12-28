#pragma once

#include <yaml-cpp/yaml.h>
#include <QtCore/QJsonObject>
#include <QtCore/QMap>
#include <QtCore/QString>
#include <QtWidgets/QDialog>

#include <array>
#include <functional>
#include <memory>
#include <optional>

QString installedScoreboardLayoutLabel(const QString& id, const QJsonObject& profile);
QMap<QString, QJsonObject> installedScoreboardLayouts(const QString& directory);
QString scoreboardLayoutTool(const QString& development_root);
QJsonObject scoreboardLayoutCatalog(const QString& tool, QString* error);

struct PausedScoreboardFrame {
  QByteArray png;
  QString label;
  std::optional<std::array<bool, 2>> flips;
};
std::optional<PausedScoreboardFrame> readPausedScoreboardFrame(
    const QString& directory,
    quint64 generation,
    QString* error);
class ScoreboardLayoutDialog final : public QDialog {
 public:
  ScoreboardLayoutDialog(
      QString tool,
      QString installed_layouts,
      QString selected,
      QString rink,
      QString game,
      YAML::Node scoreboard,
      QWidget* parent = nullptr,
      std::optional<qint64> playbackStartNs = {},
      std::optional<PausedScoreboardFrame> pausedFrame = {},
      QJsonObject reviewProfile = {},
      std::optional<QJsonObject> gameCatalog = {});
  ~ScoreboardLayoutDialog() override;
  QString selection() const;
  QJsonObject playbackLayout() const;
  bool libraryChanged() const;
  // The selector reviews a new board image before it submits corners.
  QJsonObject gameAlignment() const;
  std::optional<std::array<bool, 2>> savedGameFlips;
  std::function<QString(const QJsonObject&, const QString&)> saveGameAlignment;
  void addBoardImages(const QStringList& files);
  void reject() override;

 private:
  struct Editor;
  std::unique_ptr<Editor> editor_;
};
