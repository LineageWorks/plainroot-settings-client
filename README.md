# plainroot-settings-client

Typed C client for persistent session settings provided by
`plainroot-settingsd`. It exposes active theme selection, color scheme
selection, a persistent default output, per-output wallpaper lookup and
update, plus wallpaper-change and settings-change notifications. Consumers
should depend on this library instead of issuing D-Bus calls directly.

Per-output wallpaper keys use stable Wayland output names such as `eDP-1`.
They are distinct from connection-local output IDs. An empty wallpaper path
clears an assignment so wallpaperd can return to its Lua configuration.
Callbacks run when the caller dispatches the client with
`plainroot_settings_client_dispatch_v1`.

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

## Build

```sh
meson setup builddir --prefix=/usr
meson compile -C builddir
```

Meson installs `<plainroot/settings/client.h>`, the shared library, and the
`plainroot-settings-client` pkg-config module.

## License

Copyright © 2026 Alexei Nasra. This project is licensed under the GNU Lesser General Public License, version 3 or any later version. See [LICENSE](LICENSE) and [COPYING](COPYING).
