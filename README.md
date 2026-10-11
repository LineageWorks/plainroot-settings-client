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

## Build

```sh
meson setup builddir --prefix=/usr
meson compile -C builddir
```

Meson installs `<plainroot/settings/client.h>`, the shared library, and the
`plainroot-settings-client` pkg-config module.

## License

Copyright © 2026 Alexei Nasra. This project is licensed under the GNU Lesser General Public License, version 3 or any later version. See [LICENSE](LICENSE) and [COPYING](COPYING).
