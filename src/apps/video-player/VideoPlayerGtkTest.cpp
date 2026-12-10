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

int cursor_index(GtkTreeView* view) {
  GtkTreePath* path = nullptr;
  gtk_tree_view_get_cursor(view, &path, nullptr);
  if (!path) {
    return -1;
  }
  gint* indices = gtk_tree_path_get_indices(path);
  const int index = indices ? indices[0] : -1;
  gtk_tree_path_free(path);
  return index;
}

int selection_index(GtkTreeSelection* selection) {
  GtkTreeModel* model = nullptr;
  GtkTreeIter iter;
  if (!gtk_tree_selection_get_selected(selection, &model, &iter)) {
    return -1;
  }
  GtkTreePath* path = gtk_tree_model_get_path(model, &iter);
  gint* indices = gtk_tree_path_get_indices(path);
  const int index = indices ? indices[0] : -1;
  gtk_tree_path_free(path);
  return index;
}

void test_playlist_cursor() {
  GtkWidget* window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
  GtkListStore* store = gtk_list_store_new(1, G_TYPE_STRING);
  for (const char* title : {"first", "second"}) {
    GtkTreeIter iter;
    gtk_list_store_append(store, &iter);
    gtk_list_store_set(store, &iter, 0, title, -1);
  }
  GtkWidget* view = gtk_tree_view_new_with_model(GTK_TREE_MODEL(store));
  g_object_unref(store);
  GtkTreeSelection* selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(view));
  gtk_tree_selection_set_mode(selection, GTK_SELECTION_SINGLE);
  gtk_container_add(GTK_CONTAINER(window), view);
  gtk_widget_show_all(window);

  // Native Enter uses the cursor, while selection APIs can leave it unset.
  GtkTreePath* first = gtk_tree_path_new_from_indices(0, -1);
  hm::video_player::select_playlist_row(GTK_TREE_VIEW(view), selection, first);
  gtk_tree_path_free(first);
  expect(cursor_index(GTK_TREE_VIEW(view)) == 0, "Initial selection also establishes the first-row cursor");
  expect(selection_index(selection) == 0, "Initial selection remains on the first row");

  GtkTreePath* second = gtk_tree_path_new_from_indices(1, -1);
  hm::video_player::select_playlist_row(GTK_TREE_VIEW(view), selection, second);
  gtk_tree_path_free(second);
  expect(cursor_index(GTK_TREE_VIEW(view)) == 1, "Selection update establishes the second-row cursor");
  expect(selection_index(selection) == 1, "Selection update remains on the second row");

  gtk_widget_destroy(window);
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

  test_playlist_cursor();
  gtk_widget_destroy(window);
  if (failures != 0) {
    std::cerr << failures << " GTK checks failed\n";
    return 1;
  }
  std::cout << "All GTK checks passed\n";
  return 0;
}
