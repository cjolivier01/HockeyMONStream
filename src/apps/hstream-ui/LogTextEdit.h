#pragma once

#include <QtCore/QJsonObject>
#include <QtCore/QScopedValueRollback>
#include <QtGui/QAbstractTextDocumentLayout>
#include <QtGui/QTextBlock>
#include <QtGui/QTextCursor>
#include <QtGui/QTextDocumentFragment>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QTextEdit>

#include <algorithm>
#include <functional>
#include <optional>
#include <utility>

// No log view wraps its lines: a line wider than the view gives the log a
// sideways range, as in the main runtime log, and the two classes here turn
// wrapping off themselves so that a dialog's log cannot forget to.
//
// The main runtime log and the Highlights log are rich text. Qt scrolls a
// QTextEdit to its editing cursor the first time it is shown, and a log's
// cursor has travelled with the appended text to the end of the last line.
// Going down to the newest line is wanted. Going sideways to the end of a line
// wider than the view is not: only the reader moves a log sideways.
class RichLogTextEdit : public QTextEdit {
 public:
  explicit RichLogTextEdit(QWidget* parent = nullptr) : QTextEdit(parent) {
    setLineWrapMode(QTextEdit::NoWrap);
  }

 protected:
  void showEvent(QShowEvent* event) override {
    const int horizontal = horizontalScrollBar()->value();
    QTextEdit::showEvent(event);
    horizontalScrollBar()->setValue(horizontal);
  }
};

// Match the main runtime log: follow new output until the reader scrolls away,
// then resume only when they return to the tail. Document edits are not scrolling.
class LogTextEdit : public QPlainTextEdit {
 public:
  explicit LogTextEdit(QWidget* parent = nullptr) : QPlainTextEdit(parent) {
    setLineWrapMode(QPlainTextEdit::NoWrap);
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int value) {
      if (!updating_)
        follows_tail_ = value == verticalScrollBar()->maximum();
    });
    connect(verticalScrollBar(), &QScrollBar::rangeChanged, this, [this] {
      if (!updating_)
        scrollToTail();
    });
  }

  void editLog(const std::function<void()>& edit, bool reset = false) {
    snapshot_.reset();
    preserveViewport(edit, reset);
  }

  using FormatLine = std::function<QString(const QString&, bool)>;
  void setLogText(QString text, const QString& source, const FormatLine& format = {}) {
    text.replace("\r\n", "\n");
    text.replace('\r', '\n');
    const bool reset = source != source_;
    source_ = source;
    // The document normalizes text and may trim leading blocks. Compare the
    // supplied snapshots so neither operation turns an unchanged poll into a reset.
    const bool dark = format && palette().color(QPalette::Base).lightness() < 128;
    const bool reformat = dark != formatted_dark_ || bool(format) != bool(last_line_format_);
    if (!format)
      last_line_format_ = {};
    formatted_dark_ = dark;
    if (!reset && !reformat && snapshot_ && text == *snapshot_)
      return;
    const qsizetype prefix = !reset && !reformat && snapshot_ && text.startsWith(*snapshot_) ? snapshot_->size() : -1;
    editLog(
        [&] {
          if (format) {
            auto renderer = prefix >= 0 ? last_line_format_ : format;
            QTextCursor cursor(document());
            qsizetype start = 0;
            if (prefix >= 0) {
              // A poll can extend an incomplete line, changing its severity or ANSI style.
              start = prefix ? text.lastIndexOf('\n', prefix - 1) + 1 : 0;
              cursor.movePosition(QTextCursor::End);
              cursor.movePosition(QTextCursor::StartOfBlock, QTextCursor::KeepAnchor);
            } else {
              cursor.select(QTextCursor::Document);
            }
            cursor.beginEditBlock();
            cursor.removeSelectedText();
            cursor.setCharFormat(QTextCharFormat());
            if (prefix < 0 && maximumBlockCount() > 0 && text.count('\n') >= maximumBlockCount()) {
              // Skip history the document would immediately discard on a full refresh.
              start = text.lastIndexOf('\n');
              for (int block = 1; block < maximumBlockCount(); ++block)
                start = text.lastIndexOf('\n', start - 1);
              ++start;
              renderer(text.left(start), false);
            }
            for (;;) {
              const auto end = text.indexOf('\n', start);
              if (end < 0)
                last_line_format_ = renderer;
              cursor.insertHtml(renderer(text.mid(start, end < 0 ? -1 : end - start), true));
              if (end < 0)
                break;
              cursor.insertBlock();
              cursor.setCharFormat(QTextCharFormat());
              start = end + 1;
            }
            cursor.endEditBlock();
          } else if (prefix >= 0) {
            QTextCursor cursor(document());
            cursor.movePosition(QTextCursor::End);
            cursor.insertText(text.mid(prefix));
          } else {
            setPlainText(text);
          }
        },
        reset);
    snapshot_ = std::move(text);
  }

  void appendLogText(const QString& text) {
    editLog([&] { appendPlainText(text); });
  }

 protected:
  void showEvent(QShowEvent* event) override {
    // Showing an editor can scroll its editing cursor into view. That cursor
    // is unrelated to the reader's viewport, especially after hidden appends.
    preserveViewport([&] { QPlainTextEdit::showEvent(event); });
  }

  void resizeEvent(QResizeEvent* event) override {
    preserveViewport([&] { QPlainTextEdit::resizeEvent(event); });
  }

  void preserveViewport(const std::function<void()>& change, bool reset = false, bool trackBlock = false) {
    const int vertical = verticalScrollBar()->value();
    const int horizontal = horizontalScrollBar()->value();
    QTextCursor reader;
    int withinBlock = 0;
    if (trackBlock && !reset && !follows_tail_) {
      reader = QTextCursor(firstVisibleBlock());
      reader.setKeepPositionOnInsert(true);
      withinBlock = vertical - reader.block().firstLineNumber();
    }
    QScopedValueRollback<bool> guard(updating_, true);
    if (reset)
      follows_tail_ = true;
    change();
    const int restore = reader.isNull() ? vertical : reader.block().firstLineNumber() + withinBlock;
    verticalScrollBar()->setValue(follows_tail_ ? verticalScrollBar()->maximum() : restore);
    restoreSideways(reset ? 0 : horizontal);
  }

 private:
  // Qt measures the lines of a QPlainTextEdit as it draws them and sizes the
  // sideways range from the lines measured so far. A new width or a replaced
  // text starts that over from the newest lines, so the range can stop short of
  // a position the lines in view still reach. Measure those lines first, and
  // give the bar the range Qt gives it from what is measured.
  void restoreSideways(int position) {
    QScrollBar* bar = horizontalScrollBar();
    if (position > bar->maximum()) {
      const int bottom = viewport()->height();
      for (QTextBlock block = firstVisibleBlock(); block.isValid(); block = block.next())
        if (blockBoundingGeometry(block).translated(contentOffset()).top() > bottom)
          break;
      bar->setRange(0, int(document()->documentLayout()->documentSize().width()) - viewport()->width());
    }
    bar->setValue(position);
  }

  void scrollToTail() {
    if (!follows_tail_)
      return;
    QScopedValueRollback<bool> guard(updating_, true);
    verticalScrollBar()->setValue(verticalScrollBar()->maximum());
  }

  bool follows_tail_{true};
  bool updating_{false};
  QString source_;
  FormatLine last_line_format_;
  bool formatted_dark_ = false;
  std::optional<QString> snapshot_;
};

// The controller returns overlapping byte ranges from one attempt's processing log.
class LogWindowTextEdit : public LogTextEdit {
 public:
  explicit LogWindowTextEdit(int maximumCharacters) : maximumCharacters_(maximumCharacters) {}

  void resetWindow() {
    workflow_.clear();
    attempt_.clear();
    source_.clear();
    end_ = 0;
    clearWindow();
  }

  void clearWindow() {
    // The byte cursor survives Clear, so the next poll cannot replay old output.
    partial_.clear();
    partialFormat_ = {};
    setPlaceholderText({});
    editLog([&] { clear(); }, true);
  }

  void updateWindow(
      const QString& workflow,
      const QString& attempt,
      const QJsonObject& window,
      const QString& waiting,
      const FormatLine& format = {}) {
    if (workflow != workflow_ || (!attempt.isEmpty() && attempt != attempt_)) {
      resetWindow();
      workflow_ = workflow;
      attempt_ = attempt;
    }
    if (source_.isEmpty())
      setPlaceholderText(waiting);
    const auto source = window.value("source").toString();
    bool validStart = false, validEnd = false;
    const auto start = window.value("start").toString().toULongLong(&validStart);
    const auto end = window.value("end").toString().toULongLong(&validEnd);
    if (attempt.isEmpty() || source.isEmpty() || !validStart || !validEnd || end < start ||
        !window.value("text").isString())
      return;
    const bool reset = source != source_;
    if (!reset && end <= end_)
      return;
    const auto bytes = window.value("text").toString().toUtf8();
    if (end - start != static_cast<quint64>(bytes.size()))
      return;
    const bool gap = !reset && start > end_;
    const auto overlap = !reset && start < end_ ? static_cast<qsizetype>(end_ - start) : 0;
    QString added = QString::fromUtf8(bytes.constData() + overlap, bytes.size() - overlap);
    if (reset) {
      clearWindow();
      endedWithCR_ = false;
    }
    if (!gap && endedWithCR_ && added.startsWith('\n'))
      added.remove(0, 1);
    endedWithCR_ = bytes.endsWith('\r');
    added.replace("\r\n", "\n").replace('\r', '\n');
    if (gap) {
      added.prepend(QString("\n[%1 log bytes skipped]\n").arg(start - end_));
      partialFormat_ = {};
    }
    source_ = source;
    end_ = end;
    setPlaceholderText({});
    if (!added.isEmpty())
      appendWindowText(added, format);
  }

 private:
  void appendWindowText(const QString& added, const FormatLine& format) {
    // Reformat only the unfinished line so a split ANSI sequence or severity is
    // rendered exactly as it would be in a complete line.
    const QString text = partial_ + added;
    auto renderer = partialFormat_ ? partialFormat_ : format;
    preserveViewport(
        [&] {
          QTextCursor out(document());
          out.movePosition(QTextCursor::End);
          out.movePosition(QTextCursor::StartOfBlock);
          const int oldStart = out.position();
          const auto selection = textCursor();
          const bool selectedText = selection.hasSelection();
          const int anchorOffset = selection.anchor() - oldStart, positionOffset = selection.position() - oldStart;
          out.beginEditBlock();
          out.movePosition(QTextCursor::End, QTextCursor::KeepAnchor);
          out.removeSelectedText();
          int firstLineTrim = 0;
          qsizetype start = 0;
          for (;;) {
            const auto newline = text.indexOf('\n', start);
            auto line = text.mid(start, newline < 0 ? -1 : newline - start);
            // A newline-free producer can run indefinitely. Bound even the raw
            // partial line to one 64 KiB protocol window before formatting it.
            const int limit = std::min(maximumCharacters_, 65536);
            if (line.size() > limit) {
              qsizetype trim = line.size() - limit;
              if (line.at(trim).isLowSurrogate())
                ++trim;
              const auto prefix = line.left(trim);
              if (renderer && !start && selectedText) {
                firstLineTrim = QTextDocumentFragment::fromHtml(renderer(prefix, true)).toPlainText().size();
              } else {
                if (renderer)
                  renderer(prefix, false);
                if (!start)
                  firstLineTrim = trim;
              }
              line.remove(0, trim);
            }
            if (newline < 0) {
              partial_ = line;
              partialFormat_ = renderer;
            }
            out.setCharFormat({});
            if (renderer)
              out.insertHtml(renderer(line, true));
            else
              out.insertText(line);
            if (newline < 0)
              break;
            out.insertBlock();
            start = newline + 1;
          }
          out.endEditBlock();
          if (selectedText) {
            const int firstBlock = document()->blockCount() - 1 - text.count('\n');
            const auto restored = [&](int offset) {
              if (firstBlock < 0)
                return 0;
              const auto block = document()->findBlockByNumber(firstBlock);
              if (offset < 0)
                return std::max(0, block.position() + offset);
              return block.position() + std::clamp(offset - firstLineTrim, 0, block.length() - 1);
            };
            QTextCursor selected(document());
            selected.setPosition(restored(anchorOffset));
            selected.setPosition(restored(positionOffset), QTextCursor::KeepAnchor);
            setTextCursor(selected);
          }
          const int overflow = document()->characterCount() - 1 - maximumCharacters_;
          if (overflow > 0) {
            const auto next = document()->findBlock(overflow).next();
            QTextCursor prefix(document());
            prefix.setPosition(next.isValid() ? next.position() : overflow, QTextCursor::KeepAnchor);
            prefix.removeSelectedText();
          }
        },
        false,
        true);
  }

  const int maximumCharacters_;
  QString workflow_, attempt_, source_, partial_;
  quint64 end_{0};
  bool endedWithCR_{false};
  FormatLine partialFormat_;
};
