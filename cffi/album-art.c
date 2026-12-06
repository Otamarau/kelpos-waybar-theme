/* Waybar CFFI ABI v2: album thumbnail and shared cover/title hover preview. */
#include <gtk/gtk.h>
#include <glib/gstdio.h>
#include <gtk-layer-shell.h>

typedef struct wbcffi_module wbcffi_module;
typedef struct {
  wbcffi_module *obj;
  const char *waybar_version;
  GtkContainer *(*get_root_widget)(wbcffi_module *);
  void (*queue_update)(wbcffi_module *);
} InitInfo;
typedef struct { const char *key; const char *value; } ConfigEntry;

const size_t wbcffi_version = 2;

typedef struct {
  GtkWidget *root, *image, *title;
  GtkWidget *hover, *title_hover, *popup, *cover, *track, *artist, *toggle;
  guint hide_timer;
  gboolean over_cover, over_title, over_popup;
  gchar *path;
  guint timer;
  gint64 modified;
  goffset file_size;
} AlbumArt;

static gchar *title_markup(AlbumArt *art) {
  /* Waybar 0.16 puts the module ID on its label and the tooltip on a wrapper. */
  for (GtkWidget *widget = art->title; widget && !GTK_IS_WINDOW(widget);
       widget = gtk_widget_get_parent(widget)) {
    gchar *markup = gtk_widget_get_tooltip_markup(widget);
    if (markup && *markup) return markup;
    g_free(markup);
  }
  /* Newer Waybar supplies tooltips through callbacks, with no GTK property. */
  gchar *directory = g_path_get_dirname(art->path);
  gchar *path = g_build_filename(directory, "details.txt", NULL);
  gchar *markup = NULL;
  g_file_get_contents(path, &markup, NULL, NULL);
  g_free(path);
  g_free(directory);
  return markup;
}

static GtkWidget *find_title(GtkWidget *widget) {
  if (g_strcmp0(gtk_widget_get_name(widget), "custom-now-playing") == 0)
    return widget;
  if (!GTK_IS_CONTAINER(widget)) return NULL;
  GList *children = gtk_container_get_children(GTK_CONTAINER(widget));
  GtkWidget *found = NULL;
  for (GList *child = children; child && !found; child = child->next)
    found = find_title(GTK_WIDGET(child->data));
  g_list_free(children);
  return found;
}

static void update_popup(AlbumArt *art) {
  gchar *markup = title_markup(art);
  gchar **lines = g_strsplit(markup ? markup : "", "\n", -1);
  gtk_label_set_markup(GTK_LABEL(art->track), lines[0] && *lines[0] ? lines[0] : "Nothing playing");
  gtk_label_set_markup(GTK_LABEL(art->artist), lines[0] && lines[1] ? lines[1] : "");
  gboolean playing = markup && strstr(markup, "\nPlaying");
  gtk_button_set_label(GTK_BUTTON(art->toggle), playing ? "" : "");
  gtk_widget_set_tooltip_text(art->toggle, playing ? "Pause" : "Play");
  GdkPixbuf *pix = gdk_pixbuf_new_from_file_at_scale(art->path, 256, 256, TRUE, NULL);
  if (pix) {
    gtk_image_set_from_pixbuf(GTK_IMAGE(art->cover), pix);
    g_object_unref(pix);
  } else {
    gtk_image_set_from_icon_name(GTK_IMAGE(art->cover), "audio-x-generic", GTK_ICON_SIZE_DIALOG);
  }
  g_strfreev(lines);
  g_free(markup);
}

static gboolean hide_popup(gpointer data) {
  AlbumArt *art = data;
  art->hide_timer = 0;
  if (!art->over_cover && !art->over_title && !art->over_popup) gtk_widget_hide(art->popup);
  return G_SOURCE_REMOVE;
}

static void position_popup(AlbumArt *art) {
  GtkWidget *bar = gtk_widget_get_toplevel(art->root);
  GdkWindow *window = gtk_widget_get_window(bar);
  if (!window) return;
  GdkMonitor *monitor = gdk_display_get_monitor_at_window(gtk_widget_get_display(bar), window);
  if (!monitor) return;
  GtkWidget *anchor = art->hover;
  for (GtkWidget *parent = gtk_widget_get_parent(art->root); parent && parent != bar;
       parent = gtk_widget_get_parent(parent)) {
    if (g_strcmp0(gtk_widget_get_name(parent), "track-info") == 0) {
      anchor = parent;
      break;
    }
  }
  GdkRectangle geometry;
  gdk_monitor_get_geometry(monitor, &geometry);
  gint x = 0, y = 0, width = 0;
  gtk_widget_translate_coordinates(anchor, bar, 0, 0, &x, &y);
  gtk_widget_get_preferred_width(art->popup, NULL, &width);
  gtk_layer_set_monitor(GTK_WINDOW(art->popup), monitor);
  gtk_layer_set_margin(GTK_WINDOW(art->popup), GTK_LAYER_SHELL_EDGE_LEFT,
      CLAMP(x + (gtk_widget_get_allocated_width(anchor) - width) / 2,
            0, MAX(0, geometry.width - width)));
  gtk_layer_set_margin(GTK_WINDOW(art->popup), GTK_LAYER_SHELL_EDGE_TOP, gtk_widget_get_allocated_height(bar));
}

static gboolean enter_popup(GtkWidget *widget, GdkEventCrossing *event, gpointer data) {
  (void)event;
  AlbumArt *art = data;
  if (widget == art->hover) art->over_cover = TRUE;
  else if (widget == art->title_hover) art->over_title = TRUE;
  else art->over_popup = TRUE;
  if (art->hide_timer) { g_source_remove(art->hide_timer); art->hide_timer = 0; }
  if (gtk_widget_get_visible(art->popup)) return FALSE;
  update_popup(art);
  /* Measure the visible contents before mapping the window. */
  gtk_widget_show_all(gtk_bin_get_child(GTK_BIN(art->popup)));
  position_popup(art);
  gtk_widget_show_all(art->popup);
  return FALSE;
}

static gboolean leave_popup(GtkWidget *widget, GdkEventCrossing *event, gpointer data) {
  if (event->detail == GDK_NOTIFY_INFERIOR) return FALSE;
  AlbumArt *art = data;
  if (widget == art->hover) art->over_cover = FALSE;
  else if (widget == art->title_hover) art->over_title = FALSE;
  else art->over_popup = FALSE;
  if (art->hide_timer) g_source_remove(art->hide_timer);
  art->hide_timer = g_timeout_add(100, hide_popup, art);
  return FALSE;
}

static void control(GtkButton *button, gpointer data) {
  (void)button;
  gchar *script = g_build_filename(g_get_home_dir(), ".config/waybar/scripts/now-playing.py", NULL);
  gchar *argv[] = { "/usr/bin/python3", script, data, NULL };
  g_spawn_async(NULL, argv, NULL, G_SPAWN_DEFAULT, NULL, NULL, NULL, NULL);
  g_free(script);
}

static void button_pointer(GtkWidget *button, gpointer data) {
  (void)data;
  GdkWindow *window = gtk_button_get_event_window(GTK_BUTTON(button));
  if (!window) return;
  GdkCursor *cursor = gdk_cursor_new_from_name(gdk_window_get_display(window), "pointer");
  gdk_window_set_cursor(window, cursor);
  g_clear_object(&cursor);
}

static void create_popup(AlbumArt *art) {
  art->popup = gtk_window_new(GTK_WINDOW_TOPLEVEL);
  GdkVisual *visual = gdk_screen_get_rgba_visual(gtk_widget_get_screen(art->popup));
  if (visual) gtk_widget_set_visual(art->popup, visual);
  gtk_widget_set_name(art->popup, "album-popup");
  gtk_window_set_decorated(GTK_WINDOW(art->popup), FALSE);
  gtk_window_set_resizable(GTK_WINDOW(art->popup), FALSE);
  gtk_layer_init_for_window(GTK_WINDOW(art->popup));
  gtk_layer_set_namespace(GTK_WINDOW(art->popup), "waybar-album-preview");
  gtk_layer_set_layer(GTK_WINDOW(art->popup), GTK_LAYER_SHELL_LAYER_OVERLAY);
  gtk_layer_set_keyboard_mode(GTK_WINDOW(art->popup), GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
  gtk_layer_set_anchor(GTK_WINDOW(art->popup), GTK_LAYER_SHELL_EDGE_TOP, TRUE);
  gtk_layer_set_anchor(GTK_WINDOW(art->popup), GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
  gtk_layer_set_exclusive_zone(GTK_WINDOW(art->popup), -1);
  GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
  gtk_widget_set_name(card, "album-card");
  gtk_container_add(GTK_CONTAINER(art->popup), card);
  art->cover = gtk_image_new();
  gtk_widget_set_size_request(art->cover, 256, 256);
  gtk_box_pack_start(GTK_BOX(card), art->cover, FALSE, FALSE, 0);
  art->track = gtk_label_new("");
  art->artist = gtk_label_new("");
  gtk_widget_set_name(art->track, "album-title");
  gtk_widget_set_name(art->artist, "album-artist");
  GtkWidget *labels[] = {art->track, art->artist};
  for (guint i = 0; i < G_N_ELEMENTS(labels); i++) {
    gtk_label_set_ellipsize(GTK_LABEL(labels[i]), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(labels[i]), 28);
    gtk_box_pack_start(GTK_BOX(card), labels[i], FALSE, FALSE, 0);
  }
  GtkWidget *controls = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_box_pack_start(GTK_BOX(card), controls, FALSE, FALSE, 0);
  const char *icons[] = {"", "", ""};
  const char *actions[] = {"previous", "play-pause", "next"};
  const char *tips[] = {"Previous track", "Play / pause", "Next track"};
  for (guint i = 0; i < G_N_ELEMENTS(icons); i++) {
    GtkWidget *button = gtk_button_new_with_label(icons[i]);
    gtk_widget_set_tooltip_text(button, tips[i]);
    gtk_box_pack_start(GTK_BOX(controls), button, TRUE, TRUE, 0);
    g_signal_connect_after(button, "realize", G_CALLBACK(button_pointer), NULL);
    g_signal_connect(button, "clicked", G_CALLBACK(control), (gpointer)actions[i]);
    if (i == 1) art->toggle = button;
  }
  GtkWidget *hover[] = {art->hover, art->popup};
  for (guint i = 0; i < G_N_ELEMENTS(hover); i++) {
    gtk_widget_add_events(hover[i], GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
    g_signal_connect(hover[i], "enter-notify-event", G_CALLBACK(enter_popup), art);
    g_signal_connect(hover[i], "leave-notify-event", G_CALLBACK(leave_popup), art);
  }
}

static gboolean refresh(gpointer data) {
  AlbumArt *art = data;
  /* Waybar's outer EventBox receives pointer events before its CFFI child. */
  GtkWidget *target = art->root;
  while (target && !GTK_IS_EVENT_BOX(target)) target = gtk_widget_get_parent(target);
  if (target && target != art->hover) {
    g_signal_handlers_disconnect_by_data(art->hover, art);
    art->hover = target;
    gtk_widget_add_events(target, GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
    g_signal_connect(target, "enter-notify-event", G_CALLBACK(enter_popup), art);
    g_signal_connect(target, "leave-notify-event", G_CALLBACK(leave_popup), art);
  }
  /* The title is created after this module, so attach once the bar is built. */
  if (!art->title) {
    art->title = find_title(gtk_widget_get_toplevel(art->root));
    if (art->title) {
      g_object_add_weak_pointer(G_OBJECT(art->title), (gpointer *)&art->title);
    }
  }
  if (art->title && !art->title_hover) {
    GtkWidget *title_target = art->title;
    while (title_target && !GTK_IS_EVENT_BOX(title_target)) title_target = gtk_widget_get_parent(title_target);
    art->title_hover = title_target ? title_target : art->title;
    g_object_add_weak_pointer(G_OBJECT(art->title_hover), (gpointer *)&art->title_hover);
    gtk_widget_add_events(art->title_hover, GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
    g_signal_connect(art->title_hover, "enter-notify-event", G_CALLBACK(enter_popup), art);
    g_signal_connect(art->title_hover, "leave-notify-event", G_CALLBACK(leave_popup), art);
    gtk_widget_set_has_tooltip(art->title, FALSE);
    gtk_widget_set_has_tooltip(art->title_hover, FALSE);
  }
  if (gtk_widget_get_visible(art->popup)) {
    update_popup(art);
    position_popup(art);
  }
  GStatBuf info;
  if (g_stat(art->path, &info) != 0) {
    gtk_image_clear(GTK_IMAGE(art->image));
    art->modified = -1;
    return G_SOURCE_CONTINUE;
  }
  if (art->modified != info.st_mtime || art->file_size != info.st_size) {
    GdkPixbuf *cover = gdk_pixbuf_new_from_file_at_scale(art->path, 26, 26, TRUE, NULL);
    gtk_image_set_from_pixbuf(GTK_IMAGE(art->image), cover);
    g_clear_object(&cover);
    art->modified = info.st_mtime;
    art->file_size = info.st_size;
  }
  return G_SOURCE_CONTINUE;
}

void *wbcffi_init(const InitInfo *info, const ConfigEntry *entries, size_t count) {
  (void)entries; (void)count;
  AlbumArt *art = g_new0(AlbumArt, 1);
  art->root = GTK_WIDGET(info->get_root_widget(info->obj));
  art->image = gtk_image_new();
  gtk_widget_set_name(art->image, "image");
  gtk_style_context_add_class(gtk_widget_get_style_context(art->image), "album-art");
  art->hover = art->root;
  gtk_container_add(GTK_CONTAINER(art->root), art->image);
  create_popup(art);
  art->path = g_build_filename(g_get_user_cache_dir(), "waybar", "now-playing", "cover.png", NULL);
  art->modified = -1;
  gtk_widget_show_all(art->root);
  art->timer = g_timeout_add_seconds(1, refresh, art);
  refresh(art);
  return art;
}

void wbcffi_deinit(void *instance) {
  AlbumArt *art = instance;
  g_source_remove(art->timer);
  if (art->hide_timer) g_source_remove(art->hide_timer);
  g_signal_handlers_disconnect_by_data(art->hover, art);
  gtk_widget_destroy(art->popup);
  if (art->title) {
    g_object_remove_weak_pointer(G_OBJECT(art->title), (gpointer *)&art->title);
  }
  if (art->title_hover) {
    g_signal_handlers_disconnect_by_data(art->title_hover, art);
    g_object_remove_weak_pointer(G_OBJECT(art->title_hover), (gpointer *)&art->title_hover);
  }
  g_signal_handlers_disconnect_by_data(art->root, art);
  g_free(art->path);
  g_free(art);
}
