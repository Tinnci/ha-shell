#include "wallpaper.h"

#include <glib/gstdio.h>
#include <math.h>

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
  g_assert_false (ha_wallpaper_get_reduced_motion (b));
  ha_wallpaper_set_reduced_motion (a, TRUE);
  g_assert_cmpfloat (ha_wallpaper_get_animation_speed (b), ==, 1.0);
  ha_wallpaper_set_animation_speed (a, 0.05);
  g_assert_cmpfloat (ha_wallpaper_get_animation_speed (a), ==, 0.25);
  ha_wallpaper_set_animation_speed (a, 9.0);
  g_assert_cmpfloat (ha_wallpaper_get_animation_speed (a), ==, 2.50);
  ha_wallpaper_set_animation_speed (a, NAN);
  g_assert_cmpfloat (ha_wallpaper_get_animation_speed (a), ==, 1.0);
  ha_wallpaper_set_animation_speed (a, 0.65);
  g_assert_true (ha_wallpaper_set_standby_style_id (a, "editorial"));
  g_assert_true (ha_wallpaper_set_standby_style_id (a, "analog-fade"));
  g_assert_cmpint (ha_wallpaper_get_standby_style (a), ==, HA_STANDBY_STYLE_ANALOG_FADE);
  g_assert_true (ha_wallpaper_set_standby_style_id (a, "digital-stacked"));
  g_assert_cmpint (ha_wallpaper_get_standby_style (a), ==, HA_STANDBY_STYLE_DIGITAL_STACKED);
  g_assert_true (ha_wallpaper_set_bento_layout_id (a, "home-focus"));
  g_assert_cmpint (ha_wallpaper_get_bento_layout (a), ==, HA_BENTO_LAYOUT_HOME_FOCUS);
  g_assert_true (ha_wallpaper_set_bento_layout_id (a, "gallery"));
  g_assert_cmpint (ha_wallpaper_get_bento_layout (a), ==, HA_BENTO_LAYOUT_GALLERY);
  g_assert_true (ha_wallpaper_set_bento_layout_id (a, "classic"));
  g_assert_cmpint (ha_wallpaper_get_bento_layout (a), ==, HA_BENTO_LAYOUT_CLASSIC);
  g_assert_true (ha_wallpaper_set_bento_layout_id (a, "clock-studio"));
  g_assert_cmpint (ha_wallpaper_get_bento_layout (a), ==, HA_BENTO_LAYOUT_CLOCK_STUDIO);
  g_assert_true (ha_wallpaper_set_bento_layout_id (a, "calendar"));
  g_assert_cmpint (ha_wallpaper_get_bento_layout (a), ==, HA_BENTO_LAYOUT_CALENDAR);
  g_assert_true (ha_wallpaper_set_bento_layout_id (a, "modular"));
  g_assert_cmpint (ha_wallpaper_get_bento_layout (a), ==, HA_BENTO_LAYOUT_MODULAR);
  g_assert_true (ha_wallpaper_set_bento_layout_id (a, "calendar"));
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
  g_assert_true (ha_wallpaper_get_reduced_motion (b));
  g_assert_cmpfloat (fabs (ha_wallpaper_get_animation_speed (b) - 0.65), <, 1e-4);
  g_assert_cmpstr (ha_wallpaper_get_standby_style_id (b), ==, "digital-stacked");
  g_assert_cmpstr (ha_wallpaper_get_bento_layout_id (b), ==, "calendar");
  g_assert_cmpint (ha_wallpaper_get_bento_layout (b), ==, HA_BENTO_LAYOUT_CALENDAR);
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

static void
test_generation_contract_and_corrupt_files (void)
{
  g_autoptr (HaWallpaper) wp = ha_wallpaper_new (320, 200);
  g_autofree char *bad_json = g_build_filename (g_get_tmp_dir (), "ha-shell-corrupt-prefs.json", NULL);
  g_autofree char *bad_img = g_build_filename (g_get_tmp_dir (), "ha-shell-corrupt-photo.png", NULL);
  guint64 g0, g1;

  g_assert_nonnull (ha_wallpaper_get_base_surface (wp));
  g0 = ha_wallpaper_get_generation (wp);
  g_assert_cmpuint (g0, >, 0);

  /* Non-visual prefs mutations MUST NOT bump generation */
  ha_wallpaper_set_bento_layout (wp, HA_BENTO_LAYOUT_GALLERY);
  ha_wallpaper_set_bento_layout (wp, HA_BENTO_LAYOUT_MODULAR);
  ha_wallpaper_set_standby_style (wp, HA_STANDBY_STYLE_EDITORIAL);
  ha_wallpaper_set_bedside_night_dim (wp, FALSE);
  ha_wallpaper_set_photo_rotate_s (wp, 120);
  ha_wallpaper_set_standby_timeout_s (wp, 600);
  ha_wallpaper_toggle_pinned_app (wp, "org.gnome.Console.desktop");
  g_assert_cmpuint (ha_wallpaper_get_generation (wp), ==, g0);

  /* Visual mutators MUST bump generation */
  ha_wallpaper_set_night_glass (wp, TRUE);
  g1 = ha_wallpaper_get_generation (wp);
  g_assert_cmpuint (g1, >, g0);

  ha_wallpaper_set_high_contrast_care (wp, TRUE);
  g_assert_cmpuint (ha_wallpaper_get_generation (wp), >, g1);
  g1 = ha_wallpaper_get_generation (wp);

  ha_wallpaper_set_preset (wp, HA_WALLPAPER_PRESET_ALPINE);
  g_assert_cmpuint (ha_wallpaper_get_generation (wp), >, g1);
  g1 = ha_wallpaper_get_generation (wp);

  ha_wallpaper_set_size (wp, 400, 250);
  g_assert_cmpuint (ha_wallpaper_get_generation (wp), >, g1);

  /* Corrupt prefs & missing/corrupt photos must degrade safely */
  g_assert_true (g_file_set_contents (bad_json, "{not valid json", -1, NULL));
  g_assert_false (ha_wallpaper_load_prefs_from (wp, bad_json));
  g_assert_false (ha_wallpaper_set_photo_path (wp, "/nonexistent/missing-photo-999.jpg"));

  g_assert_true (g_file_set_contents (bad_img, "", 0, NULL));
  g_assert_true (ha_wallpaper_set_photo_path (wp, bad_img));
  g_assert_nonnull (ha_wallpaper_get_base_surface (wp));

  g_remove (bad_json);
  g_remove (bad_img);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/wallpaper/presets-and-blur", test_presets_and_blur);
  g_test_add_func ("/wallpaper/prefs-roundtrip", test_prefs_roundtrip);
  g_test_add_func ("/wallpaper/generation-and-corrupt", test_generation_contract_and_corrupt_files);
  return g_test_run ();
}
