#include <plainroot/settings/client.h>
#include <glib.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <systemd/sd-bus.h>

typedef struct {
  plainroot_settings_client *client;
  gint remaining;
  gint failures;
} test_state;

static int selection(sd_bus_message *message, void *data, sd_bus_error *error) {
  (void)data;
  (void)error;
  return sd_bus_reply_method_return(message, "sss", "default", "dark", "DP-1");
}

static int set_scheme(sd_bus *bus, const char *path, const char *interface,
                      const char *property, sd_bus_message *message, void *data,
                      sd_bus_error *error) {
  (void)bus; (void)path; (void)interface; (void)property; (void)data; (void)error;
  const char *scheme = NULL;
  return sd_bus_message_read(message, "s", &scheme) > 0 && strcmp(scheme, "dark") == 0
             ? 1 : -EINVAL;
}

static const sd_bus_vtable settings[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("GetSelectionSnapshot", "", "sss", selection, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_WRITABLE_PROPERTY("ColorScheme", "s", NULL, set_scheme, 0, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END
};

static gpointer read_selection(gpointer data) {
  test_state *state = data;
  for (int i = 0; i < 256; ++i) {
    char theme[32], scheme[32], output[32], error[256];
    if (!(i % 16) && plainroot_settings_client_set_color_scheme_v1(
            state->client, "dark", error, sizeof(error)) != PLAINROOT_SETTINGS_RESULT_OK) {
      fprintf(stderr, "setting the test scheme failed: %s\n", error);
      g_atomic_int_inc(&state->failures);
      break;
    }
    const plainroot_settings_result_v1 result =
        plainroot_settings_client_get_selection_snapshot_v1(
            state->client, theme, sizeof(theme), scheme, sizeof(scheme),
            output, sizeof(output), error, sizeof(error));
    if (result != PLAINROOT_SETTINGS_RESULT_OK || strcmp(theme, "default") ||
        strcmp(scheme, "dark") || strcmp(output, "DP-1")) {
      g_atomic_int_inc(&state->failures);
      break;
    }
  }
  g_atomic_int_dec_and_test(&state->remaining);
  return NULL;
}

int main(void) {
  sd_bus *server = NULL;
  const char *scheme = "dark";
  if (sd_bus_open_user(&server) < 0 ||
      sd_bus_add_object_vtable(server, NULL, "/org/plainroot/Settingsd",
                               "org.plainroot.Settingsd", settings, &scheme) < 0 ||
      sd_bus_request_name(server, "org.plainroot.Settingsd", 0) < 0)
    return 1;
  char error[256];
  test_state state = {.client = plainroot_settings_client_create_v1(error, sizeof(error))};
  if (!state.client) {
    fprintf(stderr, "%s\n", error);
    return 1;
  }
  GThread *workers[4];
  state.remaining = G_N_ELEMENTS(workers);
  for (size_t i = 0; i < G_N_ELEMENTS(workers); ++i)
    workers[i] = g_thread_new("settings-reader", read_selection, &state);
  while (g_atomic_int_get(&state.remaining)) {
    int result = sd_bus_process(server, NULL);
    if (result < 0 || (result == 0 && sd_bus_wait(server, 10000) < 0)) return 1;
  }
  for (size_t i = 0; i < G_N_ELEMENTS(workers); ++i) g_thread_join(workers[i]);
  plainroot_settings_client_destroy(state.client);
  sd_bus_flush_close_unref(server);
  return state.failures != 0;
}
