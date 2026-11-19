# plainroot-settings-client

Typed C client for persistent session settings provided by
`plainroot-settingsd`. It exposes active theme selection, color scheme
selection, a persistent default output, per-output wallpaper lookup and
updates, typed wallpaper snapshots, and settings-change notifications.
Consumers should depend on this library instead of issuing D-Bus calls
directly.

Per-output wallpaper keys use stable Wayland output names such as `eDP-1`.
They are distinct from connection-local output IDs. The legacy path-only API
remains available; an empty path clears its image assignment. New consumers
can use `plainroot_settings_client_get_wallpaper_state_v1` and
`plainroot_settings_client_apply_wallpaper_state_v1` to distinguish an
unassigned output, an image, and an explicit `#RRGGBB` color. The typed state
also carries the wallpaper brightness-reactivity flag and gain, independently
of any visualizer preferences. Apply uses the snapshot revision for conflict
detection and returns the committed revision. The settings service emits a
revision notification after a successful change; consumers re-read the full
snapshot when notified.
The client uses libsystemd sd-bus for session-bus IPC and GLib only to attach
the sd-bus descriptor to the default main context. It does not depend on GIO.
The descriptor source tracks sd-bus poll events and deadlines so it wakes
integrated GLib event loops when notifications arrive. Signal handlers only
queue copied values; consumer callbacks run when the thread that created the
client calls `plainroot_settings_client_dispatch_v1`.

Synchronous calls and subscription changes are serialized and may be made
from multiple threads. Dispatch callbacks always run on the client-creation
thread. Do not destroy a client while another call is using its handle.

`plainroot_settings_client_get_selection_snapshot_v1` reads active theme,
color scheme, and default output in one settingsd request. It leaves all three
destination buffers untouched if any buffer is too small or the request fails.
The snapshot groups one read response; it does not make separate setting writes
transactional.
`plainroot_settings_client_get_appearance_snapshot_v1` and
`plainroot_settings_client_apply_appearance_v1` provide the Appearance apply
path. The apply call compares the active theme, GTK theme, color scheme, and
optional output wallpaper against the captured snapshot, then updates the
requested values in one settingsd transaction. Overlapping applies use
optimistic conflict detection: after one apply commits, another apply based on
the older snapshot receives `PLAINROOT_SETTINGS_RESULT_CONFLICT`. A later
apply captures the newer state and represents a new explicit request. Result
codes distinguish invalid arguments, unavailable service, timeout, permission
denial, storage failure, conflicts, and other operation errors. The older
`BUS_ERROR` value remains for unclassified transport failures.

The session-global visualizer preference snapshot is read with
`plainroot_settings_client_get_visualizer_state_v1` and updated with
`plainroot_settings_client_apply_visualizer_state_v1`. Apply uses a field mask
and expected revision, so concurrent edits report a conflict instead of
silently replacing each other. Source selection stores a source kind and
stable PipeWire `node.name`; an empty node is valid only for the default-output
monitor source. Empty output and accent-color values follow the current
default output and active theme. The state-change subscription reports the
new revision; consumers re-read the snapshot. This API stores preferences
only, not audio samples or render state.

Wallpaper state getters require the caller to set `state->struct_size` to at
least `sizeof(plainroot_settings_wallpaper_state_v1)`. String results are
copied into caller-owned buffers and leave the state and buffers untouched if
the reply is malformed or either buffer is too small. The gain is finite and
in the inclusive range 0–10. The client does not store image bytes or resolve
source labels.

## Build

```sh
meson setup builddir --prefix=/usr
meson compile -C builddir
```

Meson installs `<plainroot/settings/client.h>`, the shared library, and the
`plainroot-settings-client` pkg-config module. The library privately depends
on `glib-2.0` (2.58 or newer) and `libsystemd`; its public C ABI exposes neither
dependency's types.

## License

Copyright © 2026 Alexei Nasra. This project is licensed under the GNU Lesser General Public License, version 3 or any later version. See [LICENSE](LICENSE) and [COPYING](COPYING).
