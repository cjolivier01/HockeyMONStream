#pragma once

#include <yaml-cpp/yaml.h>
#include <QtCore/QString>

#include <array>
#include <optional>

class QWidget;

namespace hm::ui {
struct ScoreboardTeam {
  QString name;
  QString color;
  QString icon;

  bool operator==(const ScoreboardTeam& other) const {
    return name == other.name && color == other.color && icon == other.icon;
  }
};

inline constexpr std::array<const char*, 2> kScoreboardSides{"home", "away"};
using ScoreboardTeams = std::array<ScoreboardTeam, kScoreboardSides.size()>;

ScoreboardTeams ReadScoreboardTeams(const YAML::Node& board);
void WriteScoreboardTeam(YAML::Node board, const char* side, const ScoreboardTeam& team);
QString ScoreboardTeamError(const ScoreboardTeam& team);
std::optional<ScoreboardTeams> PickScoreboardTeams(
    QWidget* parent,
    const ScoreboardTeams& current,
    const ScoreboardTeams& generic);
} // namespace hm::ui
