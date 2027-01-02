#pragma once

#include <QtCore/QString>
#include <QtWidgets/QDialog>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "src/apps/hstream-ui/ShiftVideosModel.h"
#include "src/apps/hstream-ui/ShiftVideosWorker.h"

class LogTextEdit;
class QCloseEvent;
class QComboBox;
class QLabel;
class QListWidget;
class QPushButton;
class QShowEvent;
class QTableWidget;
class QUrl;

namespace hm::ui {

// Shift videos: what a game holds of its players' shifts, in a window. It says which of five things the game
// holds and why, shows the players of one of the game's lists with what a video of each holds, one player's
// shifts and open candidates, the checks and warnings of the list, and the videos a player has. It reads the
// game and starts nothing that writes: what `hstream-shifts list` prints of a game, with the sentences a
// window owes a person who has no terminal.
//
// Every read of the game runs on the dialog's worker (ShiftVideosWorker.h), and everything that is drawn is
// drawn from one snapshot of one read (ShiftVideosModel.h), which the dialog keeps. The settings are the
// bundled baseline's alone. docs/shift-videos.md, "The Shift videos dialog".
class ShiftVideosDialog : public QDialog {
 public:
  // `game_directory` is the game's directory, and its name the game's id. `reader` stands in for
  // `shift_videos::ReadGame` in a test.
  explicit ShiftVideosDialog(const QString& game_directory, QWidget* parent = nullptr, ShiftVideosReader reader = {});
  ~ShiftVideosDialog() override;

  const QString& gameDirectory() const {
    return game_directory_;
  }
  // Closes the dialog because its window shows another game now, and says whether it closed. It holds
  // nothing a person typed, so it always closes. A later part that lets a person type (a roster) asks here
  // before it lets his text go, and answers no where he keeps it: the window then raises this dialog, which
  // still shows its own game, and opens no second one.
  bool closeForAnotherGame();

  // Reads the game again, with what the selectors ask for.
  void reload();
  // Whether a read runs or waits to.
  bool busy() const;
  // What the tables are drawn from: the newest delivery of the newest read. Null until the first.
  std::shared_ptr<const shift_videos::Snapshot> snapshot() const {
    return snapshot_;
  }
  // The players a person ticked, in the order of the table.
  std::vector<shifts::PlayerKey> tickedPlayers() const;

  // What opens the game's video folder, in place of the desktop's own handler: for a test.
  static void setFolderOpener(std::function<bool(const QUrl&)> opener);

 protected:
  void closeEvent(QCloseEvent* event) override;
  void showEvent(QShowEvent* event) override;

 private:
  void delivered(std::shared_ptr<const shift_videos::Snapshot> snapshot);
  void draw();
  void drawSelectors();
  void drawPlayers();
  void drawPlayer();
  void drawChecks();
  void say(const QString& line);
  std::optional<shifts::PlayerKey> selectedPlayer() const;

  const QString game_directory_;
  std::unique_ptr<ShiftVideosWorker> worker_;
  std::shared_ptr<const shift_videos::Snapshot> snapshot_;
  // What the selectors ask of the next read.
  shift_videos::Choice choice_;
  // The player whose shifts are shown, and the players that are ticked, kept by their keys across reads.
  std::optional<shifts::PlayerKey> selected_;
  std::vector<shifts::PlayerKey> ticked_;
  // The rows of the players' table, as it was last drawn.
  std::vector<shift_videos::PlayerRow> player_rows_;
  bool drawing_ = false;
  bool cancelled_by_close_ = false;

  QLabel* state_label_ = nullptr;
  QComboBox* recording_combo_ = nullptr;
  QComboBox* archive_combo_ = nullptr;
  QComboBox* list_combo_ = nullptr;
  QPushButton* refresh_button_ = nullptr;
  QTableWidget* players_table_ = nullptr;
  QLabel* ticked_label_ = nullptr;
  QLabel* shifts_heading_ = nullptr;
  QTableWidget* shifts_table_ = nullptr;
  QLabel* times_label_ = nullptr;
  QLabel* videos_heading_ = nullptr;
  QListWidget* videos_list_ = nullptr;
  QListWidget* checks_list_ = nullptr;
  LogTextEdit* log_ = nullptr;
  QPushButton* open_folder_button_ = nullptr;
  QPushButton* close_button_ = nullptr;
};

} // namespace hm::ui
