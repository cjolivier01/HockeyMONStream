#pragma once

#include <algorithm>

#include <QtTest/qtest_widgets.h>
#include <QtCore/QPoint>
#include <QtCore/QRect>
#include <QtGui/QRegion>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QStyle>
#include <QtWidgets/QStyleOptionButton>

// For tests that drive a window as an operator does.

// What an operator reads and presses of a check box: its indicator and its
// label. A form gives a check box a whole row of its page, and a page can be
// wider than the pane that scrolls it; the rest of the row is empty.
inline QRect checkbox_face(const QCheckBox* box) {
  QStyleOptionButton option;
  option.initFrom(box);
  option.text = box->text();
  const QRect indicator = box->style()->subElementRect(QStyle::SE_CheckBoxIndicator, &option, box);
  const QRect contents = box->style()->subElementRect(QStyle::SE_CheckBoxContents, &option, box);
  const QSize words(
      std::min(contents.width(), box->fontMetrics().size(Qt::TextShowMnemonic, box->text()).width()), contents.height());
  const QRect label = QStyle::alignedRect(box->layoutDirection(), Qt::AlignLeft | Qt::AlignVCenter, words, contents);
  return indicator.united(label).intersected(box->rect());
}

// Moves a scroll bar one line toward its start or toward its end with its own
// arrow keys. Up and Down move a vertical bar. A scroll bar inverts its
// controls, and Qt applies that to Left and Right too (Left moves a bar toward
// its end in Qt 6.4 and 6.10), so for a horizontal bar the key is whichever of
// the two moves it the right way. steps, when given, counts the key presses.
// False when the bar is at that end.
inline bool step_scroll_bar(QScrollBar* bar, bool toward_start, int* steps = nullptr) {
  const int before = bar->value();
  if (toward_start ? before <= bar->minimum() : before >= bar->maximum())
    return false;
  const auto press = [&](Qt::Key key) {
    QTest::keyClick(bar, key);
    QApplication::processEvents();
    if (steps)
      ++*steps;
    return bar->value();
  };
  const auto moved = [&](int value) { return toward_start ? value < before : value > before; };
  if (bar->orientation() == Qt::Vertical)
    return moved(press(toward_start ? Qt::Key_Up : Qt::Key_Down));
  const Qt::Key first = toward_start ? Qt::Key_Left : Qt::Key_Right;
  const Qt::Key other = toward_start ? Qt::Key_Right : Qt::Key_Left;
  const int value = press(first);
  if (moved(value))
    return true;
  // The first key runs the other way on this bar: undo its step, if it took one.
  if (value != before)
    press(other);
  return moved(press(other));
}

// Brings part, a rectangle of target, fully into the viewport of the scroll
// area that holds target, a line at a time with the scroll bars' own arrow
// keys, down the page first and then across it. steps, when given, counts the
// key presses. False when the page ends before the part is in view, or the
// part is larger than the viewport.
inline bool reveal_in_scroll_area(QScrollArea* area, QWidget* target, const QRect& part, int* steps = nullptr) {
  if (!area || !target || !area->viewport()->isAncestorOf(target))
    return false;
  const QRect view = area->viewport()->rect();
  if (part.width() > view.width() || part.height() > view.height())
    return false;
  for (int lines = 0; lines < 4000; ++lines) {
    const QRect place(target->mapTo(area->viewport(), part.topLeft()), part.size());
    if (place.top() < view.top() || place.bottom() > view.bottom()) {
      if (!step_scroll_bar(area->verticalScrollBar(), place.top() < view.top(), steps))
        return false;
    } else if (place.left() < view.left() || place.right() > view.right()) {
      if (!step_scroll_bar(area->horizontalScrollBar(), place.left() < view.left(), steps))
        return false;
    } else {
      return true;
    }
  }
  return false;
}

// The whole of target.
inline bool reveal_in_scroll_area(QScrollArea* area, QWidget* target, int* steps = nullptr) {
  return target && reveal_in_scroll_area(area, target, target->rect(), steps);
}

// Whether part of target is shown, whole and uncovered.
inline bool shown_whole(const QWidget* target, const QRect& part) {
  return target->isVisible() && QRegion(part).subtracted(target->visibleRegion()).isEmpty();
}
