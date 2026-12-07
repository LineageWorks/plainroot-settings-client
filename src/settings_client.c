#include <plainroot/settings/client.h>

#include <errno.h>
#include <glib.h>
#include <math.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <systemd/sd-bus.h>

#define BUS_NAME "org.plainroot.Settingsd"
#define OBJECT_PATH "/org/plainroot/Settingsd"
#define INTERFACE_NAME "org.plainroot.Settingsd"
#define PROPERTIES_INTERFACE "org.freedesktop.DBus.Properties"
#define GET_TIMEOUT_USEC UINT64_C(3000000)
#define APPLY_TIMEOUT_USEC UINT64_C(5000000)

typedef enum notification_type {
  NOTIFICATION_SELECTION,
  NOTIFICATION_WALLPAPER,
  NOTIFICATION_WALLPAPER_STATE,
  NOTIFICATION_VISUALIZER_STATE,
} notification_type;

typedef struct notification {
  notification_type type;
  plainroot_settings_key_v1 key;
  char *first;
  char *second;
  uint64_t revision;
  struct notification *next;
} notification;

struct plainroot_settings_client {
  sd_bus *bus;
  sd_bus_slot *selection_slot;
  sd_bus_slot *wallpaper_slot;
  sd_bus_slot *wallpaper_state_slot;
  sd_bus_slot *visualizer_state_slot;
  GSource *bus_source;
  GMutex mutex;
  gatomicrefcount references;
  GThread *owner_thread;
  gboolean destroying;
  gboolean bus_failed;
  plainroot_settings_changed_fn selection_callback;
  void *selection_user_data;
  plainroot_settings_wallpaper_changed_fn wallpaper_callback;
  void *wallpaper_user_data;
  plainroot_settings_wallpaper_state_changed_fn wallpaper_state_callback;
  void *wallpaper_state_user_data;
  plainroot_settings_visualizer_state_changed_fn visualizer_state_callback;
  void *visualizer_state_user_data;
  notification *notifications_head;
  notification *notifications_tail;
};

typedef struct bus_source {
  GSource source;
  plainroot_settings_client *client;
  gpointer fd_tag;
  GIOCondition poll_events;
  gint64 deadline_usec;
} bus_source;

static void set_error(char *buffer, size_t size, const char *name,
                      const char *message, int error_number) {
  if (buffer == NULL || size == 0) return;
  if (name != NULL && message != NULL) {
    (void)snprintf(buffer, size, "%s: %s", name, message);
  } else if (message != NULL) {
    (void)snprintf(buffer, size, "%s", message);
  } else if (error_number < 0) {
    (void)snprintf(buffer, size, "%s", strerror(-error_number));
  } else {
    (void)snprintf(buffer, size, "unknown D-Bus error");
  }
}

static gboolean error_name_is(const sd_bus_error *error,
                              const char *expected_name) {
  return error != NULL && error->name != NULL &&
         strcmp(error->name, expected_name) == 0;
}

static plainroot_settings_result_v1 result_from_error(
    int error_number, const sd_bus_error *error) {
  if (error_number == -EINVAL ||
      error_name_is(error, "org.plainroot.Settingsd.Error.InvalidArgument") ||
      error_name_is(error, "org.freedesktop.DBus.Error.InvalidArgs"))
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;
  if (error_number == -ETIMEDOUT ||
      error_name_is(error, "org.freedesktop.DBus.Error.NoReply") ||
      error_name_is(error, "org.freedesktop.DBus.Error.Timeout"))
    return PLAINROOT_SETTINGS_RESULT_TIMEOUT;
  if (error_number == -EACCES || error_number == -EPERM ||
      error_name_is(error,
                    "org.plainroot.Settingsd.Error.PermissionDenied") ||
      error_name_is(error, "org.freedesktop.DBus.Error.AccessDenied") ||
      error_name_is(error, "org.freedesktop.DBus.Error.NotAuthorized") ||
      error_name_is(error, "org.freedesktop.DBus.Error.AuthFailed"))
    return PLAINROOT_SETTINGS_RESULT_PERMISSION_DENIED;
  if (error_name_is(error, "org.plainroot.Settingsd.Error.StorageFailure"))
    return PLAINROOT_SETTINGS_RESULT_STORAGE_FAILURE;
  if (error_name_is(error, "org.plainroot.Settingsd.Error.OperationFailed"))
    return PLAINROOT_SETTINGS_RESULT_OPERATION_ERROR;
  if (error_name_is(error, "org.plainroot.Settingsd.Error.Conflict"))
    return PLAINROOT_SETTINGS_RESULT_CONFLICT;
  if (error_number == -ECONNREFUSED || error_number == -ENOTCONN ||
      error_number == -ECONNRESET || error_number == -EHOSTUNREACH ||
      error_number == -ENOENT ||
      error_name_is(error, "org.freedesktop.DBus.Error.ServiceUnknown") ||
      error_name_is(error, "org.freedesktop.DBus.Error.NameHasNoOwner") ||
      error_name_is(error, "org.freedesktop.DBus.Error.NoServer") ||
      error_name_is(error, "org.freedesktop.DBus.Error.Disconnected"))
    return PLAINROOT_SETTINGS_RESULT_SERVICE_UNAVAILABLE;
  return PLAINROOT_SETTINGS_RESULT_BUS_ERROR;
}

static void client_ref(plainroot_settings_client *client) {
  g_atomic_ref_count_inc(&client->references);
}

static void free_notification(notification *item) {
  if (item == NULL) return;
  free(item->first);
  free(item->second);
  free(item);
}

static char *copy_string(const char *value) {
  const size_t size = strlen(value) + 1;
  char *copy = malloc(size);
  if (copy != NULL) memcpy(copy, value, size);
  return copy;
}

static void client_unref(plainroot_settings_client *client) {
  if (!g_atomic_ref_count_dec(&client->references)) return;
  notification *item = client->notifications_head;
  while (item != NULL) {
    notification *next = item->next;
    free_notification(item);
    item = next;
  }
  sd_bus_slot_unref(client->selection_slot);
  sd_bus_slot_unref(client->wallpaper_slot);
  sd_bus_slot_unref(client->wallpaper_state_slot);
  sd_bus_slot_unref(client->visualizer_state_slot);
  if (client->bus != NULL) {
    sd_bus_close(client->bus);
    sd_bus_unref(client->bus);
  }
  g_mutex_clear(&client->mutex);
  free(client);
}

/* The bus mutex is held by every caller of this function. */
static void queue_notification(plainroot_settings_client *client,
                               notification_type type,
                               plainroot_settings_key_v1 key,
                               const char *first, const char *second,
                               uint64_t revision) {
  notification *item = calloc(1, sizeof(*item));
  if (item == NULL) return;
  item->type = type;
  item->key = key;
  item->revision = revision;
  item->first = copy_string(first == NULL ? "" : first);
  if (second != NULL) item->second = copy_string(second);
  if (item->first == NULL || (second != NULL && item->second == NULL)) {
    free_notification(item);
    return;
  }
  if (client->notifications_tail != NULL)
    client->notifications_tail->next = item;
  else
    client->notifications_head = item;
  client->notifications_tail = item;
}

/* The caller holds the mutex until all request and reply references are
 * released. Messages themselves hold references to their sd_bus. */
static int call_method_locked(plainroot_settings_client *client,
                              const char *interface, const char *method,
                              uint64_t timeout_usec, sd_bus_error *error,
                              sd_bus_message **reply, const char *types, ...) {
  sd_bus_message *request = NULL;
  if (client->destroying || client->bus_failed || client->bus == NULL)
    return -ENOTCONN;
  int result = sd_bus_message_new_method_call(client->bus, &request, BUS_NAME,
                                              OBJECT_PATH, interface, method);
  if (result < 0) return result;
  if (types != NULL && types[0] != '\0') {
    va_list arguments;
    va_start(arguments, types);
    result = sd_bus_message_appendv(request, types, arguments);
    va_end(arguments);
  }
  if (result >= 0)
    result = sd_bus_call(client->bus, request, timeout_usec, error, reply);
  sd_bus_message_unref(request);
  return result;
}

static plainroot_settings_result_v1 finish_call(
    int call_result, const sd_bus_error *error,
    char *error_buffer, size_t error_buffer_size) {
  if (call_result >= 0) return PLAINROOT_SETTINGS_RESULT_OK;
  set_error(error_buffer, error_buffer_size,
            error == NULL ? NULL : error->name,
            error == NULL ? NULL : error->message, call_result);
  return result_from_error(call_result, error);
}

static plainroot_settings_result_v1 get_string_property(
    plainroot_settings_client *client, const char *property, char *value,
    size_t value_size, char *error_buffer, size_t error_buffer_size) {
  sd_bus_error error = SD_BUS_ERROR_NULL;
  sd_bus_message *reply = NULL;
  const char *text = NULL;
  int result;
  if (client == NULL || property == NULL || value == NULL || value_size == 0)
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;
  g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&client->mutex);
  result = call_method_locked(client, PROPERTIES_INTERFACE, "Get",
                              GET_TIMEOUT_USEC, &error, &reply, "ss",
                              INTERFACE_NAME, property);
  if (result < 0) {
    plainroot_settings_result_v1 mapped =
        finish_call(result, &error, error_buffer, error_buffer_size);
    sd_bus_error_free(&error);
    return mapped;
  }
  result = sd_bus_message_enter_container(reply, SD_BUS_TYPE_VARIANT, "s");
  if (result > 0) result = sd_bus_message_read(reply, "s", &text);
  if (result <= 0 || text == NULL) {
    set_error(error_buffer, error_buffer_size, NULL,
              "settings property reply was not a string", 0);
    sd_bus_message_unref(reply);
    sd_bus_error_free(&error);
    return PLAINROOT_SETTINGS_RESULT_BUS_ERROR;
  }
  const size_t length = strlen(text);
  if (length + 1 > value_size) {
    set_error(error_buffer, error_buffer_size, NULL,
              "settings value does not fit the destination buffer", 0);
    sd_bus_message_unref(reply);
    sd_bus_error_free(&error);
    return PLAINROOT_SETTINGS_RESULT_BUFFER_TOO_SMALL;
  }
  memcpy(value, text, length + 1);
  sd_bus_message_unref(reply);
  sd_bus_error_free(&error);
  return PLAINROOT_SETTINGS_RESULT_OK;
}

static plainroot_settings_result_v1 set_string_property(
    plainroot_settings_client *client, const char *property, const char *value,
    char *error_buffer, size_t error_buffer_size) {
  sd_bus_error error = SD_BUS_ERROR_NULL;
  sd_bus_message *reply = NULL;
  int result;
  if (client == NULL || property == NULL || value == NULL)
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;
  g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&client->mutex);
  result = call_method_locked(client, PROPERTIES_INTERFACE, "Set", GET_TIMEOUT_USEC,
                              &error, &reply, "ssv", INTERFACE_NAME, property, "s", value);
  if (result < 0) {
    plainroot_settings_result_v1 mapped =
        finish_call(result, &error, error_buffer, error_buffer_size);
    sd_bus_error_free(&error);
    return mapped;
  }
  sd_bus_message_unref(reply);
  sd_bus_error_free(&error);
  return PLAINROOT_SETTINGS_RESULT_OK;
}

static void bus_source_finalize(GSource *source) {
  bus_source *watch = (bus_source *)source;
  client_unref(watch->client);
}

static GIOCondition poll_events_to_glib(int events) {
  GIOCondition condition = G_IO_ERR | G_IO_HUP | G_IO_NVAL;
  if ((events & POLLIN) != 0) condition |= G_IO_IN;
  if ((events & POLLOUT) != 0) condition |= G_IO_OUT;
  if ((events & POLLPRI) != 0) condition |= G_IO_PRI;
  return condition;
}

static gboolean bus_source_prepare(GSource *source, gint *timeout_milliseconds) {
  bus_source *watch = (bus_source *)source;
  plainroot_settings_client *client = watch->client;
  uint64_t deadline = UINT64_MAX;
  int events;
  int result;
  *timeout_milliseconds = -1;
  watch->deadline_usec = -1;
  g_mutex_lock(&client->mutex);
  if (client->destroying || client->bus_failed || client->bus == NULL) {
    g_mutex_unlock(&client->mutex);
    return TRUE;
  }
  events = sd_bus_get_events(client->bus);
  if (events >= 0) result = sd_bus_get_timeout(client->bus, &deadline);
  else result = events;
  if (events < 0 || result < 0) {
    client->bus_failed = TRUE;
    g_mutex_unlock(&client->mutex);
    return TRUE;
  }
  const GIOCondition poll_events = poll_events_to_glib(events);
  if (poll_events != watch->poll_events) {
    g_source_modify_unix_fd(source, watch->fd_tag, poll_events);
    watch->poll_events = poll_events;
  }
  g_mutex_unlock(&client->mutex);
  if (deadline != UINT64_MAX) {
    const gint64 now = g_get_monotonic_time();
    watch->deadline_usec = deadline > G_MAXINT64 ? G_MAXINT64 : (gint64)deadline;
    if (watch->deadline_usec <= now) return TRUE;
    const uint64_t remaining = (uint64_t)(watch->deadline_usec - now);
    const uint64_t milliseconds = (remaining + 999U) / 1000U;
    *timeout_milliseconds = milliseconds > G_MAXINT
        ? G_MAXINT : (gint)milliseconds;
  }
  return FALSE;
}

static gboolean bus_source_check(GSource *source) {
  bus_source *watch = (bus_source *)source;
  const GIOCondition condition =
      g_source_query_unix_fd(source, watch->fd_tag);
  if ((condition & (G_IO_IN | G_IO_OUT | G_IO_PRI | G_IO_ERR | G_IO_HUP |
                    G_IO_NVAL)) != 0)
    return TRUE;
  return watch->deadline_usec >= 0 &&
         g_get_monotonic_time() >= watch->deadline_usec;
}

static int process_bus_locked(plainroot_settings_client *client) {
  int result;
  if (client->destroying || client->bus_failed || client->bus == NULL)
    return -ENOTCONN;
  do {
    result = sd_bus_process(client->bus, NULL);
  } while (result > 0 || result == -EINTR);
  if (result < 0) client->bus_failed = TRUE;
  return result;
}

static gboolean bus_source_dispatch(GSource *source, GSourceFunc callback,
                                    gpointer user_data) {
  bus_source *watch = (bus_source *)source;
  plainroot_settings_client *client = watch->client;
  int result;
  (void)callback;
  (void)user_data;
  g_mutex_lock(&client->mutex);
  result = process_bus_locked(client);
  g_mutex_unlock(&client->mutex);
  return result >= 0;
}

static GSourceFuncs bus_source_functions = {
  .prepare = bus_source_prepare,
  .check = bus_source_check,
  .dispatch = bus_source_dispatch,
  .finalize = bus_source_finalize,
};

static int selection_changed(sd_bus_message *message, void *user_data,
                             sd_bus_error *error) {
  plainroot_settings_client *client = user_data;
  const char *changed_interface = NULL;
  const char *active_theme = NULL;
  const char *color_scheme = NULL;
  const char *default_output = NULL;
  int result;
  (void)error;
  result = sd_bus_message_read(message, "s", &changed_interface);
  if (result <= 0 || changed_interface == NULL ||
      strcmp(changed_interface, INTERFACE_NAME) != 0)
    return 0;
  result = sd_bus_message_enter_container(message, SD_BUS_TYPE_ARRAY,
                                          "{sv}");
  if (result <= 0) return 0;
  while ((result = sd_bus_message_enter_container(
              message, SD_BUS_TYPE_DICT_ENTRY, "sv")) > 0) {
    const char *name = NULL;
    const char *value = NULL;
    char type = 0;
    const char *contents = NULL;
    if (sd_bus_message_read(message, "s", &name) <= 0 || name == NULL) {
      (void)sd_bus_message_skip(message, "v");
    } else if (sd_bus_message_peek_type(message, &type, &contents) > 0 &&
               type == SD_BUS_TYPE_VARIANT && contents != NULL &&
               strcmp(contents, "s") == 0 &&
               sd_bus_message_enter_container(message, SD_BUS_TYPE_VARIANT,
                                               "s") > 0) {
      if (sd_bus_message_read(message, "s", &value) > 0 && value != NULL) {
        if (strcmp(name, "ActiveTheme") == 0) active_theme = value;
        else if (strcmp(name, "ColorScheme") == 0) color_scheme = value;
        else if (strcmp(name, "DefaultOutput") == 0) default_output = value;
      }
      (void)sd_bus_message_exit_container(message);
    } else {
      (void)sd_bus_message_skip(message, "v");
    }
    (void)sd_bus_message_exit_container(message);
  }
  (void)sd_bus_message_exit_container(message);
  if (active_theme != NULL)
    queue_notification(client, NOTIFICATION_SELECTION,
                       PLAINROOT_SETTINGS_KEY_ACTIVE_THEME, active_theme, NULL, 0);
  if (color_scheme != NULL)
    queue_notification(client, NOTIFICATION_SELECTION,
                       PLAINROOT_SETTINGS_KEY_COLOR_SCHEME, color_scheme, NULL, 0);
  if (default_output != NULL)
    queue_notification(client, NOTIFICATION_SELECTION,
                       PLAINROOT_SETTINGS_KEY_DEFAULT_OUTPUT, default_output,
                       NULL, 0);
  return 0;
}

static int wallpaper_changed(sd_bus_message *message, void *user_data,
                             sd_bus_error *error) {
  plainroot_settings_client *client = user_data;
  const char *output_name = NULL;
  const char *path = NULL;
  (void)error;
  if (sd_bus_message_read(message, "ss", &output_name, &path) > 0 &&
      output_name != NULL && path != NULL)
    queue_notification(client, NOTIFICATION_WALLPAPER,
                       PLAINROOT_SETTINGS_KEY_ACTIVE_THEME, output_name, path, 0);
  return 0;
}

static int wallpaper_state_changed(sd_bus_message *message, void *user_data,
                                   sd_bus_error *error) {
  plainroot_settings_client *client = user_data;
  const char *output_name = NULL;
  uint64_t revision = 0;
  (void)error;
  if (sd_bus_message_read(message, "st", &output_name, &revision) > 0 &&
      output_name != NULL)
    queue_notification(client, NOTIFICATION_WALLPAPER_STATE,
                       PLAINROOT_SETTINGS_KEY_ACTIVE_THEME, output_name, NULL,
                       revision);
  return 0;
}

static int visualizer_state_changed(sd_bus_message *message, void *user_data,
                                    sd_bus_error *error) {
  plainroot_settings_client *client = user_data;
  uint64_t revision = 0;
  (void)error;
  if (sd_bus_message_read(message, "t", &revision) > 0)
    queue_notification(client, NOTIFICATION_VISUALIZER_STATE,
                       PLAINROOT_SETTINGS_KEY_ACTIVE_THEME, NULL, NULL,
                       revision);
  return 0;
}

plainroot_settings_client *plainroot_settings_client_create_v1(
    char *error_buffer, size_t error_buffer_size) {
  return plainroot_settings_client_create_with_result_v1(
      error_buffer, error_buffer_size, NULL);
}

plainroot_settings_client *plainroot_settings_client_create_with_result_v1(
    char *error_buffer, size_t error_buffer_size,
    plainroot_settings_result_v1 *result) {
  plainroot_settings_client *client = calloc(1, sizeof(*client));
  bus_source *watch;
  int bus_fd;
  int connection_result;
  if (result != NULL) *result = PLAINROOT_SETTINGS_RESULT_OPERATION_ERROR;
  if (client == NULL) {
    set_error(error_buffer, error_buffer_size, NULL, "out of memory", 0);
    return NULL;
  }
  g_mutex_init(&client->mutex);
  g_atomic_ref_count_init(&client->references);
  client->owner_thread = g_thread_self();
  connection_result = sd_bus_open_user(&client->bus);
  if (connection_result < 0) {
    set_error(error_buffer, error_buffer_size, NULL, NULL, connection_result);
    if (result != NULL)
      *result = result_from_error(connection_result, NULL);
    client_unref(client);
    return NULL;
  }
  connection_result = sd_bus_set_method_call_timeout(client->bus,
                                                     GET_TIMEOUT_USEC);
  if (connection_result < 0) {
    set_error(error_buffer, error_buffer_size, NULL, NULL, connection_result);
    if (result != NULL)
      *result = result_from_error(connection_result, NULL);
    client_unref(client);
    return NULL;
  }
  connection_result = sd_bus_set_exit_on_disconnect(client->bus, 0);
  if (connection_result < 0) {
    set_error(error_buffer, error_buffer_size, NULL, NULL, connection_result);
    if (result != NULL)
      *result = result_from_error(connection_result, NULL);
    client_unref(client);
    return NULL;
  }
  bus_fd = sd_bus_get_fd(client->bus);
  if (bus_fd < 0) {
    set_error(error_buffer, error_buffer_size, NULL, NULL, bus_fd);
    if (result != NULL) *result = result_from_error(bus_fd, NULL);
    client_unref(client);
    return NULL;
  }
  watch = (bus_source *)g_source_new(&bus_source_functions, sizeof(*watch));
  if (watch == NULL) {
    set_error(error_buffer, error_buffer_size, NULL,
              "unable to allocate session-bus source", 0);
    client_unref(client);
    return NULL;
  }
  client_ref(client);
  watch->client = client;
  watch->poll_events = G_IO_IN | G_IO_ERR | G_IO_HUP | G_IO_NVAL;
  watch->deadline_usec = -1;
  watch->fd_tag = g_source_add_unix_fd(
      (GSource *)watch, bus_fd, watch->poll_events);
  g_source_set_name((GSource *)watch, "plainroot-settings-client-sd-bus");
  if (g_source_attach((GSource *)watch, g_main_context_default()) == 0) {
    g_source_destroy((GSource *)watch);
    g_source_unref((GSource *)watch);
    set_error(error_buffer, error_buffer_size, NULL,
              "unable to attach session-bus source to the default context", 0);
    client_unref(client);
    return NULL;
  }
  client->bus_source = (GSource *)watch;
  if (result != NULL) *result = PLAINROOT_SETTINGS_RESULT_OK;
  return client;
}

void plainroot_settings_client_destroy(plainroot_settings_client *client) {
  GSource *source;
  if (client == NULL) return;
  g_mutex_lock(&client->mutex);
  client->destroying = TRUE;
  source = client->bus_source;
  client->bus_source = NULL;
  g_mutex_unlock(&client->mutex);
  if (source != NULL) {
    g_source_destroy(source);
    g_source_unref(source);
  }
  client_unref(client);
}

plainroot_settings_result_v1
plainroot_settings_client_get_selection_snapshot_v1(
    plainroot_settings_client *client,
    char *active_theme, size_t active_theme_size,
    char *color_scheme, size_t color_scheme_size,
    char *default_output, size_t default_output_size,
    char *error_buffer, size_t error_buffer_size) {
  sd_bus_error error = SD_BUS_ERROR_NULL;
  sd_bus_message *reply = NULL;
  const char *theme = NULL;
  const char *scheme = NULL;
  const char *output = NULL;
  int result;
  if (client == NULL || active_theme == NULL || active_theme_size == 0 ||
      color_scheme == NULL || color_scheme_size == 0 ||
      default_output == NULL || default_output_size == 0)
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;
  g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&client->mutex);
  result = call_method_locked(client, INTERFACE_NAME, "GetSelectionSnapshot",
                              GET_TIMEOUT_USEC, &error, &reply, NULL);
  if (result < 0) {
    plainroot_settings_result_v1 mapped =
        finish_call(result, &error, error_buffer, error_buffer_size);
    sd_bus_error_free(&error);
    return mapped;
  }
  result = sd_bus_message_read(reply, "sss", &theme, &scheme, &output);
  if (result <= 0 || theme == NULL || scheme == NULL || output == NULL) {
    set_error(error_buffer, error_buffer_size, NULL,
              "settings snapshot reply was malformed", 0);
    sd_bus_message_unref(reply);
    sd_bus_error_free(&error);
    return PLAINROOT_SETTINGS_RESULT_BUS_ERROR;
  }
  if (strlen(theme) + 1 > active_theme_size ||
      strlen(scheme) + 1 > color_scheme_size ||
      strlen(output) + 1 > default_output_size) {
    set_error(error_buffer, error_buffer_size, NULL,
              "settings snapshot does not fit the destination buffers", 0);
    sd_bus_message_unref(reply);
    sd_bus_error_free(&error);
    return PLAINROOT_SETTINGS_RESULT_BUFFER_TOO_SMALL;
  }
  memcpy(active_theme, theme, strlen(theme) + 1);
  memcpy(color_scheme, scheme, strlen(scheme) + 1);
  memcpy(default_output, output, strlen(output) + 1);
  sd_bus_message_unref(reply);
  sd_bus_error_free(&error);
  return PLAINROOT_SETTINGS_RESULT_OK;
}

static plainroot_settings_result_v1 get_appearance_snapshot(
    plainroot_settings_client *client, const char *output_name,
    char *active_theme, size_t active_theme_size,
    char *gtk_theme, size_t gtk_theme_size,
    char *color_scheme, size_t color_scheme_size,
    char *wallpaper_path, size_t wallpaper_path_size, uint64_t *wallpaper_revision,
    char *error_buffer, size_t error_buffer_size) {
  sd_bus_error error = SD_BUS_ERROR_NULL;
  sd_bus_message *reply = NULL;
  const char *active = NULL;
  const char *gtk = NULL;
  const char *scheme = NULL;
  const char *wallpaper = NULL;
  uint64_t revision = 0;
  const gboolean use_revision = wallpaper_revision != NULL;
  int result;
  if (client == NULL || output_name == NULL || active_theme == NULL ||
      active_theme_size == 0 || gtk_theme == NULL || gtk_theme_size == 0 ||
      color_scheme == NULL || color_scheme_size == 0 ||
      (!use_revision && (wallpaper_path == NULL || wallpaper_path_size == 0)))
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;
  g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&client->mutex);
  result = call_method_locked(client, INTERFACE_NAME,
                              use_revision ? "GetAppearanceSnapshotV2"
                                           : "GetAppearanceSnapshot",
                              GET_TIMEOUT_USEC, &error, &reply, "s", output_name);
  if (result < 0) {
    plainroot_settings_result_v1 mapped =
        finish_call(result, &error, error_buffer, error_buffer_size);
    sd_bus_error_free(&error);
    return mapped;
  }
  result = use_revision
      ? sd_bus_message_read(reply, "ssst", &active, &gtk, &scheme, &revision)
      : sd_bus_message_read(reply, "ssss", &active, &gtk, &scheme, &wallpaper);
  if (result <= 0 || active == NULL || gtk == NULL || scheme == NULL ||
      (!use_revision && wallpaper == NULL)) {
    set_error(error_buffer, error_buffer_size, NULL,
              "appearance snapshot reply was malformed", 0);
    sd_bus_message_unref(reply);
    sd_bus_error_free(&error);
    return PLAINROOT_SETTINGS_RESULT_BUS_ERROR;
  }
  if (strlen(active) + 1 > active_theme_size ||
      strlen(gtk) + 1 > gtk_theme_size ||
      strlen(scheme) + 1 > color_scheme_size ||
      (!use_revision && strlen(wallpaper) + 1 > wallpaper_path_size)) {
    set_error(error_buffer, error_buffer_size, NULL,
              "appearance snapshot does not fit the destination buffers", 0);
    sd_bus_message_unref(reply);
    sd_bus_error_free(&error);
    return PLAINROOT_SETTINGS_RESULT_BUFFER_TOO_SMALL;
  }
  memcpy(active_theme, active, strlen(active) + 1);
  memcpy(gtk_theme, gtk, strlen(gtk) + 1);
  memcpy(color_scheme, scheme, strlen(scheme) + 1);
  if (use_revision)
    *wallpaper_revision = revision;
  else
    memcpy(wallpaper_path, wallpaper, strlen(wallpaper) + 1);
  sd_bus_message_unref(reply);
  sd_bus_error_free(&error);
  return PLAINROOT_SETTINGS_RESULT_OK;
}

plainroot_settings_result_v1
plainroot_settings_client_get_appearance_snapshot_v1(
    plainroot_settings_client *client, const char *output_name,
    char *active_theme, size_t active_theme_size,
    char *gtk_theme, size_t gtk_theme_size,
    char *color_scheme, size_t color_scheme_size,
    char *wallpaper_path, size_t wallpaper_path_size,
    char *error_buffer, size_t error_buffer_size) {
  return get_appearance_snapshot(client, output_name,
      active_theme, active_theme_size, gtk_theme, gtk_theme_size,
      color_scheme, color_scheme_size, wallpaper_path, wallpaper_path_size,
      NULL, error_buffer, error_buffer_size);
}

plainroot_settings_result_v1
plainroot_settings_client_get_appearance_snapshot_v2(
    plainroot_settings_client *client, const char *output_name,
    char *active_theme, size_t active_theme_size,
    char *gtk_theme, size_t gtk_theme_size,
    char *color_scheme, size_t color_scheme_size,
    uint64_t *wallpaper_revision,
    char *error_buffer, size_t error_buffer_size) {
  if (wallpaper_revision == NULL)
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;
  return get_appearance_snapshot(client, output_name,
      active_theme, active_theme_size, gtk_theme, gtk_theme_size,
      color_scheme, color_scheme_size, NULL, 0, wallpaper_revision,
      error_buffer, error_buffer_size);
}

static plainroot_settings_result_v1 apply_appearance(
    plainroot_settings_client *client,
    const char *expected_active_theme, const char *expected_gtk_theme,
    const char *expected_color_scheme, const char *expected_wallpaper_path,
    uint64_t expected_wallpaper_revision,
    const char *active_theme, const char *gtk_theme,
    const char *color_scheme, const char *output_name,
    const char *wallpaper_path,
    char *error_buffer, size_t error_buffer_size) {
  sd_bus_error error = SD_BUS_ERROR_NULL;
  sd_bus_message *reply = NULL;
  int result;
  if (client == NULL || expected_active_theme == NULL ||
      expected_gtk_theme == NULL || expected_color_scheme == NULL ||
      active_theme == NULL ||
      gtk_theme == NULL || color_scheme == NULL || output_name == NULL ||
      wallpaper_path == NULL)
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;
  g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&client->mutex);
  if (expected_wallpaper_path == NULL)
    result = call_method_locked(client, INTERFACE_NAME, "ApplyAppearanceV2",
                                APPLY_TIMEOUT_USEC, &error, &reply, "ssstsssss",
                                expected_active_theme, expected_gtk_theme,
                                expected_color_scheme, expected_wallpaper_revision,
                                active_theme, gtk_theme, color_scheme, output_name,
                                wallpaper_path);
  else
    result = call_method_locked(client, INTERFACE_NAME, "ApplyAppearance",
                                APPLY_TIMEOUT_USEC, &error, &reply, "sssssssss",
                                expected_active_theme, expected_gtk_theme,
                                expected_color_scheme, expected_wallpaper_path,
                                active_theme, gtk_theme, color_scheme, output_name,
                                wallpaper_path);
  if (result < 0) {
    plainroot_settings_result_v1 mapped =
        finish_call(result, &error, error_buffer, error_buffer_size);
    sd_bus_error_free(&error);
    return mapped;
  }
  sd_bus_message_unref(reply);
  sd_bus_error_free(&error);
  return PLAINROOT_SETTINGS_RESULT_OK;
}

plainroot_settings_result_v1
plainroot_settings_client_apply_appearance_v1(
    plainroot_settings_client *client,
    const char *expected_active_theme, const char *expected_gtk_theme,
    const char *expected_color_scheme, const char *expected_wallpaper_path,
    const char *active_theme, const char *gtk_theme,
    const char *color_scheme, const char *output_name,
    const char *wallpaper_path,
    char *error_buffer, size_t error_buffer_size) {
  if (expected_wallpaper_path == NULL)
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;
  return apply_appearance(client, expected_active_theme, expected_gtk_theme,
      expected_color_scheme, expected_wallpaper_path, 0, active_theme, gtk_theme,
      color_scheme, output_name, wallpaper_path, error_buffer, error_buffer_size);
}

plainroot_settings_result_v1
plainroot_settings_client_apply_appearance_v2(
    plainroot_settings_client *client,
    const char *expected_active_theme, const char *expected_gtk_theme,
    const char *expected_color_scheme, uint64_t expected_wallpaper_revision,
    const char *active_theme, const char *gtk_theme,
    const char *color_scheme, const char *output_name,
    const char *wallpaper_path,
    char *error_buffer, size_t error_buffer_size) {
  return apply_appearance(client, expected_active_theme, expected_gtk_theme,
      expected_color_scheme, NULL, expected_wallpaper_revision, active_theme,
      gtk_theme, color_scheme, output_name, wallpaper_path,
      error_buffer, error_buffer_size);
}

plainroot_settings_result_v1 plainroot_settings_client_get_active_theme_v1(
    plainroot_settings_client *client, char *value, size_t value_size,
    char *error_buffer, size_t error_buffer_size) {
  return get_string_property(client, "ActiveTheme", value, value_size,
                             error_buffer, error_buffer_size);
}

plainroot_settings_result_v1 plainroot_settings_client_get_color_scheme_v1(
    plainroot_settings_client *client, char *value, size_t value_size,
    char *error_buffer, size_t error_buffer_size) {
  return get_string_property(client, "ColorScheme", value, value_size,
                             error_buffer, error_buffer_size);
}

plainroot_settings_result_v1 plainroot_settings_client_get_default_output_v1(
    plainroot_settings_client *client, char *value, size_t value_size,
    char *error_buffer, size_t error_buffer_size) {
  return get_string_property(client, "DefaultOutput", value, value_size,
                             error_buffer, error_buffer_size);
}

plainroot_settings_result_v1 plainroot_settings_client_set_active_theme_v1(
    plainroot_settings_client *client, const char *theme_id,
    char *error_buffer, size_t error_buffer_size) {
  return set_string_property(client, "ActiveTheme", theme_id, error_buffer,
                             error_buffer_size);
}

plainroot_settings_result_v1 plainroot_settings_client_set_gtk_theme_v1(
    plainroot_settings_client *client, const char *theme_name,
    char *error_buffer, size_t error_buffer_size) {
  return set_string_property(client, "GtkTheme", theme_name, error_buffer,
                             error_buffer_size);
}

plainroot_settings_result_v1 plainroot_settings_client_set_color_scheme_v1(
    plainroot_settings_client *client, const char *color_scheme,
    char *error_buffer, size_t error_buffer_size) {
  return set_string_property(client, "ColorScheme", color_scheme,
                             error_buffer, error_buffer_size);
}

plainroot_settings_result_v1 plainroot_settings_client_set_default_output_v1(
    plainroot_settings_client *client, const char *output_name,
    char *error_buffer, size_t error_buffer_size) {
  return set_string_property(client, "DefaultOutput", output_name,
                             error_buffer, error_buffer_size);
}

plainroot_settings_result_v1 plainroot_settings_client_get_wallpaper_for_output_v1(
    plainroot_settings_client *client, const char *output_name, char *value,
    size_t value_size, char *error_buffer, size_t error_buffer_size) {
  sd_bus_error error = SD_BUS_ERROR_NULL;
  sd_bus_message *reply = NULL;
  const char *path = NULL;
  int result;
  if (client == NULL || output_name == NULL || *output_name == '\0' ||
      value == NULL || value_size == 0)
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;
  g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&client->mutex);
  result = call_method_locked(client, INTERFACE_NAME, "GetWallpaperForOutput",
                              GET_TIMEOUT_USEC, &error, &reply, "s", output_name);
  if (result < 0) {
    plainroot_settings_result_v1 mapped =
        finish_call(result, &error, error_buffer, error_buffer_size);
    sd_bus_error_free(&error);
    return mapped;
  }
  result = sd_bus_message_read(reply, "s", &path);
  if (result <= 0 || path == NULL) {
    set_error(error_buffer, error_buffer_size, NULL,
              "wallpaper reply was malformed", 0);
    sd_bus_message_unref(reply);
    sd_bus_error_free(&error);
    return PLAINROOT_SETTINGS_RESULT_BUS_ERROR;
  }
  const size_t length = strlen(path);
  if (length + 1 > value_size) {
    set_error(error_buffer, error_buffer_size, NULL,
              "wallpaper path does not fit the destination buffer", 0);
    sd_bus_message_unref(reply);
    sd_bus_error_free(&error);
    return PLAINROOT_SETTINGS_RESULT_BUFFER_TOO_SMALL;
  }
  memcpy(value, path, length + 1);
  sd_bus_message_unref(reply);
  sd_bus_error_free(&error);
  return PLAINROOT_SETTINGS_RESULT_OK;
}

plainroot_settings_result_v1 plainroot_settings_client_set_wallpaper_for_output_v1(
    plainroot_settings_client *client, const char *output_name,
    const char *wallpaper_path, char *error_buffer,
    size_t error_buffer_size) {
  sd_bus_error error = SD_BUS_ERROR_NULL;
  sd_bus_message *reply = NULL;
  int result;
  if (client == NULL || output_name == NULL || *output_name == '\0' ||
      wallpaper_path == NULL)
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;
  g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&client->mutex);
  result = call_method_locked(client, INTERFACE_NAME, "SetWallpaperForOutput",
                              GET_TIMEOUT_USEC, &error, &reply, "ss", output_name,
                              wallpaper_path);
  if (result < 0) {
    plainroot_settings_result_v1 mapped =
        finish_call(result, &error, error_buffer, error_buffer_size);
    sd_bus_error_free(&error);
    return mapped;
  }
  sd_bus_message_unref(reply);
  sd_bus_error_free(&error);
  return PLAINROOT_SETTINGS_RESULT_OK;
}

static gboolean valid_solid_color(const char *color) {
  if (color == NULL || strlen(color) != 7 || color[0] != '#') return FALSE;
  for (size_t index = 1; index < 7; ++index)
    if (!g_ascii_isxdigit(color[index])) return FALSE;
  return TRUE;
}

static gboolean valid_wallpaper_state_value(
    const plainroot_settings_wallpaper_state_v1 *state,
    const char *image_path, const char *solid_color) {
  if (state == NULL || state->assignment_kind >
          PLAINROOT_SETTINGS_WALLPAPER_SOLID ||
      state->audio_reactive_enabled > 1 || !isfinite(state->audio_gain) ||
      state->audio_gain < 0.0 || state->audio_gain > 10.0 ||
      image_path == NULL || solid_color == NULL)
    return FALSE;
  if (state->assignment_kind == PLAINROOT_SETTINGS_WALLPAPER_NONE)
    return image_path[0] == '\0' && solid_color[0] == '\0';
  if (state->assignment_kind == PLAINROOT_SETTINGS_WALLPAPER_IMAGE)
    return image_path[0] != '\0' && g_path_is_absolute(image_path) &&
           solid_color[0] == '\0';
  return image_path[0] == '\0' && valid_solid_color(solid_color);
}

static gboolean valid_wallpaper_state_input(
    const plainroot_settings_wallpaper_state_v1 *state,
    const char *image_path, const char *solid_color) {
  if (state == NULL || state->struct_size < sizeof(*state) ||
      state->reserved != 0 ||
      !valid_wallpaper_state_value(state, image_path, solid_color))
    return FALSE;
  return TRUE;
}

plainroot_settings_result_v1
plainroot_settings_client_get_wallpaper_state_v1(
    plainroot_settings_client *client, const char *output_name,
    plainroot_settings_wallpaper_state_v1 *state,
    char *image_path, size_t image_path_size,
    char *solid_color, size_t solid_color_size,
    char *error_buffer, size_t error_buffer_size) {
  sd_bus_error error = SD_BUS_ERROR_NULL;
  sd_bus_message *reply = NULL;
  const char *path = NULL;
  const char *color = NULL;
  uint64_t revision = 0;
  uint32_t assignment_kind = 0;
  int audio_reactive_enabled = 0;
  double audio_gain = 1.0;
  int result;
  if (client == NULL || output_name == NULL || output_name[0] == '\0' ||
      state == NULL || state->struct_size < sizeof(*state) ||
      image_path == NULL || image_path_size == 0 || solid_color == NULL ||
      solid_color_size == 0)
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;
  g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&client->mutex);
  result = call_method_locked(client, INTERFACE_NAME, "GetWallpaperState",
                              GET_TIMEOUT_USEC, &error, &reply, "s", output_name);
  if (result < 0) {
    plainroot_settings_result_v1 mapped =
        finish_call(result, &error, error_buffer, error_buffer_size);
    sd_bus_error_free(&error);
    return mapped;
  }
  result = sd_bus_message_read(reply, "tubdss", &revision,
                               &assignment_kind, &audio_reactive_enabled,
                               &audio_gain, &path, &color);
  if (result <= 0 || path == NULL || color == NULL ||
      assignment_kind > PLAINROOT_SETTINGS_WALLPAPER_SOLID ||
      !isfinite(audio_gain) || audio_gain < 0.0 || audio_gain > 10.0 ||
      (audio_reactive_enabled != 0 && audio_reactive_enabled != 1)) {
    set_error(error_buffer, error_buffer_size, NULL,
              "wallpaper state reply was malformed", 0);
    sd_bus_message_unref(reply);
    sd_bus_error_free(&error);
    return PLAINROOT_SETTINGS_RESULT_BUS_ERROR;
  }
  const size_t path_length = strlen(path);
  const size_t color_length = strlen(color);
  if (path_length + 1 > image_path_size ||
      color_length + 1 > solid_color_size) {
    set_error(error_buffer, error_buffer_size, NULL,
              "wallpaper state strings do not fit the destination buffers", 0);
    sd_bus_message_unref(reply);
    sd_bus_error_free(&error);
    return PLAINROOT_SETTINGS_RESULT_BUFFER_TOO_SMALL;
  }
  plainroot_settings_wallpaper_state_v1 updated = {
      .struct_size = sizeof(updated),
      .assignment_kind = assignment_kind,
      .audio_reactive_enabled = (uint32_t)audio_reactive_enabled,
      .revision = revision,
      .audio_gain = audio_gain,
  };
  if (!valid_wallpaper_state_value(&updated, path, color)) {
    set_error(error_buffer, error_buffer_size, NULL,
              "wallpaper state reply had inconsistent assignment fields", 0);
    sd_bus_message_unref(reply);
    sd_bus_error_free(&error);
    return PLAINROOT_SETTINGS_RESULT_BUS_ERROR;
  }
  memcpy(image_path, path, path_length + 1);
  memcpy(solid_color, color, color_length + 1);
  *state = updated;
  sd_bus_message_unref(reply);
  sd_bus_error_free(&error);
  return PLAINROOT_SETTINGS_RESULT_OK;
}

plainroot_settings_result_v1
plainroot_settings_client_apply_wallpaper_state_v1(
    plainroot_settings_client *client, const char *output_name,
    const plainroot_settings_wallpaper_state_v1 *state,
    const char *image_path, const char *solid_color,
    uint64_t *new_revision,
    char *error_buffer, size_t error_buffer_size) {
  sd_bus_error error = SD_BUS_ERROR_NULL;
  sd_bus_message *reply = NULL;
  uint64_t resulting_revision = 0;
  int result;
  if (client == NULL || output_name == NULL || output_name[0] == '\0' ||
      !valid_wallpaper_state_input(state, image_path, solid_color))
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;
  g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&client->mutex);
  result = call_method_locked(client, INTERFACE_NAME, "ApplyWallpaperState",
                              APPLY_TIMEOUT_USEC, &error, &reply,
                              "stubdss", output_name, state->revision,
                              state->assignment_kind,
                              (int)state->audio_reactive_enabled, state->audio_gain,
                              image_path, solid_color);
  if (result < 0) {
    plainroot_settings_result_v1 mapped =
        finish_call(result, &error, error_buffer, error_buffer_size);
    sd_bus_error_free(&error);
    return mapped;
  }
  result = sd_bus_message_read(reply, "t", &resulting_revision);
  if (result <= 0) {
    set_error(error_buffer, error_buffer_size, NULL,
              "wallpaper state apply reply was malformed", 0);
    sd_bus_message_unref(reply);
    sd_bus_error_free(&error);
    return PLAINROOT_SETTINGS_RESULT_BUS_ERROR;
  }
  if (new_revision != NULL) *new_revision = resulting_revision;
  sd_bus_message_unref(reply);
  sd_bus_error_free(&error);
  return PLAINROOT_SETTINGS_RESULT_OK;
}

static gboolean valid_visualizer_color(const char *value) {
  if (value == NULL || value[0] == '\0') return value != NULL;
  if (strlen(value) != 7 || value[0] != '#') return FALSE;
  for (size_t index = 1; index < 7; ++index)
    if (!g_ascii_isxdigit(value[index])) return FALSE;
  return TRUE;
}

static gboolean valid_visualizer_name(const char *value, gboolean allow_empty) {
  if (value == NULL || (!allow_empty && value[0] == '\0') ||
      strlen(value) > 255 || !g_utf8_validate(value, -1, NULL))
    return FALSE;
  for (const char *cursor = value; *cursor != '\0';
       cursor = g_utf8_next_char(cursor))
    if (g_unichar_iscntrl(g_utf8_get_char(cursor))) return FALSE;
  return TRUE;
}

static gboolean valid_visualizer_state_value(
    const plainroot_settings_visualizer_state_v1 *state,
    const char *output_name, const char *source_node_name,
    const char *accent_color) {
  if (state == NULL || state->enabled > 1 ||
      state->source_kind >
          PLAINROOT_SETTINGS_VISUALIZER_SOURCE_OUTPUT_MONITOR_NODE ||
      state->view > PLAINROOT_SETTINGS_VISUALIZER_VIEW_SPECTRUM_WAVES ||
      !isfinite(state->gain) || state->gain < 0.0 || state->gain > 10.0 ||
      state->bar_count < 1 || state->bar_count > 1024 ||
      !valid_visualizer_name(output_name, TRUE) ||
      !valid_visualizer_name(source_node_name,
          state->source_kind ==
              PLAINROOT_SETTINGS_VISUALIZER_SOURCE_DEFAULT_OUTPUT_MONITOR) ||
      !valid_visualizer_color(accent_color))
    return FALSE;
  return state->source_kind !=
             PLAINROOT_SETTINGS_VISUALIZER_SOURCE_DEFAULT_OUTPUT_MONITOR ||
         source_node_name[0] == '\0';
}

plainroot_settings_result_v1
plainroot_settings_client_get_visualizer_state_v1(
    plainroot_settings_client *client,
    plainroot_settings_visualizer_state_v1 *state,
    char *output_name, size_t output_name_size,
    char *source_node_name, size_t source_node_name_size,
    char *accent_color, size_t accent_color_size,
    char *error_buffer, size_t error_buffer_size) {
  sd_bus_error error = SD_BUS_ERROR_NULL;
  sd_bus_message *reply = NULL;
  const char *output = NULL;
  const char *source_node = NULL;
  const char *accent = NULL;
  uint64_t revision = 0;
  uint32_t source_kind = 0;
  uint32_t view = 0;
  uint32_t bar_count = 0;
  int enabled = 0;
  double gain = 0.0;
  int result;
  if (client == NULL || state == NULL || state->struct_size < sizeof(*state) ||
      output_name == NULL || output_name_size == 0 ||
      source_node_name == NULL || source_node_name_size == 0 ||
      accent_color == NULL || accent_color_size == 0)
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;
  g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&client->mutex);
  result = call_method_locked(client, INTERFACE_NAME, "GetVisualizerState",
                              GET_TIMEOUT_USEC, &error, &reply, NULL);
  if (result < 0) {
    plainroot_settings_result_v1 mapped =
        finish_call(result, &error, error_buffer, error_buffer_size);
    sd_bus_error_free(&error);
    return mapped;
  }
  result = sd_bus_message_read(reply, "tbsusudsu", &revision, &enabled,
                               &output, &source_kind, &source_node, &view,
                               &gain, &accent, &bar_count);
  if (result <= 0 || output == NULL || source_node == NULL || accent == NULL) {
    set_error(error_buffer, error_buffer_size, NULL,
              "visualizer state reply was malformed", 0);
    sd_bus_message_unref(reply);
    sd_bus_error_free(&error);
    return PLAINROOT_SETTINGS_RESULT_BUS_ERROR;
  }
  plainroot_settings_visualizer_state_v1 updated = {
      .struct_size = sizeof(updated),
      .update_mask = PLAINROOT_SETTINGS_VISUALIZER_FIELD_ALL,
      .enabled = enabled < 0 ? UINT32_MAX : (uint32_t)enabled,
      .source_kind = source_kind,
      .view = view,
      .bar_count = bar_count,
      .revision = revision,
      .gain = gain,
  };
  if ((enabled != 0 && enabled != 1) ||
      !valid_visualizer_state_value(&updated, output, source_node, accent)) {
    set_error(error_buffer, error_buffer_size, NULL,
              "visualizer state reply violated its schema", 0);
    sd_bus_message_unref(reply);
    sd_bus_error_free(&error);
    return PLAINROOT_SETTINGS_RESULT_BUS_ERROR;
  }
  const size_t output_length = strlen(output);
  const size_t source_node_length = strlen(source_node);
  const size_t accent_length = strlen(accent);
  if (output_length + 1 > output_name_size ||
      source_node_length + 1 > source_node_name_size ||
      accent_length + 1 > accent_color_size) {
    set_error(error_buffer, error_buffer_size, NULL,
              "visualizer state strings do not fit the destination buffers", 0);
    sd_bus_message_unref(reply);
    sd_bus_error_free(&error);
    return PLAINROOT_SETTINGS_RESULT_BUFFER_TOO_SMALL;
  }
  memcpy(output_name, output, output_length + 1);
  memcpy(source_node_name, source_node, source_node_length + 1);
  memcpy(accent_color, accent, accent_length + 1);
  *state = updated;
  sd_bus_message_unref(reply);
  sd_bus_error_free(&error);
  return PLAINROOT_SETTINGS_RESULT_OK;
}

plainroot_settings_result_v1
plainroot_settings_client_apply_visualizer_state_v1(
    plainroot_settings_client *client,
    const plainroot_settings_visualizer_state_v1 *state,
    const char *output_name, const char *source_node_name,
    const char *accent_color, uint64_t *new_revision,
    char *error_buffer, size_t error_buffer_size) {
  const uint32_t all_fields = PLAINROOT_SETTINGS_VISUALIZER_FIELD_ALL;
  const uint32_t mask = state == NULL ? 0 : state->update_mask;
  if (client == NULL || state == NULL || state->struct_size < sizeof(*state) ||
      state->reserved != 0 || mask == 0 || (mask & ~all_fields) != 0)
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;

  const char *output_arg = (mask & PLAINROOT_SETTINGS_VISUALIZER_FIELD_OUTPUT)
      ? output_name : "";
  const char *source_node_arg =
      (mask & PLAINROOT_SETTINGS_VISUALIZER_FIELD_SOURCE)
          ? source_node_name : "";
  const char *accent_arg =
      (mask & PLAINROOT_SETTINGS_VISUALIZER_FIELD_ACCENT_COLOR)
          ? accent_color : "";
  plainroot_settings_visualizer_state_v1 selected = *state;
  if ((mask & PLAINROOT_SETTINGS_VISUALIZER_FIELD_ENABLED) == 0)
    selected.enabled = 0;
  if ((mask & PLAINROOT_SETTINGS_VISUALIZER_FIELD_SOURCE) == 0)
    selected.source_kind =
        PLAINROOT_SETTINGS_VISUALIZER_SOURCE_DEFAULT_OUTPUT_MONITOR;
  if ((mask & PLAINROOT_SETTINGS_VISUALIZER_FIELD_VIEW) == 0)
    selected.view = PLAINROOT_SETTINGS_VISUALIZER_VIEW_BARS;
  if ((mask & PLAINROOT_SETTINGS_VISUALIZER_FIELD_GAIN) == 0)
    selected.gain = 1.0;
  if ((mask & PLAINROOT_SETTINGS_VISUALIZER_FIELD_BAR_COUNT) == 0)
    selected.bar_count = 24;
  if (((mask & PLAINROOT_SETTINGS_VISUALIZER_FIELD_ENABLED) != 0 &&
       selected.enabled > 1) ||
      ((mask & PLAINROOT_SETTINGS_VISUALIZER_FIELD_OUTPUT) != 0 &&
       !valid_visualizer_name(output_arg, TRUE)) ||
      ((mask & PLAINROOT_SETTINGS_VISUALIZER_FIELD_SOURCE) != 0 &&
       (selected.source_kind >
            PLAINROOT_SETTINGS_VISUALIZER_SOURCE_OUTPUT_MONITOR_NODE ||
        !valid_visualizer_name(source_node_arg,
            selected.source_kind ==
                PLAINROOT_SETTINGS_VISUALIZER_SOURCE_DEFAULT_OUTPUT_MONITOR) ||
        (selected.source_kind ==
             PLAINROOT_SETTINGS_VISUALIZER_SOURCE_DEFAULT_OUTPUT_MONITOR &&
         source_node_arg[0] != '\0'))) ||
      ((mask & PLAINROOT_SETTINGS_VISUALIZER_FIELD_VIEW) != 0 &&
       selected.view > PLAINROOT_SETTINGS_VISUALIZER_VIEW_SPECTRUM_WAVES) ||
      ((mask & PLAINROOT_SETTINGS_VISUALIZER_FIELD_GAIN) != 0 &&
       (!isfinite(selected.gain) || selected.gain < 0.0 ||
        selected.gain > 10.0)) ||
      ((mask & PLAINROOT_SETTINGS_VISUALIZER_FIELD_ACCENT_COLOR) != 0 &&
       !valid_visualizer_color(accent_arg)) ||
      ((mask & PLAINROOT_SETTINGS_VISUALIZER_FIELD_BAR_COUNT) != 0 &&
       (selected.bar_count < 1 || selected.bar_count > 1024)))
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;

  sd_bus_error error = SD_BUS_ERROR_NULL;
  sd_bus_message *reply = NULL;
  uint64_t resulting_revision = 0;
  g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&client->mutex);
  int result = call_method_locked(client, INTERFACE_NAME, "ApplyVisualizerState",
                                  APPLY_TIMEOUT_USEC, &error, &reply,
                                  "tubsusudsu", state->revision, mask,
                                  (int)selected.enabled, output_arg,
                                  selected.source_kind, source_node_arg,
                                  selected.view, selected.gain, accent_arg,
                                  selected.bar_count);
  if (result < 0) {
    plainroot_settings_result_v1 mapped =
        finish_call(result, &error, error_buffer, error_buffer_size);
    sd_bus_error_free(&error);
    return mapped;
  }
  result = sd_bus_message_read(reply, "t", &resulting_revision);
  if (result <= 0) {
    set_error(error_buffer, error_buffer_size, NULL,
              "visualizer state apply reply was malformed", 0);
    sd_bus_message_unref(reply);
    sd_bus_error_free(&error);
    return PLAINROOT_SETTINGS_RESULT_BUS_ERROR;
  }
  if (new_revision != NULL) *new_revision = resulting_revision;
  sd_bus_message_unref(reply);
  sd_bus_error_free(&error);
  return PLAINROOT_SETTINGS_RESULT_OK;
}

plainroot_settings_result_v1 plainroot_settings_client_subscribe_changes_v1(
    plainroot_settings_client *client,
    plainroot_settings_changed_fn callback, void *user_data) {
  static const char match[] =
      "type='signal',sender='org.plainroot.Settingsd',"
      "interface='org.freedesktop.DBus.Properties',"
      "member='PropertiesChanged',path='/org/plainroot/Settingsd'";
  sd_bus_error error = SD_BUS_ERROR_NULL;
  int result;
  if (client == NULL || callback == NULL)
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;
  g_mutex_lock(&client->mutex);
  if (client->destroying || client->bus_failed || client->bus == NULL) {
    g_mutex_unlock(&client->mutex);
    return PLAINROOT_SETTINGS_RESULT_SERVICE_UNAVAILABLE;
  }
  sd_bus_slot_unref(client->selection_slot);
  client->selection_slot = NULL;
  client->selection_callback = callback;
  client->selection_user_data = user_data;
  result = sd_bus_add_match(client->bus, &client->selection_slot, match,
                            selection_changed, client);
  g_mutex_unlock(&client->mutex);
  if (result < 0) {
    plainroot_settings_result_v1 mapped = result_from_error(result, &error);
    sd_bus_error_free(&error);
    return mapped == PLAINROOT_SETTINGS_RESULT_BUS_ERROR
        ? PLAINROOT_SETTINGS_RESULT_OPERATION_ERROR : mapped;
  }
  return PLAINROOT_SETTINGS_RESULT_OK;
}

plainroot_settings_result_v1
plainroot_settings_client_subscribe_wallpaper_changes_v1(
    plainroot_settings_client *client,
    plainroot_settings_wallpaper_changed_fn callback, void *user_data) {
  static const char match[] =
      "type='signal',sender='org.plainroot.Settingsd',"
      "interface='org.plainroot.Settingsd',"
      "member='WallpaperForOutputChanged',path='/org/plainroot/Settingsd'";
  sd_bus_error error = SD_BUS_ERROR_NULL;
  int result;
  if (client == NULL || callback == NULL)
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;
  g_mutex_lock(&client->mutex);
  if (client->destroying || client->bus_failed || client->bus == NULL) {
    g_mutex_unlock(&client->mutex);
    return PLAINROOT_SETTINGS_RESULT_SERVICE_UNAVAILABLE;
  }
  sd_bus_slot_unref(client->wallpaper_slot);
  client->wallpaper_slot = NULL;
  client->wallpaper_callback = callback;
  client->wallpaper_user_data = user_data;
  result = sd_bus_add_match(client->bus, &client->wallpaper_slot, match,
                            wallpaper_changed, client);
  g_mutex_unlock(&client->mutex);
  if (result < 0) {
    plainroot_settings_result_v1 mapped = result_from_error(result, &error);
    sd_bus_error_free(&error);
    return mapped == PLAINROOT_SETTINGS_RESULT_BUS_ERROR
        ? PLAINROOT_SETTINGS_RESULT_OPERATION_ERROR : mapped;
  }
  return PLAINROOT_SETTINGS_RESULT_OK;
}

plainroot_settings_result_v1
plainroot_settings_client_subscribe_wallpaper_state_changes_v1(
    plainroot_settings_client *client,
    plainroot_settings_wallpaper_state_changed_fn callback,
    void *user_data) {
  static const char match[] =
      "type='signal',sender='org.plainroot.Settingsd',"
      "interface='org.plainroot.Settingsd',"
      "member='WallpaperStateChanged',path='/org/plainroot/Settingsd'";
  sd_bus_error error = SD_BUS_ERROR_NULL;
  int result;
  if (client == NULL || callback == NULL)
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;
  g_mutex_lock(&client->mutex);
  if (client->destroying || client->bus_failed || client->bus == NULL) {
    g_mutex_unlock(&client->mutex);
    return PLAINROOT_SETTINGS_RESULT_SERVICE_UNAVAILABLE;
  }
  sd_bus_slot_unref(client->wallpaper_state_slot);
  client->wallpaper_state_slot = NULL;
  client->wallpaper_state_callback = callback;
  client->wallpaper_state_user_data = user_data;
  result = sd_bus_add_match(client->bus, &client->wallpaper_state_slot, match,
                            wallpaper_state_changed, client);
  g_mutex_unlock(&client->mutex);
  if (result < 0) {
    plainroot_settings_result_v1 mapped = result_from_error(result, &error);
    sd_bus_error_free(&error);
    return mapped == PLAINROOT_SETTINGS_RESULT_BUS_ERROR
        ? PLAINROOT_SETTINGS_RESULT_OPERATION_ERROR : mapped;
  }
  return PLAINROOT_SETTINGS_RESULT_OK;
}

plainroot_settings_result_v1
plainroot_settings_client_subscribe_visualizer_state_changes_v1(
    plainroot_settings_client *client,
    plainroot_settings_visualizer_state_changed_fn callback,
    void *user_data) {
  static const char match[] =
      "type='signal',sender='org.plainroot.Settingsd',"
      "interface='org.plainroot.Settingsd',"
      "member='VisualizerStateChanged',path='/org/plainroot/Settingsd'";
  sd_bus_error error = SD_BUS_ERROR_NULL;
  int result;
  if (client == NULL || callback == NULL)
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;
  g_mutex_lock(&client->mutex);
  if (client->destroying || client->bus_failed || client->bus == NULL) {
    g_mutex_unlock(&client->mutex);
    return PLAINROOT_SETTINGS_RESULT_SERVICE_UNAVAILABLE;
  }
  sd_bus_slot_unref(client->visualizer_state_slot);
  client->visualizer_state_slot = NULL;
  client->visualizer_state_callback = callback;
  client->visualizer_state_user_data = user_data;
  result = sd_bus_add_match(client->bus, &client->visualizer_state_slot, match,
                            visualizer_state_changed, client);
  g_mutex_unlock(&client->mutex);
  if (result < 0) {
    plainroot_settings_result_v1 mapped = result_from_error(result, &error);
    sd_bus_error_free(&error);
    return mapped == PLAINROOT_SETTINGS_RESULT_BUS_ERROR
        ? PLAINROOT_SETTINGS_RESULT_OPERATION_ERROR : mapped;
  }
  return PLAINROOT_SETTINGS_RESULT_OK;
}

void plainroot_settings_client_dispatch_v1(plainroot_settings_client *client) {
  if (client == NULL || client->owner_thread != g_thread_self()) return;
  client_ref(client);
  g_mutex_lock(&client->mutex);
  if (!client->destroying && !client->bus_failed)
    (void)process_bus_locked(client);
  g_mutex_unlock(&client->mutex);
  for (;;) {
    notification *item;
    plainroot_settings_changed_fn selection_callback = NULL;
    void *selection_user_data = NULL;
    plainroot_settings_wallpaper_changed_fn wallpaper_callback = NULL;
    void *wallpaper_user_data = NULL;
    plainroot_settings_wallpaper_state_changed_fn wallpaper_state_callback = NULL;
    void *wallpaper_state_user_data = NULL;
    plainroot_settings_visualizer_state_changed_fn visualizer_state_callback = NULL;
    void *visualizer_state_user_data = NULL;
    g_mutex_lock(&client->mutex);
    if (client->destroying || client->notifications_head == NULL) {
      g_mutex_unlock(&client->mutex);
      break;
    }
    item = client->notifications_head;
    client->notifications_head = item->next;
    if (client->notifications_head == NULL)
      client->notifications_tail = NULL;
    if (item->type == NOTIFICATION_SELECTION) {
      selection_callback = client->selection_callback;
      selection_user_data = client->selection_user_data;
    } else if (item->type == NOTIFICATION_WALLPAPER) {
      wallpaper_callback = client->wallpaper_callback;
      wallpaper_user_data = client->wallpaper_user_data;
    } else if (item->type == NOTIFICATION_WALLPAPER_STATE) {
      wallpaper_state_callback = client->wallpaper_state_callback;
      wallpaper_state_user_data = client->wallpaper_state_user_data;
    } else {
      visualizer_state_callback = client->visualizer_state_callback;
      visualizer_state_user_data = client->visualizer_state_user_data;
    }
    g_mutex_unlock(&client->mutex);
    if (selection_callback != NULL)
      selection_callback(selection_user_data, item->key, item->first);
    else if (wallpaper_callback != NULL)
      wallpaper_callback(wallpaper_user_data, item->first, item->second);
    else if (wallpaper_state_callback != NULL)
      wallpaper_state_callback(wallpaper_state_user_data, item->first,
                               item->revision);
    else if (visualizer_state_callback != NULL)
      visualizer_state_callback(visualizer_state_user_data, item->revision);
    free_notification(item);
  }
  client_unref(client);
}
