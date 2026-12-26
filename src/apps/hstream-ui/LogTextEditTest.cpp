#include "src/apps/hstream-ui/LogTextEdit.h"

#include <QtWidgets/QApplication>

#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char* message) {
  if (!condition)
    throw std::runtime_error(message);
}
void pump() {
  QApplication::processEvents();
}
void follows(LogTextEdit& log, const char* step) {
  pump();
  require(log.verticalScrollBar()->maximum() > 0, "Fixture needs scrollable output");
  if (log.verticalScrollBar()->value() != log.verticalScrollBar()->maximum())
    throw std::runtime_error(std::string("Log lost newest output: ") + step);
}

QJsonObject window(const QByteArray& bytes, quint64 start = 0, const QString& source = "file-one") {
  return {
      {"source", source},
      {"start", QString::number(start)},
      {"end", QString::number(start + bytes.size())},
      {"text", QString::fromUtf8(bytes)}};
}

void streamWindows() {
  LogWindowTextEdit log(512 * 1024);
  log.setMaximumBlockCount(2300);
  log.resize(500, 180);
  log.show();
  const auto format = [](const QString& text, bool) { return text.toHtmlEscaped(); };
  const auto update = [&](const QJsonObject& chunk, const QString& attempt = "one") {
    log.updateWindow("job", attempt, chunk, "Waiting", format);
  };
  QByteArray bytes;
  for (int i = 0; i < 1300; ++i)
    bytes += QByteArray::number(i) + " repeated diagnostic " + QByteArray(43, 'x') + "\n";
  update(window(bytes.left(65536)));
  follows(log, "stream starts");
  auto selection = log.document()->find("30 repeated diagnostic");
  require(selection.hasSelection(), "Fixture needs earlier text");
  log.setTextCursor(selection);
  log.verticalScrollBar()->setValue(20);
  const auto before = log.cursorForPosition({2, 2}).block().text();
  update(window(bytes.right(65536), bytes.size() - 65536));
  pump();
  require(log.toPlainText() == QString::fromUtf8(bytes), "An overlapping 64 KiB window lost or repeated bytes");
  require(
      log.textCursor().selectedText() == "30 repeated diagnostic" &&
          log.cursorForPosition({2, 2}).block().text() == before,
      "A moving byte window changed the reader's selection or position");
  update({});
  update({{"source", "bad-file"}, {"start", "0"}, {"end", "3"}, {"text", "wrong size"}});
  require(
      log.textCursor().selectedText() == "30 repeated diagnostic" && log.toPlainText() == QString::fromUtf8(bytes),
      "A missing or incomplete status erased the last verified log");
  log.clearWindow();
  update(window(bytes.right(65536), bytes.size() - 65536));
  require(log.toPlainText().isEmpty(), "Clear replayed the same byte window");
  const QByteArray repeat = bytes.mid(bytes.indexOf('\n') + 1, 20);
  auto tail = bytes.right(1000) + repeat;
  update(window(tail, bytes.size() - 1000));
  update(window(tail, bytes.size() - 1000));
  require(log.toPlainText() == QString::fromUtf8(repeat), "Clear failed when new output repeated earlier text");
  const auto offset = bytes.size() + repeat.size();
  const QByteArray utf8 = QString::fromUtf8("é🏒\r").toUtf8();
  update(window(repeat + utf8, bytes.size()));
  update(window(utf8 + "\nnext", offset));
  require(
      log.toPlainText() == QString::fromUtf8(repeat + utf8.left(utf8.size() - 1) + "\nnext"),
      "UTF-8 offsets or a split CRLF changed the displayed log");
  update(window("after a gap", offset + utf8.size() + 11));
  require(log.toPlainText().endsWith("[6 log bytes skipped]\nafter a gap"), "A disjoint window joined unrelated bytes");
  update(window("replacement", 0, "file-two"));
  require(log.toPlainText() == "replacement", "Replacing the log source retained the previous file");
  update({}, "");
  require(log.toPlainText() == "replacement", "Incomplete terminal status erased the current attempt");
  update({}, "two");
  require(log.toPlainText().isEmpty() && log.placeholderText() == "Waiting", "New attempt retained old output");
  update(window("new", 0, "file-two"), "two");
  log.updateWindow("different-job", {}, {}, "Waiting", format);
  require(log.toPlainText().isEmpty(), "Switching workflows retained previous output");

  log.setMaximumBlockCount(60);
  QByteArray initial;
  for (int i = 0; i < 55; ++i)
    initial += "line " + QByteArray::number(i) + "\n";
  update(window(initial));
  follows(log, "new attempt");
  selection = log.document()->find("line 28");
  log.setTextCursor(selection);
  log.verticalScrollBar()->setValue(20);
  const auto reading = log.cursorForPosition({2, 2}).block().text();
  update(window(QByteArray("another line\n").repeated(12), initial.size()));
  pump();
  require(
      log.textCursor().selectedText() == "line 28" && log.cursorForPosition({2, 2}).block().text() == reading,
      "Trimming leading blocks moved the reader off retained output");
  log.verticalScrollBar()->setValue(log.verticalScrollBar()->maximum());
  update(window("final", initial.size() + 12 * QByteArray("another line\n").size()));
  follows(log, "trimmed streaming buffer");

  LogWindowTextEdit bounded(256);
  const QByteArray giant(160, 'a');
  bounded.updateWindow("job", "one", window(giant), {}, format);
  selection = bounded.textCursor();
  selection.setPosition(125);
  selection.setPosition(138, QTextCursor::KeepAnchor);
  bounded.setTextCursor(selection);
  bounded.updateWindow("job", "one", window(QByteArray(160, 'b'), 160), {}, format);
  require(
      bounded.toPlainText() == QString(96, 'a') + QString(160, 'b') &&
          bounded.textCursor().selectedText() == QString(13, 'a'),
      "A giant partial line exceeded the cap or lost a retained selection");
  bounded.updateWindow("job", "one", window("\nsecond line", 320), {}, format);
  require(
      bounded.toPlainText().size() <= 256 && bounded.toPlainText().endsWith("second line"),
      "The total retained character count exceeds its cap");
}

// Only the reader moves a log sideways. Output, a selection put back after an
// update, showing and resizing leave it at the left edge, or where they put it
// while the lines in view reach that far, and a different source starts at the
// left edge.
void sideways() {
  const QString wide = QString(400, 'x') + " end";
  const auto at = [](QAbstractScrollArea& log, int position, const char* step) {
    pump();
    require(log.horizontalScrollBar()->maximum() > 60, "Fixture needs output wider than its view");
    if (log.horizontalScrollBar()->value() != position)
      throw std::runtime_error(std::string("Log moved sideways: ") + step);
  };

  // Qt scrolls a text view to its cursor when it first appears. The cursor is at
  // the end of the last line, and the last line here is wider than the view. The
  // view is made shorter before it appears, so only that scroll shows the last line.
  RichLogTextEdit rich;
  rich.setReadOnly(true);
  rich.document()->setMaximumBlockCount(60);
  rich.resize(500, 400);
  for (int line = 0; line < 80; ++line)
    rich.append(QString("Startup output %1").arg(line));
  rich.append("Startup command " + wide);
  rich.resize(500, 180);
  rich.show();
  at(rich, 0, "a rich log is first shown");
  require(
      rich.verticalScrollBar()->maximum() > 0 && rich.cursorRect().top() >= 0 &&
          rich.cursorRect().bottom() <= rich.viewport()->height(),
      "A rich log did not open at its newest output");
  rich.horizontalScrollBar()->setValue(50);
  rich.hide();
  rich.show();
  at(rich, 50, "a rich log is shown again after the reader scrolled sideways");

  LogTextEdit log;
  log.setReadOnly(true);
  log.setMaximumBlockCount(100);
  log.resize(500, 180);
  for (int line = 0; line < 150; ++line)
    log.appendLogText(QString("Hidden output %1 ").arg(line) + wide);
  log.show();
  at(log, 0, "first show");
  log.appendLogText("Shown output " + wide);
  at(log, 0, "append");
  log.resize(400, 140);
  at(log, 0, "resize");
  QString snapshot;
  for (int line = 0; line < 150; ++line)
    snapshot += QString("Snapshot %1 ").arg(line) + wide + "\n";
  log.setLogText(snapshot, "first");
  log.horizontalScrollBar()->setValue(50);
  // An append forgets the last snapshot, so the snapshot that extends it comes first.
  log.setLogText(snapshot + "Extended " + wide, "first");
  at(log, 50, "extended snapshot after the reader scrolled sideways");
  log.setLogText("Replaced " + wide + "\n" + snapshot, "first");
  at(log, 50, "replaced snapshot after the reader scrolled sideways");
  log.appendLogText("While reading the end of a line " + wide);
  at(log, 50, "append after the reader scrolled sideways");
  log.hide();
  log.appendLogText("Hidden while reading " + wide);
  log.show();
  at(log, 50, "show after the reader scrolled sideways");
  log.setLogText(snapshot, "second");
  at(log, 0, "a different source");

  LogWindowTextEdit stream(512 * 1024);
  stream.resize(500, 180);
  stream.show();
  const auto format = [](const QString& text, bool) { return text.toHtmlEscaped(); };
  quint64 end = 0;
  const auto feed = [&](const QString& text) {
    const QByteArray bytes = text.toUtf8();
    stream.updateWindow("job", "one", window(bytes, end), "Waiting", format);
    end += bytes.size();
  };
  for (int line = 0; line < 40; ++line)
    feed(QString("Stream output %1 ").arg(line) + wide + "\n");
  at(stream, 0, "stream");
  // The reader scrolls right to select the end of a line and comes back. Each
  // update puts that selection back, and Qt scrolls to a selection it is given.
  stream.setTextCursor(stream.document()->find("end"));
  require(stream.horizontalScrollBar()->value() > 0, "Fixture needs a selection out of view");
  stream.horizontalScrollBar()->setValue(0);
  feed("Stream output with a selection " + wide + "\n");
  at(stream, 0, "stream update with a selection out of view");
  require(stream.textCursor().selectedText() == "end", "A stream update lost the reader's selection");
  stream.horizontalScrollBar()->setValue(50);
  feed("Stream output while reading the end of a line " + wide + "\n");
  at(stream, 50, "stream update after the reader scrolled sideways");

  // Qt measures a QPlainTextEdit's lines as it draws them and sizes the sideways
  // range from those. A new width or a replaced text starts that over from the
  // newest lines, which are short here. The reader is at the one wide line, away
  // from the tail and halfway along it.
  QString mixed_text;
  for (int line = 0; line < 30; ++line)
    mixed_text += QString("Short line %1\n").arg(line);
  mixed_text += "The one wide line " + wide + "\n";
  for (int line = 0; line < 30; ++line)
    mixed_text += QString("Short line after %1\n").arg(line);
  const auto reading = [](QPlainTextEdit& view, int position, const char* step) {
    pump();
    if (view.horizontalScrollBar()->value() != position ||
        !view.cursorForPosition({2, 2}).block().text().startsWith("The one wide line"))
      throw std::runtime_error(std::string("Log left the line the reader was on: ") + step);
  };
  LogTextEdit mixed;
  mixed.setReadOnly(true);
  mixed.resize(500, 180);
  mixed.setLogText(mixed_text, "mixed");
  mixed.show();
  pump();
  mixed.verticalScrollBar()->setValue(30);
  const int range = mixed.horizontalScrollBar()->maximum();
  const int halfway = range / 2;
  require(halfway > 200, "Fixture needs a line much wider than its view");
  mixed.horizontalScrollBar()->setValue(halfway);
  reading(mixed, halfway, "fixture");
  mixed.resize(600, 180);
  reading(mixed, halfway, "a wider view");
  require(mixed.horizontalScrollBar()->maximum() == range - 100, "A wider view left a range that is not the text's");
  mixed.resize(450, 180);
  reading(mixed, halfway, "a narrower view");
  require(mixed.horizontalScrollBar()->maximum() == range + 50, "A narrower view left a range that is not the text's");
  mixed.hide();
  mixed.resize(600, 180);
  mixed.show();
  reading(mixed, halfway, "shown again wider");
  // A view wide enough for the wide line has no sideways range. The log is then
  // at its left edge, and stays there when the view is narrow again.
  mixed.resize(mixed.horizontalScrollBar()->maximum() + mixed.width() + 200, 180);
  pump();
  require(
      mixed.horizontalScrollBar()->value() == 0 && mixed.horizontalScrollBar()->minimum() == 0 &&
          mixed.horizontalScrollBar()->maximum() == 0,
      "A view wide enough for every line kept a sideways position");
  mixed.resize(500, 180);
  pump();
  require(mixed.horizontalScrollBar()->value() == 0, "A narrower view moved the log away from its left edge");
  // A replaced text, read from its top, where the wide line is the second in view.
  const QString top = "Short line above\nThe one wide line " + wide + "\n";
  mixed.setLogText(top + mixed_text, "mixed");
  mixed.verticalScrollBar()->setValue(0);
  pump();
  require(mixed.horizontalScrollBar()->maximum() >= halfway, "Fixture needs the wide line in view");
  mixed.horizontalScrollBar()->setValue(halfway);
  mixed.setLogText(top + "Short line between\n" + mixed_text, "mixed");
  pump();
  require(
      mixed.horizontalScrollBar()->value() == halfway &&
          mixed.cursorForPosition({2, 2}).block().text() == "Short line above",
      "A replaced snapshot left the place the reader was at");

  LogWindowTextEdit mixed_stream(512 * 1024);
  mixed_stream.resize(500, 180);
  mixed_stream.show();
  mixed_stream.updateWindow("job", "one", window(mixed_text.toUtf8()), "Waiting", format);
  pump();
  mixed_stream.verticalScrollBar()->setValue(30);
  mixed_stream.horizontalScrollBar()->setValue(halfway);
  reading(mixed_stream, halfway, "stream fixture");
  mixed_stream.resize(600, 180);
  reading(mixed_stream, halfway, "a wider stream view");
}
} // namespace

int main(int argc, char** argv) {
  QApplication app(argc, argv);
  try {
    // No log view wraps its lines. Both classes turn wrapping off themselves:
    // none of the logs below asks for it.
    require(
        LogTextEdit().lineWrapMode() == QPlainTextEdit::NoWrap &&
            LogWindowTextEdit(1024).lineWrapMode() == QPlainTextEdit::NoWrap &&
            RichLogTextEdit().lineWrapMode() == QTextEdit::NoWrap,
        "A log view wraps its lines");
    streamWindows();
    sideways();
    LogTextEdit log;
    log.setReadOnly(true);
    log.setMaximumBlockCount(100);
    log.resize(500, 180);
    QString text;
    for (int line = 0; line < 150; ++line)
      text += QString("Output %1\n").arg(line);
    log.setLogText(text, "first");
    log.show();
    follows(log, "initial show");
    QTextCursor selection(log.document());
    selection.setPosition(10);
    selection.setPosition(20, QTextCursor::KeepAnchor);
    log.setTextCursor(selection);
    const QString selected_text = selection.selectedText();
    require(!selected_text.isEmpty(), "Fixture needs a selection");
    log.setLogText(text, "first");
    require(log.textCursor().selectedText() == selected_text, "Unchanged bounded log erased selection");
    log.resize(400, 140);
    pump();
    log.setLogText(text, "first");
    require(log.textCursor().selectedText() == selected_text, "Unchanged poll after resize erased selection");
    log.hide();
    log.show();
    pump();
    log.setLogText(text, "first");
    require(log.textCursor().selectedText() == selected_text, "Unchanged poll after showing erased selection");
    log.verticalScrollBar()->setValue(log.verticalScrollBar()->maximum());
    for (int line = 0; line < 200; ++line)
      log.appendLogText(QString("New output %1").arg(line));
    follows(log, "cap");
    require(log.document()->blockCount() == 100, "Log history is no longer bounded");
    const int near_tail = log.verticalScrollBar()->maximum() - 1;
    log.verticalScrollBar()->setValue(near_tail);
    log.appendLogText("One line back is still reading history");
    pump();
    require(log.verticalScrollBar()->value() == near_tail, "Appending ignored a one-line manual scroll");
    log.verticalScrollBar()->setValue(20);
    log.appendLogText("While reading history");
    pump();
    require(log.verticalScrollBar()->value() == 20, "Appending moved the reader");
    log.setLogText(text, "first");
    pump();
    require(log.verticalScrollBar()->value() == 20, "Replacing a bounded snapshot moved the reader");
    log.verticalScrollBar()->setValue(log.verticalScrollBar()->maximum());
    log.appendLogText("Resumed");
    follows(log, "resume");
    log.resize(250, 100);
    follows(log, "resize");
    log.hide();
    log.appendLogText(QString("Hidden output\n").repeated(100));
    log.show();
    follows(log, "hidden-follow");
    log.verticalScrollBar()->setValue(20);
    log.hide();
    log.appendLogText("Hidden while reading");
    log.show();
    pump();
    require(log.verticalScrollBar()->value() == 20, "Hiding the log lost the reader's position");
    log.setLogText(text, "second");
    follows(log, "source");
    log.editLog([&] { log.clear(); }, true);
    log.appendLogText(text);
    follows(log, "clear");
    const QString crlf = "first\r\nsecond\r\nthird\r\n";
    log.setLogText(crlf, "crlf");
    selection = QTextCursor(log.document());
    selection.setPosition(1);
    selection.setPosition(4, QTextCursor::KeepAnchor);
    log.setTextCursor(selection);
    log.setLogText(crlf, "crlf");
    require(log.textCursor().selectedText() == "irs", "Unchanged CRLF snapshot erased selection");
    log.setLogText(crlf + "fourth\r", "crlf");
    log.setLogText(crlf + "fourth\r\nfifth", "crlf");
    require(log.toPlainText() == "first\nsecond\nthird\nfourth\nfifth", "Split CRLF append duplicated a line");
    log.editLog([&] { log.clear(); }, true);
    log.setLogText(crlf, "crlf");
    require(log.toPlainText() == "first\nsecond\nthird\n", "Clearing retained a stale snapshot cache");
    std::cout << "Log tail, manual and sideways scroll, bounded history, resize, hidden updates and reset passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
