#ifndef LATTICE_SETTINGS_CLIENT_H
#define LATTICE_SETTINGS_CLIENT_H

#include <stddef.h>
#include <stdint.h>

#if defined _WIN32 || defined __CYGWIN__
#  ifdef LATTICE_SETTINGS_CLIENT_BUILD
#    define LATTICE_SETTINGS_CLIENT_API __declspec(dllexport)
#  else
#    define LATTICE_SETTINGS_CLIENT_API __declspec(dllimport)
#  endif
#elif defined __GNUC__
#  define LATTICE_SETTINGS_CLIENT_API __attribute__((visibility("default")))
#else
#  define LATTICE_SETTINGS_CLIENT_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct lattice_settings_client lattice_settings_client;

typedef enum lattice_settings_result_v1 {
  LATTICE_SETTINGS_RESULT_OK = 0,
  LATTICE_SETTINGS_RESULT_INVALID_ARGUMENT = 1,
  LATTICE_SETTINGS_RESULT_BUS_ERROR = 2,
  LATTICE_SETTINGS_RESULT_BUFFER_TOO_SMALL = 3,
} lattice_settings_result_v1;

typedef enum lattice_settings_key_v1 {
  LATTICE_SETTINGS_KEY_ACTIVE_THEME = 1,
  LATTICE_SETTINGS_KEY_COLOR_SCHEME = 2,
  LATTICE_SETTINGS_KEY_DEFAULT_OUTPUT = 3,
} lattice_settings_key_v1;

typedef void (*lattice_settings_wallpaper_changed_fn)(
    void *user_data, const char *output_name, const char *wallpaper_path);
typedef void (*lattice_settings_changed_fn)(
    void *user_data, lattice_settings_key_v1 key, const char *value);

LATTICE_SETTINGS_CLIENT_API lattice_settings_client *
lattice_settings_client_create_v1(char *error_buffer,
                                  size_t error_buffer_size);
LATTICE_SETTINGS_CLIENT_API void
lattice_settings_client_destroy(lattice_settings_client *client);

LATTICE_SETTINGS_CLIENT_API lattice_settings_result_v1
lattice_settings_client_get_active_theme_v1(
    lattice_settings_client *client, char *value, size_t value_size,
    char *error_buffer, size_t error_buffer_size);
LATTICE_SETTINGS_CLIENT_API lattice_settings_result_v1
lattice_settings_client_get_color_scheme_v1(
    lattice_settings_client *client, char *value, size_t value_size,
    char *error_buffer, size_t error_buffer_size);
/* Default output uses a stable Wayland output name. An empty value means the
 * application should choose its documented fallback. */
LATTICE_SETTINGS_CLIENT_API lattice_settings_result_v1
lattice_settings_client_get_default_output_v1(
    lattice_settings_client *client, char *value, size_t value_size,
    char *error_buffer, size_t error_buffer_size);
LATTICE_SETTINGS_CLIENT_API lattice_settings_result_v1
lattice_settings_client_set_active_theme_v1(
    lattice_settings_client *client, const char *theme_id,
    char *error_buffer, size_t error_buffer_size);
LATTICE_SETTINGS_CLIENT_API lattice_settings_result_v1
lattice_settings_client_set_gtk_theme_v1(
    lattice_settings_client *client, const char *theme_name,
    char *error_buffer, size_t error_buffer_size);
LATTICE_SETTINGS_CLIENT_API lattice_settings_result_v1
lattice_settings_client_set_color_scheme_v1(
    lattice_settings_client *client, const char *color_scheme,
    char *error_buffer, size_t error_buffer_size);
LATTICE_SETTINGS_CLIENT_API lattice_settings_result_v1
lattice_settings_client_set_default_output_v1(
    lattice_settings_client *client, const char *output_name,
    char *error_buffer, size_t error_buffer_size);

LATTICE_SETTINGS_CLIENT_API lattice_settings_result_v1
lattice_settings_client_get_wallpaper_for_output_v1(
    lattice_settings_client *client, const char *output_name, char *value,
    size_t value_size, char *error_buffer, size_t error_buffer_size);
LATTICE_SETTINGS_CLIENT_API lattice_settings_result_v1
lattice_settings_client_set_wallpaper_for_output_v1(
    lattice_settings_client *client, const char *output_name,
    const char *wallpaper_path, char *error_buffer,
    size_t error_buffer_size);

LATTICE_SETTINGS_CLIENT_API lattice_settings_result_v1
lattice_settings_client_subscribe_changes_v1(
    lattice_settings_client *client, lattice_settings_changed_fn callback,
    void *user_data);
LATTICE_SETTINGS_CLIENT_API lattice_settings_result_v1
lattice_settings_client_subscribe_wallpaper_changes_v1(
    lattice_settings_client *client,
    lattice_settings_wallpaper_changed_fn callback, void *user_data);
/* Dispatch queued D-Bus notifications on the calling thread. */
LATTICE_SETTINGS_CLIENT_API void
lattice_settings_client_dispatch_v1(lattice_settings_client *client);

#ifdef __cplusplus
}
#endif

#endif
