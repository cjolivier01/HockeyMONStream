#include "src/apps/hstream-ui/ScoreboardLayoutDialog.h"
#include "hstream/src/libs/media/TestMp4.h"
#include "src/apps/hstream-ui/ValueControlWheel.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>
#include <QtGui/QKeyEvent>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtTest/QTest>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QToolButton>

#include <functional>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace {
void check(bool value, QString message) {
  if (!value)
    throw std::runtime_error(message.toStdString());
}
template <class T>
T* widget(ScoreboardLayoutDialog& dialog, const char* name) {
  auto* w = dialog.findChild<T*>(name);
  check(w != nullptr, name);
  return w;
}
void waitFor(ScoreboardLayoutDialog& dialog, const QString& text) {
  auto* readings = widget<QPlainTextEdit>(dialog, "layoutReadings");
  QElapsedTimer elapsed;
  elapsed.start();
  while (!readings->toPlainText().contains(text) && elapsed.elapsed() < 12000)
    QTest::qWait(20);
  check(
      readings->toPlainText().contains(text),
      "Unexpected reading: " + readings->toPlainText() + " " + widget<QLabel>(dialog, "layoutStatus")->text());
}
void makeBoard(const QString& path, bool lit) {
  QImage image(110, 58, QImage::Format_RGB32);
  image.fill(QColor(10, 10, 10));
  if (lit) {
    QPainter p(&image);
    p.setPen(QPen(QColor(245, 150, 25), 3));
    p.translate(5, 5);
    for (const auto& line :
         {QLine(4, 3, 19, 3),
          QLine(20, 6, 20, 18),
          QLine(20, 25, 20, 38),
          QLine(4, 40, 19, 40),
          QLine(3, 25, 3, 38),
          QLine(3, 6, 3, 18),
          QLine(4, 22, 19, 22)})
      p.drawLine(line);
  }
  check(image.save(path), "Unable to save fixture");
}
QPoint canvasPoint(QWidget* canvas, QPoint p) {
  QSizeF scaled(110, 58);
  scaled.scale(canvas->rect().adjusted(8, 8, -8, -8).size(), Qt::KeepAspectRatio);
  return {
      qRound((canvas->width() - scaled.width()) / 2 + (p.x() + .5) * scaled.width() / 110),
      qRound((canvas->height() - scaled.height()) / 2 + (p.y() + .5) * scaled.height() / 58)};
}
void mouse(QWidget* canvas, QEvent::Type event, QPoint pos, Qt::KeyboardModifiers modifiers = {}) {
  const auto button = event == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
  const auto buttons = event == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton;
  QMouseEvent input(event, pos, canvas->mapToGlobal(pos), button, buttons, modifiers);
  QApplication::sendEvent(canvas, &input);
}
void drag(QWidget* canvas, QPoint start, QPoint end, Qt::KeyboardModifiers modifiers = {}) {
  mouse(canvas, QEvent::MouseButtonPress, start, modifiers);
  mouse(canvas, QEvent::MouseMove, end, modifiers);
  mouse(canvas, QEvent::MouseButtonRelease, end, modifiers);
}
void key(QWidget* target, Qt::Key code, bool repeat = false) {
  QKeyEvent press(QEvent::KeyPress, code, Qt::NoModifier, {}, repeat);
  QApplication::sendEvent(target, &press);
  QKeyEvent release(QEvent::KeyRelease, code, Qt::NoModifier, {}, repeat);
  QApplication::sendEvent(target, &release);
}
// A wheel over a value control, as a trackpad's pixels and as one notch of a mouse wheel. A spin box and a combo
// box step by the angle and take no notice of pixels, so only the notch can change one. Either form has to leave
// the control as it was and scroll the pane.
void checkWheelScrollsPane(
    QWidget* control,
    QScrollBar* bar,
    const std::function<bool()>& unchanged,
    const QString& message) {
  for (const auto& [pixels, angle] : {std::pair{QPoint(0, -30), QPoint()}, std::pair{QPoint(), QPoint(0, -120)}}) {
    bar->setValue(bar->minimum());
    QWheelEvent wheel(
        QPointF(1, 1), QPointF(1, 1), pixels, angle, Qt::NoButton, Qt::NoModifier, Qt::ScrollUpdate, false);
    QApplication::sendEvent(control, &wheel);
    check(unchanged() && bar->value() > bar->minimum(), message + (angle.isNull() ? " (pixels)" : " (one notch)"));
  }
}
void checkLayoutReload(const QString& helper) {
  QTemporaryDir installed, external;
  check(installed.isValid() && external.isValid(), "Cannot create layout directories");
  const auto arena = installed.filePath("arena.json"), added = installed.filePath("new.json");
  const auto custom = external.filePath("custom.json");
  auto writeProfile = [](const QString& path, int x) {
    QFile file(path);
    const auto bytes = QString(R"({"schema":"hstream-scoreboard-layout-v1","name":"Arena %1","size":[80,50],)"
                               R"("fields":{"period":{"number":{"digits":[[%1,5,24,44]]}}}})").arg(x).toUtf8();
    check(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(), "Cannot write " + path);
  };
  writeProfile(arena, 1);
  writeProfile(custom, 2);
  ScoreboardLayoutDialog editor(helper, installed.path(), custom, {}, {}, {});
  const auto library = widget<QComboBox>(editor, "layoutLibrary");
  const auto name = widget<QLineEdit>(editor, "layoutName");
  const auto cell = widget<QComboBox>(editor, "layoutCell");
  const auto reload = widget<QPushButton>(editor, "layoutReload");
  writeProfile(custom, 3);
  writeProfile(arena, 4);
  writeProfile(added, 5);
  reload->click();
  check(editor.libraryChanged() && library->currentData() == custom && cell->currentText().contains("(3, 5)") &&
            library->itemText(library->findData("arena")) == "Arena 4 (installed)" && library->findData("new") >= 0,
        "Reload lost the absolute selection or kept outdated installed layouts");
  check(QFile::remove(custom), "Cannot remove selected custom layout");
  reload->click();
  check(library->findData(custom) < 0 && library->currentData() == "arena" &&
            cell->currentText().contains("(4, 5)") && widget<QLabel>(editor, "layoutStatus")->text().contains("unavailable"),
        "Reload retained boxes from a deleted selection");
  widget<QPushButton>(editor, "layoutClone")->click();
  name->setText("Unsaved clone");
  check(QFile::remove(arena) && QFile::remove(added), "Cannot remove installed layouts");
  auto answer = [&](QMessageBox::StandardButton choice) {
    QTimer::singleShot(0, &editor, [choice] {
      auto* question = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
      if (question)
        question->button(choice)->click();
    });
    reload->click();
  };
  answer(QMessageBox::Cancel);
  check(name->text() == "Unsaved clone" && cell->currentText().contains("(4, 5)") && library->count() == 2,
        "Canceling Reload discarded the layout draft");
  answer(QMessageBox::Discard);
  check(library->count() == 0 && name->text().isEmpty() && !name->isReadOnly(),
        "Reload kept stale choices after the last installed layout was removed");
}
void checkInteractiveEditing(const QString& helper, const QString& installed, const QString& image) {
  ScoreboardLayoutDialog editor(helper, installed, "managed:home-arena", {}, {}, {});
  editor.addBoardImages({image});
  editor.show();
  editor.activateWindow();
  QTest::qWait(20);
  auto* canvas = widget<QWidget>(editor, "scoreboardLayoutCanvas");
  auto* field = widget<QComboBox>(editor, "layoutField");
  auto* cell = widget<QComboBox>(editor, "layoutCell");
  const auto coords = [&] {
    QList<int> result;
    for (const auto* label : {"X", "Y", "Width", "Height"})
      for (auto* spin : editor.findChildren<QSpinBox*>())
        if (spin->accessibleName() == label)
          result.push_back(spin->value());
    return result;
  };
  const auto point = [&](int x, int y) { return canvasPoint(canvas, {x, y}); };
  const auto click = [&](int x, int y) { drag(canvas, point(x, y), point(x, y)); };
  const QString original = "Home penalty 2 player · number · Digit 1";
  check(
      canvas->accessibleDescription() == original && coords() == QList<int>{5, 5, 24, 44},
      "Opening a layout did not select its existing box");
  widget<QPushButton>(editor, "layoutClone")->click();
  check(canvas->accessibleDescription() == original, "Clone lost the selected box");
  auto* name = widget<QLineEdit>(editor, "layoutName");
  name->setText("Canvas edits");
  field->setCurrentText("away_score");
  drag(canvas, point(5, 5), point(28, 48), Qt::ShiftModifier);
  check(
      canvas->accessibleDescription() == "Away score · number · Digit 1" && cell->currentData().toInt() == 0,
      "The newly drawn box was not selected");
  click(15, 20);
  click(15, 20);
  check(field->currentText() == "away_score", "Clicking an overlapping box escaped the edited field and format");
  field->setCurrentText("home_penalty_2_player");
  auto* addBox = widget<QPushButton>(editor, "layoutDrawBox");
  addBox->click();
  key(addBox, Qt::Key_Escape);
  check(editor.isVisible() && !addBox->isChecked(), "Escape did not disarm Add box before a drag");
  addBox->click();
  mouse(canvas, QEvent::MouseButtonPress, point(5, 5));
  mouse(canvas, QEvent::MouseMove, point(28, 48));
  key(canvas, Qt::Key_Escape);
  mouse(canvas, QEvent::MouseButtonRelease, point(28, 48));
  drag(canvas, point(15, 20), point(50, 25));
  check(cell->count() == 2 && coords() == QList<int>{40, 10, 24, 44}, "Escape left Add box armed for the next move");
  // The bottom-right handle sits at the boundary just beyond the last pixel.
  const QPoint handle = (point(63, 53) + point(64, 54)) / 2;
  const QPoint resized = handle + point(60, 50) - point(63, 53);
  drag(canvas, handle, resized);
  check(coords() == QList<int>{40, 10, 21, 41}, "Dragging the corner did not resize both axes");
  mouse(canvas, QEvent::MouseButtonPress, point(50, 25));
  mouse(canvas, QEvent::MouseMove, point(70, 25));
  key(canvas, Qt::Key_Delete);
  check(cell->count() == 2, "Delete during a drag removed the selected box");
  key(canvas, Qt::Key_Escape);
  mouse(canvas, QEvent::MouseButtonRelease, point(70, 25));
  check(
      coords() == QList<int>{40, 10, 21, 41} && editor.isVisible(),
      "Escape committed a pending gesture or closed the editor");
  // Move the box through a magnified and panned viewport. The controls still
  // report coordinates in the original layout.
  auto* zoom = widget<QPushButton>(editor, "layoutZoomIn");
  zoom->click();
  zoom->click();
  auto* pan = widget<QPushButton>(editor, "layoutPan");
  pan->click();
  const QPoint origin = canvas->rect().center();
  mouse(canvas, QEvent::MouseButtonPress, origin);
  key(canvas, Qt::Key_Delete);
  key(canvas, Qt::Key_Escape);
  check(editor.isVisible() && cell->count() == 2, "Keys during a pan deleted the selected box or closed the editor");
  mouse(canvas, QEvent::MouseButtonRelease, origin);
  drag(canvas, origin, origin + QPoint(24, 0));
  pan->click();
  const auto zoomed = [&](int x, int y) { return origin + (point(x, y) - origin) * (1.25 * 1.25) + QPoint(24, 0); };
  drag(canvas, zoomed(50, 25), zoomed(53, 25));
  check(coords() == QList<int>{43, 10, 21, 41}, "Zoomed and panned drag used screen coordinates");
  drag(canvas, zoomed(53, 25), zoomed(50, 25));
  widget<QPushButton>(editor, "layoutFit")->click();
  drag(canvas, point(2, 1), point(8, 2));
  check(cell->count() == 2, "Dragging empty space created a box");
  widget<QPushButton>(editor, "layoutDrawBox")->click();
  drag(canvas, point(2, 1), point(8, 2));
  check(
      cell->currentData().toInt() == 1 && canvas->accessibleDescription().endsWith("Digit 2"),
      "Empty drag failed to append");
  drag(canvas, point(62, 52), point(1, 0));
  cell->setFocus();
  key(cell, Qt::Key_Delete);
  check(
      cell->count() == 3 && !widget<QPushButton>(editor, "layoutRemoveCell")->isEnabled(),
      "A group allowed removal of one arbitrary member");
  drag(canvas, point(50, 25), point(49, 26));
  check(
      cell->itemText(cell->findData(0)).contains("(39, 11)") && cell->itemText(cell->findData(1)).contains("(1, 2)"),
      "Group drag did not translate both boxes");
  drag(canvas, point(49, 26), point(50, 25));
  cell->setCurrentIndex(cell->findData(0));
  check(
      canvas->accessibleDescription() == original && coords() == QList<int>{40, 10, 21, 41},
      "Box dropdown did not restore the right preview selection");
  name->setFocus();
  name->setCursorPosition(0);
  key(name, Qt::Key_Delete);
  check(name->text() == "anvas edits" && cell->count() == 3, "Text editing deleted a box");
  name->setText("Canvas edits");
  click(5, 1);
  key(canvas, Qt::Key_Delete);
  key(canvas, Qt::Key_Delete, true);
  check(cell->count() == 2 && canvas->accessibleDescription() == original, "Held Delete removed a second digit");
  field->setCurrentText("away_score");
  check(
      canvas->accessibleDescription() == "Away score · number · Digit 1" && coords() == QList<int>{5, 5, 24, 44},
      "Changing fields did not select the corresponding box");
  cell->setFocus();
  key(cell, Qt::Key_Delete, true);
  check(cell->count() == 2, "The picker repeated Delete");
  key(cell, Qt::Key_Delete);
  check(
      cell->count() == 1 && cell->currentData().toInt() == -1 && canvas->accessibleDescription().isEmpty(),
      "Delete from the Box picker did not remove the selected box");
  widget<QPushButton>(editor, "layoutSave")->click();
  check(editor.result() == QDialog::Accepted, widget<QLabel>(editor, "layoutStatus")->text());
  ScoreboardLayoutDialog saved(helper, installed, editor.selection(), {}, {}, {});
  auto* savedCell = widget<QComboBox>(saved, "layoutCell");
  check(savedCell->currentText().contains("(40, 10)   21 × 41"), "A moved and resized box did not survive save");
  ScoreboardLayoutDialog source(helper, installed, "managed:home-arena", {}, {}, {});
  check(
      widget<QComboBox>(source, "layoutCell")->currentText().contains("(5, 5)   24 × 44"),
      "Editing the clone altered its source");
}
void checkRegistrationPreview(const QString& actualTool) {
  QTemporaryDir files;
  const auto tool = files.filePath("layout-tool"), frame = files.filePath("board.png");
  const auto write = [](const QString& path, const QByteArray& bytes) {
    QFile f(path);
    check(f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size(), "Cannot write " + path);
  };
  write(files.filePath("registered.json"), R"({"schema":"hstream-scoreboard-layout-v1","name":"Registered",
    "size":[110,58],"clock_registration_radius":12,"fields":{
    "period":{"number":{"digits":[[5,5,24,44]]}},
    "game_clock":{"m:ss":{"digits":[[30,4,6,16],[42,4,6,16],[50,4,6,16]],"dots":[[38,7,2,2],[38,13,2,2]]}}}})");
  // Control the asynchronous reading response independently of recognition accuracy.
  write(tool, R"(#!/usr/bin/env python3
import json, os, sys
if sys.argv[1] == "preview":
    radius = json.load(sys.stdin)["profile"].get("clock_registration_radius", 0)
    answer = sys.argv[0] + "-answer"
    if os.path.exists(answer):
        text = open(answer).read()
        sys.exit(text) if text.startswith("fail") else print(text)
    else:
        print(json.dumps({"fields": {"period": radius}, "offset": [8,4] if radius else [0,0]}))
else:
    os.execv(sys.argv[0] + "-real", [sys.argv[0] + "-real", *sys.argv[1:]])
)");
  check(
      QFile::link(actualTool, tool + "-real") &&
          QFile::setPermissions(tool, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner),
      "Cannot install preview fixture");
  QImage image(110, 58, QImage::Format_RGB32);
  image.fill(Qt::black);
  QPainter paint(&image);
  paint.fillRect(88, 34, 4, 4, Qt::green);
  paint.end();
  check(image.save(frame), "Cannot save registration frame");
  ScoreboardLayoutDialog editor(tool, files.path(), "registered", {}, {}, {});
  editor.addBoardImages({frame});
  editor.show();
  auto* canvas = widget<QWidget>(editor, "scoreboardLayoutCanvas");
  auto* radius = widget<QSpinBox>(editor, "layoutRegistrationRadius");
  const auto pixel = [&](int x, int y) { return canvas->grab().toImage().pixelColor(canvasPoint(canvas, {x, y})); };
  waitFor(editor, "period    12");
  check(
      !radius->isEnabled() && radius->value() == 12 && pixel(82, 32) == Qt::green && pixel(90, 36) == Qt::black,
      "Installed layout did not show the registered pixels beneath nominal boxes");
  widget<QPushButton>(editor, "layoutClone")->click();
  check(radius->isEnabled() && radius->value() == 12, "Clone lost alignment radius");
  widget<QComboBox>(editor, "layoutField")->setCurrentText("period");
  mouse(canvas, QEvent::MouseButtonPress, canvasPoint(canvas, {15, 24}));
  radius->setValue(0);
  waitFor(editor, "period    0");
  check(pixel(82, 32) == Qt::green, "Registration update moved the image mid-gesture");
  mouse(canvas, QEvent::MouseMove, canvasPoint(canvas, {20, 26}));
  mouse(canvas, QEvent::MouseButtonRelease, canvasPoint(canvas, {20, 26}));
  check(
      pixel(90, 36) == Qt::green && widget<QComboBox>(editor, "layoutCell")->currentText().contains("(10, 7)"),
      "Releasing the gesture did not restore the raw frame and save nominal coordinates");
  // What the stand-in tool answers next, and a preview that waits for the answer: a new radius asks for one.
  int asked = 100;
  const auto answer = [&](const QByteArray& offset) {
    write(tool + "-answer", "{\"fields\":{\"period\":" + QByteArray::number(++asked) + "}" + offset + "}");
    radius->setValue(radius->value() == 12 ? 11 : 12);
    waitFor(editor, QString("period    %1").arg(asked));
  };
  const auto moved = [&] { return pixel(82, 32) == Qt::green && pixel(90, 36) == Qt::black; };
  const auto atSavedPlace = [&] { return pixel(90, 36) == Qt::green && pixel(82, 32) == Qt::black; };
  // The board is drawn where a preview found it only for an offset of two whole numbers within the radius. Any
  // other answer draws it at its saved place: outside the radius across or down, a fraction, three numbers, none.
  for (const char* refused :
       {R"(,"offset":[13,4])", R"(,"offset":[8,-13])", R"(,"offset":[8.5,4])", R"(,"offset":[8,4,0])", ""}) {
    answer(R"(,"offset":[8,4])");
    check(moved(), "An offset within the radius did not move the board");
    answer(refused);
    check(atSavedPlace(), QString("The board is not at its saved place after the answer ") + refused);
  }
  // A preview that fails drops the offset of the one before it.
  answer(R"(,"offset":[8,4])");
  write(tool + "-answer", "fail: no reading");
  radius->setValue(10);
  waitFor(editor, "fail: no reading");
  check(atSavedPlace(), "A failed preview kept the offset of the one before it");
  // So does another frame, before its own preview has answered, and so does a radius of 0.
  answer(R"(,"offset":[8,4])");
  editor.addBoardImages({frame});
  check(atSavedPlace(), "A new frame was drawn at the offset of the frame before it");
  answer(R"(,"offset":[8,4])");
  check(moved(), "An offset within the radius did not move the new frame");
  radius->setValue(0);
  check(atSavedPlace(), "A radius of 0 left the board where the last preview found it");
  check(QFile::remove(tool + "-answer"), "Cannot remove the stand-in tool's answer");
  radius->setValue(9);
  // A wheel over the radius leaves it alone and scrolls the pane it sits in.
  editor.resize(900, 350);
  QTest::qWait(20);
  checkWheelScrollsPane(
      radius,
      widget<QScrollArea>(editor, "layoutControlPane")->verticalScrollBar(),
      [&] { return radius->value() == 9; },
      "Wheel changed the alignment radius or did not scroll the editor");
  widget<QPushButton>(editor, "layoutSave")->click();
  check(editor.result() == QDialog::Accepted, widget<QLabel>(editor, "layoutStatus")->text());
  ScoreboardLayoutDialog saved(tool, files.path(), editor.selection(), {}, {}, {});
  auto* savedRadius = widget<QSpinBox>(saved, "layoutRegistrationRadius");
  check(savedRadius->value() == 9, "Adjusted alignment radius was not saved");
  savedRadius->setValue(0);
  widget<QPushButton>(saved, "layoutSave")->click();
  QString error;
  const auto profile = scoreboardLayoutCatalog(actualTool, &error)["catalog"]
                           .toObject()["layouts"]
                           .toObject()[editor.selection().mid(8)]
                           .toObject();
  check(
      saved.result() == QDialog::Accepted && error.isEmpty() && !profile.isEmpty() &&
          !profile.contains("clock_registration_radius"),
      "Switching alignment off left an active radius in the saved layout");
}
// A layout names the segments of a digit that never light in its JSON, one entry for each digit box. The editor
// has no control for them and keeps each entry with its box: a box that is moved keeps its entry, a box that is
// removed takes its entry with it, and a new box has none.
void checkDeadSegments(const QString& helper, const QString& image) {
  QTemporaryDir installed;
  check(installed.isValid(), "Cannot create a layout directory");
  {
    QFile file(installed.filePath("dead.json"));
    const QByteArray bytes =
        R"({"schema":"hstream-scoreboard-layout-v1","name":"Dead","size":[110,58],"fields":{)"
        R"("home_penalty_1_clock":{"m:ss":{"digits":[[4,4,20,30],[40,4,20,30],[64,4,20,30]],)"
        R"("dots":[[30,10,3,3],[30,24,3,3]],"dead_segments":["f","g","a"]}},)"
        R"("home_score":{"number":{"digits":[[4,38,10,16],[18,38,10,16]],"dead_segments":["","b"]}}}})";
    check(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(), "Cannot write the layout");
  }
  // The saved layout's format of a field, as the catalog has it.
  const auto saved = [&](const QString& selection, const char* field, const char* format) {
    QString error;
    const auto layouts = scoreboardLayoutCatalog(helper, &error)["catalog"].toObject()["layouts"].toObject();
    check(error.isEmpty() && layouts.contains(selection.mid(8)), "The layout was not saved: " + error);
    return layouts[selection.mid(8)].toObject()["fields"].toObject()[field].toObject()[format].toObject();
  };
  const auto strings = [](const QJsonValue& value) {
    QStringList result;
    for (const auto& entry : value.toArray())
      result << entry.toString();
    return result;
  };
  const auto boxes = [](const QJsonValue& value) {
    QList<QList<int>> result;
    for (const auto& entry : value.toArray()) {
      result.push_back({});
      for (const auto& number : entry.toArray())
        result.back().push_back(number.toInt());
    }
    return result;
  };
  // Selects a box of the editor by its field, its kind and its number.
  const auto select = [](ScoreboardLayoutDialog& editor, const char* field, const char* role, int index) {
    widget<QComboBox>(editor, "layoutField")->setCurrentText(field);
    auto* roles = widget<QComboBox>(editor, "layoutRole");
    roles->setCurrentIndex(roles->findData(role));
    auto* cell = widget<QComboBox>(editor, "layoutCell");
    check(cell->findData(index) >= 0, QString("The editor has no %1 box %2 of %3").arg(role).arg(index).arg(field));
    cell->setCurrentIndex(cell->findData(index));
  };
  const auto save = [](ScoreboardLayoutDialog& editor) {
    widget<QPushButton>(editor, "layoutSave")->click();
    check(editor.result() == QDialog::Accepted, widget<QLabel>(editor, "layoutStatus")->text());
    return editor.selection();
  };
  QString selection;
  {
    // A clone keeps every entry, and so does a box that moves: the second digit of the clock, one pixel right.
    ScoreboardLayoutDialog editor(helper, installed.path(), "dead", {}, {}, {});
    widget<QPushButton>(editor, "layoutClone")->click();
    widget<QLineEdit>(editor, "layoutName")->setText("Dead segments");
    select(editor, "home_penalty_1_clock", "digits", 1);
    for (auto* spin : editor.findChildren<QSpinBox*>())
      if (spin->accessibleName() == "X")
        spin->setValue(41);
    selection = save(editor);
    const auto clock = saved(selection, "home_penalty_1_clock", "m:ss");
    check(
        boxes(clock["digits"]) == QList<QList<int>>{{4, 4, 20, 30}, {41, 4, 20, 30}, {64, 4, 20, 30}} &&
            strings(clock["dead_segments"]) == QStringList{"f", "g", "a"},
        "A clone or a moved box lost its dead segments");
    check(
        strings(saved(selection, "home_score", "number")["dead_segments"]) == QStringList{"", "b"},
        "A field that was not edited lost its dead segments");
  }
  {
    // The first digit is removed and takes its entry with it. A new box, drawn right of the others, has none.
    ScoreboardLayoutDialog editor(helper, installed.path(), selection, {}, {}, {});
    editor.addBoardImages({image});
    editor.show();
    editor.activateWindow();
    QTest::qWait(20);
    select(editor, "home_penalty_1_clock", "digits", 0);
    widget<QPushButton>(editor, "layoutRemoveCell")->click();
    auto* canvas = widget<QWidget>(editor, "scoreboardLayoutCanvas");
    drag(canvas, canvasPoint(canvas, {88, 4}), canvasPoint(canvas, {107, 33}), Qt::ShiftModifier);
    // A lamp that is removed and drawn again leaves the digits' entries alone.
    select(editor, "home_penalty_1_clock", "dots", 1);
    widget<QPushButton>(editor, "layoutRemoveCell")->click();
    drag(canvas, canvasPoint(canvas, {30, 25}), canvasPoint(canvas, {32, 27}), Qt::ShiftModifier);
    check(save(editor) == selection, "The layout was saved under another name");
    const auto clock = saved(selection, "home_penalty_1_clock", "m:ss");
    check(
        boxes(clock["digits"]) == QList<QList<int>>{{41, 4, 20, 30}, {64, 4, 20, 30}, {88, 4, 20, 30}},
        "The digits are not the two that were kept and the new one");
    check(
        strings(clock["dead_segments"]) == QStringList{"g", "a", ""},
        "Dead segments after a box was removed and one drawn: " + strings(clock["dead_segments"]).join(","));
    check(
        boxes(clock["dots"]) == QList<QList<int>>{{30, 10, 3, 3}, {30, 25, 3, 3}},
        "The lamps are not the one that was kept and the new one");
  }
  {
    // The last digit with a dead segment goes: no entry is left that names one, and the list goes with it.
    ScoreboardLayoutDialog editor(helper, installed.path(), selection, {}, {}, {});
    select(editor, "home_score", "digits", 1);
    widget<QPushButton>(editor, "layoutRemoveCell")->click();
    save(editor);
    const auto score = saved(selection, "home_score", "number");
    check(
        boxes(score["digits"]) == QList<QList<int>>{{4, 38, 10, 16}} && !score.contains("dead_segments"),
        "A number whose digits are whole still lists dead segments");
    check(
        strings(saved(selection, "home_penalty_1_clock", "m:ss")["dead_segments"]) == QStringList{"g", "a", ""},
        "Editing one field changed the dead segments of another");
  }
  {
    // A format that loses every digit loses the list with them, and the field its only format. The digits go
    // from the last to the first: the list names a segment until its last entry goes.
    ScoreboardLayoutDialog editor(helper, installed.path(), selection, {}, {}, {});
    for (int i = 0; i < 3; ++i) {
      select(editor, "home_penalty_1_clock", "digits", 2 - i);
      widget<QPushButton>(editor, "layoutRemoveCell")->click();
    }
    for (int i = 0; i < 2; ++i) {
      select(editor, "home_penalty_1_clock", "dots", 0);
      widget<QPushButton>(editor, "layoutRemoveCell")->click();
    }
    save(editor);
    QString error;
    const auto fields = scoreboardLayoutCatalog(helper, &error)["catalog"]
                            .toObject()["layouts"]
                            .toObject()[selection.mid(8)]
                            .toObject()["fields"]
                            .toObject();
    check(fields.keys() == QStringList{"home_score"}, "A field without boxes was kept: " + fields.keys().join(","));
  }
  {
    // The list is the digits' alone. A blank digit and a dark separator that are removed leave it as it was.
    QFile file(installed.filePath("tenths.json"));
    const QByteArray bytes =
        R"({"schema":"hstream-scoreboard-layout-v1","name":"Tenths","size":[160,58],"fields":{"game_clock":{"ss.t":{)"
        R"("digits":[[4,4,20,30],[30,4,20,30],[64,4,20,30]],"dots":[[56,28,3,3]],)"
        R"("dark_dots":[[56,10,3,3],[56,18,3,3]],"blank_digits":[[90,4,20,30],[116,4,20,30]],)"
        R"("dead_segments":["a","","g"]}}}})";
    check(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(), "Cannot write the tenths layout");
    file.close();
    ScoreboardLayoutDialog editor(helper, installed.path(), "tenths", {}, {}, {});
    widget<QPushButton>(editor, "layoutClone")->click();
    widget<QLineEdit>(editor, "layoutName")->setText("Tenths kept");
    select(editor, "game_clock", "blank_digits", 0);
    widget<QPushButton>(editor, "layoutRemoveCell")->click();
    select(editor, "game_clock", "dark_dots", 0);
    widget<QPushButton>(editor, "layoutRemoveCell")->click();
    const auto tenths = saved(save(editor), "game_clock", "ss.t");
    check(
        strings(tenths["dead_segments"]) == QStringList{"a", "", "g"},
        "Dead segments after a blank digit and a dark separator were removed: " +
            strings(tenths["dead_segments"]).join(","));
    check(
        boxes(tenths["digits"]) == QList<QList<int>>{{4, 4, 20, 30}, {30, 4, 20, 30}, {64, 4, 20, 30}} &&
            boxes(tenths["blank_digits"]) == QList<QList<int>>{{116, 4, 20, 30}} &&
            boxes(tenths["dark_dots"]) == QList<QList<int>>{{56, 18, 3, 3}},
        "The boxes are not the ones that were kept");
  }
}
} // namespace
// An account saved a copy of City National as "sharks-ice" before a package shipped the Sharks Ice layout under
// that identifier. The copy stays in the library under its own name and takes edits, and saving it leaves the
// packaged file alone.
void checkPersonalLayoutWithFactoryIdentifier(const QString& helper, const QString& installed, const QString& home) {
  QFile national(QDir(installed).filePath("city-national.json")), factory(QDir(installed).filePath("sharks-ice.json"));
  check(national.open(QIODevice::ReadOnly) && factory.open(QIODevice::ReadOnly), "Cannot read the installed layouts");
  const auto shipped = factory.readAll();
  auto copy = QJsonDocument::fromJson(national.readAll()).object();
  check(
      QJsonDocument::fromJson(shipped).object()["name"] == "Sharks Ice" && copy["fields"].toObject().size() == 14,
      "The Sharks Ice or City National factory layout is missing");
  copy["name"] = "sharks-ice";
  QFile library(QDir(home).filePath(".config/hstream-ui/scoreboard-layouts.json"));
  check(library.open(QIODevice::WriteOnly | QIODevice::Truncate), "Cannot write the layout library");
  library.write(
      QJsonDocument(
          QJsonObject{{"version", 1}, {"layouts", QJsonObject{{"sharks-ice", copy}}}, {"rinks", QJsonObject{}}})
          .toJson(QJsonDocument::Compact));
  library.close();
  ScoreboardLayoutDialog own(helper, installed, "managed:sharks-ice", {}, {}, {});
  auto* profiles = widget<QComboBox>(own, "layoutLibrary");
  auto* name = widget<QLineEdit>(own, "layoutName");
  check(
      profiles->currentData() == "managed:sharks-ice" && profiles->currentText() == "sharks-ice" &&
          profiles->itemText(profiles->findData("sharks-ice")) == "Sharks Ice (installed)" &&
          name->text() == "sharks-ice" && !name->isReadOnly(),
      "A factory layout hid the personal layout saved under its identifier");
  auto* lights = widget<QComboBox>(own, "layoutIllumination");
  lights->setCurrentIndex(lights->findData("red"));
  widget<QPushButton>(own, "layoutSave")->click();
  QString error;
  const auto kept = scoreboardLayoutCatalog(helper, &error)["catalog"].toObject()["layouts"].toObject();
  const auto saved = kept["sharks-ice"].toObject();
  check(
      own.result() == QDialog::Accepted && own.selection() == "managed:sharks-ice" && error.isEmpty() &&
          kept.size() == 1 && saved["name"] == "sharks-ice" && saved["illumination"] == "red" &&
          saved["size"] == copy["size"] && saved["fields"].toObject().keys() == copy["fields"].toObject().keys(),
      "A factory layout prevented edits to the personal layout saved under its identifier");
  check(
      factory.seek(0) && factory.readAll() == shipped,
      "Saving a personal layout wrote the factory layout that has its identifier");
}

int main(int argc, char** argv) {
  try {
    check(argc == 2, "Expected baseline configuration path");
    QApplication app(argc, argv);
    install_value_control_wheel_guard();
    QTemporaryDir root;
    check(root.isValid(), "Cannot create test home");
    qputenv("HOME", root.path().toUtf8());
    const QString helper = scoreboardLayoutTool({});
    const QString installed = QFileInfo(argv[1]).dir().filePath("scoreboard-layouts");
    if (const auto frame = qEnvironmentVariable("HSTREAM_LAYOUT_REGISTRATION_FRAME"); !frame.isEmpty()) {
      ScoreboardLayoutDialog capture(helper, installed, "vallco", {}, {}, {});
      capture.resize(1200, 800);
      capture.show();
      capture.addBoardImages({frame});
      widget<QPushButton>(capture, "layoutClone")->click();
      widget<QComboBox>(capture, "layoutField")->setCurrentText("game_clock");
      widget<QSpinBox>(capture, "layoutRegistrationRadius")->setValue(16);
      waitFor(capture, "game clock    ");
      check(
          capture.grab().save(qEnvironmentVariable("HSTREAM_LAYOUT_REGISTRATION_SCREENSHOT")),
          "Cannot save editor capture");
      return 0;
    }
    checkLayoutReload(helper);
    const auto lit = root.filePath("occupied.png"), blank = root.filePath("empty.png");
    makeBoard(lit, true);
    makeBoard(blank, false);
    ScoreboardLayoutDialog editor(helper, installed, "eagles", "sharks-ice", {}, {});
    editor.show();
    auto* maximize = widget<QToolButton>(editor, "layoutMaximize");
    maximize->click();
    QTest::qWait(20);
    check(editor.isMaximized(), "Could not maximize the layout editor");
    maximize->click();
    editor.resize(900, 350);
    QTest::qWait(20);
    auto* field = widget<QComboBox>(editor, "layoutField");
    const auto previous = field->currentText();
    checkWheelScrollsPane(
        field,
        widget<QScrollArea>(editor, "layoutControlPane")->verticalScrollBar(),
        [&] { return field->currentText() == previous; },
        "Wheel changed a field or did not scroll the editor");
    editor.resize(1120, 760);
    QTest::qWait(30);
    check(widget<QLineEdit>(editor, "layoutName")->isReadOnly(), "Bundled layout must be read-only");
    widget<QPushButton>(editor, "layoutNew")->click();
    auto* name = widget<QLineEdit>(editor, "layoutName");
    name->setText("Home arena");
    editor.addBoardImages({lit, blank});
    field->setCurrentText("home_penalty_2_player");
    auto* canvas = widget<QWidget>(editor, "scoreboardLayoutCanvas");
    const auto pressAt = canvasPoint(canvas, {5, 5}), releaseAt = canvasPoint(canvas, {28, 48});
    QMouseEvent press(
        QEvent::MouseButtonPress,
        pressAt,
        canvas->mapToGlobal(pressAt),
        Qt::LeftButton,
        Qt::LeftButton,
        Qt::NoModifier);
    QMouseEvent release(
        QEvent::MouseButtonRelease,
        releaseAt,
        canvas->mapToGlobal(releaseAt),
        Qt::LeftButton,
        Qt::NoButton,
        Qt::NoModifier);
    widget<QPushButton>(editor, "layoutDrawBox")->click();
    QApplication::sendEvent(canvas, &press);
    QApplication::sendEvent(canvas, &release);
    waitFor(editor, "home penalty 2 player    8");
    field->setCurrentText("away_penalty_1_clock");
    drag(canvas, pressAt, releaseAt, Qt::ShiftModifier);
    field->setCurrentText("away_penalty_2_clock");
    waitFor(editor, "home penalty 2 player    8");
    auto* status = widget<QLabel>(editor, "layoutStatus");
    const QString expected = "Away penalty 1 clock (m:ss) has 1 of 3 Digit boxes and 0 of 2 Lit separator boxes. "
                             "Use Digit for each numeral, left to right. Use Lit separator for the upper and lower colon dots.";
    check(status->text() == expected, status->text());
    widget<QPushButton>(editor, "layoutSave")->click();
    check(editor.result() != QDialog::Accepted && status->text() == expected &&
              field->currentText() == "away_penalty_2_clock", "Save lost the failing clock or changed the draft");
    field->setCurrentText("away_penalty_1_clock");
    widget<QPushButton>(editor, "layoutRemoveField")->click();
    waitFor(editor, "home penalty 2 player    8");
    check(status->text().isEmpty(), "Repaired draft still shows a clock error");
    widget<QComboBox>(editor, "layoutFrames")->setCurrentIndex(1);
    waitFor(editor, "home penalty 2 player    —");
    widget<QCheckBox>(editor, "layoutRinkDefault")->click();
    widget<QPushButton>(editor, "layoutSave")->click();
    check(
        editor.result() == QDialog::Accepted && editor.selection() == "@rink",
        widget<QLabel>(editor, "layoutStatus")->text());
    QString error;
    const auto cat = scoreboardLayoutCatalog(helper, &error)["catalog"].toObject();
    const auto owned = cat["layouts"].toObject();
    check(
        error.isEmpty() && owned.size() == 1 && owned["home-arena"].toObject()["name"] == "Home arena" &&
            cat["rinks"].toObject()["sharks-ice"] == "managed:home-arena",
        "Managed layout or rink was not saved");
    const auto game = root.filePath("game");
    const auto state = QDir(game).filePath("_hockeymon");
    check(QDir().mkpath(state), "Cannot make test calibration directory");
    const QByteArray geometry =
        "game: {videos: {single: camera.mp4}}\nrink: {scoreboard: {perspective_polygon: [[100,80],[209,80],[209,137],[100,137]]}}\n";
    QFile gameConfig(QDir(state).filePath("config.yaml"));
    check(
        gameConfig.open(QIODevice::WriteOnly) && gameConfig.write(geometry) == geometry.size(),
        "Cannot write game geometry");
    gameConfig.close();
    QImage panorama(640, 360, QImage::Format_RGB32);
    panorama.fill(Qt::black);
    {
      QPainter painter(&panorama);
      painter.drawImage(100, 80, QImage(lit));
    }
    const auto sample = root.filePath("playback-start.png");
    check(panorama.save(sample), "Cannot create playback frame");
    hm::media::test::Ffmpeg(
        {"-i",
         sample.toStdString(),
         "-c:v",
         "libx264",
         "-pix_fmt",
         "yuv420p",
         "-qp",
         "0",
         QDir(game).filePath("camera.mp4").toStdString()});
    auto board = YAML::LoadFile(argv[1])["rink"]["scoreboard"];
    board["camera"]["preview_max_source_pixels"] = 640 * 360;
    board["perspective_polygon"] = YAML::Load(geometry.constData())["rink"]["scoreboard"]["perspective_polygon"];
    ScoreboardLayoutDialog clone(helper, installed, "@rink", "sharks-ice", game, board);
    ScoreboardLayoutDialog stale(helper, installed, "@rink", "sharks-ice", {}, {});
    check(widget<QLineEdit>(clone, "layoutName")->text() == "Home arena", "Rink did not open its effective layout");
    clone.show();
    waitFor(clone, "home penalty 2 player    8");
    check(widget<QComboBox>(clone, "layoutFrames")->count() == 1, "Opening must capture exactly one calibration frame");
    {
      const auto before = scoreboardLayoutCatalog(helper, &error);
      ScoreboardLayoutDialog fit(helper, installed, "@rink", "sharks-ice", game, board);
      fit.addBoardImages({lit});
      fit.show();
      QTest::qWait(20);
      widget<QPushButton>(fit, "layoutAlignGame")->click();
      auto* canvas = widget<QWidget>(fit, "scoreboardLayoutCanvas");
      const auto point = [&](int x, int y) { return canvasPoint(canvas, {x, y}); };
      drag(canvas, point(16, 22), point(23, 25));
      check(
          fit.gameAlignment()["bounds"].toArray() == QJsonArray{12, 8, 24, 44},
          "Group drag did not translate the boxes");
      const auto handle = (point(35, 51) + point(36, 52)) / 2;
      drag(canvas, handle, handle + point(40, 52) - point(35, 51));
      const auto saved = fit.gameAlignment();
      const auto bounds = saved["bounds"].toArray();
      check(
          bounds[0] == 12 && bounds[1] == 8 && bounds[2].toInt() > 24 && bounds[3].toInt() > 44,
          "Group resize did not resize the box envelope: " + QString::fromUtf8(QJsonDocument(saved).toJson()));
      widget<QPushButton>(fit, "layoutSave")->click();
      check(fit.result() == QDialog::Accepted && fit.selection() == "@rink", "Game alignment lost the rink selection");
      auto savedBoard = YAML::Clone(board);
      savedBoard["layout_alignment"] = YAML::Load(QJsonDocument(saved).toJson().toStdString());
      {
        auto collapsed = YAML::Clone(savedBoard);
        collapsed["layout_alignment"]["bounds"] = YAML::Load("[0,0,2,44]");
        ScoreboardLayoutDialog narrow(helper, installed, "managed:home-arena", {}, game, collapsed);
        widget<QPushButton>(narrow, "layoutAlignGame")->click();
        bool refused = false;
        try {
          (void)narrow.playbackLayout();
        } catch (const std::runtime_error& error) {
          refused = std::string(error.what()).find("Review the game alignment") != std::string::npos;
        }
        check(refused, "A saved game alignment that collapses a digit reached playback");
      }
      auto runningProfile = owned["home-arena"].toObject();
      runningProfile["name"] = "Frozen run profile";
      QFile sample(lit);
      check(sample.open(QIODevice::ReadOnly), "Cannot read paused test frame");
      PausedScoreboardFrame mirrored{sample.readAll(), "Mirrored playback", std::array{true, false}};
      ScoreboardLayoutDialog review(
          helper, installed, "managed:home-arena", {}, game, savedBoard, nullptr, {}, mirrored, runningProfile);
      review.savedGameFlips = std::array{false, false};
      check(
          review.gameAlignment() == saved && widget<QLineEdit>(review, "layoutName")->text() == "Frozen run profile" &&
              !widget<QComboBox>(review, "layoutLibrary")->isEnabled(),
          "Review must show the running layout from the selector");
      widget<QPushButton>(review, "layoutSave")->click();
      check(
          review.result() != QDialog::Accepted &&
              widget<QLabel>(review, "layoutStatus")->text().contains("saved flips"),
          "Corner review saved a fit from a mirrored run");
      widget<QPushButton>(review, "layoutResetAlignment")->click();
      widget<QPushButton>(review, "layoutSave")->click();
      check(
          review.result() == QDialog::Accepted && review.gameAlignment().isEmpty(),
          "A mirrored run must still be able to reset the alignment");

      auto flippedBoard = YAML::Clone(savedBoard);
      flippedBoard["flip_vertical"] = true;
      ScoreboardLayoutDialog flipped(helper, installed, "managed:home-arena", {}, game, flippedBoard);
      flipped.savedGameFlips = std::array{false, false};
      check(
          QTest::qWaitFor([&] { return widget<QComboBox>(flipped, "layoutFrames")->count() == 1; }),
          "Did not receive the stopped game's vertically flipped frame");
      widget<QPushButton>(flipped, "layoutSave")->click();
      check(
          flipped.result() != QDialog::Accepted &&
              widget<QLabel>(flipped, "layoutStatus")->text().contains("Save the flip settings"),
          "Unsaved game flips were used to persist an alignment");
      flipped.addBoardImages({lit});
      widget<QPushButton>(flipped, "layoutSave")->click();
      check(
          flipped.result() == QDialog::Accepted && flipped.gameAlignment() == saved,
          "Importing an upright image must allow a game fit independently of draft flips");
      QJsonObject pinned{
          {"layouts", QJsonObject{{"home-arena", runningProfile}}},
          {"rinks", QJsonObject{{"sharks-ice", "managed:home-arena"}}}};
      savedBoard["layout_alignment"]["bounds"] = YAML::Load("[5000,0,20,80]");
      ScoreboardLayoutDialog recovery(
          helper, installed, "@rink", "sharks-ice", game, savedBoard, nullptr, {}, {}, {}, pinned);
      recovery.addBoardImages({lit});
      check(
          widget<QPushButton>(recovery, "layoutResetAlignment")->isEnabled() &&
              widget<QLineEdit>(recovery, "layoutName")->text() == "Frozen run profile",
          "A stale fit must be resettable on the game catalog layout");
      widget<QPushButton>(recovery, "layoutResetAlignment")->click();
      widget<QPushButton>(recovery, "layoutSave")->click();
      check(
          recovery.result() == QDialog::Accepted && recovery.gameAlignment().isEmpty() &&
              recovery.selection() == "@rink",
          "Resetting a stale fit failed to retain the game catalog selection");
      check(scoreboardLayoutCatalog(helper, &error) == before, "Game alignment modified the layout library");
    }
    ScoreboardLayoutDialog importing(helper, installed, "@rink", "sharks-ice", game, board);
    importing.addBoardImages({blank});
    importing.show();
    waitFor(importing, "home penalty 2 player    —");
    auto* importedFrames = widget<QComboBox>(importing, "layoutFrames");
    QElapsedTimer wait;
    wait.start();
    while (importedFrames->count() < 2 && wait.elapsed() < 10000)
      QTest::qWait(10);
    check(
        importedFrames->count() == 2 && importedFrames->currentText() == "empty.png",
        "The automatic calibration frame replaced the user's image");
    importing.close();
    check(
        gameConfig.open(QIODevice::ReadOnly) && gameConfig.readAll() == geometry,
        "Layout editor changed camera geometry");
    widget<QPushButton>(clone, "layoutClone")->click();
    widget<QPushButton>(clone, "layoutSave")->click();
    check(
        clone.result() == QDialog::Accepted && clone.selection() == "managed:home-arena-copy",
        "Failed to clone an editable layout");
    widget<QLineEdit>(stale, "layoutName")->setText("Retained draft");
    widget<QPushButton>(stale, "layoutSave")->click();
    check(
        stale.result() != QDialog::Accepted && widget<QLabel>(stale, "layoutStatus")->text().contains("changed") &&
            widget<QLineEdit>(stale, "layoutName")->text() == "Retained draft",
        "A stale editor silently replaced a global layout");
    ScoreboardLayoutDialog names(helper, installed, "managed:home-arena-copy", "sharks-ice", {}, {});
    auto* draftName = widget<QLineEdit>(names, "layoutName");
    auto* saveName = widget<QPushButton>(names, "layoutSave");
    for (const auto& duplicate : {"HOME ARENA", "Eagles", "City National"}) {
      draftName->setText(duplicate);
      saveName->click();
      check(
          names.result() != QDialog::Accepted && widget<QLabel>(names, "layoutStatus")->text().contains("in use"),
          "Renaming allowed a duplicate layout name");
    }
    draftName->setText("Unsaved draft");
    names.addBoardImages({lit});
    waitFor(names, "home penalty 2 player    8");
    auto* clear = widget<QPushButton>(names, "layoutClearRinkDefault");
    check(
        clear->isEnabled() && widget<QLabel>(names, "layoutRinkAssignment")->text().contains("Home arena"),
        "Current rink assignment unavailable");
    clear->click();
    const auto cleared = scoreboardLayoutCatalog(helper, &error)["catalog"].toObject();
    check(
        !clear->isEnabled() && names.libraryChanged() && cleared["rinks"].toObject().isEmpty() &&
            cleared["layouts"].toObject()["home-arena-copy"].toObject()["name"] == "Home arena copy" &&
            draftName->text() == "Unsaved draft" && widget<QComboBox>(names, "layoutFrames")->count() == 1,
        "Clearing the rink default changed the layout draft or the saved layout");
    saveName->click();
    check(
        names.result() == QDialog::Accepted && names.selection() == "managed:home-arena-copy",
        "Clearing the rink default prevented saving the retained draft");
    checkInteractiveEditing(helper, installed, lit);
    checkRegistrationPreview(helper);
    checkDeadSegments(helper, lit);
    // Simulate an upgrade that adds a factory layout after the personal layout was saved.
    const auto upgraded = root.filePath("upgraded-layouts");
    check(QDir().mkpath(upgraded) &&
              QFile::copy(QDir(installed).filePath("eagles.json"), QDir(upgraded).filePath("home-arena.json")),
          "Cannot install the new factory layout");
    ScoreboardLayoutDialog personal(helper, upgraded, "managed:home-arena", {}, {}, {});
    auto* lights = widget<QComboBox>(personal, "layoutIllumination");
    lights->setCurrentIndex(lights->findData("red"));
    widget<QPushButton>(personal, "layoutSave")->click();
    const auto updated = scoreboardLayoutCatalog(helper, &error)["catalog"].toObject();
    check(personal.result() == QDialog::Accepted && personal.selection() == "managed:home-arena" &&
              updated["layouts"].toObject()["home-arena"].toObject()["illumination"] == "red",
          "A new factory layout prevented edits to a personal layout with the same identifier");
    checkPersonalLayoutWithFactoryIdentifier(helper, installed, root.path());
    if (!qEnvironmentVariableIsEmpty("HSTREAM_SCOREBOARD_EDITOR_FRAME")) {
      ScoreboardLayoutDialog capture(helper, installed, "dublin-iceland", "tv-dublin", {}, {});
      capture.show();
      capture.addBoardImages({qEnvironmentVariable("HSTREAM_SCOREBOARD_EDITOR_FRAME")});
      widget<QComboBox>(capture, "layoutField")->setCurrentText("game_clock");
      widget<QComboBox>(capture, "layoutFormat")->setCurrentText("ss.t");
      waitFor(capture, "game clock    13.6");
      QDir dir(qEnvironmentVariable("HSTREAM_SCOREBOARD_ARTIFACTS"));
      check(dir.mkpath("."), "Cannot create screenshot directory");
      check(capture.grab().save(dir.filePath("qt-layout-editor.png")), "Cannot save screenshot");
    }
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
