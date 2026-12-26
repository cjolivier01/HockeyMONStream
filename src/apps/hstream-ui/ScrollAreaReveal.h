#pragma once

#include <QtTest/qtest_widgets.h>
#include <QtCore/QPoint>
#include <QtWidgets/QApplication>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QScrollBar>

// For tests that drive a window as an operator does. Brings target fully into
// the viewport of the scroll area that holds it, a line at a time, with the
// vertical scroll bar's own Up and Down keys. steps, when given, counts the
// key presses. False when the page ends before the control is in view, or the
// control is taller than the viewport.
inline bool reveal_in_scroll_area(QScrollArea* area, QWidget* target, int* steps = nullptr) {
  if (!area || !target || !area->viewport()->isAncestorOf(target))
    return false;
  auto* bar = area->verticalScrollBar();
  for (int presses = 0; presses < 2000; ++presses) {
    const int top = target->mapTo(area->viewport(), QPoint(0, 0)).y();
    const bool above = top < 0;
    if (!above && top + target->height() <= area->viewport()->height())
      return true;
    const int before = bar->value();
    QTest::keyClick(bar, above ? Qt::Key_Up : Qt::Key_Down);
    QApplication::processEvents();
    if (steps)
      ++*steps;
    if (bar->value() == before)
      return false;
  }
  return false;
}
