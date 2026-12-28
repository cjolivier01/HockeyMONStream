#pragma once

#include "src/apps/hstream-ui/ActionIcons.h"

#include <QtCore/QEvent>
#include <QtWidgets/QDialog>
#include <QtWidgets/QToolButton>

// Qt::Window belongs in the QDialog constructor. Native Dialog windows cannot
// maximize under Mutter even when they request a maximize button.
inline void configure_preview_dialog_window(QDialog* dialog) {
  dialog->setWindowFlag(Qt::WindowMaximizeButtonHint, true);
  dialog->setWindowFlag(Qt::WindowContextHelpButtonHint, false);
  dialog->setSizeGripEnabled(true);
}

// Keep the explicit window action in sync with title-bar and window-manager changes.
class PreviewDialogWindowSizeButton : public QToolButton {
 public:
  explicit PreviewDialogWindowSizeButton(QDialog* dialog) : QToolButton(dialog), dialog_(dialog) {
    dialog_->installEventFilter(this);
    connect(this, &QToolButton::clicked, dialog_, [this]() {
      if (dialog_->isMaximized())
        dialog_->showNormal();
      else
        dialog_->showMaximized();
    });
    updateAction();
  }

 protected:
  bool eventFilter(QObject* object, QEvent* event) override {
    if (object == dialog_ && event->type() == QEvent::WindowStateChange)
      updateAction();
    return QToolButton::eventFilter(object, event);
  }

 private:
  void updateAction() {
    const bool maximized = dialog_->isMaximized();
    setIcon(action_icon(maximized ? ActionIcon::Restore : ActionIcon::Expand));
    setText(maximized ? "Restore window" : "Maximize window");
    setToolTip(text());
    setAccessibleName(text());
  }

  QDialog* dialog_;
};

class PreviewFocusButton : public QToolButton {
 public:
  // `double_click` says whether the preview beside the button takes a double
  // click for the same thing. The help names the double click only where one
  // is taken: a preview that is edited with the mouse takes none.
  explicit PreviewFocusButton(QWidget* parent, bool double_click = true)
      : QToolButton(parent), double_click_(double_click) {
    setToolButtonStyle(Qt::ToolButtonIconOnly);
    setIconSize(QSize(20, 20));
    setFixedSize(32, 32);
    setFocused(false);
  }

  void setFocused(bool focused) {
    setIcon(action_icon(focused ? ActionIcon::Restore : ActionIcon::Expand));
    const QString label = focused ? "Restore preview" : "Maximize preview";
    setToolTip(double_click_ ? label + " (or double-click the preview)" : label);
    setAccessibleName(label);
  }

 private:
  bool double_click_;
};
