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

# Concentric squircle corner-radius & Liquid Glass icon contract
assert re.search(r"\.hv-dock-inner\s*\{[^}]*padding:\s*12px;", css, re.DOTALL)
assert re.search(r"\.hv-dock-btn\s*\{[^}]*background:\s*transparent;", css, re.DOTALL)
glass_h = (ROOT / "src" / "glass-card.h").read_text(encoding="utf-8")
assert "HA_RADIUS_DOCK          22.0" in glass_h
assert "HA_RADIUS_OUTER         34.0" in glass_h
assert "HA_RADIUS_INNER         20.0" in glass_h
assert "HA_RADIUS_ICON_SHORTCUT 14.0" in glass_h
assert "HA_RADIUS_ICON_DOCK     12.0" in glass_h
assert "ha_cairo_smooth_rounded_rect" in glass_h
assert "ha_cairo_smooth_rounded_rect_corners" in glass_h
assert "ha_glass_wrap_corners" in glass_h
glass_icon_c = (ROOT / "src" / "glass-icon.c").read_text(encoding="utf-8")
assert "ha_cairo_smooth_rounded_rect" in glass_icon_c
dash_src = (ROOT / "src" / "layer-dashboard.c").read_text(encoding="utf-8")
assert "ha_glass_icon_new" in dash_src
glass_card_c = (ROOT / "src" / "glass-card.c").read_text(encoding="utf-8")
assert "ha_wallpaper_get_tonal_rgb" in glass_card_c
for tone in ("amber", "rose", "indigo", "teal", "blue", "slate", "clear"):
    assert f".ha-glyph-{tone}" in css, f"Missing M3E glyph class .ha-glyph-{tone}"

for svg in sorted((ROOT / "data" / "icons").rglob("*.svg")):
    svg_text = svg.read_text(encoding="utf-8")
    assert "stroke=" not in svg_text, f"Symbolic SVG {svg.name} must use filled geometry, not stroke="

assert "hv-dock-glass" in glass_card_c
assert "hv-media-accent" in glass_card_c
assert "hv-voice-accent" in glass_card_c
assert "cairo_paint (cr);" in glass_card_c
assert "cairo_paint_with_alpha" not in glass_card_c
assert "gtk_snapshot_append_texture" in glass_card_c
assert "hv-voice-accent" in dash_src
assert "ha_motion_stage_new" in dash_src
assert "ha_wallpaper_get_base_texture" in dash_src
wallpaper_h = (ROOT / "src" / "wallpaper.h").read_text(encoding="utf-8")
assert "ha_wallpaper_get_deep_glass_surface" in wallpaper_h
assert "ha_wallpaper_get_glass_texture" in wallpaper_h
assert "ha_wallpaper_is_bedside_hours" in wallpaper_h
assert "HA_BENTO_LAYOUT_HOME_FOCUS" in wallpaper_h
assert "HA_BENTO_LAYOUT_CLOCK_STUDIO" in wallpaper_h
assert "HA_BENTO_LAYOUT_CALENDAR" in wallpaper_h
assert "HA_STANDBY_STYLE_ANALOG_FADE" in wallpaper_h
assert "HA_STANDBY_STYLE_DIGITAL_STACKED" in wallpaper_h
assert "ha_wallpaper_get_bento_layout" in wallpaper_h
spring_h = (ROOT / "core" / "ha-spring.h").read_text(encoding="utf-8")
assert "ha_spring_step" in spring_h
assert "ha_rubber_band" in spring_h
perf_h = (ROOT / "src" / "perf-monitor.h").read_text(encoding="utf-8")
assert "HaPerfMonitor" in perf_h
overlay_h = (ROOT / "src" / "layer-overlay.h").read_text(encoding="utf-8")
assert "HA_OVERLAY_MODE_LAYOUT_PICKER" in overlay_h
assert "HA_OVERLAY_MODE_DRAWER" in overlay_h
assert "ha_cairo_paint_progressive_blur" in dash_src
overlay_c = (ROOT / "src" / "layer-overlay.c").read_text(encoding="utf-8")
assert "ha_cairo_paint_progressive_blur" in overlay_c
assert "font-variation-settings" in css
assert "Roboto Flex" in css
type_scale_h = (ROOT / "core" / "ha-type-scale.h").read_text(encoding="utf-8")
assert "ha_type_scale_compute_tile" in type_scale_h
assert "ha_type_format_metric_markup" in type_scale_h
assert "pango_font_description_set_variations" in dash_src
analog_c = (ROOT / "src" / "analog-clock.c").read_text(encoding="utf-8")
assert "pango_font_description_set_variations" in analog_c
cal_c = (ROOT / "src" / "calendar-view.c").read_text(encoding="utf-8")
assert "pango_font_description_set_variations" in cal_c

for token in (
    ".standby-bedside",
    ".standby-analog-fade",
    ".standby-digital-stacked",
    ".hv-standby-stack-hh",
    ".hv-standby-stack-mm",
    ".hv-standby-info-pill",
    ".hv-state-badge",
    ".hv-huge-pwr-btn",
    ".hv-dock-label",
    ".hv-layout-card",
    ".hv-thermostat-temp",
    ".hv-pastel-tile",
    ".hv-modular-light",
    ".hv-clock-digital-hh",
    ".hv-clock-digital-mm",
    ".hv-cal-day-hero",
    ".hv-cal-progress",
    ".ha-light-surface",
    ".hv-drawer-sheet",
    ".hv-cc-sheet",
    ".hv-sheet-handle",
    ".hv-cc-status-strip",
    ".hv-face-indicator-pill",
    ".hv-perf-hud",
    ".hv-overlay-inner",
    ".hv-sheet-close-btn",
    ".hv-voice-phase-pill",
    ".hv-voice-transcript",
    ".hv-voice-dock",
    ".hv-cc-slider",
    ".hv-cc-tile",
    ".hv-device-hero",
):
    assert token in css, f"Missing Huge Bento / StandBy / HomeView CSS class {token}"
assert "ha_type_format_metric_markup" in overlay_c
assert "hv-glass-circle" in glass_card_c
assert "hv-pastel-tile" in glass_card_c
assert "ha_analog_clock_new" in dash_src
assert "ha_calendar_view_new" in dash_src
assert (ROOT / "src" / "analog-clock.c").is_file()
assert (ROOT / "src" / "calendar-view.c").is_file()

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
