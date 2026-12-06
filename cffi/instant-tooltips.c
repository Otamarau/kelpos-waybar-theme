/* GTK 3 hardcodes its tooltip delay. Make only Waybar's popup timer ready now.
 * Keep GTK's own query, placement, cancellation and dismissal behaviour. */
#include <glib.h>
#include <string.h>
#include <unistd.h>

static gboolean is_waybar(void) {
  static gsize result;
  if (g_once_init_enter(&result)) {
    char executable[4096];
    ssize_t length = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
    gboolean matches = FALSE;
    if (length >= 0) {
      executable[length] = '\0';
      const char *name = strrchr(executable, '/');
      matches = g_strcmp0(name ? name + 1 : executable, "waybar") == 0;
    }
    g_once_init_leave(&result, matches ? 2 : 1);
  }
  return result == 2;
}

/* This public GLib helper looks up a source on the default context and names
 * it. Interposing it lets us identify GTK's timer without private GTK structs. */
void g_source_set_name_by_id(guint tag, const gchar *name) {
  GSource *source = g_main_context_find_source_by_id(NULL, tag);
  if (!source) return;
  g_source_set_name(source, name);
  if (g_strcmp0(name, "[gtk+] tooltip_popup_timeout") == 0 && is_waybar())
    g_source_set_ready_time(source, 0);
}
