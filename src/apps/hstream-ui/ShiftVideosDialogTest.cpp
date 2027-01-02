// The Shift videos dialog as a window, offscreen: what it says of each of the five things a game can hold,
// its three selectors, the players' table and one player's shifts and videos against the model's rows, the
// ticks, the checks, a selection that is changed while a read is under way, a dialog that is closed while a
// read is under way, the wheel over every table and selector, the icons, the log and the folder button, and
// that the window leaves the files of the game it shows as they were. The games are made up
// (ShiftVideosTestGame.h).
//
// HSTREAM_TEST_SHIFT_VIDEOS_SCREENSHOTS names a directory: the dialog is then saved there as a picture in
// each of the five states and with a player selected. The pictures decide nothing.
#include "src/apps/hstream-ui/ShiftVideosDialog.h"

#include "src/apps/hstream-ui/LogTextEdit.h"
#include "src/apps/hstream-ui/RecordingVersionCombo.h"
#include "src/apps/hstream-ui/ShiftVideosTestGame.h"
#include "src/apps/hstream-ui/ValueControlWheel.h"

#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QThread>
#include <QtCore/QUrl>
#include <QtGui/QWheelEvent>
#include <QtTest/QTest>
#include <QtWidgets/QAbstractButton>
#include <QtWidgets/QApplication>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QLabel>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QTabBar>
#include <QtWidgets/QTableWidget>
#include <QtWidgets/QToolButton>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>

using hm::ui::ShiftVideosDialog;
using namespace hm::ui::shift_videos;
using namespace hm::ui::shift_videos::test;
namespace shifts = hm::shifts;

namespace {

QString Q(const std::string& text) {
  return QString::fromStdString(text);
}

bool Has(const std::string& text, const std::string& part) {
  return text.find(part) != std::string::npos;
}

// Waits until the dialog's read has delivered twice and ended.
bool Idle(ShiftVideosDialog* dialog) {
  return QTest::qWaitFor(
      [&] { return !dialog->busy() && dialog->snapshot() && dialog->snapshot()->videos_checked; }, 30000);
}

template <class Widget>
Widget* Child(QWidget* dialog, const char* name) {
  auto* widget = dialog->findChild<Widget*>(name);
  expect(widget != nullptr, std::string("the dialog has ") + name);
  if (!widget) {
    std::cerr << "shift_videos_dialog_test cannot go on\n";
    std::exit(EXIT_FAILURE);
  }
  return widget;
}

// A pick of a person's in a selector.
void Pick(QComboBox* combo, int index) {
  combo->setCurrentIndex(index);
  emit combo->activated(index);
}

void Wheel(QWidget* widget, bool pixels = false) {
  const QPoint position = widget->rect().center();
  QWheelEvent event(
      position,
      widget->mapToGlobal(position),
      pixels ? QPoint(0, -48) : QPoint(),
      QPoint(0, -240),
      Qt::NoButton,
      Qt::NoModifier,
      Qt::NoScrollPhase,
      false);
  QApplication::sendEvent(widget, &event);
}

// The texts of a table's cells, a row a line.
std::vector<std::vector<std::string>> Texts(const QTableWidget* table) {
  std::vector<std::vector<std::string>> rows;
  for (int row = 0; row < table->rowCount(); ++row) {
    std::vector<std::string> cells;
    for (int column = 0; column < table->columnCount(); ++column)
      cells.push_back(table->item(row, column) ? table->item(row, column)->text().toStdString() : "<no item>");
    rows.push_back(cells);
  }
  return rows;
}
std::vector<std::string> Heads(const QTableWidget* table) {
  std::vector<std::string> heads;
  for (int column = 0; column < table->columnCount(); ++column)
    heads.push_back(
        table->horizontalHeaderItem(column) ? table->horizontalHeaderItem(column)->text().toStdString() : "");
  return heads;
}
std::vector<std::string> Lines(const QListWidget* list) {
  std::vector<std::string> lines;
  for (int row = 0; row < list->count(); ++row)
    lines.push_back(list->item(row)->text().toStdString());
  return lines;
}

int RowOfPlayer(ShiftVideosDialog* dialog, const std::string& side, const std::string& number) {
  const std::vector<PlayerRow> rows = PlayerRows(*dialog->snapshot());
  for (size_t row = 0; row < rows.size(); ++row)
    if (!rows[row].unnamed && rows[row].player.side == side && rows[row].player.number == number)
      return static_cast<int>(row);
  return -1;
}

void Picture(QWidget* dialog, const QString& name) {
  const QString directory = qEnvironmentVariable("HSTREAM_TEST_SHIFT_VIDEOS_SCREENSHOTS");
  if (directory.isEmpty())
    return;
  QApplication::processEvents();
  expect(dialog->grab().save(QDir(directory).filePath(name)), "a picture is saved: " + name.toStdString());
}

// ---- The window itself, and what it says of each of the five states.

void States(const fs::path& scratch) {
  const fs::path game = NewGame(scratch, "states");
  const QString directory = Q(game.string());
  const auto shown = [&](GameState wanted, const QString& picture, const std::string& what) {
    ShiftVideosDialog dialog(directory);
    dialog.show();
    expect(Idle(&dialog), what + ": the read ends");
    const StateLine line = StateOf(*dialog.snapshot());
    expect(line.state == wanted, what + ": the state");
    same(
        Child<QLabel>(&dialog, "shiftGameStateLabel")->text().toStdString(),
        line.text,
        what + ": what the dialog says");
    expect(!line.text.empty(), what + ": it says something");
    Picture(&dialog, picture);
    return line.text;
  };

  {
    // The window: a window of its own that resizes and maximizes, not modal, with its size control.
    ShiftVideosDialog dialog(directory);
    expect(dialog.objectName() == "shiftVideosDialog", "the dialog's name");
    same(dialog.windowTitle().toStdString(), "Shift videos \xE2\x80\x94 game-a", "the title names the game");
    // Its type is a window's, not a dialog's: a native window of the dialog type cannot maximize under Mutter
    // even when it asks for a maximize button (PreviewDialogWindow.h). The type itself is held, because a
    // dialog built without one has the flag Qt::Window too: Qt::Dialog holds that bit.
    expect(
        dialog.windowType() == Qt::Window && dialog.windowFlags().testFlag(Qt::WindowMaximizeButtonHint) &&
            dialog.isSizeGripEnabled() && !dialog.isModal(),
        "a window of its own that resizes and maximizes, and is not modal");
    same(
        Child<QLabel>(&dialog, "shiftGameStateLabel")->text().toStdString(),
        "Reading game-a\xE2\x80\xA6",
        "before the first read is in the dialog says that it reads");
    expect(!Child<QPushButton>(&dialog, "shiftRefreshButton")->isEnabled(), "and Refresh waits for the read");
    auto* size = Child<QToolButton>(&dialog, "shiftMaximizeWindowButton");
    expect(!size->icon().isNull() && size->accessibleName() == "Maximize window", "the size control");
    dialog.show();
    expect(Idle(&dialog), "the first read ends");
    expect(Child<QPushButton>(&dialog, "shiftRefreshButton")->isEnabled(), "Refresh is back when the read has ended");
    // Every button has an icon, and the dialog has no tab without one. (A table's corner is a button of
    // Qt's own, which selects every row: it is neither a push button nor a tool button.)
    QList<QAbstractButton*> buttons;
    for (auto* button : dialog.findChildren<QPushButton*>())
      buttons << button;
    for (auto* button : dialog.findChildren<QToolButton*>())
      buttons << button;
    for (const auto* button : buttons)
      expect(
          !button->icon().isNull() && !button->objectName().isEmpty(),
          "a button has a name and an icon: " + button->objectName().toStdString());
    expect(buttons.size() == 4, "Refresh, Open folder, Close and the size control");
    for (const auto* bar : dialog.findChildren<QTabBar*>())
      for (int tab = 0; tab < bar->count(); ++tab)
        expect(!bar->tabIcon(tab).isNull(), "a tab has an icon");
    // The log is the application's log view, and the tables and lists have their names.
    expect(
        dynamic_cast<LogTextEdit*>(Child<QPlainTextEdit>(&dialog, "shiftLog")) != nullptr, "the log is a LogTextEdit");
    expect(Child<QPlainTextEdit>(&dialog, "shiftLog")->isReadOnly(), "which nobody types into");
    same(
        Child<QTableWidget>(&dialog, "shiftPlayersTable")->accessibleName().toStdString(),
        "Players",
        "the players' table");
    same(Child<QTableWidget>(&dialog, "shiftsTable")->accessibleName().toStdString(), "Shifts", "the shifts' table");
    same(
        Child<QListWidget>(&dialog, "shiftPlayerVideosList")->accessibleName().toStdString(),
        "Videos",
        "the videos' list");
    for (const char* name :
         {"shiftRecordingCombo",
          "shiftArchiveCombo",
          "shiftListCombo",
          "shiftRefreshButton",
          "shiftPlayersTable",
          "shiftsTable",
          "shiftPlayerVideosList",
          "shiftChecksList",
          "shiftOpenFolderButton",
          "shiftCloseButton"})
      expect(!Child<QWidget>(&dialog, name)->toolTip().isEmpty(), std::string(name) + " has help");
    // An empty game: nothing to select, nothing to open.
    for (const char* name : {"shiftRecordingCombo", "shiftListCombo"})
      expect(
          !Child<QComboBox>(&dialog, name)->isEnabled() && Child<QComboBox>(&dialog, name)->count() == 0,
          std::string(name) + " is empty and off");
    auto* archives = Child<QComboBox>(&dialog, "shiftArchiveCombo");
    expect(archives->count() == 1 && archives->currentText() == "Automatic", "Cut from has Automatic alone");
    expect(!Child<QPushButton>(&dialog, "shiftOpenFolderButton")->isEnabled(), "no video folder, nothing to open");
    expect(Child<QTableWidget>(&dialog, "shiftPlayersTable")->rowCount() == 0, "no player without a list");
    expect(Child<QLabel>(&dialog, "shiftTickedLabel")->text().isEmpty(), "and nothing said of ticks");
    same(
        Child<QLabel>(&dialog, "shiftsHeadingLabel")->text().toStdString(),
        "Shifts: select a player above",
        "the shifts' heading");
    same(Child<QLabel>(&dialog, "shiftVideosHeadingLabel")->text().toStdString(), "Videos", "the videos' heading");
    // Close closes.
    Child<QPushButton>(&dialog, "shiftCloseButton")->click();
    expect(!dialog.isVisible(), "Close closes the dialog");
  }

  expect(Has(shown(GameState::kNoRun, "state-1-no-run.png", "no run"), "DriveGPT database"), "no run: the reason");
  AddRecording(game, 3, "run-three");
  AddArchive(game, kArchive4k);
  expect(
      Has(shown(GameState::kNoEvidence, "state-2-no-evidence.png", "no evidence"), kArchive4k),
      "no evidence: the archive");
  AddEvidence(game, "shifts-3.evidence", {{shifts::evidence_key::kLooksPerSecond, "1.2"}});
  expect(
      Has(shown(GameState::kNoRoster, "state-3-no-roster.png", "no roster"), "no roster yet"), "no roster: the reason");
  SetRoster(game, "4,8,17,22,g31,u1,x9", "5,12", "home");
  expect(
      Has(shown(GameState::kNoList, "state-4-no-list.png", "no list"), "no shifts have been worked out"),
      "no list: the reason");
  const auto roster = shifts::LoadRoster(shifts::RosterPath(game));
  SaveList(game, DetectedList(roster.ok() ? shifts::RosterSha256(roster->roster) : std::string()), "shifts-3");
  expect(Has(shown(GameState::kList, "state-5-list.png", "a list"), "as it is now"), "a list: current");
}

// ---- The tables against the model's rows, the ticks, the checks, the folder.

void Tables(const fs::path& game) {
  QUrl opened;
  ShiftVideosDialog::setFolderOpener([&](const QUrl& url) {
    opened = url;
    return true;
  });
  // The game's directory and the one it stands in, as they are before the window is made.
  PastItsWrites(game.parent_path().parent_path());
  const auto tree_before = Tree(game.parent_path());
  ShiftVideosDialog dialog(Q(game.string()));
  dialog.resize(1500, 900);
  dialog.show();
  expect(Idle(&dialog), "the full game is read");
  auto* players = Child<QTableWidget>(&dialog, "shiftPlayersTable");
  auto* shift_rows = Child<QTableWidget>(&dialog, "shiftsTable");
  auto* videos = Child<QListWidget>(&dialog, "shiftPlayerVideosList");
  auto* ticked = Child<QLabel>(&dialog, "shiftTickedLabel");
  const Snapshot& snapshot = *dialog.snapshot();

  // The players' table is the model's rows, cell for cell, under the model's heads.
  const std::vector<PlayerRow> rows = PlayerRows(snapshot);
  expect(Heads(players) == PlayerHeads(snapshot), "the players' heads are the model's");
  const auto cells = Texts(players);
  expect(cells.size() == rows.size() && rows.size() == 8, "a row a player and a row a side's unnamed time");
  for (size_t row = 0; row < rows.size() && row < cells.size(); ++row) {
    expect(cells[row] == rows[row].cells, "row " + std::to_string(row) + " is the model's");
    const QTableWidgetItem* tick = players->item(static_cast<int>(row), kPlayerTicked);
    const QTableWidgetItem* side = players->item(static_cast<int>(row), kPlayerSide);
    // A player has a tick, unticked; the time nobody is named for has none.
    expect(
        tick->flags().testFlag(Qt::ItemIsUserCheckable) == !rows[row].unnamed &&
            tick->data(Qt::CheckStateRole).isValid() == !rows[row].unnamed,
        "a player's row has a tick and an unnamed row has none");
    expect(rows[row].unnamed || tick->checkState() == Qt::Unchecked, "nobody is ticked at first");
    // The side's sweater colour stands beside the side.
    const QColor colour = side->data(Qt::DecorationRole).value<QColor>();
    expect(
        colour.isValid() && colour == (rows[row].player.side == "home" ? QColor(200, 160, 30) : QColor(20, 20, 24)),
        "the side's sweater colour");
    expect(side->toolTip().contains(colour.name()), "and its help names the colour");
    expect(
        !tick->flags().testFlag(Qt::ItemIsEditable) && !side->flags().testFlag(Qt::ItemIsEditable),
        "no cell is typed into");
  }
  same(ticked->text().toStdString(), "No player is ticked.", "the ticks' line");
  expect(shift_rows->rowCount() == 0 && videos->count() == 0, "no player is selected at first");
  expect(Heads(shift_rows) == ShiftHeads(), "the shifts' heads are the model's");
  Picture(&dialog, "state-5-list-full.png");

  // Selecting a player shows his shifts, his candidates and his videos.
  const int seventeen = RowOfPlayer(&dialog, "home", "17");
  players->selectRow(seventeen);
  QApplication::processEvents();
  const std::vector<ShiftRow> wanted = ShiftRows(snapshot, {"home", "17"});
  const auto shift_cells = Texts(shift_rows);
  expect(shift_cells.size() == wanted.size() && wanted.size() == 5, "his three shifts and two candidates");
  for (size_t row = 0; row < wanted.size() && row < shift_cells.size(); ++row)
    expect(shift_cells[row] == wanted[row].cells, "a shift's row is the model's");
  same(Child<QLabel>(&dialog, "shiftsHeadingLabel")->text().toStdString(), "Shifts of home:17", "whose shifts");
  same(Child<QLabel>(&dialog, "shiftVideosHeadingLabel")->text().toStdString(), "Videos of home:17", "whose videos");
  same(Child<QLabel>(&dialog, "shiftTimesLabel")->text().toStdString(), TimesLine(snapshot), "what the times are");
  std::vector<std::string> video_lines;
  for (const VideoRow& video : VideosOf(snapshot, {"home", "17"}))
    video_lines.push_back(video.text);
  expect(Lines(videos) == video_lines && video_lines.size() == 3, "his three videos, as the model lists them");
  Picture(&dialog, "player-selected.png");
  // Another player, then the time nobody is named for, which is nobody's shifts.
  players->selectRow(RowOfPlayer(&dialog, "away", "12"));
  QApplication::processEvents();
  expect(shift_rows->rowCount() == 2 && videos->count() == 0, "away:12 has two shifts and no video");
  int unnamed_row = -1;
  for (size_t row = 0; row < rows.size(); ++row)
    if (rows[row].unnamed)
      unnamed_row = static_cast<int>(row);
  players->selectRow(unnamed_row);
  QApplication::processEvents();
  expect(shift_rows->rowCount() == 0, "an unnamed row has no shifts to show");
  same(
      Child<QLabel>(&dialog, "shiftsHeadingLabel")->text().toStdString(),
      "Shifts: select a player above",
      "and no heading of a player");
  players->selectRow(seventeen);
  QApplication::processEvents();

  // The ticks add up the ticked players' videos, and are the dialog's to hand on.
  players->item(seventeen, kPlayerTicked)->setCheckState(Qt::Checked);
  players->item(RowOfPlayer(&dialog, "home", "4"), kPlayerTicked)->setCheckState(Qt::Checked);
  QApplication::processEvents();
  const std::vector<shifts::PlayerKey> two = {{"home", "17"}, {"home", "4"}};
  same(ticked->text().toStdString(), TickedLine(snapshot, two), "two players ticked");
  expect(Has(ticked->text().toStdString(), "2 players are ticked; their newest videos are "), "in the form for many");
  expect(
      dialog.tickedPlayers().size() == 2 && dialog.tickedPlayers()[0].number == "17" &&
          dialog.tickedPlayers()[1].number == "4",
      "the dialog answers who is ticked, in the table's order");

  // Checks and warnings: the model's groups, the headings in bold.
  auto* checks = Child<QListWidget>(&dialog, "shiftChecksList");
  std::vector<std::string> check_lines;
  std::vector<bool> bold;
  for (const CheckGroup& group : ChecksAndWarnings(snapshot)) {
    check_lines.push_back(group.heading);
    bold.push_back(true);
    for (const std::string& line : group.lines) {
      check_lines.push_back(line);
      bold.push_back(false);
    }
  }
  expect(Lines(checks) == check_lines && check_lines.size() > 12, "the checks are the model's, a line each");
  for (int row = 0; row < checks->count() && static_cast<size_t>(row) < bold.size(); ++row)
    expect(checks->item(row)->font().bold() == bold[static_cast<size_t>(row)], "a heading is bold and a line is not");

  // The folder of the game's videos.
  auto* folder = Child<QPushButton>(&dialog, "shiftOpenFolderButton");
  expect(folder->isEnabled(), "a game with videos has a folder to open");
  folder->click();
  expect(opened == QUrl::fromLocalFile(Q((game / "shifts").string())), "Open folder opens the game's video folder");
  ShiftVideosDialog::setFolderOpener([](const QUrl&) { return false; });
  auto* log = Child<QPlainTextEdit>(&dialog, "shiftLog");
  folder->click();
  expect(
      log->toPlainText().endsWith(Q((game / "shifts").string()) + " could not be opened."),
      "a folder that does not open is said in the log");
  ShiftVideosDialog::setFolderOpener({});
  // The log has what the read said: what is shown, the archive that did not open, the videos checked.
  expect(log->toPlainText().contains("Read game-a: showing shifts-3."), "the log says what is shown");
  expect(
      log->toPlainText().contains(QString("whether the videos cut from ") + kArchiveMobile),
      "and which archive did not open");
  // Of the game's five videos, the four whose archive opened.
  expect(
      log->toPlainText().contains("Checked whether 4 videos are the ones a cut would write now."),
      "and what was checked");

  // Refresh reads again: the selection and the ticks stay, by their players.
  auto* refresh = Child<QPushButton>(&dialog, "shiftRefreshButton");
  const auto before = dialog.snapshot();
  refresh->click();
  expect(!refresh->isEnabled(), "Refresh is off while it reads");
  expect(Idle(&dialog) && dialog.snapshot() != before, "a new read is in");
  expect(refresh->isEnabled(), "and on again afterwards");
  expect(
      players->selectionModel()->selectedRows().size() == 1 &&
          players->selectionModel()->selectedRows().first().row() == seventeen,
      "the selected player stays selected");
  expect(shift_rows->rowCount() == 5, "with his shifts");
  expect(dialog.tickedPlayers().size() == 2, "and the ticks stay");
  same(ticked->text().toStdString(), TickedLine(*dialog.snapshot(), two), "with their line");

  // The window shows, and changes nothing. Its first read and a Refresh's, each with the videos checked,
  // players selected and ticked, and the folder asked for of the test's stand-in for the desktop's handler
  // have left every entry of the game's directory, and of the directory it stands in, as it was before the
  // window was made.
  for (const std::string& difference : Differences(tree_before, Tree(game.parent_path())))
    expect(false, "the window changed the game: " + difference);
  expect(tree_before.count(kGameId) == 1 && tree_before.size() > 10, "the listing holds the game's entries");

  // A Refresh after the list gained a player who stands before the others. Every row has moved down by one,
  // and the selection and the ticks have moved with their players, not stayed with their rows' numbers.
  const auto roster_now = shifts::LoadRoster(shifts::RosterPath(game));
  shifts::ShiftList longer = DetectedList(roster_now.ok() ? shifts::RosterSha256(roster_now->roster) : std::string());
  longer.players.insert(longer.players.begin(), Of("home", "6", {{1, 4, 0.9, false, 3}}));
  SaveList(game, longer, "shifts-3");
  refresh->click();
  expect(Idle(&dialog), "the read after the list gained a player");
  const int six = RowOfPlayer(&dialog, "home", "6");
  const int moved_seventeen = RowOfPlayer(&dialog, "home", "17");
  const int moved_four = RowOfPlayer(&dialog, "home", "4");
  expect(
      six == seventeen && moved_seventeen == seventeen + 1 && moved_four == seventeen + 2,
      "the new player stands where home:17 stood, and the two others a row further down");
  expect(
      players->selectionModel()->selectedRows().size() == 1 &&
          players->selectionModel()->selectedRows().first().row() == moved_seventeen,
      "the selection has moved with its player");
  same(Child<QLabel>(&dialog, "shiftsHeadingLabel")->text().toStdString(), "Shifts of home:17", "whose shifts still");
  expect(shift_rows->rowCount() == 5, "with his five rows");
  const std::vector<shifts::PlayerKey> still = dialog.tickedPlayers();
  expect(
      still.size() == 2 && still[0].side == "home" && still[0].number == "17" && still[1].side == "home" &&
          still[1].number == "4",
      "the ticks have moved with their players");
  if (six >= 0 && moved_seventeen >= 0 && moved_four >= 0)
    expect(
        players->item(six, kPlayerTicked)->checkState() == Qt::Unchecked &&
            players->item(moved_seventeen, kPlayerTicked)->checkState() == Qt::Checked &&
            players->item(moved_four, kPlayerTicked)->checkState() == Qt::Checked,
        "and the table shows them there: the new player's row has no tick");
  same(ticked->text().toStdString(), TickedLine(*dialog.snapshot(), two), "with their line");

  // What changed on disk is seen by a Refresh: the roster gains a number, and the list is old.
  SetRoster(game, "4,8,17,22,40,g31,u1,x9", "5,12", "home");
  refresh->click();
  expect(Idle(&dialog), "the read after the roster changed");
  expect(StateOf(*dialog.snapshot()).age == ListAge::kOld, "the list is old now");
  expect(
      Child<QLabel>(&dialog, "shiftGameStateLabel")->text().contains("The roster's numbers have changed since"),
      "and the dialog says so");
}

// ---- The three selectors.

void Selectors(const fs::path& scratch) {
  const fs::path game = NewGame(scratch, "selectors");
  AddRecording(game, 3, "run-three");
  AddRecording(game, 4, "run-four", "", "2026-12-09T19:00:00Z");
  AddArchive(game, kArchive4k);
  AddArchive(game, "game-a-program_4k_output-with-audio-4.mp4");
  SetRoster(game, "4,17", "5,12", "home");
  SaveList(game, DetectedList(""), "shifts-3");
  SaveList(game, ImportedList(), "imported-first");
  ShiftVideosDialog dialog(Q(game.string()));
  dialog.show();
  expect(Idle(&dialog), "the game with two recordings is read");
  auto* recordings = Child<QComboBox>(&dialog, "shiftRecordingCombo");
  auto* archives = Child<QComboBox>(&dialog, "shiftArchiveCombo");
  auto* lists = Child<QComboBox>(&dialog, "shiftListCombo");
  auto* state = Child<QLabel>(&dialog, "shiftGameStateLabel");
  auto* players = Child<QTableWidget>(&dialog, "shiftPlayersTable");

  // Recording is the shared picker without its entry for a recording from outside the game.
  expect(recordings->count() == 3, "the latest and the two versions");
  for (int index = 0; index < recordings->count(); ++index) {
    expect(recordings->itemText(index) != "Custom recording", "no entry for a recording from outside the game");
    recordings->setCurrentIndex(index);
    expect(hm::ui::SelectedCameraRecording(recordings).has_value(), "every entry is a recording of the game");
  }
  dialog.reload();
  expect(Idle(&dialog), "the selectors are drawn again");
  // Where a person chose nothing: the game's own detection, and its run.
  same(lists->currentText().toStdString(), "shifts-3: detected in recording version 3", "the game's choice of list");
  expect(
      recordings->currentText().startsWith("Version 3"), "the list's run: " + recordings->currentText().toStdString());
  same(archives->currentText().toStdString(), "Automatic", "no archive is named");
  expect(lists->count() == 2 && archives->count() == 3, "two lists, Automatic and two archives");
  expect(players->rowCount() > 0, "the list's players are shown");

  // He picks the import where he picked no recording: Recording stays on the run that was in view, the
  // detection's, though the game's newest recording that is not planned is version 4.
  Pick(lists, lists->findData("imported-first"));
  expect(Idle(&dialog), "the read of the import where no recording was picked");
  same(dialog.snapshot()->list_name, "imported-first", "the import is shown where no recording was picked");
  expect(
      recordings->currentText().startsWith("Version 3"),
      "and Recording stays on the run that was in view: " + recordings->currentText().toStdString());

  // A person picks recording 4: its own detection, which it has not.
  Pick(recordings, recordings->findText("Version 4", Qt::MatchStartsWith));
  expect(Idle(&dialog), "the read of recording 4");
  expect(recordings->currentText().startsWith("Version 4"), "recording 4 stays picked");
  expect(lists->currentIndex() == -1 && players->rowCount() == 0, "no list of it is shown");
  expect(StateOf(*dialog.snapshot()).state == GameState::kNoEvidence, "the state is recording 4's");
  same(state->text().toStdString(), StateOf(*dialog.snapshot()).text, "and is what the dialog says");
  expect(
      state->text().contains("The game has 2 lists: choose one under Shifts from."),
      "with the way to the game's lists");

  // He picks the import: the recording stays.
  Pick(lists, lists->findData("imported-first"));
  expect(Idle(&dialog), "the read of the import");
  same(dialog.snapshot()->list_name, "imported-first", "the import is shown");
  expect(recordings->currentText().startsWith("Version 4"), "and Recording stays where it was");
  expect(players->rowCount() == 3, "its two players and the row without a side");
  // He picks the detected list: Recording moves to its run.
  Pick(lists, lists->findData("shifts-3"));
  expect(Idle(&dialog), "the read of the detection");
  expect(recordings->currentText().startsWith("Version 3"), "a detected list moves Recording to its run");
  same(dialog.snapshot()->list_name, "shifts-3", "and is shown");

  // Cut from: an archive by its name.
  Pick(archives, archives->findData(kArchive4k));
  expect(Idle(&dialog), "the read with an archive named");
  same(dialog.snapshot()->asked.archive, kArchive4k, "the archive a person picked is asked for");
  same(archives->currentData().toString().toStdString(), kArchive4k, "and stays picked");
  Pick(archives, 0);
  expect(Idle(&dialog), "the read with Automatic again");
  expect(dialog.snapshot()->asked.archive.empty(), "Automatic names none");
}

// ---- A selection that is changed while a read is under way, and a dialog that is closed while one is.

void Reads(const fs::path& game) {
  // The second read of this dialog waits for the test, then delivers although a newer one was asked for:
  // a read that did not notice. What it delivers has a line of its own.
  std::mutex mutex;
  std::condition_variable wake;
  bool released = false;
  std::atomic<int> calls{0}, waiting{0}, asked_to_stop{0};
  const hm::ui::ShiftVideosReader held =
      [&](const fs::path& of, const Choice& choice, const Deliver& deliver, const std::function<bool()>& cancelled) {
        if (++calls != 2) {
          ReadGame(of, choice, deliver, cancelled);
          return;
        }
        ++waiting;
        {
          std::unique_lock<std::mutex> lock(mutex);
          wake.wait(lock, [&] { return released; });
        }
        asked_to_stop += cancelled();
        auto late = std::make_shared<Snapshot>();
        late->game = of;
        late->asked = choice;
        late->fault = "late";
        late->log = {"the read of a selection a person has left"};
        late->videos_checked = true;
        deliver(late);
      };
  {
    ShiftVideosDialog dialog(Q(game.string()), nullptr, held);
    dialog.show();
    expect(Idle(&dialog), "the first read");
    auto* archives = Child<QComboBox>(&dialog, "shiftArchiveCombo");
    auto* state = Child<QLabel>(&dialog, "shiftGameStateLabel");
    auto* log = Child<QPlainTextEdit>(&dialog, "shiftLog");
    const QString before = state->text();
    const auto first = dialog.snapshot();
    Pick(archives, archives->findData(kArchive4k));
    expect(QTest::qWaitFor([&] { return waiting == 1; }, 10000), "the second read is under way");
    expect(dialog.busy() && dialog.snapshot() == first, "and nothing of it is in yet");
    // The person changes his mind while it runs.
    Pick(archives, 0);
    {
      std::lock_guard<std::mutex> lock(mutex);
      released = true;
    }
    wake.notify_all();
    expect(Idle(&dialog), "the third read ends");
    expect(calls == 3 && asked_to_stop == 1, "the read in hand was asked to stop, and the newest was read after it");
    expect(dialog.snapshot() != first && dialog.snapshot()->fault.empty(), "what is shown is the newest read's");
    expect(dialog.snapshot()->asked.archive.empty(), "of the selection as it stands");
    same(state->text().toStdString(), before.toStdString(), "the late read never reached the dialog");
    expect(!log->toPlainText().contains("a selection a person has left"), "nor its log");
    same(archives->currentText().toStdString(), "Automatic", "the selector is as the person left it");
  }

  // A dialog that is closed while its read is under way: the read is asked to stop, nothing of it is drawn,
  // and destroying the dialog waits for it. The stand-in reads until it is asked to stop, and then takes
  // `stop_takes_ms` more before it has stopped, as a read does that has a document in hand.
  std::atomic<int> entered{0}, stopped{0}, delivered{0}, stop_takes_ms{0};
  std::atomic<bool> deliver_anyway{false};
  const hm::ui::ShiftVideosReader waits =
      [&](const fs::path& of, const Choice& choice, const Deliver& deliver, const std::function<bool()>& cancelled) {
        ++entered;
        while (!cancelled())
          QThread::msleep(1);
        QThread::msleep(static_cast<unsigned long>(stop_takes_ms.load()));
        ++stopped;
        if (deliver_anyway) {
          auto late = std::make_shared<Snapshot>();
          late->game = of;
          late->asked = choice;
          late->fault = "late";
          late->videos_checked = true;
          deliver(late);
          ++delivered;
        }
      };
  {
    auto dialog = std::make_unique<ShiftVideosDialog>(Q(game.string()), nullptr, waits);
    dialog->show();
    expect(QTest::qWaitFor([&] { return entered == 1; }, 10000), "a read is under way");
    deliver_anyway = true;
    dialog->close();
    expect(
        QTest::qWaitFor([&] { return stopped == 1 && delivered == 1 && !dialog->busy(); }, 10000),
        "closing asks the read to stop");
    QApplication::processEvents();
    expect(!dialog->snapshot(), "what a closed dialog's read delivers is dropped");
    same(
        Child<QLabel>(dialog.get(), "shiftGameStateLabel")->text().toStdString(),
        "Reading game-a\xE2\x80\xA6",
        "and is not drawn");
    // Shown again, the dialog reads again; destroyed while that read runs, it waits for it. This read takes
    // a fifth of a second to stop once it is asked to: a destructor that asked and did not wait would return
    // before the read has stopped, and well inside that time.
    deliver_anyway = false;
    stop_takes_ms = 200;
    dialog->show();
    expect(QTest::qWaitFor([&] { return entered == 2; }, 10000), "a dialog that is shown again reads again");
    QElapsedTimer waited;
    waited.start();
    dialog.reset();
    const qint64 took_ms = waited.elapsed();
    expect(stopped == 2, "destroying the dialog waits until its read has stopped");
    expect(took_ms >= 200, "for as long as the read takes to stop: " + std::to_string(took_ms) + " ms");
    expect(took_ms < 5000, "and not for long after it");
  }
  // A dialog that closes for another game closes, and says that it did.
  {
    ShiftVideosDialog dialog(Q(game.string()));
    dialog.show();
    expect(dialog.closeForAnotherGame() && !dialog.isVisible(), "a dialog whose window shows another game closes");
    expect(dialog.gameDirectory() == Q(game.string()), "it knows whose it was");
  }
}

// ---- The wheel changes nothing, and scrolls what can scroll; the log follows its tail.

void WheelAndLog(const fs::path& game) {
  // A read whose log is long, for a log that has a tail to follow.
  const hm::ui::ShiftVideosReader chatty =
      [](const fs::path& of, const Choice& choice, const Deliver& deliver, const std::function<bool()>& cancelled) {
        ReadGame(
            of,
            choice,
            [&](std::shared_ptr<const Snapshot> snapshot) {
              auto longer = std::make_shared<Snapshot>(*snapshot);
              for (int line = 0; line < 40; ++line)
                longer->log.push_back(
                    "line " + std::to_string(line) + " of a read that has much to say, and says it at length");
              deliver(longer);
            },
            cancelled);
      };
  ShiftVideosDialog dialog(Q(game.string()), nullptr, chatty);
  // Small, so that the tables and the log have more than they show.
  dialog.resize(760, 520);
  dialog.show();
  expect(Idle(&dialog), "the game is read");
  auto* players = Child<QTableWidget>(&dialog, "shiftPlayersTable");
  auto* shift_rows = Child<QTableWidget>(&dialog, "shiftsTable");
  players->selectRow(RowOfPlayer(&dialog, "home", "17"));
  players->item(RowOfPlayer(&dialog, "home", "4"), kPlayerTicked)->setCheckState(Qt::Checked);
  QApplication::processEvents();

  // Over a selector, focused or not, by notches and by pixels: the entry stays.
  for (const char* name : {"shiftRecordingCombo", "shiftArchiveCombo", "shiftListCombo"}) {
    auto* combo = Child<QComboBox>(&dialog, name);
    expect(combo->count() > 1, std::string(name) + " has entries to move between");
    combo->setCurrentIndex(0);
    for (const bool focused : {false, true})
      for (const bool pixels : {false, true}) {
        if (focused)
          combo->setFocus();
        else
          combo->clearFocus();
        Wheel(combo, pixels);
        expect(combo->currentIndex() == 0, std::string("the wheel changes no entry of ") + name);
      }
  }
  dialog.reload();
  expect(Idle(&dialog), "the selectors are as the game has them again");
  expect(
      dialog.snapshot()->asked.database.empty() && dialog.snapshot()->asked.list.empty(),
      "and the wheel asked for nothing");

  // Over a table: its rows scroll, and neither the selection nor a tick changes.
  for (auto* table : {players, shift_rows}) {
    auto* bar = table->verticalScrollBar();
    expect(bar->maximum() > 0, "the table has more rows than it shows: " + table->objectName().toStdString());
    const QModelIndexList selected = players->selectionModel()->selectedRows();
    const auto ticks = dialog.tickedPlayers();
    for (const bool pixels : {false, true}) {
      bar->setValue(0);
      Wheel(table->viewport(), pixels);
      expect(bar->value() > 0, "the wheel scrolls the table's rows: " + table->objectName().toStdString());
    }
    expect(players->selectionModel()->selectedRows() == selected, "the wheel selects no other row");
    expect(dialog.tickedPlayers().size() == ticks.size() && ticks.size() == 1, "and changes no tick");
  }
  // Over a button: nothing is pressed.
  auto* refresh = Child<QPushButton>(&dialog, "shiftRefreshButton");
  const auto snapshot = dialog.snapshot();
  Wheel(refresh);
  QApplication::processEvents();
  expect(!dialog.busy() && dialog.snapshot() == snapshot, "the wheel presses no button");

  // The log opens at its newest line and follows it; a reader who scrolled up keeps his place.
  auto* log = Child<QPlainTextEdit>(&dialog, "shiftLog");
  auto* bar = log->verticalScrollBar();
  expect(log->lineWrapMode() == QPlainTextEdit::NoWrap, "the log does not wrap its lines");
  expect(bar->maximum() > 0 && bar->value() == bar->maximum(), "the log shows its newest line");
  refresh->click();
  expect(Idle(&dialog), "a read more");
  expect(bar->value() == bar->maximum(), "and follows it as lines arrive");
  bar->setValue(bar->maximum() / 2);
  const int place = bar->value();
  refresh->click();
  expect(Idle(&dialog), "another read");
  expect(bar->value() == place && bar->maximum() > place, "a reader who scrolled up keeps his place");
  bar->setValue(bar->maximum());
  refresh->click();
  expect(Idle(&dialog), "one more");
  expect(bar->value() == bar->maximum(), "back at the tail, the log follows again");
  expect(log->horizontalScrollBar()->value() == 0, "and was never moved sideways");
}

} // namespace

int main(int argc, char** argv) {
  if (qEnvironmentVariableIsEmpty("DISPLAY"))
    qputenv("QT_QPA_PLATFORM", "offscreen");
  const fs::path scratch = Scratch("shift-videos-dialog");
  // Nothing of this account is read or written: the dialog's settings are the baseline's alone.
  qputenv("HOME", QByteArray::fromStdString((scratch / "home").string()));
  qputenv("XDG_CONFIG_HOME", QByteArray::fromStdString((scratch / "home" / ".config").string()));
  fs::create_directories(scratch / "home" / ".config");
  QApplication app(argc, argv);
  // As the application does at its start: the dialog opts into nothing.
  install_value_control_wheel_guard();

  States(scratch);
  const fs::path game = FullGame(scratch);
  Tables(game);
  Selectors(scratch);
  const fs::path second = FullGame(scratch, "full-again");
  Reads(second);
  // A second list, so that every selector has an entry for a wheel to move to.
  SaveList(second, ImportedList(), "imported-first");
  WheelAndLog(second);
  std::error_code error;
  fs::remove_all(scratch, error);
  if (ok)
    std::cout << "shift_videos_dialog_test passed\n";
  return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
