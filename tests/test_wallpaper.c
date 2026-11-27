#include "wallpaper.h"

#include <glib/gstdio.h>

static void
test_presets_and_blur (void)
{
  g_autoptr (HaWallpaper) wp = ha_wallpaper_new (640, 400);
  const char *presets[] = { "dunes", "alpine", "midnight", "forest", "custom" };

  g_assert_nonnull (wp);
  for (guint i = 0; i < G_N_ELEMENTS (presets); i++) {
    cairo_surface_t *base;
    cairo_surface_t *soft;
    cairo_surface_t *glass;
    cairo_surface_t *deep_glass;
    double seed_hue;
    double tr = -1.0, tg = -1.0, tb = -1.0;

    g_assert_true (ha_wallpaper_set_preset_id (wp, presets[i]));
    base = ha_wallpaper_get_base_surface (wp);
    soft = ha_wallpaper_get_soft_surface (wp);
    glass = ha_wallpaper_get_glass_surface (wp);
    deep_glass = ha_wallpaper_get_deep_glass_surface (wp);
    seed_hue = ha_wallpaper_get_seed_hue (wp);
    ha_wallpaper_get_tonal_rgb (wp, 0.0, 0.4, 0.5, &tr, &tg, &tb);
    g_assert_nonnull (base);
    g_assert_nonnull (soft);
    g_assert_nonnull (glass);
    g_assert_nonnull (deep_glass);
    g_assert_cmpint (cairo_image_surface_get_width (base), ==, 640);
    g_assert_cmpint (cairo_image_surface_get_height (base), ==, 400);
    g_assert_cmpint (cairo_image_surface_get_width (soft), >=, 32);
    g_assert_cmpint (cairo_image_surface_get_height (soft), >=, 32);
    g_assert_cmpint (cairo_image_surface_get_width (glass), >=, 32);
    g_assert_cmpint (cairo_image_surface_get_height (glass), >=, 32);
    g_assert_cmpint (cairo_image_surface_get_width (deep_glass), >=, 32);
    g_assert_cmpint (cairo_image_surface_get_height (deep_glass), >=, 32);
    g_assert_cmpfloat (seed_hue, >=, 0.0);
    g_assert_cmpfloat (seed_hue, <, 360.0);
    g_assert_cmpfloat (tr, >=, 0.0);
    g_assert_cmpfloat (tr, <=, 1.0);
    g_assert_cmpfloat (tg, >=, 0.0);
    g_assert_cmpfloat (tg, <=, 1.0);
    g_assert_cmpfloat (tb, >=, 0.0);
    g_assert_cmpfloat (tb, <=, 1.0);
  }
}

static void
test_prefs_roundtrip (void)
{
  g_autoptr (HaWallpaper) a = ha_wallpaper_new (320, 200);
  g_autoptr (HaWallpaper) b = ha_wallpaper_new (320, 200);
  g_autofree char *tmp_path = g_build_filename (g_get_tmp_dir (), "ha-shell-test-prefs.json", NULL);

  ha_wallpaper_set_custom_color (a, 145, 58);
  ha_wallpaper_set_night_glass (a, TRUE);
  ha_wallpaper_set_bedside_night_dim (a, FALSE);
  ha_wallpaper_set_high_contrast_care (a, TRUE);
  g_assert_true (ha_wallpaper_set_standby_style_id (a, "editorial"));
  g_assert_true (ha_wallpaper_set_bento_layout_id (a, "home-focus"));
  g_assert_cmpint (ha_wallpaper_get_bento_layout (a), ==, HA_BENTO_LAYOUT_HOME_FOCUS);
  g_assert_true (ha_wallpaper_set_bento_layout_id (a, "gallery"));
  g_assert_cmpint (ha_wallpaper_get_bento_layout (a), ==, HA_BENTO_LAYOUT_GALLERY);
  g_assert_true (ha_wallpaper_set_bento_layout_id (a, "classic"));
  g_assert_cmpint (ha_wallpaper_get_bento_layout (a), ==, HA_BENTO_LAYOUT_CLASSIC);
  g_assert_true (ha_wallpaper_set_bento_layout_id (a, "modular"));
  g_assert_cmpint (ha_wallpaper_get_bento_layout (a), ==, HA_BENTO_LAYOUT_MODULAR);
  g_assert_true (ha_wallpaper_set_bento_layout_id (a, "home-focus"));
  ha_wallpaper_set_photo_rotate_s (a, 60);
  ha_wallpaper_set_standby_timeout_s (a, 600);
  g_assert_true (ha_wallpaper_toggle_pinned_app (a, "org.gnome.Console.desktop"));
  g_assert_true (ha_wallpaper_toggle_pinned_app (a, "chromium.desktop"));
  g_assert_true (ha_wallpaper_is_app_pinned (a, "org.gnome.Console.desktop"));
  g_assert_false (ha_wallpaper_toggle_pinned_app (a, "chromium.desktop"));
  g_assert_true (ha_wallpaper_save_prefs_to (a, tmp_path));

  g_assert_true (ha_wallpaper_load_prefs_from (b, tmp_path));
  g_assert_cmpstr (ha_wallpaper_get_preset_id (b), ==, "custom");
  g_assert_cmpint (ha_wallpaper_get_hue (b), ==, 145);
  g_assert_cmpint (ha_wallpaper_get_lightness (b), ==, 58);
  g_assert_true (ha_wallpaper_get_night_glass (b));
  g_assert_false (ha_wallpaper_get_bedside_night_dim (b));
  g_assert_true (ha_wallpaper_get_high_contrast_care (b));
  g_assert_cmpstr (ha_wallpaper_get_standby_style_id (b), ==, "editorial");
  g_assert_cmpstr (ha_wallpaper_get_bento_layout_id (b), ==, "home-focus");
  g_assert_cmpint (ha_wallpaper_get_bento_layout (b), ==, HA_BENTO_LAYOUT_HOME_FOCUS);
  g_assert_cmpint (ha_wallpaper_get_photo_rotate_s (b), ==, 60);
  g_assert_cmpint (ha_wallpaper_get_standby_timeout_s (b), ==, 600);
  g_assert_true (ha_wallpaper_is_app_pinned (b, "org.gnome.Console.desktop"));
  g_assert_false (ha_wallpaper_is_app_pinned (b, "chromium.desktop"));

  g_assert_true (ha_wallpaper_is_bedside_hours (22));
  g_assert_true (ha_wallpaper_is_bedside_hours (23));
  g_assert_true (ha_wallpaper_is_bedside_hours (0));
  g_assert_true (ha_wallpaper_is_bedside_hours (6));
  g_assert_false (ha_wallpaper_is_bedside_hours (7));
  g_assert_false (ha_wallpaper_is_bedside_hours (12));
  g_assert_false (ha_wallpaper_is_bedside_hours (21));

  g_remove (tmp_path);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/wallpaper/presets-and-blur", test_presets_and_blur);
  g_test_add_func ("/wallpaper/prefs-roundtrip", test_prefs_roundtrip);
  return g_test_run ();
}
