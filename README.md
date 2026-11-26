# ha-shell

Purpose-built GTK4 + `gtk4-layer-shell` smart-home Wayland shell for postmarketOS tablets (`google-kukui`), running on stock `phoc` without `gnome-session` or `phosh`.

## Quick Build & Test

```sh
meson setup build -Dwarning_level=2
ninja -C build
meson test -C build --print-errorlogs
```

## CLI Modes

```sh
./build/ha-shell --version     # Prints package version and exits 0
./build/ha-shell --self-test   # Runs core + D-Bus introspection self-checks and exits 0
./build/ha-shell --windowed    # Runs on a desktop/nested Wayland window without layer-shell
./build/ha-shell               # Full gtk4-layer-shell session mode (TOP / BOTTOM / OVERLAY)
```

## Layout & Environment Overrides

- `KUKUI_DASHBOARD_FILE`: override `~/.local/state/kukui-display/dashboard.json`
- `KUKUI_STATUS_MODEL_FILE`: override `~/.local/state/kukui-display/status.json`
- `KUKUI_STATUS_FILE`: override `~/.local/state/kukui-display/status.ini`
- `HA_SHELL_CSS_FILE`: override the installed `ha-shell.css` stylesheet path

See [ARCHITECTURE.md](./ARCHITECTURE.md) for the Wayland layer design and D-Bus compatibility contract.
