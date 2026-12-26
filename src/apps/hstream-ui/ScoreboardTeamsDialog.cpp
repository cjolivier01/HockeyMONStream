#include "src/apps/hstream-ui/ScoreboardTeamsDialog.h"

#include "hstream/src/libs/common/UserConfig.h"
#include "hstream/src/libs/scoreboard/ScoreboardTeams.h"
#include "src/apps/hstream-ui/ActionIcons.h"

#include <QtCore/QBuffer>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QLockFile>
#include <QtCore/QSaveFile>
#include <QtCore/QSet>
#include <QtGui/QImage>
#include <QtGui/QImageReader>
#include <QtGui/QPixmap>
#include <QtWidgets/QColorDialog>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDialog>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>

namespace hm::ui {
namespace {
constexpr int kMaximumTeams = 256;
constexpr qint64 kMaximumCatalogBytes = 256 * 1024 + kMaximumTeams * scoreboard::kMaximumTeamIconBase64Length;
using Catalog = QList<ScoreboardTeam>;

QByteArray teamIconBytes(const QString& encoded) {
  auto base64 = encoded.toLatin1();
  base64.replace('-', '+');
  base64.replace('_', '/');
  while (base64.size() % 4)
    base64.append('=');
  return QByteArray::fromBase64(base64);
}

QImage teamIconImage(const QString& encoded) {
  return QImage::fromData(teamIconBytes(encoded), "PNG");
}

bool importTeamIcon(QWidget* parent, QString* icon, QString* error) {
  const auto path = QFileDialog::getOpenFileName(parent, "Team logo", {}, "Images (*.png *.jpg *.jpeg)");
  if (path.isEmpty())
    return false;
  QFile file(path);
  constexpr qint64 kMaximumSourceBytes = 16 * 1024 * 1024;
  if (!file.open(QIODevice::ReadOnly)) {
    *error = "Could not open the team logo: " + file.errorString();
    return false;
  }
  const auto bytes = file.read(kMaximumSourceBytes + 1);
  if (file.error() != QFile::NoError || bytes.size() > kMaximumSourceBytes) {
    *error = "Choose a PNG or JPEG logo of at most 16 MiB.";
    return false;
  }
  QBuffer input;
  input.setData(bytes);
  input.open(QIODevice::ReadOnly);
  QImageReader reader(&input);
  reader.setAutoTransform(true);
  const auto dimensions = reader.size();
  if ((dimensions.isValid() && (dimensions.width() > 8192 || dimensions.height() > 8192)) ||
      (dimensions.isValid() && qint64(dimensions.width()) * dimensions.height() > 32 * 1024 * 1024)) {
    *error = "Choose a logo of at most 8192 by 8192 pixels and 32 megapixels.";
    return false;
  }
  auto image = reader.read();
  if (image.isNull() || image.width() > 8192 || image.height() > 8192 ||
      qint64(image.width()) * image.height() > 32 * 1024 * 1024) {
    *error = "Could not read a PNG or JPEG team logo of at most 32 megapixels.";
    return false;
  }
  image = image
              .scaled(
                  scoreboard::kMaximumTeamIconSide,
                  scoreboard::kMaximumTeamIconSide,
                  Qt::KeepAspectRatio,
                  Qt::SmoothTransformation)
              .convertToFormat(QImage::Format_RGBA8888);
  QByteArray png;
  QBuffer output(&png);
  if (!output.open(QIODevice::WriteOnly) || !image.save(&output, "PNG")) {
    *error = "Could not encode the team logo as PNG.";
    return false;
  }
  const auto encoded = png.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
  if (!scoreboard::ValidTeamIcon(std::string_view(encoded.constData(), encoded.size()))) {
    *error = "The normalized team logo is too large. Choose a simpler image.";
    return false;
  }
  *icon = QString::fromLatin1(encoded);
  return true;
}

QString loadCatalog(const QString& path, Catalog& catalog) {
  const QFileInfo info(path);
  if (!info.exists() && !info.isSymLink())
    return {};
  QFile file(path);
  if (info.isSymLink() || !info.isFile() || !file.open(QIODevice::ReadOnly))
    return "Cannot open the saved team catalog: " + path;
  const auto bytes = file.read(kMaximumCatalogBytes + 1);
  const auto document = QJsonDocument::fromJson(bytes);
  const auto object = document.object();
  if (file.error() != QFile::NoError || bytes.size() > kMaximumCatalogBytes || object["version"] != 1 ||
      !object["teams"].isArray() || object["teams"].toArray().size() > kMaximumTeams)
    return "Invalid saved team catalog: " + path;
  QSet<QString> names;
  for (const auto& entry : object["teams"].toArray()) {
    const auto row = entry.toObject();
    ScoreboardTeam team{row["name"].toString(), row["color"].toString(), row["icon"].toString()};
    const auto icon = teamIconImage(team.icon);
    if (!ScoreboardTeamError(team).isEmpty() || names.contains(team.name.toLower()) ||
        (row.contains("icon") && !row["icon"].isString()) ||
        (!team.icon.isEmpty() &&
         (icon.isNull() || icon.width() > static_cast<int>(scoreboard::kMaximumTeamIconSide) ||
          icon.height() > static_cast<int>(scoreboard::kMaximumTeamIconSide))))
      return "Invalid or duplicate team in the saved team catalog: " + path;
    team.color = team.color.toUpper();
    names.insert(team.name.toLower());
    catalog.append(team);
  }
  return {};
}

int catalogIndex(const Catalog& catalog, const QString& name) {
  for (int i = 0; i < catalog.size(); ++i)
    if (catalog[i].name.compare(name, Qt::CaseInsensitive) == 0)
      return i;
  return -1;
}

template <class Change>
QString changeCatalog(const QString& path, Catalog& catalog, Change change) {
  if (!QDir().mkpath(QFileInfo(path).absolutePath()))
    return "Cannot create the saved team catalog directory.";
  QLockFile lock(path + ".lock");
  lock.setStaleLockTime(0);
  if (!lock.tryLock())
    return "Cannot lock the saved team catalog. Try saving again.";
  Catalog latest;
  if (const auto error = loadCatalog(path, latest); !error.isEmpty())
    return error;
  if (const auto error = change(latest); !error.isEmpty())
    return error;
  QJsonArray rows;
  for (const auto& saved : latest)
    rows.append(QJsonObject{{"name", saved.name}, {"color", saved.color}, {"icon", saved.icon}});
  const auto bytes = QJsonDocument(QJsonObject{{"version", 1}, {"teams", rows}}).toJson(QJsonDocument::Indented);
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
    return "Could not save the team catalog: " + file.errorString();
  catalog = std::move(latest);
  return {};
}

QString addToCatalog(const QString& path, ScoreboardTeam team, Catalog& catalog) {
  if (const auto error = ScoreboardTeamError(team); !error.isEmpty())
    return error;
  team.color = team.color.toUpper();
  return changeCatalog(path, catalog, [&](Catalog& latest) -> QString {
    if (catalogIndex(latest, team.name) >= 0)
      return "A team with that name is already saved.";
    if (latest.size() >= kMaximumTeams)
      return QString("The catalog already contains %1 teams.").arg(kMaximumTeams);
    latest.append(team);
    return {};
  });
}

QString editCatalogTeam(const QString& path, const QString& originalName, ScoreboardTeam team, Catalog& catalog) {
  if (const auto error = ScoreboardTeamError(team); !error.isEmpty())
    return error;
  team.color = team.color.toUpper();
  return changeCatalog(path, catalog, [&](Catalog& latest) -> QString {
    const int original = catalogIndex(latest, originalName);
    if (original < 0)
      return "That team is no longer saved. Reopen Teams… to reload the catalog.";
    const int duplicate = catalogIndex(latest, team.name);
    if (duplicate >= 0 && duplicate != original)
      return "A team with that name is already saved.";
    latest[original] = team;
    return {};
  });
}

QString deleteCatalogTeam(const QString& path, const QString& name, Catalog& catalog) {
  return changeCatalog(path, catalog, [&](Catalog& latest) -> QString {
    const int index = catalogIndex(latest, name);
    if (index < 0)
      return "That team is no longer saved. Reopen Teams… to reload the catalog.";
    latest.removeAt(index);
    return {};
  });
}

QIcon swatch(const QString& color) {
  QPixmap sample(16, 16);
  sample.fill(QColor(color));
  return QIcon(sample);
}

std::optional<ScoreboardTeam> editTeam(
    QWidget* parent,
    const QString& path,
    const ScoreboardTeam& initial,
    Catalog& catalog,
    const QString& originalName = {}) {
  const bool editing = !originalName.isEmpty();
  QDialog dialog(parent);
  dialog.setWindowTitle(editing ? "Edit team" : "Add team");
  dialog.setObjectName(editing ? "scoreboardEditTeamDialog" : "scoreboardAddTeamDialog");
  auto* column = new QVBoxLayout(&dialog);
  auto* form = new QFormLayout;
  column->addLayout(form);
  auto* name = new QLineEdit(initial.name);
  name->setObjectName("scoreboardTeamName");
  form->addRow("Name:", name);
  auto* colorRow = new QHBoxLayout;
  auto* color = new QLineEdit(initial.color);
  color->setObjectName("scoreboardTeamColor");
  color->setAccessibleName("Team color (#RRGGBB)");
  colorRow->addWidget(color);
  auto* choose = new QPushButton;
  choose->setAccessibleName("Choose team color");
  choose->setToolTip("Choose team color");
  choose->setAutoDefault(false);
  colorRow->addWidget(choose);
  form->addRow("Color (#RRGGBB):", colorRow);
  auto* iconRow = new QHBoxLayout;
  auto* iconPreview = new QLabel;
  iconPreview->setObjectName("scoreboardTeamIconPreview");
  iconPreview->setFixedSize(40, 40);
  iconPreview->setAlignment(Qt::AlignCenter);
  iconRow->addWidget(iconPreview);
  auto* chooseIcon = new QPushButton(action_icon(ActionIcon::Open), "Choose logo…");
  chooseIcon->setObjectName("scoreboardTeamIconChoose");
  chooseIcon->setAutoDefault(false);
  iconRow->addWidget(chooseIcon);
  auto* clearIcon = new QPushButton(action_icon(ActionIcon::Delete), "Remove logo");
  clearIcon->setObjectName("scoreboardTeamIconRemove");
  clearIcon->setAutoDefault(false);
  iconRow->addWidget(clearIcon);
  form->addRow("Logo:", iconRow);
  QString icon = initial.icon;
  QObject::connect(choose, &QPushButton::clicked, &dialog, [&] {
    const auto initialColor = scoreboard::ValidTeamColor(color->text().toStdString()) ? color->text() : initial.color;
    const auto picked = QColorDialog::getColor(QColor(initialColor), &dialog, "Team color");
    if (picked.isValid())
      color->setText(picked.name().toUpper());
  });
  auto* message = new QLabel;
  message->setObjectName(editing ? "scoreboardEditTeamStatus" : "scoreboardAddTeamStatus");
  message->setWordWrap(true);
  column->addWidget(message);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
  auto* save = buttons->button(QDialogButtonBox::Save);
  save->setIcon(action_icon(ActionIcon::Save));
  buttons->button(QDialogButtonBox::Cancel)->setIcon(action_icon(ActionIcon::Cancel));
  column->addWidget(buttons);
  const auto refresh = [&] {
    const auto error = ScoreboardTeamError({name->text(), color->text(), icon});
    save->setEnabled(error.isEmpty());
    message->setText(!error.isEmpty() && !name->text().isEmpty() ? error : "Saved teams are available for every game.");
    const auto shown = scoreboard::ValidTeamColor(color->text().toStdString()) ? color->text() : initial.color;
    choose->setIcon(swatch(shown));
    iconPreview->setPixmap(
        icon.isEmpty() ? QPixmap()
                       : QPixmap::fromImage(teamIconImage(icon))
                             .scaled(iconPreview->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
    iconPreview->setText(icon.isEmpty() ? "None" : QString());
    clearIcon->setEnabled(!icon.isEmpty());
  };
  QObject::connect(chooseIcon, &QPushButton::clicked, &dialog, [&] {
    QString error;
    if (importTeamIcon(&dialog, &icon, &error))
      refresh();
    else if (!error.isEmpty())
      message->setText(error);
  });
  QObject::connect(clearIcon, &QPushButton::clicked, &dialog, [&] {
    icon.clear();
    refresh();
  });
  QObject::connect(name, &QLineEdit::textChanged, &dialog, refresh);
  QObject::connect(color, &QLineEdit::textChanged, &dialog, refresh);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  ScoreboardTeam result;
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
    result = {name->text(), color->text().toUpper(), icon};
    const auto error =
        editing ? editCatalogTeam(path, originalName, result, catalog) : addToCatalog(path, result, catalog);
    if (error.isEmpty())
      dialog.accept();
    else
      message->setText(error);
  });
  refresh();
  if (dialog.exec() == QDialog::Accepted)
    return result;
  return std::nullopt;
}

ScoreboardTeam selected(const QComboBox* combo) {
  return {
      combo->currentData().toString(),
      combo->currentData(Qt::UserRole + 1).toString(),
      combo->currentData(Qt::UserRole + 2).toString()};
}

void fill(QComboBox* combo, const ScoreboardTeam& generic, const ScoreboardTeam& current, const Catalog& catalog) {
  combo->clear();
  int choice = -1;
  const auto add = [&](const ScoreboardTeam& team, const QString& label) {
    const int index = combo->count();
    combo->addItem(swatch(team.color), label, team.name);
    combo->setItemData(index, team.color, Qt::UserRole + 1);
    combo->setItemData(index, team.icon, Qt::UserRole + 2);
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

void fillCatalog(QComboBox* combo, const Catalog& catalog, const QString& preferred) {
  combo->clear();
  int choice = -1;
  for (const auto& team : catalog) {
    const int index = combo->count();
    combo->addItem(swatch(team.color), team.name, team.name);
    combo->setItemData(index, team.color, Qt::UserRole + 1);
    combo->setItemData(index, team.icon, Qt::UserRole + 2);
    combo->setItemData(index, team.name + " · " + team.color, Qt::ToolTipRole);
    if (team.name == preferred)
      choice = index;
  }
  combo->setCurrentIndex(choice >= 0 ? choice : (combo->count() > 0 ? 0 : -1));
}
} // namespace

QString ScoreboardTeamError(const ScoreboardTeam& team) {
  if (!scoreboard::ValidTeamName(team.name.toStdString()))
    return QString(
               "Use 1–%1 ASCII letters, digits, spaces or . & ' ( ) -. Start with a letter or digit and end without a space.")
        .arg(scoreboard::kMaximumTeamNameLength);
  if (!scoreboard::ValidTeamColor(team.color.toStdString()))
    return "Enter a six-digit hexadecimal color (#RRGGBB).";
  if (!scoreboard::ValidTeamIcon(team.icon.toStdString()))
    return "Choose a PNG or JPEG logo; it will be stored as a bounded PNG.";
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
      if (const auto icon = row["icon"]; icon.IsDefined() && icon.IsScalar())
        teams[i].icon = QString::fromStdString(icon.Scalar());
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
  row["icon"] = team.icon.toStdString();
  // Keep names such as 007, OFF and null strings for other YAML readers.
  row["name"].SetTag("tag:yaml.org,2002:str");
  row["icon"].SetTag("tag:yaml.org,2002:str");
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
  auto* managed = new QComboBox;
  managed->setObjectName("scoreboardCatalogTeam");
  // "Shared by all games" is true of the desktop's catalog and of an account's list in the web service.
  managed->setToolTip("Choose a saved team to edit or delete from the catalog shared by all games.");
  form->addRow("Saved team:", managed);
  auto* catalogActions = new QHBoxLayout;
  auto* add = new QPushButton(action_icon(ActionIcon::Add), "Add team…");
  add->setObjectName("scoreboardAddTeamButton");
  add->setAutoDefault(false);
  add->setToolTip("Save a new name, text color and optional logo in the catalog shared by all games.");
  catalogActions->addWidget(add);
  auto* edit = new QPushButton(action_icon(ActionIcon::Apply), "Edit team…");
  edit->setObjectName("scoreboardEditTeamButton");
  edit->setAutoDefault(false);
  edit->setToolTip("Rename the selected saved team or change its color or logo.");
  catalogActions->addWidget(edit);
  auto* remove = new QPushButton(action_icon(ActionIcon::Delete), "Delete team…");
  remove->setObjectName("scoreboardDeleteTeamButton");
  remove->setAutoDefault(false);
  remove->setToolTip("Delete the selected saved team from the catalog shared by all games.");
  catalogActions->addWidget(remove);
  form->addRow(QString(), catalogActions);
  auto* message = new QLabel;
  message->setObjectName("scoreboardTeamsStatus");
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
  const auto refresh = [&](const ScoreboardTeams& draft, const QString& preferred) {
    std::sort(catalog.begin(), catalog.end(), [](const auto& a, const auto& b) {
      return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    for (size_t i = 0; i < combos.size(); ++i)
      fill(combos[i], generic[i], draft[i], catalog);
    fillCatalog(managed, catalog, preferred);
    edit->setEnabled(error.isEmpty() && managed->count() > 0);
    remove->setEnabled(error.isEmpty() && managed->count() > 0);
  };
  const auto selection = [&] { return ScoreboardTeams{selected(combos[0]), selected(combos[1])}; };
  const auto clearMessage = [&] {
    message->clear();
    message->hide();
  };
  refresh(current, QString());
  QObject::connect(add, &QPushButton::clicked, &dialog, [&] {
    if (const auto added = editTeam(&dialog, path, {"", generic[0].color}, catalog)) {
      clearMessage();
      refresh(selection(), added->name);
    }
  });
  QObject::connect(edit, &QPushButton::clicked, &dialog, [&] {
    const auto original = selected(managed);
    if (const auto edited = editTeam(&dialog, path, original, catalog, original.name)) {
      clearMessage();
      refresh(selection(), edited->name);
    }
  });
  QObject::connect(remove, &QPushButton::clicked, &dialog, [&] {
    const auto team = selected(managed);
    if (team.name.isEmpty())
      return;
    QMessageBox prompt(&dialog);
    prompt.setObjectName("scoreboardDeleteTeamConfirmation");
    prompt.setIcon(QMessageBox::Warning);
    prompt.setWindowTitle("Delete team");
    prompt.setText(QString("Delete “%1” from the saved team catalog?").arg(team.name));
    prompt.setInformativeText("Games and Defaults keep their existing team names, colors and logos.");
    auto* confirm = prompt.addButton("Delete team", QMessageBox::DestructiveRole);
    confirm->setObjectName("scoreboardDeleteTeamConfirm");
    confirm->setIcon(action_icon(ActionIcon::Delete));
    auto* cancel = prompt.addButton("Cancel", QMessageBox::RejectRole);
    cancel->setObjectName("scoreboardDeleteTeamCancel");
    cancel->setIcon(action_icon(ActionIcon::Cancel));
    prompt.setDefaultButton(cancel);
    prompt.setEscapeButton(cancel);
    prompt.exec();
    if (prompt.clickedButton() != confirm)
      return;
    if (const auto deleteError = deleteCatalogTeam(path, team.name, catalog); !deleteError.isEmpty()) {
      message->setText(deleteError);
      message->show();
      return;
    }
    clearMessage();
    refresh(selection(), QString());
  });
  if (dialog.exec() == QDialog::Accepted)
    return selection();
  return std::nullopt;
}
} // namespace hm::ui
