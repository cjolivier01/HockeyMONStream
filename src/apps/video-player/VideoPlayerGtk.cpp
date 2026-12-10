#include "VideoPlayerGtk.h"

namespace hm::video_player {
namespace {

gboolean consume_value_control_scroll(GtkWidget* /*widget*/, GdkEventScroll* /*event*/, gpointer /*user_data*/) {
  return TRUE;
}

} // namespace

void install_value_control_wheel_guard(GtkWidget* widget) {
  if (!widget) {
    return;
  }
  gtk_widget_add_events(widget, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
  g_signal_connect(widget, "scroll-event", G_CALLBACK(consume_value_control_scroll), nullptr);
}

void select_playlist_row(GtkTreeView* view, GtkTreeSelection* selection, GtkTreePath* path) {
  if (!view || !selection || !path) {
    return;
  }
  gtk_tree_selection_select_path(selection, path);
  gtk_tree_view_set_cursor(view, path, nullptr, FALSE);
}

} // namespace hm::video_player
