#pragma once

#include <cairo.h>
#include <gdk/gdk.h>
#include <glib.h>

typedef enum {
  HA_WALLPAPER_PRESET_DUNES = 0,
  HA_WALLPAPER_PRESET_ALPINE,
  HA_WALLPAPER_PRESET_MIDNIGHT,
  HA_WALLPAPER_PRESET_FOREST,
  HA_WALLPAPER_PRESET_CUSTOM,
  HA_WALLPAPER_PRESET_PHOTO,
} HaWallpaperPreset;

typedef enum {
  HA_STANDBY_STYLE_MINIMAL = 0,
  HA_STANDBY_STYLE_EDITORIAL,
  HA_STANDBY_STYLE_PHOTO_FRAME,
  HA_STANDBY_STYLE_ANALOG_FADE,
  HA_STANDBY_STYLE_DIGITAL_STACKED,
} HaStandbyStyle;

typedef enum {
  HA_BENTO_LAYOUT_MODULAR = 0,
  HA_BENTO_LAYOUT_HOME_FOCUS,
  HA_BENTO_LAYOUT_GALLERY,
  HA_BENTO_LAYOUT_CLASSIC,
  HA_BENTO_LAYOUT_CLOCK_STUDIO,
  HA_BENTO_LAYOUT_CALENDAR,
} HaBentoLayout;

typedef struct _HaWallpaper HaWallpaper;

typedef void (*HaWallpaperChangedCallback) (HaWallpaper *wp, gpointer user_data);

HaWallpaper *ha_wallpaper_new (int width, int height);
void ha_wallpaper_free (HaWallpaper *wp);

void ha_wallpaper_set_size (HaWallpaper *wp, int width, int height);
int ha_wallpaper_get_width (const HaWallpaper *wp);
int ha_wallpaper_get_height (const HaWallpaper *wp);

HaWallpaperPreset ha_wallpaper_get_preset (const HaWallpaper *wp);
const char *ha_wallpaper_get_preset_id (const HaWallpaper *wp);
void ha_wallpaper_set_preset (HaWallpaper *wp, HaWallpaperPreset preset);
gboolean ha_wallpaper_set_preset_id (HaWallpaper *wp, const char *preset_id);

void ha_wallpaper_set_custom_color (HaWallpaper *wp, int hue, int lightness);
int ha_wallpaper_get_hue (const HaWallpaper *wp);
int ha_wallpaper_get_lightness (const HaWallpaper *wp);

const char *ha_wallpaper_get_photo_path (const HaWallpaper *wp);
gboolean ha_wallpaper_set_photo_path (HaWallpaper *wp, const char *path);

gboolean ha_wallpaper_get_night_glass (const HaWallpaper *wp);
void ha_wallpaper_set_night_glass (HaWallpaper *wp, gboolean night_glass);

gboolean ha_wallpaper_get_bedside_night_dim (const HaWallpaper *wp);
void ha_wallpaper_set_bedside_night_dim (HaWallpaper *wp, gboolean enabled);
gboolean ha_wallpaper_is_bedside_hours (int hour);

gboolean ha_wallpaper_get_high_contrast_care (const HaWallpaper *wp);
void ha_wallpaper_set_high_contrast_care (HaWallpaper *wp, gboolean enabled);

gboolean ha_wallpaper_get_reduced_motion (const HaWallpaper *wp);
void ha_wallpaper_set_reduced_motion (HaWallpaper *wp, gboolean enabled);

double ha_wallpaper_get_animation_speed (const HaWallpaper *wp);
void ha_wallpaper_set_animation_speed (HaWallpaper *wp, double speed);

HaStandbyStyle ha_wallpaper_get_standby_style (const HaWallpaper *wp);
const char *ha_wallpaper_get_standby_style_id (const HaWallpaper *wp);
void ha_wallpaper_set_standby_style (HaWallpaper *wp, HaStandbyStyle style);
gboolean ha_wallpaper_set_standby_style_id (HaWallpaper *wp, const char *style_id);

HaBentoLayout ha_wallpaper_get_bento_layout (const HaWallpaper *wp);
const char *ha_wallpaper_get_bento_layout_id (const HaWallpaper *wp);
void ha_wallpaper_set_bento_layout (HaWallpaper *wp, HaBentoLayout layout);
gboolean ha_wallpaper_set_bento_layout_id (HaWallpaper *wp, const char *layout_id);

int ha_wallpaper_get_photo_rotate_s (const HaWallpaper *wp);
void ha_wallpaper_set_photo_rotate_s (HaWallpaper *wp, int seconds);

int ha_wallpaper_get_standby_timeout_s (const HaWallpaper *wp);
void ha_wallpaper_set_standby_timeout_s (HaWallpaper *wp, int seconds);

const GPtrArray *ha_wallpaper_get_pinned_apps (const HaWallpaper *wp);
gboolean ha_wallpaper_is_app_pinned (const HaWallpaper *wp, const char *app_id);
gboolean ha_wallpaper_toggle_pinned_app (HaWallpaper *wp, const char *app_id);

cairo_surface_t *ha_wallpaper_get_base_surface (HaWallpaper *wp);
cairo_surface_t *ha_wallpaper_get_soft_surface (HaWallpaper *wp);
cairo_surface_t *ha_wallpaper_get_glass_surface (HaWallpaper *wp);
cairo_surface_t *ha_wallpaper_get_deep_glass_surface (HaWallpaper *wp);
GdkTexture *ha_wallpaper_get_base_texture (HaWallpaper *wp);
GdkTexture *ha_wallpaper_get_soft_texture (HaWallpaper *wp);
GdkTexture *ha_wallpaper_get_glass_texture (HaWallpaper *wp);
GdkTexture *ha_wallpaper_get_deep_glass_texture (HaWallpaper *wp);
guint64 ha_wallpaper_get_generation (const HaWallpaper *wp);
double ha_wallpaper_get_seed_hue (HaWallpaper *wp);
void ha_wallpaper_get_tonal_rgb (HaWallpaper *wp,
                                 double       hue_offset,
                                 double       saturation,
                                 double       lightness,
                                 double      *r,
                                 double      *g,
                                 double      *b);

GPtrArray *ha_wallpaper_scan_photos (void);
gboolean ha_wallpaper_next_photo (HaWallpaper *wp);

char *ha_wallpaper_default_prefs_path (void);
gboolean ha_wallpaper_load_prefs (HaWallpaper *wp);
gboolean ha_wallpaper_load_prefs_from (HaWallpaper *wp, const char *path);
gboolean ha_wallpaper_save_prefs (const HaWallpaper *wp);
gboolean ha_wallpaper_save_prefs_to (const HaWallpaper *wp, const char *path);

guint ha_wallpaper_add_listener (HaWallpaper                *wp,
                                 HaWallpaperChangedCallback  cb,
                                 gpointer                    user_data);
void ha_wallpaper_remove_listener (HaWallpaper *wp, guint id);
void ha_wallpaper_touch (HaWallpaper *wp);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (HaWallpaper, ha_wallpaper_free)
