# `ha-shell` Architecture

Purpose-built GTK4 + `gtk4-layer-shell` Wayland smart-home shell for `google-kukui` (`phoc` compositor), replacing `gnome-session` + `phosh` + ~40 phone/desktop background daemons with a single lightweight native shell process backed by `libha-core`.

## Wayland & System Architecture

```text
tinydm (Wayland session selector: phosh.desktop | ha-shell.desktop)
  └── /usr/bin/phoc -C /etc/ha-shell/phoc.ini -E ha-shell-session
        ├── user services kept alive:
        │     ├── pipewire / pipewire-pulse / wireplumber
        │     ├── kukui-display-agent (HTTP :10710 + ~/.local/state/kukui-display/{dashboard.json,status.json})
        │     └── wyoming-satellite (voice capture/playback + ~/.local/state/kukui-display/status.json)
        └── ha-shell (GTK4 + libadwaita + gtk4-layer-shell)
              ├── GTK_LAYER_SHELL_LAYER_TOP      (src/layer-topbar.c)    Exclusive 44px bar: clock, weather pill, HA dot, voice pill, Control Center trigger
              ├── GTK_LAYER_SHELL_LAYER_BOTTOM   (src/layer-dashboard.c) Fullscreen HomeView-Pro8 Bento dashboard + floating Glass Dock
              ├── GTK_LAYER_SHELL_LAYER_OVERLAY  (src/layer-overlay.c)   Control Center sheet, Wyoming Voice Focus Cairo waveform, App Launcher drawer
              ├── D-Bus Compatibility Shim       (src/dbus-compat.c)     org.gnome.ScreenSaver + org.gnome.SettingsDaemon.Power.Screen
              └── libha-core                     (core/*.c)              100% GTK-free GLib/GIO/json-glib/Cairo state, i18n, clock, agent client, motion
```

## Module Boundaries

### 1. `libha-core` (`core/`) — 100% GTK-Free
Compiled as a standalone static library linking only `glib-2.0`, `gio-2.0`, `json-glib-1.0`, `cairo`, and `libm`:
- `ha-agent-client.[ch]`: Async HTTP client (`GTask` + `GSocketClient`) posting JSON/paths to `kukui-display-agent` (`127.0.0.1:10710`).
- `ha-dashboard-model.[ch]`: Strict schema validator & JSON accessors for `kukui.dashboard/1`.
- `ha-status-model.[ch]` & `ha-status-source.[ch]`: `GFileMonitor` watcher and JSON/INI parser for `status.json` / `status.ini`.
- `ha-lockscreen-clock.[ch]` & `ha-i18n.[ch]`: Locale-aware zh-Hans / en time & date formatting.
- `ha-ticker-model.[ch]` & `ha-voice-activity.[ch]`: Alert prioritization and Wyoming voice profile resolution.
- `ha-voice-motion.[ch]`: Pure Cairo renderer (`ha_voice_motion_render`) drawing the radial halo, concentric rings, 21 PCM RMS bars, and thinking dots.

### 2. Wayland Shell Layers (`src/`)
- `shell-app.[ch]`: Owns `AdwApplication`, loads GTK4 CSS + custom `kukui-*-symbolic` icons, coordinates periodic clock ticks, `HaStatusSource`, `HaDbusCompat`, and the three layer surfaces.
- `layer-topbar.[ch]`: Persistent 44 px top bar (`ANCHOR_TOP | ANCHOR_LEFT | ANCHOR_RIGHT`, `gtk_layer_auto_exclusive_zone_enable`). Always visible above normal/maximized Chromium/Terminal/Wayland apps, while shrinking `phoc`'s usable area so windows start cleanly below it.
- `layer-dashboard.[ch]`: HomeView-Pro8 Bento Glass workspace (`LAYER_BOTTOM`, anchored to all 4 edges, `exclusive_zone = -1` for full-bleed wallpaper behind the top bar, `KEYBOARD_MODE_ON_DEMAND`). Renders Weather & My Home hero cards, adaptive `GtkFlowBox` device grid, and floating bottom Glass Dock.
- `layer-overlay.[ch]`: On-demand full-screen modal overlay (`LAYER_OVERLAY`, anchored to all 4 edges, `exclusive_zone = -1`) hosting:
  1. **Control Center** (brightness slider wired to `HaDbusCompat`, mic/mute/night-mode/volume/refresh buttons wired to `/dashboard/action`, Screen Sleep action).
  2. **Wyoming Voice Focus** (`GtkDrawingArea` driven at 40 ms by `ha_voice_motion_render` whenever voice state is active).
  3. **App Launcher Drawer** (`GAppInfo` launcher for installed desktop/Wayland apps).

### 3. `HaDbusCompat` (`src/dbus-compat.[ch]`)
Exposes the two interfaces required by `kukui-display-agent` and `wyoming-satellite` when `gnome-session` is absent:
- `org.gnome.ScreenSaver` (`/org/gnome/ScreenSaver`):
  - `GetActive() -> (b)`
  - `SetActive(b)`
  - `Lock()`
  - signal `ActiveChanged(b)`
- `org.gnome.SettingsDaemon.Power` (`/org/gnome/SettingsDaemon/Power`):
  - property `org.gnome.SettingsDaemon.Power.Screen.Brightness` (`i`, `0..100`, backed by `/sys/class/backlight/*` when writable or tracked in-memory cleanly).

## Side-by-Side Migration & Rollback
1. Phase 1 trims unused phone/GNOME services per-user inside Phosh while keeping stock `phosh.desktop` untouched. Reversal is `/home/user/backups/restore-phosh-session.sh`.
2. Phase 2 installs `ha-shell` and `/usr/share/wayland-sessions/ha-shell.desktop` alongside `phosh.desktop`.
3. Cutover only switches `/var/lib/tinydm/default-session.desktop`; rolling back simply points that symlink back to `/usr/share/wayland-sessions/phosh.desktop`.
