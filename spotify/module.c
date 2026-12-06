#include <gio/gunixinputstream.h>
#include <gtk/gtk.h>
#include <gtk-layer-shell.h>
#include <json-glib/json-glib.h>
#include <signal.h>

/* Public Waybar CFFI ABI v2. */
typedef struct wbcffi_module wbcffi_module;
typedef struct {
    wbcffi_module *obj;
    const char *waybar_version;
    GtkContainer *(*get_root_widget)(wbcffi_module *);
    void (*queue_update)(wbcffi_module *);
} InitInfo;
typedef struct { const char *key, *value; } ConfigEntry;
const size_t wbcffi_version = 2;

typedef struct {
    GtkWidget *root, *button, *popup, *title, *artist, *art, *toggle, *prev, *next, *viz;
    GtkWidget *bar_prev, *bar_next;
    GdkPixbuf *cover;
    GSubprocess *backend;
    GIOChannel *channel;
    guint watch, hide_timer, player_watch;
    gboolean over_button, over_popup;
    char *art_path;
    int bars[24];
} Spotify;

/* Use the hover button's own bounds so the icon and border share a centre. */
static gboolean draw_icon(GtkWidget *widget, cairo_t *cr, gpointer data) {
    Spotify *s = data;
    double x = gtk_widget_get_allocated_width(widget) / 2.0;
    double y = gtk_widget_get_allocated_height(widget) / 2.0;
    if (s->cover) {
        cairo_save(cr);
        cairo_translate(cr, x - 12, y - 12);
        gdk_cairo_set_source_pixbuf(cr, s->cover, 0, 0);
        cairo_rectangle(cr, 0, 0, 24, 24);
        cairo_fill(cr);
        cairo_restore(cr);
        return FALSE;
    }
    cairo_translate(cr, x - 8, y - 8);
    cairo_scale(cr, 16.0 / 18.0, 16.0 / 18.0);
    cairo_set_source_rgb(cr, 0.114, 0.725, 0.329);
    cairo_arc(cr, 9, 9, 9, 0, 2 * G_PI);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 0.07, 0.07, 0.07);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    for (int i = 0; i < 3; i++) {
        double top = 6.1 + i * 3.0;
        cairo_set_line_width(cr, 1.65 - i * 0.25);
        cairo_move_to(cr, 4.1 + i * 0.35, top);
        cairo_curve_to(cr, 7.0, top - 1.1, 11.4, top - 0.7, 14.0 - i * 0.65, top + 0.9);
        cairo_stroke(cr);
    }
    return FALSE;
}

static void spawn(const char *command) {
    GError *error = NULL;
    if (!g_spawn_command_line_async(command, &error)) {
        g_warning("Spotify: %s", error->message);
        g_clear_error(&error);
    }
}
static void control(GtkButton *button, gpointer data) {
    (void)button;
    spawn((const char *)data);
}
static gboolean draw(GtkWidget *widget, cairo_t *cr, gpointer data) {
    Spotify *s = data;
    double w = gtk_widget_get_allocated_width(widget), h = gtk_widget_get_allocated_height(widget);
    cairo_set_source_rgb(cr, 0.114, 0.725, 0.329);
    for (int i = 0; i < 24; i++) {
        double height = MAX(2, h * s->bars[i] / 100.0);
        cairo_rectangle(cr, i * w / 24, h - height, w / 24 - 3, height);
    }
    cairo_fill(cr);
    return FALSE;
}
static void update(Spotify *s, const char *line) {
    JsonParser *parser = json_parser_new();
    if (!json_parser_load_from_data(parser, line, -1, NULL)) { g_object_unref(parser); return; }
    JsonObject *o = json_node_get_object(json_parser_get_root(parser));
    gtk_label_set_text(GTK_LABEL(s->title), json_object_get_string_member(o, "title"));
    gtk_label_set_text(GTK_LABEL(s->artist), json_object_get_string_member(o, "artist"));
    gboolean available = json_object_get_boolean_member(o, "available");
    gboolean playing = json_object_get_boolean_member(o, "playing");
    gtk_button_set_label(GTK_BUTTON(s->toggle), playing ? "" : "");
    gtk_widget_set_tooltip_text(s->toggle, playing ? "Pause" : "Play");
    gtk_widget_set_sensitive(s->bar_prev, available);
    gtk_widget_set_sensitive(s->bar_next, available);
    gtk_widget_set_sensitive(s->toggle, available);
    gtk_widget_set_sensitive(s->prev, available);
    gtk_widget_set_sensitive(s->next, available);
    const char *art = json_object_get_string_member(o, "art");
    if (g_strcmp0(art, s->art_path)) {
        g_free(s->art_path); s->art_path = g_strdup(art);
        g_clear_object(&s->cover);
        s->cover = *art ? gdk_pixbuf_new_from_file_at_scale(art, 24, 24, FALSE, NULL) : NULL;
        gtk_widget_queue_draw(s->button);
        GdkPixbuf *pix = *art ? gdk_pixbuf_new_from_file_at_scale(art, 256, 256, TRUE, NULL) : NULL;
        if (pix) { gtk_image_set_from_pixbuf(GTK_IMAGE(s->art), pix); g_object_unref(pix); }
        else gtk_image_set_from_icon_name(GTK_IMAGE(s->art), "audio-x-generic", GTK_ICON_SIZE_DIALOG);
    }
    JsonArray *bars = json_object_get_array_member(o, "bars");
    for (int i = 0; i < 24; i++) s->bars[i] = playing ? json_array_get_int_element(bars, i) : 0;
    gtk_widget_queue_draw(s->viz);
    g_object_unref(parser);
}
static gboolean incoming(GIOChannel *channel, GIOCondition condition, gpointer data) {
    Spotify *s = data;
    char *line = NULL;
    GIOStatus status;
    while ((status = g_io_channel_read_line(channel, &line, NULL, NULL, NULL)) == G_IO_STATUS_NORMAL) {
        update(s, line); g_free(line); line = NULL;
    }
    g_free(line);
    if (status == G_IO_STATUS_EOF || status == G_IO_STATUS_ERROR || (condition & (G_IO_HUP | G_IO_ERR))) {
        s->watch = 0;
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}
static void reaped(GObject *process, GAsyncResult *result, gpointer data) {
    (void)data;
    g_subprocess_wait_finish(G_SUBPROCESS(process), result, NULL);
}
static void stop_backend(Spotify *s) {
    if (s->watch) { g_source_remove(s->watch); s->watch = 0; }
    if (s->channel) { g_io_channel_unref(s->channel); s->channel = NULL; }
    if (s->backend) {
        g_subprocess_send_signal(s->backend, SIGTERM);
        g_subprocess_wait_async(s->backend, NULL, reaped, NULL);
        g_clear_object(&s->backend);
    }
}
static void start_backend(Spotify *s) {
    if (s->backend) return;
    char *path = g_build_filename(g_get_home_dir(), ".config/waybar/spotify/backend.py", NULL);
    s->backend = g_subprocess_new(G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE,
                                 NULL, "/usr/bin/python3", path, NULL);
    g_free(path);
    if (s->backend) {
        GInputStream *stream = g_subprocess_get_stdout_pipe(s->backend);
        int fd = g_unix_input_stream_get_fd(G_UNIX_INPUT_STREAM(stream));
        s->channel = g_io_channel_unix_new(fd);
        g_io_channel_set_flags(s->channel, G_IO_FLAG_NONBLOCK, NULL);
        s->watch = g_io_add_watch(s->channel, G_IO_IN | G_IO_HUP | G_IO_ERR, incoming, s);
    }
}
static void player_appeared(GDBusConnection *connection, const char *name,
                            const char *owner, gpointer data) {
    (void)connection; (void)name; (void)owner;
    Spotify *s = data;
    gtk_widget_show(s->root);
    start_backend(s);
}
static void player_vanished(GDBusConnection *connection, const char *name, gpointer data) {
    (void)connection; (void)name;
    Spotify *s = data;
    if (s->hide_timer) { g_source_remove(s->hide_timer); s->hide_timer = 0; }
    s->over_button = s->over_popup = FALSE;
    gtk_widget_hide(s->popup);
    gtk_widget_hide(s->root);
    stop_backend(s);
}
static gboolean hide_popup(gpointer data) {
    Spotify *s = data;
    s->hide_timer = 0;
    if (!s->over_button && !s->over_popup) {
        gtk_widget_hide(s->popup);
        if (s->backend) {
            GOutputStream *input = g_subprocess_get_stdin_pipe(s->backend);
            g_output_stream_write(input, "hide\n", 5, NULL, NULL);
        }
    }
    return G_SOURCE_REMOVE;
}
static void show_popup(Spotify *s) {
    if (s->hide_timer) { g_source_remove(s->hide_timer); s->hide_timer = 0; }
    if (gtk_widget_get_visible(s->popup)) return;
    GtkWidget *bar = gtk_widget_get_toplevel(s->button);
    GdkWindow *window = gtk_widget_get_window(bar);
    GdkMonitor *monitor = gdk_display_get_monitor_at_window(gtk_widget_get_display(bar), window);
    GdkRectangle geometry;
    gdk_monitor_get_geometry(monitor, &geometry);
    int x = 0, y = 0;
    gtk_widget_translate_coordinates(s->button, bar, 0, 0, &x, &y);
    gtk_layer_set_monitor(GTK_WINDOW(s->popup), monitor);
    gtk_layer_set_margin(GTK_WINDOW(s->popup), GTK_LAYER_SHELL_EDGE_LEFT,
                         CLAMP(x + gtk_widget_get_allocated_width(s->button) / 2 - 148, 0, MAX(0, geometry.width - 300)));
    gtk_layer_set_margin(GTK_WINDOW(s->popup), GTK_LAYER_SHELL_EDGE_TOP, gtk_widget_get_allocated_height(bar));
    gtk_widget_show_all(s->popup);
    if (s->backend) {
        GOutputStream *input = g_subprocess_get_stdin_pipe(s->backend);
        g_output_stream_write(input, "show\n", 5, NULL, NULL);
    }
}
static gboolean enter(GtkWidget *widget, GdkEventCrossing *event, gpointer data) {
    (void)event;
    Spotify *s = data;
    if (widget == s->button) s->over_button = TRUE; else s->over_popup = TRUE;
    show_popup(s);
    return FALSE;
}
static gboolean leave(GtkWidget *widget, GdkEventCrossing *event, gpointer data) {
    Spotify *s = data;
    if (event->detail == GDK_NOTIFY_INFERIOR) return FALSE;
    if (widget == s->button) s->over_button = FALSE; else s->over_popup = FALSE;
    if (s->hide_timer) g_source_remove(s->hide_timer);
    s->hide_timer = g_timeout_add(450, hide_popup, s);
    return FALSE;
}
static void clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    spawn("playerctl --player=spotify play-pause");
}
static void button_pointer(GtkWidget *button, gpointer data) {
    (void)data;
    GdkWindow *window = gtk_button_get_event_window(GTK_BUTTON(button));
    if (!window) return;
    GdkCursor *cursor = gdk_cursor_new_from_name(gdk_window_get_display(window), "pointer");
    gdk_window_set_cursor(window, cursor);
    g_clear_object(&cursor);
}
static GtkWidget *action(GtkWidget *box, const char *label, const char *tooltip, const char *command) {
    GtkWidget *button = gtk_button_new_with_label(label);
    gtk_widget_set_tooltip_text(button, tooltip);
    gtk_box_pack_start(GTK_BOX(box), button, TRUE, TRUE, 0);
    g_signal_connect_after(button, "realize", G_CALLBACK(button_pointer), NULL);
    g_signal_connect(button, "clicked", G_CALLBACK(control), (gpointer)command);
    return button;
}
void *wbcffi_init(const InitInfo *info, const ConfigEntry *entries, size_t count) {
    (void)entries; (void)count;
    Spotify *s = g_new0(Spotify, 1);
    s->root = GTK_WIDGET(info->get_root_widget(info->obj));
    /* Keep Waybar's show_all() from exposing an unavailable player. */
    gtk_widget_set_no_show_all(s->root, TRUE);
    gtk_widget_hide(s->root);
    s->button = gtk_button_new();
    g_signal_connect_after(s->button, "realize", G_CALLBACK(button_pointer), NULL);
    g_signal_connect_after(s->button, "draw", G_CALLBACK(draw_icon), s);
    gtk_widget_set_name(s->button, "spotify-button");
    GtkWidget *bar_controls = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_widget_set_name(bar_controls, "spotify-bar-controls");
    gtk_container_add(GTK_CONTAINER(s->root), bar_controls);
    s->bar_prev = action(bar_controls, "", "Previous track", "playerctl --player=spotify previous");
    gtk_box_pack_start(GTK_BOX(bar_controls), s->button, FALSE, FALSE, 0);
    s->bar_next = action(bar_controls, "", "Next track", "playerctl --player=spotify next");
    gtk_widget_set_sensitive(s->bar_prev, FALSE);
    gtk_widget_set_sensitive(s->bar_next, FALSE);
    s->popup = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GdkVisual *visual = gdk_screen_get_rgba_visual(gtk_widget_get_screen(s->popup));
    if (visual) gtk_widget_set_visual(s->popup, visual);
    gtk_widget_set_name(s->popup, "spotify-popup");
    gtk_window_set_decorated(GTK_WINDOW(s->popup), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(s->popup), FALSE);
    gtk_layer_init_for_window(GTK_WINDOW(s->popup));
    gtk_layer_set_namespace(GTK_WINDOW(s->popup), "waybar-spotify");
    gtk_layer_set_layer(GTK_WINDOW(s->popup), GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_keyboard_mode(GTK_WINDOW(s->popup), GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    gtk_layer_set_anchor(GTK_WINDOW(s->popup), GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_anchor(GTK_WINDOW(s->popup), GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
    gtk_layer_set_exclusive_zone(GTK_WINDOW(s->popup), -1);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_name(box, "spotify-card");
    gtk_container_add(GTK_CONTAINER(s->popup), box);
    s->art = gtk_image_new_from_icon_name("audio-x-generic", GTK_ICON_SIZE_DIALOG);
    gtk_widget_set_size_request(s->art, 256, 256);
    gtk_box_pack_start(GTK_BOX(box), s->art, FALSE, FALSE, 0);
    s->title = gtk_label_new("Connecting to Spotify…");
    s->artist = gtk_label_new("Album art and playback controls");
    gtk_widget_set_name(s->title, "spotify-title");
    gtk_widget_set_name(s->artist, "spotify-artist");
    GtkWidget *labels[] = {s->title, s->artist};
    for (int i = 0; i < 2; i++) {
        gtk_label_set_ellipsize(GTK_LABEL(labels[i]), PANGO_ELLIPSIZE_END);
        gtk_label_set_max_width_chars(GTK_LABEL(labels[i]), 28);
        gtk_box_pack_start(GTK_BOX(box), labels[i], FALSE, FALSE, 0);
    }
    GtkWidget *controls = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(box), controls, FALSE, FALSE, 0);
    s->prev = action(controls, "", "Previous track", "playerctl --player=spotify previous");
    s->toggle = action(controls, "", "Play / pause", "playerctl --player=spotify play-pause");
    s->next = action(controls, "", "Next track", "playerctl --player=spotify next");
    gtk_widget_set_sensitive(s->prev, FALSE);
    gtk_widget_set_sensitive(s->toggle, FALSE);
    gtk_widget_set_sensitive(s->next, FALSE);
    s->viz = gtk_drawing_area_new();
    gtk_widget_set_size_request(s->viz, 256, 44);
    gtk_widget_set_tooltip_text(s->viz, "Cava · system audio output");
    gtk_box_pack_start(GTK_BOX(box), s->viz, FALSE, FALSE, 0);
    g_signal_connect(s->viz, "draw", G_CALLBACK(draw), s);
    action(box, "Open Spotify", "Open Spotify", "spotify");
    GtkWidget *hover[] = {s->button, s->popup};
    for (int i = 0; i < 2; i++) {
        gtk_widget_add_events(hover[i], GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
        g_signal_connect(hover[i], "enter-notify-event", G_CALLBACK(enter), s);
        g_signal_connect(hover[i], "leave-notify-event", G_CALLBACK(leave), s);
    }
    g_signal_connect(s->button, "clicked", G_CALLBACK(clicked), s);
    gtk_widget_show_all(bar_controls);
    s->player_watch = g_bus_watch_name(G_BUS_TYPE_SESSION, "org.mpris.MediaPlayer2.spotify",
                                      G_BUS_NAME_WATCHER_FLAGS_NONE,
                                      player_appeared, player_vanished, s, NULL);
    return s;
}
void wbcffi_deinit(void *instance) {
    Spotify *s = instance;
    g_bus_unwatch_name(s->player_watch);
    if (s->hide_timer) g_source_remove(s->hide_timer);
    stop_backend(s);
    gtk_widget_destroy(s->popup);
    g_signal_handlers_disconnect_by_data(s->button, s);
    g_clear_object(&s->cover);
    g_free(s->art_path);
    g_free(s);
}
