#include <plainroot/settings/client.h>

#include <gio/gio.h>
#include <stdio.h>
#include <string.h>

#define BUS_NAME "org.plainroot.Settingsd"
#define OBJECT_PATH "/org/plainroot/Settingsd"
#define INTERFACE_NAME "org.plainroot.Settingsd"

struct plainroot_settings_client {
  GDBusConnection *connection;
  guint selection_subscription;
  guint wallpaper_subscription;
  plainroot_settings_changed_fn selection_callback;
  void *selection_user_data;
  plainroot_settings_wallpaper_changed_fn wallpaper_callback;
  void *wallpaper_user_data;
};

static void set_error(char *buffer, size_t size, const char *message) {
  if (buffer == NULL || size == 0) return;
  g_strlcpy(buffer, message == NULL ? "unknown D-Bus error" : message, size);
}

static gboolean error_has_remote_name(const GError *error,
                                      const char *expected_name) {
  char *remote_name = g_dbus_error_get_remote_error(error);
  gboolean matches = g_strcmp0(remote_name, expected_name) == 0;
  g_free(remote_name);
  return matches;
}

static plainroot_settings_result_v1 result_from_error(const GError *error) {
  if (error == NULL) return PLAINROOT_SETTINGS_RESULT_OPERATION_ERROR;

  if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT) ||
      error_has_remote_name(error,
          "org.plainroot.Settingsd.Error.InvalidArgument") ||
      error_has_remote_name(error, "org.freedesktop.DBus.Error.InvalidArgs"))
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;
  if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT) ||
      error_has_remote_name(error, "org.freedesktop.DBus.Error.NoReply") ||
      error_has_remote_name(error, "org.freedesktop.DBus.Error.Timeout") ||
      g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_NO_REPLY) ||
      g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_TIMEOUT) ||
      g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_TIMED_OUT))
    return PLAINROOT_SETTINGS_RESULT_TIMEOUT;
  if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CONNECTION_REFUSED) ||
      g_error_matches(error, G_IO_ERROR, G_IO_ERROR_NOT_CONNECTED) ||
      g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CLOSED))
    return PLAINROOT_SETTINGS_RESULT_SERVICE_UNAVAILABLE;
  if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED) ||
      error_has_remote_name(error,
          "org.plainroot.Settingsd.Error.PermissionDenied") ||
      error_has_remote_name(error, "org.freedesktop.DBus.Error.AccessDenied") ||
      error_has_remote_name(error, "org.freedesktop.DBus.Error.NotAuthorized") ||
      error_has_remote_name(error, "org.freedesktop.DBus.Error.AuthFailed") ||
      g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_ACCESS_DENIED) ||
      g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_AUTH_FAILED))
    return PLAINROOT_SETTINGS_RESULT_PERMISSION_DENIED;
  if (error_has_remote_name(error,
          "org.plainroot.Settingsd.Error.StorageFailure"))
    return PLAINROOT_SETTINGS_RESULT_STORAGE_FAILURE;
  if (error_has_remote_name(error,
          "org.plainroot.Settingsd.Error.OperationFailed"))
    return PLAINROOT_SETTINGS_RESULT_OPERATION_ERROR;
  if (error_has_remote_name(error,
          "org.plainroot.Settingsd.Error.Conflict"))
    return PLAINROOT_SETTINGS_RESULT_CONFLICT;
  if (error_has_remote_name(error,
          "org.freedesktop.DBus.Error.ServiceUnknown") ||
      error_has_remote_name(error,
          "org.freedesktop.DBus.Error.NameHasNoOwner") ||
      error_has_remote_name(error, "org.freedesktop.DBus.Error.NoServer") ||
      error_has_remote_name(error, "org.freedesktop.DBus.Error.Disconnected") ||
      g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_SERVICE_UNKNOWN) ||
      g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_NAME_HAS_NO_OWNER) ||
      g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_NO_SERVER) ||
      g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_DISCONNECTED))
    return PLAINROOT_SETTINGS_RESULT_SERVICE_UNAVAILABLE;

  return PLAINROOT_SETTINGS_RESULT_BUS_ERROR;
}

static plainroot_settings_result_v1 set_string_property(
    plainroot_settings_client *client, const char *property, const char *value,
    char *error_buffer, size_t error_buffer_size) {
  GError *error = NULL;
  GVariant *reply;
  if (client == NULL || property == NULL || value == NULL)
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;
  reply = g_dbus_connection_call_sync(
      client->connection, BUS_NAME, OBJECT_PATH,
      "org.freedesktop.DBus.Properties", "Set",
      g_variant_new("(ssv)", INTERFACE_NAME, property,
                    g_variant_new_string(value)), NULL,
      G_DBUS_CALL_FLAGS_NONE, 3000, NULL, &error);
  if (reply == NULL) {
    set_error(error_buffer, error_buffer_size, error->message);
    plainroot_settings_result_v1 result = result_from_error(error);
    g_clear_error(&error);
    return result;
  }
  g_variant_unref(reply);
  return PLAINROOT_SETTINGS_RESULT_OK;
}

static plainroot_settings_result_v1 get_string_property(
    plainroot_settings_client *client, const char *property, char *value,
    size_t value_size, char *error_buffer, size_t error_buffer_size) {
  GError *error = NULL;
  GVariant *reply;
  const char *text;
  if (client == NULL || property == NULL || value == NULL || value_size == 0)
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;
  reply = g_dbus_connection_call_sync(
      client->connection, BUS_NAME, OBJECT_PATH,
      "org.freedesktop.DBus.Properties", "Get",
      g_variant_new("(ss)", INTERFACE_NAME, property),
      G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, 3000, NULL, &error);
  if (reply == NULL) {
    set_error(error_buffer, error_buffer_size, error->message);
    plainroot_settings_result_v1 result = result_from_error(error);
    g_clear_error(&error);
    return result;
  }
  GVariant *boxed = g_variant_get_child_value(reply, 0);
  GVariant *inner = g_variant_get_variant(boxed);
  text = g_variant_get_string(inner, NULL);
  const size_t length = strlen(text);
  if (length + 1 > value_size) {
    set_error(error_buffer, error_buffer_size,
              "settings value does not fit the destination buffer");
    g_variant_unref(inner);
    g_variant_unref(boxed);
    g_variant_unref(reply);
    return PLAINROOT_SETTINGS_RESULT_BUFFER_TOO_SMALL;
  }
  memcpy(value, text, length + 1);
  g_variant_unref(inner);
  g_variant_unref(boxed);
  g_variant_unref(reply);
  return PLAINROOT_SETTINGS_RESULT_OK;
}

plainroot_settings_client *plainroot_settings_client_create_v1(
    char *error_buffer, size_t error_buffer_size) {
  return plainroot_settings_client_create_with_result_v1(
      error_buffer, error_buffer_size, NULL);
}

plainroot_settings_client *plainroot_settings_client_create_with_result_v1(
    char *error_buffer, size_t error_buffer_size,
    plainroot_settings_result_v1 *result) {
  GError *error = NULL;
  plainroot_settings_client *client = g_new0(plainroot_settings_client, 1);
  if (result != NULL) *result = PLAINROOT_SETTINGS_RESULT_OPERATION_ERROR;
  client->connection = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &error);
  if (client->connection == NULL) {
    set_error(error_buffer, error_buffer_size, error->message);
    if (result != NULL) *result = result_from_error(error);
    g_clear_error(&error);
    g_free(client);
    return NULL;
  }
  if (result != NULL) *result = PLAINROOT_SETTINGS_RESULT_OK;
  return client;
}

void plainroot_settings_client_destroy(plainroot_settings_client *client) {
  if (client == NULL) return;
  if (client->selection_subscription != 0)
    g_dbus_connection_signal_unsubscribe(client->connection,
                                         client->selection_subscription);
  if (client->wallpaper_subscription != 0)
    g_dbus_connection_signal_unsubscribe(client->connection,
                                         client->wallpaper_subscription);
  g_clear_object(&client->connection);
  g_free(client);
}

plainroot_settings_result_v1
plainroot_settings_client_get_selection_snapshot_v1(
    plainroot_settings_client *client,
    char *active_theme, size_t active_theme_size,
    char *color_scheme, size_t color_scheme_size,
    char *default_output, size_t default_output_size,
    char *error_buffer, size_t error_buffer_size) {
  GError *error = NULL;
  GVariant *reply;
  const char *theme;
  const char *scheme;
  const char *output;
  if (client == NULL || active_theme == NULL || active_theme_size == 0 ||
      color_scheme == NULL || color_scheme_size == 0 ||
      default_output == NULL || default_output_size == 0)
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;

  reply = g_dbus_connection_call_sync(
      client->connection, BUS_NAME, OBJECT_PATH, INTERFACE_NAME,
      "GetSelectionSnapshot", NULL, G_VARIANT_TYPE("(sss)"),
      G_DBUS_CALL_FLAGS_NONE, 3000, NULL, &error);
  if (reply == NULL) {
    set_error(error_buffer, error_buffer_size, error->message);
    plainroot_settings_result_v1 result = result_from_error(error);
    g_clear_error(&error);
    return result;
  }

  g_variant_get(reply, "(&s&s&s)", &theme, &scheme, &output);
  if (strlen(theme) + 1 > active_theme_size ||
      strlen(scheme) + 1 > color_scheme_size ||
      strlen(output) + 1 > default_output_size) {
    set_error(error_buffer, error_buffer_size,
              "settings snapshot does not fit the destination buffers");
    g_variant_unref(reply);
    return PLAINROOT_SETTINGS_RESULT_BUFFER_TOO_SMALL;
  }
  memcpy(active_theme, theme, strlen(theme) + 1);
  memcpy(color_scheme, scheme, strlen(scheme) + 1);
  memcpy(default_output, output, strlen(output) + 1);
  g_variant_unref(reply);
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
  GError *error = NULL;
  GVariant *reply;
  const char *active;
  const char *gtk;
  const char *scheme;
  const char *wallpaper;
  if (client == NULL || output_name == NULL || active_theme == NULL ||
      active_theme_size == 0 || gtk_theme == NULL || gtk_theme_size == 0 ||
      color_scheme == NULL || color_scheme_size == 0 || wallpaper_path == NULL ||
      wallpaper_path_size == 0)
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;
  reply = g_dbus_connection_call_sync(
      client->connection, BUS_NAME, OBJECT_PATH, INTERFACE_NAME,
      "GetAppearanceSnapshot", g_variant_new("(s)", output_name),
      G_VARIANT_TYPE("(ssss)"), G_DBUS_CALL_FLAGS_NONE, 3000, NULL, &error);
  if (reply == NULL) {
    set_error(error_buffer, error_buffer_size, error->message);
    plainroot_settings_result_v1 result = result_from_error(error);
    g_clear_error(&error);
    return result;
  }
  g_variant_get(reply, "(&s&s&s&s)", &active, &gtk, &scheme, &wallpaper);
  if (strlen(active) + 1 > active_theme_size ||
      strlen(gtk) + 1 > gtk_theme_size ||
      strlen(scheme) + 1 > color_scheme_size ||
      strlen(wallpaper) + 1 > wallpaper_path_size) {
    set_error(error_buffer, error_buffer_size,
              "appearance snapshot does not fit the destination buffers");
    g_variant_unref(reply);
    return PLAINROOT_SETTINGS_RESULT_BUFFER_TOO_SMALL;
  }
  memcpy(active_theme, active, strlen(active) + 1);
  memcpy(gtk_theme, gtk, strlen(gtk) + 1);
  memcpy(color_scheme, scheme, strlen(scheme) + 1);
  memcpy(wallpaper_path, wallpaper, strlen(wallpaper) + 1);
  g_variant_unref(reply);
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
  GError *error = NULL;
  GVariant *reply;
  if (client == NULL || expected_active_theme == NULL ||
      expected_gtk_theme == NULL || expected_color_scheme == NULL ||
      expected_wallpaper_path == NULL || active_theme == NULL ||
      gtk_theme == NULL || color_scheme == NULL || output_name == NULL ||
      wallpaper_path == NULL)
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;
  reply = g_dbus_connection_call_sync(
      client->connection, BUS_NAME, OBJECT_PATH, INTERFACE_NAME,
      "ApplyAppearance",
      g_variant_new("(sssssssss)", expected_active_theme,
                    expected_gtk_theme, expected_color_scheme,
                    expected_wallpaper_path, active_theme, gtk_theme,
                    color_scheme, output_name, wallpaper_path),
      NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, &error);
  if (reply == NULL) {
    set_error(error_buffer, error_buffer_size, error->message);
    plainroot_settings_result_v1 result = result_from_error(error);
    g_clear_error(&error);
    return result;
  }
  g_variant_unref(reply);
  return PLAINROOT_SETTINGS_RESULT_OK;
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
  GError *error = NULL;
  GVariant *reply;
  const char *path;
  if (client == NULL || output_name == NULL || *output_name == '\0' ||
      value == NULL || value_size == 0)
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;
  reply = g_dbus_connection_call_sync(
      client->connection, BUS_NAME, OBJECT_PATH, INTERFACE_NAME,
      "GetWallpaperForOutput", g_variant_new("(s)", output_name),
      G_VARIANT_TYPE("(s)"), G_DBUS_CALL_FLAGS_NONE, 3000, NULL, &error);
  if (reply == NULL) {
    set_error(error_buffer, error_buffer_size, error->message);
    plainroot_settings_result_v1 result = result_from_error(error);
    g_clear_error(&error);
    return result;
  }
  g_variant_get(reply, "(&s)", &path);
  const size_t length = strlen(path);
  if (length + 1 > value_size) {
    set_error(error_buffer, error_buffer_size,
              "wallpaper path does not fit the destination buffer");
    g_variant_unref(reply);
    return PLAINROOT_SETTINGS_RESULT_BUFFER_TOO_SMALL;
  }
  memcpy(value, path, length + 1);
  g_variant_unref(reply);
  return PLAINROOT_SETTINGS_RESULT_OK;
}

plainroot_settings_result_v1 plainroot_settings_client_set_wallpaper_for_output_v1(
    plainroot_settings_client *client, const char *output_name,
    const char *wallpaper_path, char *error_buffer,
    size_t error_buffer_size) {
  GError *error = NULL;
  GVariant *reply;
  if (client == NULL || output_name == NULL || *output_name == '\0' ||
      wallpaper_path == NULL)
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;
  reply = g_dbus_connection_call_sync(
      client->connection, BUS_NAME, OBJECT_PATH, INTERFACE_NAME,
      "SetWallpaperForOutput", g_variant_new("(ss)", output_name,
                                              wallpaper_path),
      NULL, G_DBUS_CALL_FLAGS_NONE, 3000, NULL, &error);
  if (reply == NULL) {
    set_error(error_buffer, error_buffer_size, error->message);
    plainroot_settings_result_v1 result = result_from_error(error);
    g_clear_error(&error);
    return result;
  }
  g_variant_unref(reply);
  return PLAINROOT_SETTINGS_RESULT_OK;
}

static void wallpaper_changed(GDBusConnection *connection,
                              const char *sender_name,
                              const char *object_path,
                              const char *interface_name,
                              const char *signal_name,
                              GVariant *parameters, gpointer user_data) {
  plainroot_settings_client *client = user_data;
  const char *output_name;
  const char *path;
  (void)connection;
  (void)sender_name;
  (void)object_path;
  (void)interface_name;
  (void)signal_name;
  g_variant_get(parameters, "(&s&s)", &output_name, &path);
  if (client->wallpaper_callback != NULL)
    client->wallpaper_callback(client->wallpaper_user_data, output_name, path);
}

static void selection_changed(GDBusConnection *connection,
                              const char *sender_name,
                              const char *object_path,
                              const char *interface_name,
                              const char *signal_name,
                              GVariant *parameters, gpointer user_data) {
  plainroot_settings_client *client = user_data;
  const char *changed_interface;
  GVariant *changed;
  GVariant *invalidated;
  const char *value = NULL;
  (void)connection;
  (void)sender_name;
  (void)object_path;
  (void)interface_name;
  (void)signal_name;
  g_variant_get(parameters, "(&s@a{sv}@as)", &changed_interface, &changed,
                &invalidated);
  if (g_strcmp0(changed_interface, INTERFACE_NAME) == 0 &&
      client->selection_callback != NULL) {
    if (g_variant_lookup(changed, "ActiveTheme", "&s", &value))
      client->selection_callback(client->selection_user_data,
                                 PLAINROOT_SETTINGS_KEY_ACTIVE_THEME, value);
    if (g_variant_lookup(changed, "ColorScheme", "&s", &value))
      client->selection_callback(client->selection_user_data,
                                 PLAINROOT_SETTINGS_KEY_COLOR_SCHEME, value);
    if (g_variant_lookup(changed, "DefaultOutput", "&s", &value))
      client->selection_callback(client->selection_user_data,
                                 PLAINROOT_SETTINGS_KEY_DEFAULT_OUTPUT, value);
  }
  g_variant_unref(changed);
  g_variant_unref(invalidated);
}

plainroot_settings_result_v1 plainroot_settings_client_subscribe_changes_v1(
    plainroot_settings_client *client,
    plainroot_settings_changed_fn callback, void *user_data) {
  if (client == NULL || callback == NULL)
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;
  if (client->selection_subscription != 0)
    g_dbus_connection_signal_unsubscribe(client->connection,
                                         client->selection_subscription);
  client->selection_callback = callback;
  client->selection_user_data = user_data;
  client->selection_subscription = g_dbus_connection_signal_subscribe(
      client->connection, BUS_NAME, "org.freedesktop.DBus.Properties",
      "PropertiesChanged", OBJECT_PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
      selection_changed, client, NULL);
  return client->selection_subscription == 0
      ? PLAINROOT_SETTINGS_RESULT_OPERATION_ERROR
      : PLAINROOT_SETTINGS_RESULT_OK;
}

plainroot_settings_result_v1
plainroot_settings_client_subscribe_wallpaper_changes_v1(
    plainroot_settings_client *client,
    plainroot_settings_wallpaper_changed_fn callback, void *user_data) {
  if (client == NULL || callback == NULL)
    return PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT;
  if (client->wallpaper_subscription != 0)
    g_dbus_connection_signal_unsubscribe(client->connection,
                                         client->wallpaper_subscription);
  client->wallpaper_callback = callback;
  client->wallpaper_user_data = user_data;
  client->wallpaper_subscription = g_dbus_connection_signal_subscribe(
      client->connection, BUS_NAME, INTERFACE_NAME,
      "WallpaperForOutputChanged", OBJECT_PATH, NULL,
      G_DBUS_SIGNAL_FLAGS_NONE, wallpaper_changed, client, NULL);
  return client->wallpaper_subscription == 0
      ? PLAINROOT_SETTINGS_RESULT_OPERATION_ERROR
      : PLAINROOT_SETTINGS_RESULT_OK;
}

void plainroot_settings_client_dispatch_v1(plainroot_settings_client *client) {
  if (client == NULL) return;
  while (g_main_context_iteration(NULL, FALSE)) {}
}
