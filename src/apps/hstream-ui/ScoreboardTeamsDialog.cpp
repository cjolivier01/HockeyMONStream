#include "src/apps/hstream-ui/ScoreboardTeamsDialog.h"

#include "hstream/src/libs/common/UserConfig.h"
#include "hstream/src/libs/scoreboard/ScoreboardTeams.h"
#include "src/apps/hstream-ui/ActionIcons.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QLockFile>
#include <QtCore/QSaveFile>
#include <QtCore/QSet>
#include <QtGui/QPixmap>
#include <QtWidgets/QColorDialog>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDialog>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>

namespace hm::ui {
namespace {
constexpr int kMaximumTeams = 256;
using Catalog = QList<ScoreboardTeam>;

QString loadCatalog(const QString& path, Catalog& catalog) {
  const QFileInfo info(path);
  if (!info.exists() && !info.isSymLink())
    return {};
  QFile file(path);
  if (info.isSymLink() || !info.isFile() || !file.open(QIODevice::ReadOnly))
    return "Cannot open the saved team catalog: " + path;
  constexpr int kMaximumBytes = 256 * 1024;
  const auto bytes = file.read(kMaximumBytes + 1);
  const auto document = QJsonDocument::fromJson(bytes);
  const auto object = document.object();
  if (file.error() != QFile::NoError || bytes.size() > kMaximumBytes || object["version"] != 1 ||
      !object["teams"].isArray() || object["teams"].toArray().size() > kMaximumTeams)
    return "Invalid saved team catalog: " + path;
  QSet<QString> names;
  for (const auto& entry : object["teams"].toArray()) {
    const auto row = entry.toObject();
    ScoreboardTeam team{row["name"].toString(), row["color"].toString()};
    if (!ScoreboardTeamError(team).isEmpty() || names.contains(team.name.toLower()))
      return "Invalid or duplicate team in the saved team catalog: " + path;
    team.color = team.color.toUpper();
    names.insert(team.name.toLower());
    catalog.append(team);
  }
  return {};
}

QString addToCatalog(const QString& path, ScoreboardTeam team, Catalog& catalog) {
  if (const auto error = ScoreboardTeamError(team); !error.isEmpty())
    return error;
  team.color = team.color.toUpper();
  if (!QDir().mkpath(QFileInfo(path).absolutePath()))
    return "Cannot create the saved team catalog directory.";
  QLockFile lock(path + ".lock");
  lock.setStaleLockTime(0);
  if (!lock.tryLock())
    return "Cannot lock the saved team catalog. Try saving again.";
  Catalog latest;
  if (const auto error = loadCatalog(path, latest); !error.isEmpty())
    return error;
  for (const auto& saved : latest)
    if (saved.name.compare(team.name, Qt::CaseInsensitive) == 0)
      return "A team with that name is already saved.";
  if (latest.size() >= kMaximumTeams)
    return QString("The catalog already contains %1 teams.").arg(kMaximumTeams);
  latest.append(team);
  QJsonArray rows;
  for (const auto& saved : latest)
    rows.append(QJsonObject{{"name", saved.name}, {"color", saved.color}});
  const auto bytes = QJsonDocument(QJsonObject{{"version", 1}, {"teams", rows}}).toJson(QJsonDocument::Indented);
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
    return "Could not save the team catalog: " + file.errorString();
  catalog = std::move(latest);
  return {};
}

QIcon swatch(const QString& color) {
  QPixmap sample(16, 16);
  sample.fill(QColor(color));
  return QIcon(sample);
}

bool addTeam(QWidget* parent, const QString& path, const QString& initialColor, Catalog& catalog) {
  QDialog dialog(parent);
  dialog.setWindowTitle("Add team");
  dialog.setObjectName("scoreboardAddTeamDialog");
  auto* column = new QVBoxLayout(&dialog);
  auto* form = new QFormLayout;
  column->addLayout(form);
  auto* name = new QLineEdit;
  name->setObjectName("scoreboardTeamName");
  form->addRow("Name:", name);
  auto* colorRow = new QHBoxLayout;
  auto* color = new QLineEdit(initialColor);
  color->setObjectName("scoreboardTeamColor");
  color->setAccessibleName("Team color (#RRGGBB)");
  colorRow->addWidget(color);
  auto* choose = new QPushButton;
  choose->setAccessibleName("Choose team color");
  choose->setToolTip("Choose team color");
  choose->setAutoDefault(false);
  colorRow->addWidget(choose);
  form->addRow("Color (#RRGGBB):", colorRow);
  QObject::connect(choose, &QPushButton::clicked, &dialog, [&] {
    const auto initial = scoreboard::ValidTeamColor(color->text().toStdString()) ? color->text() : initialColor;
    const auto picked = QColorDialog::getColor(QColor(initial), &dialog, "Team color");
    if (picked.isValid())
      color->setText(picked.name().toUpper());
  });
  auto* message = new QLabel;
  message->setObjectName("scoreboardAddTeamStatus");
  message->setWordWrap(true);
  column->addWidget(message);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
  auto* save = buttons->button(QDialogButtonBox::Save);
  save->setIcon(action_icon(ActionIcon::Save));
  buttons->button(QDialogButtonBox::Cancel)->setIcon(action_icon(ActionIcon::Cancel));
  column->addWidget(buttons);
  const auto refresh = [&] {
    const auto error = ScoreboardTeamError({name->text(), color->text()});
    save->setEnabled(error.isEmpty());
    message->setText(!error.isEmpty() && !name->text().isEmpty() ? error : "Saved teams are available for every game.");
    const auto shown = scoreboard::ValidTeamColor(color->text().toStdString()) ? color->text() : initialColor;
    choose->setIcon(swatch(shown));
  };
  QObject::connect(name, &QLineEdit::textChanged, &dialog, refresh);
  QObject::connect(color, &QLineEdit::textChanged, &dialog, refresh);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
    const auto error = addToCatalog(path, {name->text(), color->text()}, catalog);
    if (error.isEmpty())
      dialog.accept();
    else
      message->setText(error);
  });
  refresh();
  return dialog.exec() == QDialog::Accepted;
}

ScoreboardTeam selected(const QComboBox* combo) {
  return {combo->currentData().toString(), combo->currentData(Qt::UserRole + 1).toString()};
}

void fill(QComboBox* combo, const ScoreboardTeam& generic, const ScoreboardTeam& current, const Catalog& catalog) {
  combo->clear();
  int choice = -1;
  const auto add = [&](const ScoreboardTeam& team, const QString& label) {
    const int index = combo->count();
    combo->addItem(swatch(team.color), label, team.name);
    combo->setItemData(index, team.color, Qt::UserRole + 1);
    combo->setItemData(index, team.name + " · " + team.color, Qt::ToolTipRole);
    if (team == current)
      choice = index;
  };
  add(generic, "Generic · " + generic.name);
  for (const auto& team : catalog)
    if (!(team == generic))
      add(team, team.name);
  if (choice < 0 && ScoreboardTeamError(current).isEmpty())
    add(current, current.name + " (current)");
  combo->setCurrentIndex(std::max(choice, 0));
}
} // namespace

QString ScoreboardTeamError(const ScoreboardTeam& team) {
  if (!scoreboard::ValidTeamName(team.name.toStdString()))
    return QString(
               "Use 1–%1 ASCII letters, digits, spaces or . & ' ( ) -. Start with a letter or digit and end without a space.")
        .arg(scoreboard::kMaximumTeamNameLength);
  if (!scoreboard::ValidTeamColor(team.color.toStdString()))
    return "Enter a six-digit hexadecimal color (#RRGGBB).";
  return {};
}

ScoreboardTeams ReadScoreboardTeams(const YAML::Node& board) {
  ScoreboardTeams teams;
  if (const auto rows = board["teams"]; rows.IsDefined() && rows.IsMap()) {
    for (size_t i = 0; i < teams.size(); ++i) {
      const auto row = rows[kScoreboardSides[i]];
      if (!row.IsDefined() || !row.IsMap())
        continue;
      if (const auto name = row["name"]; name.IsDefined() && name.IsScalar())
        teams[i].name = QString::fromStdString(name.Scalar());
      if (const auto color = row["color"]; color.IsDefined() && color.IsScalar()) {
        teams[i].color = QString::fromStdString(color.Scalar());
        if (scoreboard::ValidTeamColor(color.Scalar()))
          teams[i].color = teams[i].color.toUpper();
      }
    }
  }
  return teams;
}

void WriteScoreboardTeam(YAML::Node board, const char* side, const ScoreboardTeam& team) {
  auto rows = board["teams"];
  if (!rows.IsMap())
    rows = YAML::Node(YAML::NodeType::Map);
  auto row = rows[side];
  if (!row.IsMap())
    row = YAML::Node(YAML::NodeType::Map);
  row["name"] = team.name.toStdString();
  row["color"] = team.color.toStdString();
  // Keep names such as 007, OFF and null strings for other YAML readers.
  row["name"].SetTag("!");
  row["color"].SetTag("!");
}

std::optional<ScoreboardTeams> PickScoreboardTeams(
    QWidget* parent,
    const ScoreboardTeams& current,
    const ScoreboardTeams& generic) {
  QDialog dialog(parent);
  dialog.setWindowTitle("Scoreboard teams");
  dialog.setObjectName("scoreboardTeamsDialog");
  auto* column = new QVBoxLayout(&dialog);
  auto* form = new QFormLayout;
  column->addLayout(form);
  std::array<QComboBox*, 2> combos{new QComboBox, new QComboBox};
  combos[0]->setObjectName("scoreboardHomeTeam");
  combos[1]->setObjectName("scoreboardAwayTeam");
  form->addRow("Home:", combos[0]);
  form->addRow("Away:", combos[1]);
  auto* add = new QPushButton(action_icon(ActionIcon::Add), "Add team…");
  add->setObjectName("scoreboardAddTeamButton");
  add->setAutoDefault(false);
  form->addRow(QString(), add);
  auto* message = new QLabel;
  message->setWordWrap(true);
  column->addWidget(message);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  buttons->button(QDialogButtonBox::Ok)->setIcon(action_icon(ActionIcon::Apply));
  buttons->button(QDialogButtonBox::Cancel)->setIcon(action_icon(ActionIcon::Cancel));
  column->addWidget(buttons);
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

  const auto defaults = user_config::defaults_path();
  const auto path =
      defaults.ok() ? QString::fromStdString((defaults->parent_path() / "scoreboard-teams.json").string()) : QString();
  Catalog catalog;
  const auto error = defaults.ok() ? loadCatalog(path, catalog) : QString::fromStdString(defaults.status().ToString());
  if (!error.isEmpty())
    catalog.clear();
  message->setText(error);
  message->setVisible(!error.isEmpty());
  add->setEnabled(error.isEmpty());
  const auto refresh = [&](const ScoreboardTeams& draft) {
    std::sort(catalog.begin(), catalog.end(), [](const auto& a, const auto& b) {
      return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    for (size_t i = 0; i < combos.size(); ++i)
      fill(combos[i], generic[i], draft[i], catalog);
  };
  const auto selection = [&] { return ScoreboardTeams{selected(combos[0]), selected(combos[1])}; };
  refresh(current);
  QObject::connect(add, &QPushButton::clicked, &dialog, [&] {
    if (addTeam(&dialog, path, generic[0].color, catalog))
      refresh(selection());
  });
  if (dialog.exec() == QDialog::Accepted)
    return selection();
  return std::nullopt;
}
} // namespace hm::ui
