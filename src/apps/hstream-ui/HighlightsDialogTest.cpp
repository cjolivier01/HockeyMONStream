#include "src/apps/hstream-ui/HighlightsDialog.h"

#include "src/apps/hstream-ui/ArchiveCatalog.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QProcess>
#include <QtCore/QProcessEnvironment>
#include <QtCore/QStandardPaths>
#include <QtCore/QTemporaryDir>
#include <QtCore/QThread>
#include <QtGui/QKeyEvent>
#include <QtWidgets/QApplication>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QSizeGrip>
#include <QtWidgets/QTableWidget>
#include <QtWidgets/QTextEdit>
#include <QtWidgets/QToolButton>

#include <cmath>
#include <iostream>

namespace {

QApplication* application = nullptr;

bool run(const QString& program, const QStringList& args, QByteArray* output = nullptr) {
  QProcess process;
  process.start(program, args);
  if (!process.waitForFinished(120000) || process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
    std::cerr << process.readAllStandardError().constData() << std::endl;
    return false;
  }
  if (output)
    *output = process.readAllStandardOutput();
  return true;
}

// A published archive is two visibly different halves, so a cut can be checked
// by sampling a pixel rather than by trusting the reported duration.
bool publishArchive(const QString& path, const QString& first_color, const QString& second_color, int size) {
  const QString geometry = QString("%1x%2").arg(size).arg(size * 3 / 4);
  return run(
      "ffmpeg",
      {"-hide_banner",
       "-loglevel",
       "error",
       "-y",
       "-f",
       "lavfi",
       "-i",
       "color=c=" + first_color + ":s=" + geometry + ":r=30:d=3",
       "-f",
       "lavfi",
       "-i",
       "sine=frequency=440:sample_rate=48000:duration=3",
       "-f",
       "lavfi",
       "-i",
       "color=c=" + second_color + ":s=" + geometry + ":r=30:d=3",
       "-f",
       "lavfi",
       "-i",
       "sine=frequency=660:sample_rate=48000:duration=3",
       "-filter_complex",
       "[0:v][1:a][2:v][3:a]concat=n=2:v=1:a=1[v][a]",
       "-map",
       "[v]",
       "-map",
       "[a]",
       "-c:v",
       "libx264",
       "-pix_fmt",
       "yuv420p",
       "-g",
       "30",
       "-c:a",
       "aac",
       path});
}

bool writeSidecar(const QString& archive_path, const QString& game_id, const QString& kind, qint64 start_time_ms) {
  hm::ui::ArchiveEntry entry;
  entry.path = archive_path;
  entry.game_id = game_id;
  entry.kind = kind;
  entry.start_time_ms = start_time_ms;
  entry.start_time_known = true;
  QString error;
  if (hm::ui::SaveArchiveSidecar(entry, &error))
    return true;
  std::cerr << error.toStdString() << std::endl;
  return false;
}

bool settle(hm::ui::HighlightsDialog* dialog, int milliseconds) {
  for (int elapsed = 0; elapsed < milliseconds && dialog->isBusy(); ++elapsed) {
    application->processEvents();
    QThread::msleep(1);
  }
  application->processEvents();
  if (!dialog->isBusy())
    return true;
  std::cerr << "Dialog stayed busy: " << dialog->findChild<QLabel*>("highlightStatus")->text().toStdString()
            << std::endl;
  return false;
}

QString statusOf(hm::ui::HighlightsDialog* dialog) {
  return dialog->findChild<QLabel*>("highlightStatus")->text();
}

bool addRange(hm::ui::HighlightsDialog* dialog, const QString& name, const QString& start, const QString& end) {
  auto* table = dialog->findChild<QTableWidget*>("highlightsTable");
  const int before = table->rowCount();
  dialog->findChild<QComboBox*>("highlightModeCombo")->setCurrentIndex(1);
  dialog->findChild<QLineEdit*>("highlightLabelEdit")->setText(name);
  dialog->findChild<QLineEdit*>("highlightFirstTimeEdit")->setText(start);
  dialog->findChild<QLineEdit*>("highlightSecondTimeEdit")->setText(end);
  dialog->findChild<QPushButton*>("highlightAddButton")->click();
  if (table->rowCount() == before + 1)
    return true;
  std::cerr << "Could not add " << name.toStdString() << ": " << statusOf(dialog).toStdString() << std::endl;
  return false;
}

QString cell(hm::ui::HighlightsDialog* dialog, int row, int column) {
  auto* item = dialog->findChild<QTableWidget*>("highlightsTable")->item(row, column);
  return item ? item->text() : QString();
}

// The "In archive" cell is a dash when the interval does not fit, and the two
// archive timestamps otherwise. Checking the ends keeps the test off the exact
// separator character.
bool mapsTo(hm::ui::HighlightsDialog* dialog, int row, const QString& start, const QString& end) {
  const QString text = cell(dialog, row, 5);
  return text.startsWith(start) && text.endsWith(end);
}

bool unmapped(hm::ui::HighlightsDialog* dialog, int row) {
  return !cell(dialog, row, 5).contains(':');
}

// Mean red and blue of one decoded frame, so clip order and content can be
// asserted without decoding the whole output.
bool samplePixel(const QString& path, const QString& at, int* red, int* blue) {
  QByteArray pixel;
  if (!run(
          "ffmpeg",
          {"-hide_banner",
           "-loglevel",
           "error",
           "-ss",
           at,
           "-i",
           path,
           "-frames:v",
           "1",
           "-vf",
           "scale=1:1",
           "-pix_fmt",
           "rgb24",
           "-f",
           "rawvideo",
           "pipe:1"},
          &pixel) ||
      pixel.size() != 3)
    return false;
  *red = static_cast<unsigned char>(pixel[0]);
  *blue = static_cast<unsigned char>(pixel[2]);
  return true;
}

} // namespace

int main(int argc, char** argv) {
  QApplication app(argc, argv);
  application = &app;
  if (QStandardPaths::findExecutable("ffmpeg").isEmpty() || QStandardPaths::findExecutable("ffprobe").isEmpty()) {
    std::cerr << "ffmpeg and ffprobe are required" << std::endl;
    return 1;
  }
  QTemporaryDir temporary(QDir::tempPath() + "/hstream-highlights-test-XXXXXX");
  if (!temporary.isValid())
    return 1;
  const QString game_dir = temporary.filePath("test-game");
  if (!QDir().mkpath(game_dir))
    return 1;
  const QString program_archive = QDir(game_dir).filePath("test-game-tracking_output-with-audio-7.mp4");
  const QString reduced_archive = QDir(game_dir).filePath("test-game-program_4k_output-with-audio-1.mp4");
  if (!publishArchive(program_archive, "red", "blue", 320) || !publishArchive(reduced_archive, "green", "white", 160) ||
      !writeSidecar(program_archive, "test-game", "program", 600000) ||
      !writeSidecar(reduced_archive, "test-game", "program_4k", 1200000))
    return 1;

  QVector<hm::ui::ArchiveEntry> archives = hm::ui::DiscoverArchives(game_dir, "test-game");
  if (archives.size() != 2 || archives.at(0).kind != "program" || archives.at(1).kind != "program_4k") {
    std::cerr << "Published archives were not discovered in preference order" << std::endl;
    return 1;
  }

  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  // FFmpeg is only the independent fixture/oracle. Export must ignore it.
  env.insert("HSTREAM_UI_FFMPEG", "hstream-no-ffmpeg-for-export");

  // The inherited playback origin is separate from the archive origin. Offsets
  // become absolute clip moments only at the editor boundary.
  const QString offset_dir = QDir(game_dir).filePath("offset-plan");
  if (!QDir().mkpath(offset_dir))
    return 1;
  {
    hm::ui::HighlightsDialog offsets("test-game", offset_dir, env, archives, nullptr, 600000);
    if (!settle(&offsets, 30000))
      return 1;
    auto* playback_start = offsets.findChild<QLineEdit*>("highlightPlaybackStartEdit");
    if (!playback_start || playback_start->text() != "00:10:00" || !addRange(&offsets, "Offset clip", "0.5", "2.5") ||
        !mapsTo(&offsets, 0, "00:00:00.500", "00:00:02.500")) {
      std::cerr << "Highlights did not inherit Playback start or resolve offsets against it\n";
      return 1;
    }
    playback_start->setText("10:00.125");
    emit playback_start->editingFinished();
    hm::ui::HighlightPlan offset_plan;
    QString error;
    if (!hm::ui::LoadHighlightPlan(QDir(offset_dir).filePath("_hockeymon/highlights.json"), &offset_plan, &error) ||
        offset_plan.playback_start_ms != 600125 || offset_plan.intervals[0].start_ms != 600625 ||
        offsets.findChild<QLineEdit*>("highlightFirstTimeEdit")->text() != "00:00:00.500") {
      std::cerr << "Changing Playback start did not retain the entered offset\n";
      return 1;
    }
    offsets.findChild<QLineEdit*>("highlightFirstTimeEdit")->setText("-1");
    offsets.findChild<QPushButton*>("highlightAddButton")->click();
    if (offsets.findChild<QTableWidget*>("highlightsTable")->rowCount() != 1 ||
        !statusOf(&offsets).contains("Invalid offset")) {
      std::cerr << "Negative highlight offset was accepted\n";
      return 1;
    }
    if (!addRange(&offsets, "Long offset", "90:23", "5424.125"))
      return 1;
    offsets.show();
    offsets.findChild<QPushButton*>("highlightCloseButton")->click();
    if (offsets.isVisible() || offsets.result() != QDialog::Accepted)
      return 1;
  }
  {
    hm::ui::HighlightsDialog restored("test-game", offset_dir, env, archives, nullptr, 300000);
    if (!settle(&restored, 30000) || cell(&restored, 1, 0) != "Long offset" ||
        restored.findChild<QLineEdit*>("highlightPlaybackStartEdit")->text() != "00:10:00.125") {
      std::cerr << "The edited Highlights playback origin was not retained\n";
      return 1;
    }
  }

  // A scoreboard timeline beside the plan gives the selected archive's goals as clips, once. The home score is 0
  // for ten seconds from the archive's start and 1 from then on. The timeline has the number of the Program
  // archive, which the dialog selects: Highlights reads the timeline of the selected archive's own run.
  const QString timeline_name = "test-game_scoreboard-7.jsonl";
  const QString goals_dir = QDir(game_dir).filePath("goals-plan");
  if (!QDir().mkpath(goals_dir))
    return 1;
  {
    QFile timeline(QDir(goals_dir).filePath(timeline_name));
    if (!timeline.open(QIODevice::WriteOnly))
      return 1;
    timeline.write(
        R"({"schema":"hstream-scoreboard-timeline-v1","game_id":"test-game","start_time_ms":600000})"
        "\n");
    for (int second = 0; second <= 40; ++second)
      timeline.write(QString(
                         R"({"schema":"hstream-scoreboard-reading-v1","layout":"test","time_ns":%1,)"
                         R"("fields":{"home_score":%2,"away_score":0}})"
                         "\n")
                         .arg(qint64(600 + second) * 1000000000)
                         .arg(second < 10 ? 0 : 1)
                         .toUtf8());
  }
  const QString goals_plan = QDir(goals_dir).filePath("_hockeymon/highlights.json");
  const auto saved_goals = [&](hm::ui::HighlightPlan* plan) {
    QString error;
    *plan = hm::ui::HighlightPlan();
    return hm::ui::LoadHighlightPlan(goals_plan, plan, &error);
  };
  {
    hm::ui::HighlightsDialog goals("test-game", goals_dir, env, archives);
    if (!settle(&goals, 30000))
      return 1;
    auto* table = goals.findChild<QTableWidget*>("highlightsTable");
    const QString added = "Ready. Added a clip for 1 goal from the scoreboard timeline " + timeline_name + ".";
    if (table->rowCount() != 1 || !cell(&goals, 0, 0).startsWith("Goal: ") || statusOf(&goals) != added) {
      std::cerr << "The archive's scoreboard timeline did not give its goal as a clip: "
                << statusOf(&goals).toStdString() << std::endl;
      return 1;
    }
    // The goal is five seconds into the archive, and its clip would begin before the archive does: it begins with
    // the archive, ten minutes into the recording.
    if (cell(&goals, 0, 2) != "00:10:00") {
      std::cerr << "A goal's clip began before its archive: " << cell(&goals, 0, 2).toStdString() << std::endl;
      return 1;
    }
    // Opening alone writes nothing to the game: the clips are saved with the plan's next change.
    if (QFile::exists(goals_plan)) {
      std::cerr << "Opening Highlights on a game with a timeline wrote its plan" << std::endl;
      return 1;
    }
    // A copy is the author's own clip; the goal's clip is the one it was made from.
    table->setCurrentCell(0, 0);
    goals.findChild<QPushButton*>("highlightDuplicateButton")->click();
    hm::ui::HighlightPlan plan;
    if (table->rowCount() != 2 || !saved_goals(&plan) || plan.intervals.size() != 2 ||
        plan.intervals[0].event_id != "goal:home:1-0" || !plan.intervals[1].event_id.isEmpty() ||
        !plan.dismissed_events.isEmpty()) {
      std::cerr << "A copied goal clip kept the goal's identity, or the plan was not saved" << std::endl;
      return 1;
    }
    // Removing the goal's clip is remembered; removing the copy is an ordinary removal.
    table->setCurrentCell(0, 0);
    goals.findChild<QPushButton*>("highlightRemoveButton")->click();
    table->setCurrentCell(0, 0);
    goals.findChild<QPushButton*>("highlightRemoveButton")->click();
    if (table->rowCount() != 0 || !saved_goals(&plan) || !plan.intervals.isEmpty() ||
        plan.dismissed_events != QStringList{"goal:home:1-0"}) {
      std::cerr << "Removing a goal's clip did not record the goal as removed" << std::endl;
      return 1;
    }
  }
  {
    hm::ui::HighlightsDialog reopened("test-game", goals_dir, env, archives);
    if (!settle(&reopened, 30000))
      return 1;
    if (reopened.findChild<QTableWidget*>("highlightsTable")->rowCount() != 0) {
      std::cerr << "A goal clip the operator removed was added again" << std::endl;
      return 1;
    }
  }

  {
    // A plan whose playback starts three seconds into the archive: the goal's clip, which would begin before
    // either, begins with the plan.
    const QString late_dir = QDir(game_dir).filePath("goals-late");
    if (!QDir().mkpath(late_dir) ||
        !QFile::copy(QDir(goals_dir).filePath(timeline_name), QDir(late_dir).filePath(timeline_name)))
      return 1;
    hm::ui::HighlightsDialog late("test-game", late_dir, env, archives, nullptr, 603000);
    if (!settle(&late, 30000))
      return 1;
    auto* table = late.findChild<QTableWidget*>("highlightsTable");
    if (table->rowCount() != 1 || cell(&late, 0, 2) != "00:00:00") {
      std::cerr << "A goal's clip began before the plan's playback start: " << cell(&late, 0, 2).toStdString()
                << std::endl;
      return 1;
    }
  }

  {
    // A plan that did not load takes no goals: its file stays as it is until the author has put it right.
    const QString broken_dir = QDir(game_dir).filePath("goals-broken");
    const QString broken_plan = QDir(broken_dir).filePath("_hockeymon/highlights.json");
    if (!QDir().mkpath(QDir(broken_dir).filePath("_hockeymon")) ||
        !QFile::copy(QDir(goals_dir).filePath(timeline_name), QDir(broken_dir).filePath(timeline_name)))
      return 1;
    {
      QFile plan(broken_plan);
      if (!plan.open(QIODevice::WriteOnly) || plan.write("{not a plan") != 11)
        return 1;
    }
    hm::ui::HighlightsDialog broken("test-game", broken_dir, env, archives);
    if (!settle(&broken, 30000))
      return 1;
    QFile plan(broken_plan);
    if (broken.findChild<QTableWidget*>("highlightsTable")->rowCount() != 0 ||
        !statusOf(&broken).startsWith("Could not load highlights: ") || !plan.open(QIODevice::ReadOnly) ||
        plan.readAll() != "{not a plan") {
      std::cerr << "A plan that did not load took the timeline's goals: " << statusOf(&broken).toStdString()
                << std::endl;
      return 1;
    }
  }

  hm::ui::HighlightsDialog dialog("test-game", game_dir, env, archives);
  dialog.show();
  if (!settle(&dialog, 30000))
    return 1;

  auto* maximize_window = dialog.findChild<QToolButton*>("maximizeHighlightsWindowButton");
  auto* resize_grip = dialog.findChild<QSizeGrip*>();
  if (!dialog.windowFlags().testFlag(Qt::WindowMaximizeButtonHint) || !dialog.isSizeGripEnabled() || !resize_grip ||
      !resize_grip->isVisible() || !maximize_window) {
    std::cerr << "Highlights window must support maximize and resize" << std::endl;
    return 1;
  }
  const QSize resized = dialog.size() + QSize(80, 60);
  dialog.resize(resized);
  for (int attempt = 0; attempt < 200 && dialog.size() != resized; ++attempt) {
    app.processEvents();
    QThread::msleep(10);
  }
  if (dialog.size() != resized) {
    std::cerr << "Highlights window did not resize" << std::endl;
    return 1;
  }
  maximize_window->click();
  for (int attempt = 0; attempt < 200 && !dialog.isMaximized(); ++attempt) {
    app.processEvents();
    QThread::msleep(10);
  }
  if (!dialog.isMaximized() || maximize_window->text() != "Restore window") {
    std::cerr << "Highlights window did not maximize" << std::endl;
    return 1;
  }
  maximize_window->click();
  for (int attempt = 0; attempt < 200 && dialog.isMaximized(); ++attempt) {
    app.processEvents();
    QThread::msleep(10);
  }
  if (dialog.isMaximized() || maximize_window->text() != "Maximize window") {
    std::cerr << "Highlights window did not restore" << std::endl;
    return 1;
  }
  auto* expand_preview = dialog.findChild<QToolButton*>("highlightExpandPreviewButton");
  if (!dialog.findChild<QWidget*>("highlightVideo") || !expand_preview || expand_preview->icon().isNull() ||
      !expand_preview->text().isEmpty() || expand_preview->accessibleName() != "Maximize preview" ||
      // This preview takes a double click (highlightVideo's mouseDoubleClickEvent), and the help says so.
      expand_preview->toolTip() != "Maximize preview (or double-click the preview)")
    return 1;
  expand_preview->click();
  app.processEvents();
  if (dialog.findChild<QTableWidget*>("highlightsTable")->isVisible() ||
      expand_preview->accessibleName() != "Restore preview" ||
      !dialog.findChild<QWidget*>("highlightVideo")->isVisible()) {
    std::cerr << "Expanded preview did not focus the video" << std::endl;
    return 1;
  }
  expand_preview->click();
  app.processEvents();
  if (!dialog.findChild<QTableWidget*>("highlightsTable")->isVisible())
    return 1;
  for (const char* name :
       {"highlightAddButton",
        "highlightUpdateButton",
        "highlightRemoveButton",
        "highlightUpButton",
        "highlightDownButton",
        "highlightPreviewSelectedButton",
        "highlightPreviewAllButton",
        "highlightLoopSelectedButton",
        "highlightLoopButton",
        "highlightExportSelectedButton",
        "highlightExportAllButton",
        "highlightCloseButton",
        "highlightStopButton"}) {
    auto* button = dialog.findChild<QPushButton*>(name);
    if (!button || button->icon().isNull()) {
      std::cerr << "Missing colored action icon: " << name << std::endl;
      return 1;
    }
  }

  auto* archive_combo = dialog.findChild<QComboBox*>("highlightArchiveCombo");
  auto* archive_offset = dialog.findChild<QLineEdit*>("highlightArchiveOffsetEdit");
  auto* archive_detail = dialog.findChild<QLabel*>("highlightArchiveDetail");
  if (!archive_combo || !archive_offset || !archive_detail || archive_combo->count() != 2 ||
      !archive_combo->isVisible()) {
    std::cerr << "Two archives must be offered for selection" << std::endl;
    return 1;
  }
  if (!archive_combo->itemText(0).contains("Program") || !archive_combo->itemText(0).contains("320") ||
      !archive_combo->itemText(0).contains("240") || !archive_combo->itemText(0).contains("starts 00:10:00") ||
      !archive_combo->itemText(1).contains("4K Program")) {
    std::cerr << "Archive labels did not describe the sources: " << archive_combo->itemText(0).toStdString()
              << std::endl;
    return 1;
  }
  if (archive_offset->text() != "00:10:00" || !archive_detail->text().contains("covers 00:10:00 to 00:10:06") ||
      !archive_detail->text().contains("H264") || !archive_detail->text().contains("with audio")) {
    std::cerr << "Inspection did not describe the selected archive: " << archive_detail->text().toStdString()
              << std::endl;
    return 1;
  }

  // Intervals are kept in game time; the archive's own timeline starts at the
  // sidecar's offset.
  if (!addRange(&dialog, "First", "00:10:00.500", "00:10:02.500") ||
      !addRange(&dialog, "Second", "00:10:03.500", "00:10:05.500"))
    return 1;
  if (!mapsTo(&dialog, 0, "00:00:00.500", "00:00:02.500") || !mapsTo(&dialog, 1, "00:00:03.500", "00:00:05.500")) {
    std::cerr << "Game times were not mapped onto the archive: " << cell(&dialog, 0, 5).toStdString() << std::endl;
    return 1;
  }

  // Preview needs the GPU renderer and an X11 display; this test runs offscreen.
  if (dialog.findChild<QPushButton*>("highlightPreviewAllButton")->isEnabled() ||
      dialog.findChild<QPushButton*>("highlightLoopButton")->isEnabled() ||
      !dialog.findChild<QPushButton*>("highlightExportAllButton")->isEnabled()) {
    std::cerr << "Preview must be disabled without a renderer while export stays available" << std::endl;
    return 1;
  }

  dialog.findChild<QPushButton*>("highlightExportAllButton")->click();
  if (!settle(&dialog, 180000))
    return 1;
  const QString output = QDir(game_dir).filePath("test-game-highlights-program-7-1.mp4");
  if (!QFileInfo::exists(output) || !statusOf(&dialog).contains("Highlights saved")) {
    std::cerr << "Export did not publish: " << statusOf(&dialog).toStdString() << std::endl;
    std::cerr << dialog.findChild<QTextEdit*>("highlightLog")->toPlainText().toStdString() << std::endl;
    return 1;
  }
  QByteArray probe;
  if (!run("ffprobe", {"-v", "error", "-show_streams", "-show_format", "-of", "json", output}, &probe))
    return 1;
  const QJsonObject root = QJsonDocument::fromJson(probe).object();
  const double duration = root.value("format").toObject().value("duration").toString().toDouble();
  if (std::abs(duration - 4.0) > 0.1 || root.value("streams").toArray().size() != 2) {
    std::cerr << "Unexpected joined streams or duration: " << probe.constData() << std::endl;
    return 1;
  }
  int red = 0;
  int blue = 0;
  if (!samplePixel(output, "0.5", &red, &blue) || red < blue + 50) {
    std::cerr << "The first clip did not come from the first half of the archive" << std::endl;
    return 1;
  }
  if (!samplePixel(output, "3.0", &red, &blue) || blue < red + 50) {
    std::cerr << "The second clip did not come from the second half of the archive" << std::endl;
    return 1;
  }
  // The work directory lives inside the game directory so publication can hard
  // link out of it; a successful export must not leave it behind.
  if (!QDir(QDir(game_dir).filePath("_hockeymon"))
           .entryList({".highlights-export-*"}, QDir::Dirs | QDir::Hidden)
           .isEmpty()) {
    std::cerr << "A successful export left its work directory behind" << std::endl;
    return 1;
  }

  auto* log = dialog.findChild<QTextEdit*>("highlightLog");
  log->verticalScrollBar()->setValue(log->verticalScrollBar()->maximum());
  dialog.findChild<QPushButton*>("highlightExportAllButton")->click();
  if (!settle(&dialog, 180000))
    return 1;
  if (!QFileInfo::exists(QDir(game_dir).filePath("test-game-highlights-program-7-2.mp4"))) {
    std::cerr << "A second export did not take the next generation" << std::endl;
    return 1;
  }
  if (log->verticalScrollBar()->value() != log->verticalScrollBar()->maximum()) {
    std::cerr << "Highlights log did not follow the newest line" << std::endl;
    return 1;
  }
  // The log scrolls sideways like the main runtime log: its lines are not
  // wrapped, and two exports' output left the view at the left edge.
  if (log->lineWrapMode() != QTextEdit::NoWrap || log->horizontalScrollBar()->value() != 0) {
    std::cerr << "Highlights log wrapped its lines or moved sideways with its output" << std::endl;
    return 1;
  }

  // One interval is already the finished video, so it is encoded straight to
  // the output with no join pass. That shortcut still has to publish.
  dialog.findChild<QTableWidget*>("highlightsTable")->setCurrentCell(0, 0);
  dialog.findChild<QPushButton*>("highlightExportSelectedButton")->click();
  if (!settle(&dialog, 180000))
    return 1;
  const QString single = QDir(game_dir).filePath("test-game-highlights-program-7-3.mp4");
  QByteArray single_probe;
  if (!QFileInfo::exists(single) ||
      !run("ffprobe", {"-v", "error", "-show_streams", "-show_format", "-of", "json", single}, &single_probe))
    return 1;
  const QJsonObject single_root = QJsonDocument::fromJson(single_probe).object();
  if (std::abs(single_root.value("format").toObject().value("duration").toString().toDouble() - 2.0) > 0.1 ||
      single_root.value("streams").toArray().size() != 2) {
    std::cerr << "A single-interval export did not produce a two second clip: " << single_probe.constData()
              << std::endl;
    return 1;
  }
  int only_red = 0;
  int only_blue = 0;
  if (!samplePixel(single, "1.0", &only_red, &only_blue) || only_red < only_blue + 50) {
    std::cerr << "The single-interval export did not come from the first half of the archive" << std::endl;
    return 1;
  }

  // Out-of-range intervals are named, not clamped or silently skipped.
  if (!addRange(&dialog, "Late", "00:10:05", "00:10:08"))
    return 1;
  if (!unmapped(&dialog, 2)) {
    std::cerr << "An interval past the archive end must not report a mapping" << std::endl;
    return 1;
  }
  dialog.findChild<QPushButton*>("highlightExportAllButton")->click();
  app.processEvents();
  if (dialog.isBusy() || !statusOf(&dialog).contains("\"Late\" ends after this archive, which stops at 00:10:06")) {
    std::cerr << "Export did not refuse an interval past the archive end: " << statusOf(&dialog).toStdString()
              << std::endl;
    return 1;
  }
  dialog.findChild<QTableWidget*>("highlightsTable")->setCurrentCell(2, 0);
  dialog.findChild<QPushButton*>("highlightRemoveButton")->click();
  if (!addRange(&dialog, "Early", "00:09:59", "00:10:01"))
    return 1;
  dialog.findChild<QPushButton*>("highlightExportAllButton")->click();
  app.processEvents();
  if (dialog.isBusy() || !statusOf(&dialog).contains("\"Early\" starts 00:00:01 before this archive begins")) {
    std::cerr << "Export did not refuse an interval before the archive start: " << statusOf(&dialog).toStdString()
              << std::endl;
    return 1;
  }
  dialog.findChild<QTableWidget*>("highlightsTable")->setCurrentCell(2, 0);
  dialog.findChild<QPushButton*>("highlightRemoveButton")->click();

  // An edited offset re-reads the same game times against the archive and
  // survives a round trip through the other archive.
  archive_offset->setText("00:00:00");
  emit archive_offset->editingFinished();
  app.processEvents();
  if (!unmapped(&dialog, 0) || !statusOf(&dialog).contains("archive starting at 00:00:00")) {
    std::cerr << "Editing the offset did not re-read the intervals: " << statusOf(&dialog).toStdString() << std::endl;
    return 1;
  }
  // The correction is written back beside the archive, so an archive published
  // before sidecars existed does not need its origin retyped on every visit.
  hm::ui::ArchiveEntry remembered;
  if (!hm::ui::LoadArchiveSidecar(program_archive, &remembered) || !remembered.start_time_known ||
      remembered.start_time_ms != 0) {
    std::cerr << "An edited archive offset was not recorded in the sidecar" << std::endl;
    return 1;
  }
  archive_combo->setCurrentIndex(1);
  if (!settle(&dialog, 30000))
    return 1;
  if (archive_offset->text() != "00:20:00" || !archive_detail->text().contains("covers 00:20:00 to 00:20:06") ||
      !archive_detail->text().contains("program_4k_output")) {
    std::cerr << "Selecting the other archive did not re-inspect it: " << archive_detail->text().toStdString()
              << std::endl;
    return 1;
  }
  archive_combo->setCurrentIndex(0);
  if (!settle(&dialog, 30000))
    return 1;
  if (archive_offset->text() != "00:00:00") {
    std::cerr << "The edited offset was lost when the archive was reselected" << std::endl;
    return 1;
  }
  archive_offset->setText("00:10:00");
  emit archive_offset->editingFinished();
  app.processEvents();
  if (!mapsTo(&dialog, 0, "00:00:00.500", "00:00:02.500"))
    return 1;
  archive_offset->setText("nonsense");
  emit archive_offset->editingFinished();
  app.processEvents();
  if (archive_offset->text() != "00:10:00" || !statusOf(&dialog).contains("Invalid archive start time")) {
    std::cerr << "An unreadable offset must be rejected and reverted" << std::endl;
    return 1;
  }

  // Escape closes the dialog when nothing is running.
  QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
  QApplication::sendEvent(&dialog, &escape);
  app.processEvents();
  if (dialog.isVisible()) {
    std::cerr << "Escape did not close an idle Highlights dialog" << std::endl;
    return 1;
  }

  // An unreadable plan blocks every edit, and inspection still reports the
  // archive without overwriting the explanation.
  const QString incompatible_dir = temporary.filePath("incompatible-game");
  if (!QDir().mkpath(QDir(incompatible_dir).filePath("_hockeymon")))
    return 1;
  const QString incompatible_plan_path = QDir(incompatible_dir).filePath("_hockeymon/highlights.json");
  const QByteArray incompatible_plan = R"({"schema":3,"base_name":"future","intervals":[]})";
  QFile incompatible_file(incompatible_plan_path);
  if (!incompatible_file.open(QIODevice::WriteOnly) ||
      incompatible_file.write(incompatible_plan) != incompatible_plan.size())
    return 1;
  incompatible_file.close();
  const QString incompatible_archive =
      QDir(incompatible_dir).filePath("incompatible-game-tracking_output-with-audio-1.mp4");
  if (!QFile::copy(program_archive, incompatible_archive))
    return 1;
  hm::ui::HighlightsDialog incompatible_dialog(
      "incompatible-game", incompatible_dir, env, hm::ui::DiscoverArchives(incompatible_dir, "incompatible-game"));
  if (!settle(&incompatible_dialog, 30000))
    return 1;
  if (incompatible_dialog.findChild<QPushButton*>("highlightAddButton")->isEnabled() ||
      incompatible_dialog.findChild<QLineEdit*>("highlightBaseNameEdit")->isEnabled() ||
      !statusOf(&incompatible_dialog).contains("Unsupported highlights schema")) {
    std::cerr << "An unreadable highlight plan must block edits: " << statusOf(&incompatible_dialog).toStdString()
              << std::endl;
    return 1;
  }
  incompatible_dialog.findChild<QPushButton*>("highlightAddButton")->click();
  if (!incompatible_file.open(QIODevice::ReadOnly) || incompatible_file.readAll() != incompatible_plan) {
    std::cerr << "Editing an unreadable plan must not replace it" << std::endl;
    return 1;
  }
  incompatible_file.close();

  // An export that fails before writing its first part has nothing to retain,
  // so it must not strand a work directory in the game folder or offer one up
  // for inspection.
  const QString broken_dir = temporary.filePath("broken-game");
  if (!QDir().mkpath(broken_dir))
    return 1;
  if (!QFile::copy(program_archive, QDir(broken_dir).filePath("broken-game-tracking_output-with-audio-1.mp4")))
    return 1;
  QProcessEnvironment broken_env = env;
  broken_env.insert("HSTREAM_UI_FFMPEG", "hstream-highlights-no-such-ffmpeg");
  hm::ui::HighlightsDialog broken_dialog(
      "broken-game", broken_dir, broken_env, hm::ui::DiscoverArchives(broken_dir, "broken-game"));
  if (!settle(&broken_dialog, 30000))
    return 1;
  // The copy carries no sidecar, so this archive's timeline starts at zero.
  if (!addRange(&broken_dialog, "Doomed", "00:00:00.500", "00:00:02.500"))
    return 1;
  QFile::remove(QDir(broken_dir).filePath("broken-game-tracking_output-with-audio-1.mp4"));
  broken_dialog.findChild<QPushButton*>("highlightExportAllButton")->click();
  if (!settle(&broken_dialog, 30000))
    return 1;
  if (!statusOf(&broken_dialog).contains("Clip is outside its selected archive")) {
    std::cerr << "The missing archive was not rejected: " << statusOf(&broken_dialog).toStdString() << std::endl;
    return 1;
  }
  if (statusOf(&broken_dialog).contains("Work files retained") ||
      !QDir(QDir(broken_dir).filePath("_hockeymon"))
           .entryList({".highlights-export-*"}, QDir::Dirs | QDir::Hidden)
           .isEmpty()) {
    std::cerr << "A failed export with nothing written left a work directory behind: "
              << statusOf(&broken_dialog).toStdString() << std::endl;
    return 1;
  }

  // A game with nothing published must explain itself rather than crash.
  const QString empty_dir = temporary.filePath("empty-game");
  if (!QDir().mkpath(empty_dir))
    return 1;
  hm::ui::HighlightsDialog empty_dialog("empty-game", empty_dir, env, {});
  app.processEvents();
  if (empty_dialog.isBusy() ||
      !empty_dialog.findChild<QLabel*>("highlightArchiveDetail")->text().contains("No published archive") ||
      empty_dialog.findChild<QPushButton*>("highlightExportAllButton")->isEnabled()) {
    std::cerr << "A game with no archive must disable cutting and say why" << std::endl;
    return 1;
  }
  return 0;
}
