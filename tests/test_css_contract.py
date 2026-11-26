#!/usr/bin/env python3
"""Contract checks for GTK4 stylesheet and Wayland session/packaging files."""

from pathlib import Path
import re
import sys

ROOT = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parents[1]

css_path = ROOT / "data" / "ha-shell.css"
css = css_path.read_text(encoding="utf-8")

# GTK3-only or unsupported GTK4 CSS constructs must never appear
FORBIDDEN_CSS = [
    "-gtk-gradient",
    "-gtk-icon-source",
    "gtk-icon-",
    "backdrop-filter",
    "@define-color",
    "box-pack-",
]
for token in FORBIDDEN_CSS:
    assert token not in css, f"Forbidden GTK3/unsupported CSS token found: {token}"

# Every core/*.h except ha-voice-motion.h (cairo.h) must stay free of gtk headers
for hdr in sorted((ROOT / "core").glob("*.h")):
    text = hdr.read_text(encoding="utf-8")
    assert "<gtk/gtk.h>" not in text, f"core header {hdr.name} must not include <gtk/gtk.h>"

for src in sorted((ROOT / "core").glob("*.c")):
    text = src.read_text(encoding="utf-8")
    assert "<gtk/gtk.h>" not in text, f"core source {src.name} must not include <gtk/gtk.h>"

desktop = (ROOT / "session" / "ha-shell.desktop").read_text(encoding="utf-8")
assert "Exec=ha-shell-session" in desktop
assert "Type=Application" in desktop

session_script = (ROOT / "session" / "ha-shell-session").read_text(encoding="utf-8")
assert "phoc" in session_script
assert "ha-shell" in session_script
assert "gnome-session" not in session_script

apkbuild = (ROOT / "packaging" / "alpine" / "APKBUILD").read_text(encoding="utf-8")
assert "pkgname=ha-shell" in apkbuild
assert "gtk4-layer-shell-dev" in apkbuild
assert re.search(r"abuild-meson\s+\.\s+output", apkbuild)

# Concentric corner-radius contract (R_outer 28 - padding 12 = R_inner 16)
assert re.search(r"\.hv-dock-inner\s*\{[^}]*padding:\s*12px;", css, re.DOTALL)
assert re.search(r"\.hv-dock-btn\s*\{[^}]*border-radius:\s*16px;", css, re.DOTALL)
glass_h = (ROOT / "src" / "glass-card.h").read_text(encoding="utf-8")
assert "HA_RADIUS_DOCK      28.0" in glass_h
assert "ha_cairo_smooth_rounded_rect" in glass_h

# Layer-shell exclusive zone contract:
# - topbar reserves its height so normal Wayland apps never sit under the status bar
# - dashboard and overlay ignore exclusive zones to keep full-bleed wallpaper/lockscreen
topbar_c = (ROOT / "src" / "layer-topbar.c").read_text(encoding="utf-8")
assert "gtk_layer_auto_exclusive_zone_enable (topbar->window)" in topbar_c
assert "gtk_layer_set_exclusive_zone (topbar->window, -1)" not in topbar_c

dash_c = (ROOT / "src" / "layer-dashboard.c").read_text(encoding="utf-8")
assert "gtk_layer_set_exclusive_zone (dash->window, -1)" in dash_c

overlay_c = (ROOT / "src" / "layer-overlay.c").read_text(encoding="utf-8")
assert "gtk_layer_set_exclusive_zone (overlay->window, -1)" in overlay_c

print("CSS and session contract checks passed")
