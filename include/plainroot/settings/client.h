/**
 * @file
 * @brief Typed session settings snapshots, change subscriptions, and appearance updates.
 *
 * Synchronous calls are serialized. Dispatch runs on the client-creation
 * thread. Read a fresh snapshot after a revision notification and use its
 * revision when applying updates that detect concurrent changes.
 */

#ifndef PLAINROOT_SETTINGS_CLIENT_H
#define PLAINROOT_SETTINGS_CLIENT_H

#include <stddef.h>
#include <stdint.h>

#if defined _WIN32 || defined __CYGWIN__
#  ifdef PLAINROOT_SETTINGS_CLIENT_BUILD
#    define PLAINROOT_SETTINGS_CLIENT_API __declspec(dllexport)
#  else
#    define PLAINROOT_SETTINGS_CLIENT_API __declspec(dllimport)
#  endif
#elif defined __GNUC__
#  define PLAINROOT_SETTINGS_CLIENT_API __attribute__((visibility("default")))
#else
#  define PLAINROOT_SETTINGS_CLIENT_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct plainroot_settings_client plainroot_settings_client;

/** Numeric values are stable and new result categories are appended. BUS_ERROR
 * means the transport failure did not match a known category. */
typedef enum plainroot_settings_result_v1 {
  PLAINROOT_SETTINGS_RESULT_OK = 0,
  PLAINROOT_SETTINGS_RESULT_INVALID_ARGUMENT = 1,
  PLAINROOT_SETTINGS_RESULT_BUS_ERROR = 2,
  PLAINROOT_SETTINGS_RESULT_BUFFER_TOO_SMALL = 3,
  PLAINROOT_SETTINGS_RESULT_SERVICE_UNAVAILABLE = 4,
  PLAINROOT_SETTINGS_RESULT_TIMEOUT = 5,
  PLAINROOT_SETTINGS_RESULT_PERMISSION_DENIED = 6,
  PLAINROOT_SETTINGS_RESULT_STORAGE_FAILURE = 7,
  PLAINROOT_SETTINGS_RESULT_OPERATION_ERROR = 8,
  PLAINROOT_SETTINGS_RESULT_CONFLICT = 9,
} plainroot_settings_result_v1;

typedef enum plainroot_settings_key_v1 {
  PLAINROOT_SETTINGS_KEY_ACTIVE_THEME = 1,
  PLAINROOT_SETTINGS_KEY_COLOR_SCHEME = 2,
  PLAINROOT_SETTINGS_KEY_DEFAULT_OUTPUT = 3,
} plainroot_settings_key_v1;

typedef void (*plainroot_settings_wallpaper_changed_fn)(
    void *user_data, const char *output_name, const char *wallpaper_path);
typedef void (*plainroot_settings_wallpaper_state_changed_fn)(
    void *user_data, const char *output_name, uint64_t revision);
typedef void (*plainroot_settings_visualizer_state_changed_fn)(
    void *user_data, uint64_t revision);
typedef void (*plainroot_settings_changed_fn)(
    void *user_data, plainroot_settings_key_v1 key, const char *value);

typedef enum plainroot_settings_wallpaper_assignment_v1 {
  PLAINROOT_SETTINGS_WALLPAPER_NONE = 0,
  PLAINROOT_SETTINGS_WALLPAPER_IMAGE = 1,
  PLAINROOT_SETTINGS_WALLPAPER_SOLID = 2,
} plainroot_settings_wallpaper_assignment_v1;

typedef struct plainroot_settings_wallpaper_state_v1 {
  uint32_t struct_size;
  uint32_t assignment_kind;
  uint32_t audio_reactive_enabled;
  uint32_t reserved;
  uint64_t revision;
  double audio_gain;
} plainroot_settings_wallpaper_state_v1;

typedef enum plainroot_settings_visualizer_source_v1 {
  PLAINROOT_SETTINGS_VISUALIZER_SOURCE_DEFAULT_OUTPUT_MONITOR = 0,
  PLAINROOT_SETTINGS_VISUALIZER_SOURCE_INPUT_NODE = 1,
  PLAINROOT_SETTINGS_VISUALIZER_SOURCE_OUTPUT_MONITOR_NODE = 2,
} plainroot_settings_visualizer_source_v1;

typedef enum plainroot_settings_visualizer_view_v1 {
  PLAINROOT_SETTINGS_VISUALIZER_VIEW_BARS = 0,
  PLAINROOT_SETTINGS_VISUALIZER_VIEW_WAVE = 1,
  PLAINROOT_SETTINGS_VISUALIZER_VIEW_WAVE_LINE = 2,
  PLAINROOT_SETTINGS_VISUALIZER_VIEW_SPECTRUM_WAVES = 3,
} plainroot_settings_visualizer_view_v1;

typedef enum plainroot_settings_visualizer_field_v1 {
  PLAINROOT_SETTINGS_VISUALIZER_FIELD_ENABLED = 1u << 0,
  PLAINROOT_SETTINGS_VISUALIZER_FIELD_OUTPUT = 1u << 1,
  PLAINROOT_SETTINGS_VISUALIZER_FIELD_SOURCE = 1u << 2,
  PLAINROOT_SETTINGS_VISUALIZER_FIELD_VIEW = 1u << 3,
  PLAINROOT_SETTINGS_VISUALIZER_FIELD_GAIN = 1u << 4,
  PLAINROOT_SETTINGS_VISUALIZER_FIELD_ACCENT_COLOR = 1u << 5,
  PLAINROOT_SETTINGS_VISUALIZER_FIELD_BAR_COUNT = 1u << 6,
  PLAINROOT_SETTINGS_VISUALIZER_FIELD_ALL = (1u << 7) - 1u,
} plainroot_settings_visualizer_field_v1;

/** Session-global overlay preferences. Strings are supplied separately to
 * get/apply so callers can choose their storage and buffer sizes. Set
 * struct_size before get/apply. On apply, update_mask selects fields to write;
 * revision is the expected revision from get. Gain is finite in [0, 10],
 * bar_count is in [1, 1024], and empty output/accent strings select the
 * current default output/theme accent. */
typedef struct plainroot_settings_visualizer_state_v1 {
  uint32_t struct_size;
  uint32_t update_mask;
  uint32_t enabled;
  uint32_t source_kind;
  uint32_t view;
  uint32_t bar_count;
  uint32_t reserved;
  uint64_t revision;
  double gain;
} plainroot_settings_visualizer_state_v1;

PLAINROOT_SETTINGS_CLIENT_API plainroot_settings_client *
plainroot_settings_client_create_v1(char *error_buffer,
                                  size_t error_buffer_size);
/** The result output is optional and receives a typed failure category if
 * creating the session-bus connection fails. */
PLAINROOT_SETTINGS_CLIENT_API plainroot_settings_client *
plainroot_settings_client_create_with_result_v1(
    char *error_buffer, size_t error_buffer_size,
    plainroot_settings_result_v1 *result);
PLAINROOT_SETTINGS_CLIENT_API void
plainroot_settings_client_destroy(plainroot_settings_client *client);

/** Read the three user-facing selection settings in one service operation.
 * The service captures all values together. No output is modified if a
 * destination is invalid, too small, or the request fails. */
PLAINROOT_SETTINGS_CLIENT_API plainroot_settings_result_v1
plainroot_settings_client_get_selection_snapshot_v1(
    plainroot_settings_client *client,
    char *active_theme, size_t active_theme_size,
    char *color_scheme, size_t color_scheme_size,
    char *default_output, size_t default_output_size,
    char *error_buffer, size_t error_buffer_size);

/** Capture the settings relevant to an Appearance apply in one daemon call.
 * output_name may be empty when the operation does not assign a wallpaper. */
PLAINROOT_SETTINGS_CLIENT_API plainroot_settings_result_v1
plainroot_settings_client_get_appearance_snapshot_v1(
    plainroot_settings_client *client, const char *output_name,
    char *active_theme, size_t active_theme_size,
    char *gtk_theme, size_t gtk_theme_size,
    char *color_scheme, size_t color_scheme_size,
    char *wallpaper_path, size_t wallpaper_path_size,
    char *error_buffer, size_t error_buffer_size);

/** Compare against a previously captured snapshot and update all appearance
 * selections plus an optional output wallpaper in one service transaction.
 * An empty output name means no wallpaper assignment is part of this update. */
PLAINROOT_SETTINGS_CLIENT_API plainroot_settings_result_v1
plainroot_settings_client_apply_appearance_v1(
    plainroot_settings_client *client,
    const char *expected_active_theme, const char *expected_gtk_theme,
    const char *expected_color_scheme, const char *expected_wallpaper_path,
    const char *active_theme, const char *gtk_theme,
    const char *color_scheme, const char *output_name,
    const char *wallpaper_path,
    char *error_buffer, size_t error_buffer_size);

/** Capture the per-output wallpaper state revision with the appearance
 * settings. It covers image, solid color, no assignment, and audio effects.
 * An empty output name returns revision zero for a theme-only operation. */
PLAINROOT_SETTINGS_CLIENT_API plainroot_settings_result_v1
plainroot_settings_client_get_appearance_snapshot_v2(
    plainroot_settings_client *client, const char *output_name,
    char *active_theme, size_t active_theme_size,
    char *gtk_theme, size_t gtk_theme_size,
    char *color_scheme, size_t color_scheme_size,
    uint64_t *wallpaper_revision,
    char *error_buffer, size_t error_buffer_size);

/** Commit a theme and optional wallpaper using the v2 snapshot. A stale
 * revision returns CONFLICT without committing settings or wallpaper.
 * Use revision zero and an empty wallpaper path for a theme-only operation. */
PLAINROOT_SETTINGS_CLIENT_API plainroot_settings_result_v1
plainroot_settings_client_apply_appearance_v2(
    plainroot_settings_client *client,
    const char *expected_active_theme, const char *expected_gtk_theme,
    const char *expected_color_scheme, uint64_t expected_wallpaper_revision,
    const char *active_theme, const char *gtk_theme,
    const char *color_scheme, const char *output_name,
    const char *wallpaper_path,
    char *error_buffer, size_t error_buffer_size);

PLAINROOT_SETTINGS_CLIENT_API plainroot_settings_result_v1
plainroot_settings_client_get_active_theme_v1(
    plainroot_settings_client *client, char *value, size_t value_size,
    char *error_buffer, size_t error_buffer_size);
PLAINROOT_SETTINGS_CLIENT_API plainroot_settings_result_v1
plainroot_settings_client_get_color_scheme_v1(
    plainroot_settings_client *client, char *value, size_t value_size,
    char *error_buffer, size_t error_buffer_size);
/** Default output uses a stable Wayland output name. An empty value means the
 * application should choose its documented fallback. */
PLAINROOT_SETTINGS_CLIENT_API plainroot_settings_result_v1
plainroot_settings_client_get_default_output_v1(
    plainroot_settings_client *client, char *value, size_t value_size,
    char *error_buffer, size_t error_buffer_size);
PLAINROOT_SETTINGS_CLIENT_API plainroot_settings_result_v1
plainroot_settings_client_set_active_theme_v1(
    plainroot_settings_client *client, const char *theme_id,
    char *error_buffer, size_t error_buffer_size);
PLAINROOT_SETTINGS_CLIENT_API plainroot_settings_result_v1
plainroot_settings_client_set_gtk_theme_v1(
    plainroot_settings_client *client, const char *theme_name,
    char *error_buffer, size_t error_buffer_size);
PLAINROOT_SETTINGS_CLIENT_API plainroot_settings_result_v1
plainroot_settings_client_set_color_scheme_v1(
    plainroot_settings_client *client, const char *color_scheme,
    char *error_buffer, size_t error_buffer_size);
PLAINROOT_SETTINGS_CLIENT_API plainroot_settings_result_v1
plainroot_settings_client_set_default_output_v1(
    plainroot_settings_client *client, const char *output_name,
    char *error_buffer, size_t error_buffer_size);

PLAINROOT_SETTINGS_CLIENT_API plainroot_settings_result_v1
plainroot_settings_client_get_wallpaper_for_output_v1(
    plainroot_settings_client *client, const char *output_name, char *value,
    size_t value_size, char *error_buffer, size_t error_buffer_size);
PLAINROOT_SETTINGS_CLIENT_API plainroot_settings_result_v1
plainroot_settings_client_set_wallpaper_for_output_v1(
    plainroot_settings_client *client, const char *output_name,
    const char *wallpaper_path, char *error_buffer,
    size_t error_buffer_size);

/** The typed per-output snapshot distinguishes an unassigned output, an image,
 * and an explicit solid color. A missing legacy kind is inferred from the
 * path-only WallpaperOutput value. On get, set state->struct_size before the
 * call; image_path and solid_color are always written as NUL-terminated
 * strings. On apply, state->revision is the expected revision returned by get.
 * The service increments it atomically on change and returns the resulting
 * revision through new_revision. Gain is finite and in [0, 10]. */
PLAINROOT_SETTINGS_CLIENT_API plainroot_settings_result_v1
plainroot_settings_client_get_wallpaper_state_v1(
    plainroot_settings_client *client, const char *output_name,
    plainroot_settings_wallpaper_state_v1 *state,
    char *image_path, size_t image_path_size,
    char *solid_color, size_t solid_color_size,
    char *error_buffer, size_t error_buffer_size);
PLAINROOT_SETTINGS_CLIENT_API plainroot_settings_result_v1
plainroot_settings_client_apply_wallpaper_state_v1(
    plainroot_settings_client *client, const char *output_name,
    const plainroot_settings_wallpaper_state_v1 *state,
    const char *image_path, const char *solid_color,
    uint64_t *new_revision,
    char *error_buffer, size_t error_buffer_size);

PLAINROOT_SETTINGS_CLIENT_API plainroot_settings_result_v1
plainroot_settings_client_get_visualizer_state_v1(
    plainroot_settings_client *client,
    plainroot_settings_visualizer_state_v1 *state,
    char *output_name, size_t output_name_size,
    char *source_node_name, size_t source_node_name_size,
    char *accent_color, size_t accent_color_size,
    char *error_buffer, size_t error_buffer_size);
PLAINROOT_SETTINGS_CLIENT_API plainroot_settings_result_v1
plainroot_settings_client_apply_visualizer_state_v1(
    plainroot_settings_client *client,
    const plainroot_settings_visualizer_state_v1 *state,
    const char *output_name, const char *source_node_name,
    const char *accent_color, uint64_t *new_revision,
    char *error_buffer, size_t error_buffer_size);

PLAINROOT_SETTINGS_CLIENT_API plainroot_settings_result_v1
plainroot_settings_client_subscribe_changes_v1(
    plainroot_settings_client *client, plainroot_settings_changed_fn callback,
    void *user_data);
PLAINROOT_SETTINGS_CLIENT_API plainroot_settings_result_v1
plainroot_settings_client_subscribe_wallpaper_changes_v1(
    plainroot_settings_client *client,
    plainroot_settings_wallpaper_changed_fn callback, void *user_data);
PLAINROOT_SETTINGS_CLIENT_API plainroot_settings_result_v1
plainroot_settings_client_subscribe_wallpaper_state_changes_v1(
    plainroot_settings_client *client,
    plainroot_settings_wallpaper_state_changed_fn callback,
    void *user_data);
PLAINROOT_SETTINGS_CLIENT_API plainroot_settings_result_v1
plainroot_settings_client_subscribe_visualizer_state_changes_v1(
    plainroot_settings_client *client,
    plainroot_settings_visualizer_state_changed_fn callback,
    void *user_data);
/** Dispatch queued D-Bus notifications on the thread that created the client.
 * The client watches its sd-bus descriptor on the default GLib main context,
 * which wakes integrated event loops. Signal handlers only enqueue values;
 * consumer callbacks run here. Synchronous calls and subscription changes
 * serialize access and may be made from multiple threads. Do not overlap
 * destruction with other calls using the handle. */
PLAINROOT_SETTINGS_CLIENT_API void
plainroot_settings_client_dispatch_v1(plainroot_settings_client *client);

#ifdef __cplusplus
}
#endif

#endif
