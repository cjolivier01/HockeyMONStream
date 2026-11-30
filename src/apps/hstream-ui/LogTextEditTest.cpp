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
  log.setLineWrapMode(QPlainTextEdit::NoWrap);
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
  bounded.setLineWrapMode(QPlainTextEdit::NoWrap);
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
} // namespace

int main(int argc, char** argv) {
  QApplication app(argc, argv);
  try {
    streamWindows();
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
    std::cout << "Log tail, manual scroll, bounded history, resize, hidden updates and reset passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
