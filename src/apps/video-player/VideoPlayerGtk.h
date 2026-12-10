#pragma once

#include <gtk/gtk.h>

namespace hm::video_player {

void install_value_control_wheel_guard(GtkWidget* widget);
void select_playlist_row(GtkTreeView* view, GtkTreeSelection* selection, GtkTreePath* path);

} // namespace hm::video_player
