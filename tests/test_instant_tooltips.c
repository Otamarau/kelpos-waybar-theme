/* Run with the shim preloaded as both "waybar" and another executable name. */
#include <glib.h>

static gboolean callback(gpointer data) { (void)data; return G_SOURCE_REMOVE; }

int main(int argc, char **argv) {
  g_assert_cmpint(argc, ==, 2);
  gboolean expect_instant = g_strcmp0(argv[1], "instant") == 0;
  guint popup = g_timeout_add(500, callback, NULL);
  guint ordinary = g_timeout_add(500, callback, NULL);
  guint dismiss = g_timeout_add(500, callback, NULL);
  g_source_set_name_by_id(popup, "[gtk+] tooltip_popup_timeout");
  g_source_set_name_by_id(ordinary, "ordinary-module-update");
  g_source_set_name_by_id(dismiss, "[gtk+] tooltip_browse_mode_expired");
  gint64 ready = g_source_get_ready_time(g_main_context_find_source_by_id(NULL, popup));
  if (expect_instant) g_assert_cmpint(ready, ==, 0);
  else g_assert_cmpint(ready, >, g_get_monotonic_time());
  g_assert_cmpint(g_source_get_ready_time(g_main_context_find_source_by_id(NULL, ordinary)),
                  >, g_get_monotonic_time());
  g_assert_cmpint(g_source_get_ready_time(g_main_context_find_source_by_id(NULL, dismiss)),
                  >, g_get_monotonic_time());
  g_assert_cmpstr(g_source_get_name(g_main_context_find_source_by_id(NULL, popup)),
                  ==, "[gtk+] tooltip_popup_timeout");
  g_source_remove(popup);
  g_source_remove(ordinary);
  g_source_remove(dismiss);
  return 0;
}
