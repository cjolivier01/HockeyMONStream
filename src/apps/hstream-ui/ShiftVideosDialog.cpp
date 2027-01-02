#include "src/apps/hstream-ui/ShiftVideosDialog.h"

#include "hstream/src/libs/shifts/ShiftVideos.h"
#include "src/apps/hstream-ui/ActionIcons.h"
#include "src/apps/hstream-ui/ArchiveCatalog.h"
#include "src/apps/hstream-ui/LogTextEdit.h"
#include "src/apps/hstream-ui/PreviewDialogWindow.h"
#include "src/apps/hstream-ui/RecordingVersionCombo.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QStringList>
#include <QtCore/QUrl>
#include <QtGui/QCloseEvent>
#include <QtGui/QColor>
#include <QtGui/QDesktopServices>
#include <QtGui/QShowEvent>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QLabel>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QTableWidget>
#include <QtWidgets/QVBoxLayout>
#include <algorithm>
#include <filesystem>
#include <utility>

namespace hm::ui {
namespace {
namespace model = shift_videos;

QString Q(const std::string& text) {
  return QString::fromStdString(text);
}

std::function<bool(const QUrl&)>& FolderOpener() {
  static std::function<bool(const QUrl&)> opener;
  return opener;
}

bool SamePlayer(const shifts::PlayerKey& left, const shifts::PlayerKey& right) {
  return left.side == right.side && left.number == right.number;
}

// Gives a cell its text, and makes the item where the table has none there yet. A table that is drawn again
// keeps its items, and with them its selection, its ticks and its place.
QTableWidgetItem* Cell(QTableWidget* table, int row, int column, const QString& text) {
  QTableWidgetItem* item = table->item(row, column);
  if (!item) {
    item = new QTableWidgetItem();
    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    table->setItem(row, column, item);
  }
  if (item->text() != text)
    item->setText(text);
  return item;
}

// A table of rows a person reads and selects: nothing in it is edited by a key or a wheel.
void ConfigureTable(QTableWidget* table, const std::vector<std::string>& heads) {
  table->setColumnCount(static_cast<int>(heads.size()));
  QStringList labels;
  for (const std::string& head : heads)
    labels << Q(head);
  table->setHorizontalHeaderLabels(labels);
  table->setSelectionBehavior(QAbstractItemView::SelectRows);
  table->setSelectionMode(QAbstractItemView::SingleSelection);
  table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table->setAlternatingRowColors(true);
  table->setWordWrap(false);
  table->verticalHeader()->setVisible(false);
  table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
  table->horizontalHeader()->setStretchLastSection(true);
}

// Fills a selector and selects the entry of `value`; none where no entry has it. A selector that holds
// these entries already is left as it is, so that a list a person has open does not close under him.
void SetItems(QComboBox* combo, const std::vector<model::Item>& items, const std::string& value) {
  bool same = combo->count() == static_cast<int>(items.size());
  for (int index = 0; same && index < combo->count(); ++index)
    same = combo->itemText(index) == Q(items[static_cast<size_t>(index)].text) &&
        combo->itemData(index).toString() == Q(items[static_cast<size_t>(index)].value);
  if (!same) {
    combo->clear();
    for (const model::Item& item : items)
      combo->addItem(Q(item.text), Q(item.value));
  }
  combo->setCurrentIndex(combo->findData(Q(value)));
  combo->setEnabled(combo->count() > 0);
}

// Fills a list with lines, the headings among them in bold. A list that holds these lines already is left as
// it is, and keeps its place.
void SetLines(QListWidget* list, const std::vector<std::pair<QString, bool>>& lines) {
  bool same = list->count() == static_cast<int>(lines.size());
  for (int row = 0; same && row < list->count(); ++row)
    same = list->item(row)->text() == lines[static_cast<size_t>(row)].first;
  if (same)
    return;
  list->clear();
  for (const auto& [text, heading] : lines) {
    auto* item = new QListWidgetItem(text, list);
    item->setFlags(Qt::ItemIsEnabled);
    if (heading) {
      QFont font = item->font();
      font.setBold(true);
      item->setFont(font);
    }
  }
}
} // namespace

ShiftVideosDialog::ShiftVideosDialog(const QString& game_directory, QWidget* parent, ShiftVideosReader reader)
    : QDialog(parent, Qt::Window), game_directory_(game_directory) {
  setObjectName("shiftVideosDialog");
  setWindowTitle(Q(model::Sentence("title", "Shift videos — {}", {QDir(game_directory_).dirName().toStdString()})));
  configure_preview_dialog_window(this);
  resize(1320, 880);
  auto* root = new QVBoxLayout(this);

  // What the game holds, said in one place.
  auto* top = new QHBoxLayout();
  state_label_ = new QLabel(this);
  state_label_->setObjectName("shiftGameStateLabel");
  state_label_->setWordWrap(true);
  state_label_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  top->addWidget(state_label_, 1);
  auto* maximize = new PreviewDialogWindowSizeButton(this);
  maximize->setObjectName("shiftMaximizeWindowButton");
  top->addWidget(maximize, 0, Qt::AlignTop);
  root->addLayout(top);

  auto* selectors = new QHBoxLayout();
  auto* recording_label = new QLabel("Recording");
  recording_combo_ = new QComboBox(this);
  recording_combo_->setObjectName("shiftRecordingCombo");
  recording_combo_->setToolTip(
      "Which run of the game is looked at. Shifts are detected in a run's telemetry database and in an archive of "
      "the same run.");
  recording_label->setBuddy(recording_combo_);
  selectors->addWidget(recording_label);
  selectors->addWidget(recording_combo_, 2);
  auto* archive_label = new QLabel("Cut from");
  archive_combo_ = new QComboBox(this);
  archive_combo_->setObjectName("shiftArchiveCombo");
  archive_combo_->setToolTip(
      "The archive a player's video is cut from. Automatic takes the first kind of archive that the list's "
      "recording has, in the order the settings name the kinds. With an archive chosen, the Video column shows the "
      "videos that were cut from it.");
  archive_label->setBuddy(archive_combo_);
  selectors->addWidget(archive_label);
  selectors->addWidget(archive_combo_, 3);
  auto* list_label = new QLabel("Shifts from");
  list_combo_ = new QComboBox(this);
  list_combo_->setObjectName("shiftListCombo");
  list_combo_->setToolTip(
      "The list whose shifts are shown: the one detected in a recording, or one that was imported. Choosing a "
      "detected list moves Recording to its run.");
  list_label->setBuddy(list_combo_);
  selectors->addWidget(list_label);
  selectors->addWidget(list_combo_, 3);
  refresh_button_ = new QPushButton(action_icon(ActionIcon::Refresh), "Refresh");
  refresh_button_->setObjectName("shiftRefreshButton");
  refresh_button_->setToolTip("Read the game's folder again: its recordings, its lists, its roster and its videos.");
  selectors->addWidget(refresh_button_);
  root->addLayout(selectors);

  auto* panes = new QSplitter(Qt::Vertical, this);
  panes->setChildrenCollapsible(false);

  auto* players_pane = new QWidget(panes);
  auto* players_layout = new QVBoxLayout(players_pane);
  players_layout->setContentsMargins(0, 0, 0, 0);
  auto* players_label = new QLabel("Players");
  players_table_ = new QTableWidget(this);
  players_table_->setObjectName("shiftPlayersTable");
  players_table_->setAccessibleName("Players");
  players_table_->setToolTip(
      "Each player of the list: how many shifts he has, how long he was on the ice and in play, how much of that "
      "a read of his number supports, what a video of his holds and leaves out, and his newest video. Select a "
      "player to see his shifts. Tick players to add up their videos.");
  players_label->setBuddy(players_table_);
  ConfigureTable(players_table_, std::vector<std::string>(model::kPlayerColumns));
  players_layout->addWidget(players_label);
  players_layout->addWidget(players_table_, 1);
  ticked_label_ = new QLabel(this);
  ticked_label_->setObjectName("shiftTickedLabel");
  players_layout->addWidget(ticked_label_);
  panes->addWidget(players_pane);

  auto* player_pane = new QSplitter(Qt::Horizontal, panes);
  player_pane->setChildrenCollapsible(false);
  auto* shifts_pane = new QWidget(player_pane);
  auto* shifts_layout = new QVBoxLayout(shifts_pane);
  shifts_layout->setContentsMargins(0, 0, 0, 0);
  shifts_heading_ = new QLabel(this);
  shifts_heading_->setObjectName("shiftsHeadingLabel");
  shifts_table_ = new QTableWidget(this);
  shifts_table_->setObjectName("shiftsTable");
  shifts_table_->setAccessibleName("Shifts");
  shifts_table_->setToolTip(
      "The selected player's shifts in the order of the game, then his candidates that nobody has answered: what "
      "one decoder shows and the vote drops. A candidate is written c3, and is no shift until a person confirms "
      "it.");
  ConfigureTable(shifts_table_, model::ShiftHeads());
  shifts_layout->addWidget(shifts_heading_);
  shifts_layout->addWidget(shifts_table_, 1);
  times_label_ = new QLabel(this);
  times_label_->setObjectName("shiftTimesLabel");
  shifts_layout->addWidget(times_label_);
  player_pane->addWidget(shifts_pane);
  auto* videos_pane = new QWidget(player_pane);
  auto* videos_layout = new QVBoxLayout(videos_pane);
  videos_layout->setContentsMargins(0, 0, 0, 0);
  videos_heading_ = new QLabel(this);
  videos_heading_->setObjectName("shiftVideosHeadingLabel");
  videos_list_ = new QListWidget(this);
  videos_list_->setObjectName("shiftPlayerVideosList");
  videos_list_->setAccessibleName("Videos");
  videos_list_->setToolTip(
      "Every video of the selected player in the game's video folder, the newest first: his videos and his review "
      "files, each with its size. A cut never replaces a video: an earlier version stays until somebody removes "
      "it.");
  videos_list_->setSelectionMode(QAbstractItemView::NoSelection);
  videos_list_->setWordWrap(true);
  videos_layout->addWidget(videos_heading_);
  videos_layout->addWidget(videos_list_, 1);
  player_pane->addWidget(videos_pane);
  player_pane->setStretchFactor(0, 7);
  player_pane->setStretchFactor(1, 3);
  panes->addWidget(player_pane);

  auto* checks_pane = new QWidget(panes);
  auto* checks_layout = new QVBoxLayout(checks_pane);
  checks_layout->setContentsMargins(0, 0, 0, 0);
  auto* checks_label = new QLabel("Checks and warnings");
  checks_list_ = new QListWidget(this);
  checks_list_->setObjectName("shiftChecksList");
  checks_list_->setToolTip(
      "What to know of the list beside its rows. A check is a question for a person, not a fault. A warning is "
      "the list's own, or what the scan noted of the recording.");
  checks_label->setBuddy(checks_list_);
  checks_list_->setSelectionMode(QAbstractItemView::NoSelection);
  checks_list_->setWordWrap(true);
  checks_layout->addWidget(checks_label);
  checks_layout->addWidget(checks_list_, 1);
  panes->addWidget(checks_pane);

  auto* log_pane = new QWidget(panes);
  auto* log_layout = new QVBoxLayout(log_pane);
  log_layout->setContentsMargins(0, 0, 0, 0);
  auto* log_label = new QLabel("Log");
  log_ = new LogTextEdit(this);
  log_->setObjectName("shiftLog");
  log_->setReadOnly(true);
  log_label->setBuddy(log_);
  log_layout->addWidget(log_label);
  log_layout->addWidget(log_, 1);
  panes->addWidget(log_pane);
  panes->setStretchFactor(0, 4);
  panes->setStretchFactor(1, 3);
  panes->setStretchFactor(2, 2);
  panes->setStretchFactor(3, 1);
  root->addWidget(panes, 1);

  auto* buttons = new QHBoxLayout();
  buttons->addStretch(1);
  open_folder_button_ = new QPushButton(action_icon(ActionIcon::Open), "Open folder");
  open_folder_button_->setObjectName("shiftOpenFolderButton");
  open_folder_button_->setToolTip("Open the game's folder of shift videos in the file manager.");
  buttons->addWidget(open_folder_button_);
  close_button_ = new QPushButton(action_icon(ActionIcon::Close), "Close");
  close_button_->setObjectName("shiftCloseButton");
  close_button_->setToolTip("Close this window. Nothing here is unsaved.");
  buttons->addWidget(close_button_);
  root->addLayout(buttons);

  // A pick of a person's, never a change the dialog makes itself: `activated` is sent for no other.
  connect(recording_combo_, &QComboBox::activated, this, [this](int) {
    if (const auto recording = SelectedCameraRecording(recording_combo_)) {
      choice_ = model::WithRecording(
          choice_, QFileInfo(recording->database_path).fileName().toStdString(), recording->run_id.toStdString());
      reload();
    }
  });
  connect(archive_combo_, &QComboBox::activated, this, [this](int index) {
    choice_.archive = archive_combo_->itemData(index).toString().toStdString();
    reload();
  });
  connect(list_combo_, &QComboBox::activated, this, [this](int index) {
    if (!snapshot_)
      return;
    choice_ = model::WithList(*snapshot_, choice_, list_combo_->itemData(index).toString().toStdString());
    reload();
  });
  connect(refresh_button_, &QPushButton::clicked, this, [this] { reload(); });
  connect(players_table_, &QTableWidget::itemSelectionChanged, this, [this] {
    if (drawing_)
      return;
    selected_.reset();
    const QModelIndexList rows = players_table_->selectionModel()->selectedRows();
    if (!rows.isEmpty() && static_cast<size_t>(rows.first().row()) < player_rows_.size()) {
      const model::PlayerRow& row = player_rows_[static_cast<size_t>(rows.first().row())];
      if (!row.unnamed)
        selected_ = row.player;
    }
    drawing_ = true;
    drawPlayer();
    drawing_ = false;
  });
  connect(players_table_, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* item) {
    if (drawing_ || !snapshot_ || item->column() != model::kPlayerTicked)
      return;
    ticked_ = tickedPlayers();
    ticked_label_->setText(Q(model::TickedLine(*snapshot_, ticked_)));
  });
  connect(open_folder_button_, &QPushButton::clicked, this, [this] {
    const QString folder = QDir(game_directory_).filePath(shifts::kVideoDirectory);
    const QUrl url = QUrl::fromLocalFile(folder);
    if (!(FolderOpener() ? FolderOpener()(url) : QDesktopServices::openUrl(url)))
      say(Q(model::Sentence("log.folder_not_opened", "{} could not be opened.", {folder.toStdString()})));
  });
  connect(close_button_, &QPushButton::clicked, this, &QDialog::close);

  worker_ = std::make_unique<ShiftVideosWorker>(
      std::filesystem::path(QFile::encodeName(game_directory_).toStdString()),
      reader ? std::move(reader) : ShiftVideosReader(model::ReadGame),
      [this](std::shared_ptr<const model::Snapshot> snapshot) { delivered(std::move(snapshot)); });
  worker_->setIdle([this] { refresh_button_->setEnabled(true); });
  draw();
  reload();
}

ShiftVideosDialog::~ShiftVideosDialog() {
  // The read in hand is asked to stop and waited for before the widgets it is drawn into go.
  worker_.reset();
}

void ShiftVideosDialog::setFolderOpener(std::function<bool(const QUrl&)> opener) {
  FolderOpener() = std::move(opener);
}

bool ShiftVideosDialog::closeForAnotherGame() {
  close();
  return true;
}

bool ShiftVideosDialog::busy() const {
  return worker_->busy();
}

void ShiftVideosDialog::reload() {
  cancelled_by_close_ = false;
  refresh_button_->setEnabled(false);
  worker_->request(choice_);
}

void ShiftVideosDialog::closeEvent(QCloseEvent* event) {
  // Nothing a read still has on its way is drawn into a closed dialog.
  worker_->cancel();
  cancelled_by_close_ = true;
  QDialog::closeEvent(event);
}

void ShiftVideosDialog::showEvent(QShowEvent* event) {
  QDialog::showEvent(event);
  // A dialog that is shown again after it was closed has to read again: its last read was dropped.
  if (cancelled_by_close_ && !event->spontaneous())
    reload();
}

void ShiftVideosDialog::say(const QString& line) {
  log_->appendLogText(line);
}

void ShiftVideosDialog::delivered(std::shared_ptr<const shift_videos::Snapshot> snapshot) {
  snapshot_ = std::move(snapshot);
  for (const std::string& line : snapshot_->log)
    say(Q(line));
  draw();
}

std::vector<shifts::PlayerKey> ShiftVideosDialog::tickedPlayers() const {
  std::vector<shifts::PlayerKey> ticked;
  for (int row = 0; row < players_table_->rowCount() && static_cast<size_t>(row) < player_rows_.size(); ++row) {
    const QTableWidgetItem* tick = players_table_->item(row, model::kPlayerTicked);
    if (tick && tick->checkState() == Qt::Checked && !player_rows_[static_cast<size_t>(row)].unnamed)
      ticked.push_back(player_rows_[static_cast<size_t>(row)].player);
  }
  return ticked;
}

std::optional<shifts::PlayerKey> ShiftVideosDialog::selectedPlayer() const {
  return selected_;
}

void ShiftVideosDialog::draw() {
  drawing_ = true;
  if (!snapshot_) {
    state_label_->setText(
        Q(model::Sentence("state.reading", "Reading {}…", {QDir(game_directory_).dirName().toStdString()})));
    for (QComboBox* combo : {recording_combo_, archive_combo_, list_combo_})
      combo->setEnabled(false);
    open_folder_button_->setEnabled(false);
    drawPlayer();
  } else {
    state_label_->setText(Q(model::StateOf(*snapshot_).text));
    drawSelectors();
    drawPlayers();
    drawPlayer();
    drawChecks();
    open_folder_button_->setEnabled(snapshot_->video_folder);
  }
  drawing_ = false;
}

void ShiftVideosDialog::drawSelectors() {
  // Recording is the picker of a game's recording versions that the main window's controls share. It is
  // filled again only where the game's recordings changed.
  QStringList recordings;
  for (const model::Recording& recording : snapshot_->recordings)
    recordings << Q(recording.published.database_path) + QChar('\n') + Q(recording.published.run_id);
  if (recording_combo_->property("shiftRecordings").toStringList() != recordings || recording_combo_->count() == 0) {
    QVector<CameraRecordingEntry> entries;
    for (const model::Recording& recording : snapshot_->recordings) {
      CameraRecordingEntry entry;
      entry.generation = recording.published.generation;
      entry.database_path = Q(recording.published.database_path);
      entry.run_id = Q(recording.published.run_id);
      entry.started_utc = Q(recording.published.started_utc);
      entry.planned_camera = recording.published.planned_camera;
      entry.merged = recording.published.merged;
      entries.push_back(entry);
    }
    PopulateRecordingVersionCombo(recording_combo_, entries);
    // The picker ends with an entry for a recording a person names himself, from outside the game. Shifts
    // are of the game's own recordings: the entry is taken out.
    recording_combo_->removeItem(recording_combo_->count() - 1);
    recording_combo_->setProperty("shiftRecordings", recordings);
  }
  int index = -1;
  if (snapshot_->recording >= 0) {
    const model::Recording& recording = snapshot_->recordings[static_cast<size_t>(snapshot_->recording)];
    index = FindCameraRecordingVersion(
        recording_combo_, Q(recording.published.database_path), Q(recording.published.run_id));
  }
  recording_combo_->setCurrentIndex(index);
  recording_combo_->setEnabled(recording_combo_->count() > 0);
  SetItems(archive_combo_, model::ArchiveItems(*snapshot_), snapshot_->asked.archive);
  SetItems(list_combo_, model::ListItems(*snapshot_), snapshot_->list_name);
}

void ShiftVideosDialog::drawPlayers() {
  const std::vector<std::string> heads = model::PlayerHeads(*snapshot_);
  QStringList labels;
  for (const std::string& head : heads)
    labels << Q(head);
  players_table_->setHorizontalHeaderLabels(labels);
  // The ticks as they stand, before the rows they are read by are replaced.
  const std::vector<shifts::PlayerKey> ticked = tickedPlayers();
  player_rows_ = model::PlayerRows(*snapshot_);
  players_table_->setRowCount(static_cast<int>(player_rows_.size()));
  int select = -1;
  for (int row = 0; row < players_table_->rowCount(); ++row) {
    const model::PlayerRow& of = player_rows_[static_cast<size_t>(row)];
    for (int column = 0; column < model::kPlayerColumns; ++column) {
      QTableWidgetItem* item = Cell(players_table_, row, column, Q(of.cells[static_cast<size_t>(column)]));
      const bool words = column == model::kPlayerSide || column == model::kPlayerRole ||
          column == model::kPlayerLeftOut || column == model::kPlayerVideo;
      item->setTextAlignment((words ? Qt::AlignLeft : Qt::AlignRight) | Qt::AlignVCenter);
    }
    // A player's row has a tick; the time nobody is named for has none.
    QTableWidgetItem* tick = players_table_->item(row, model::kPlayerTicked);
    if (of.unnamed) {
      tick->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
      tick->setData(Qt::CheckStateRole, QVariant());
    } else {
      tick->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
      const bool is_ticked = std::any_of(
          ticked.begin(), ticked.end(), [&](const shifts::PlayerKey& key) { return SamePlayer(key, of.player); });
      tick->setCheckState(is_ticked ? Qt::Checked : Qt::Unchecked);
    }
    // The colour a detection found the side's sweaters to be stands beside the side.
    QTableWidgetItem* side = players_table_->item(row, model::kPlayerSide);
    if (of.sweater) {
      const QColor colour(
          static_cast<int>((*of.sweater)[0] & 0xFF),
          static_cast<int>((*of.sweater)[1] & 0xFF),
          static_cast<int>((*of.sweater)[2] & 0xFF));
      side->setData(Qt::DecorationRole, colour);
      side->setToolTip(Q(model::Sentence(
          "players.sweater", "A detection found this side's sweaters to be {}.", {colour.name().toStdString()})));
    } else {
      side->setData(Qt::DecorationRole, QVariant());
      side->setToolTip(QString());
    }
    if (selected_ && !of.unnamed && SamePlayer(*selected_, of.player))
      select = row;
  }
  ticked_ = tickedPlayers();
  if (select >= 0) {
    players_table_->selectRow(select);
  } else {
    players_table_->clearSelection();
    selected_.reset();
  }
  ticked_label_->setText(Q(model::TickedLine(*snapshot_, ticked_)));
}

void ShiftVideosDialog::drawPlayer() {
  std::vector<model::ShiftRow> rows;
  std::vector<model::VideoRow> videos;
  if (snapshot_ && selected_) {
    rows = model::ShiftRows(*snapshot_, *selected_);
    videos = model::VideosOf(*snapshot_, *selected_);
    const std::string name = shifts::PlayerName(*selected_);
    shifts_heading_->setText(Q(model::Sentence("shifts.heading", "Shifts of {}", {name})));
    videos_heading_->setText(Q(model::Sentence("videos.heading", "Videos of {}", {name})));
  } else {
    shifts_heading_->setText(Q(model::Sentence("shifts.heading.none", "Shifts: select a player above")));
    videos_heading_->setText(Q(model::Sentence("videos.heading.none", "Videos")));
  }
  shifts_table_->setRowCount(static_cast<int>(rows.size()));
  for (int row = 0; row < shifts_table_->rowCount(); ++row)
    for (int column = 0; column < model::kShiftColumns; ++column) {
      QTableWidgetItem* item =
          Cell(shifts_table_, row, column, Q(rows[static_cast<size_t>(row)].cells[static_cast<size_t>(column)]));
      const bool words =
          column == model::kShiftState || column == model::kShiftInVideo || column == model::kShiftForReview;
      item->setTextAlignment((words ? Qt::AlignLeft : Qt::AlignRight) | Qt::AlignVCenter);
    }
  times_label_->setText(snapshot_ ? Q(model::TimesLine(*snapshot_)) : QString());
  std::vector<std::pair<QString, bool>> lines;
  for (const model::VideoRow& video : videos)
    lines.emplace_back(Q(video.text), false);
  SetLines(videos_list_, lines);
}

void ShiftVideosDialog::drawChecks() {
  std::vector<std::pair<QString, bool>> lines;
  for (const model::CheckGroup& group : model::ChecksAndWarnings(*snapshot_)) {
    lines.emplace_back(Q(group.heading), true);
    for (const std::string& line : group.lines)
      lines.emplace_back(Q(line), false);
  }
  SetLines(checks_list_, lines);
}

} // namespace hm::ui
