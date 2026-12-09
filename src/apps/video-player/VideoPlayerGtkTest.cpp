#include "VideoPlayerGtk.h"

#include <cmath>
#include <iostream>

namespace {

int failures = 0;

void expect(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
  }
}

void send_scroll(GtkWidget* widget, GdkScrollDirection direction) {
  GdkEvent* event = gdk_event_new(GDK_SCROLL);
  event->scroll.direction = direction;
  event->scroll.time = GDK_CURRENT_TIME;
  const gboolean handled = gtk_widget_event(widget, event);
  expect(handled == TRUE, "Value-control scroll is consumed");
  gdk_event_free(event);
}

} // namespace

int main(int argc, char** argv) {
  if (!gtk_init_check(&argc, &argv)) {
    std::cerr << "This regression requires a GTK display\n";
    return 2;
  }

  GtkWidget* window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
  GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
  gtk_container_add(GTK_CONTAINER(window), box);

  GtkWidget* scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0.0, 100.0, 1.0);
  gtk_range_set_value(GTK_RANGE(scale), 40.0);
  gtk_box_pack_start(GTK_BOX(box), scale, FALSE, FALSE, 0);

  GtkWidget* combo = gtk_combo_box_text_new();
  gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo), "Off");
  gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo), "One");
  gtk_combo_box_set_active(GTK_COMBO_BOX(combo), 1);
  gtk_box_pack_start(GTK_BOX(box), combo, FALSE, FALSE, 0);

  hm::video_player::install_value_control_wheel_guard(scale);
  hm::video_player::install_value_control_wheel_guard(combo);
  gtk_widget_show_all(window);
  gtk_widget_realize(window);

  for (GdkScrollDirection direction :
       {GDK_SCROLL_UP, GDK_SCROLL_DOWN, GDK_SCROLL_LEFT, GDK_SCROLL_RIGHT, GDK_SCROLL_SMOOTH}) {
    send_scroll(scale, direction);
    send_scroll(combo, direction);
    expect(
        std::abs(gtk_range_get_value(GTK_RANGE(scale)) - 40.0) < 1e-9,
        "Wheel gestures leave the slider value unchanged");
    expect(gtk_combo_box_get_active(GTK_COMBO_BOX(combo)) == 1, "Wheel gestures leave the combo selection unchanged");
  }

  gtk_widget_destroy(window);
  if (failures != 0) {
    std::cerr << failures << " GTK wheel-guard checks failed\n";
    return 1;
  }
  std::cout << "All GTK wheel-guard checks passed\n";
  return 0;
}
