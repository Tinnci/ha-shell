#include "ha-type-scale.h"

#include <glib.h>
#include <string.h>

static void
test_tile_scale_hierarchy (void)
{
  HaTileMetrics compact, std, wide, hero;

  ha_type_scale_compute_tile (HA_TILE_1X1_COMPACT, 220.0, 170.0, &compact);
  ha_type_scale_compute_tile (HA_TILE_1X1_STANDARD, 290.0, 230.0, &std);
  ha_type_scale_compute_tile (HA_TILE_2X1_WIDE, 460.0, 120.0, &wide);
  ha_type_scale_compute_tile (HA_TILE_2X2_HERO, 600.0, 460.0, &hero);

  g_assert_cmpint (compact.icon_px, >=, 30);
  g_assert_cmpint (compact.icon_px, <=, 38);
  g_assert_cmpint (std.icon_px, >=, 38);
  g_assert_cmpint (std.icon_px, <=, 52);
  g_assert_cmpint (wide.icon_px, >=, 34);
  g_assert_cmpint (wide.icon_px, <=, 46);
  g_assert_cmpint (hero.icon_px, >=, 48);
  g_assert_cmpint (hero.icon_px, <=, 68);
  g_assert_cmpfloat (hero.hero_numeral_pt, >, std.hero_numeral_pt);
  g_assert_cmpfloat (std.hero_numeral_pt, >, compact.title_pt);
}

static void
test_metric_markup_units_and_escaping (void)
{
  g_autofree char *m1 = ha_type_format_metric_markup ("24°", 54, 28000);
  g_autofree char *m2 = ha_type_format_metric_markup ("65%", 68, 0);
  g_autofree char *m3 = ha_type_format_metric_markup ("21–24°C", 58, 12000);
  g_autofree char *m4 = ha_type_format_metric_markup ("--°", 58, 12000);
  g_autofree char *m5 = ha_type_format_metric_markup ("A & B", 58, 0);

  g_assert_nonnull (strstr (m1, "24<span size='54%'"));
  g_assert_nonnull (strstr (m1, "rise='28000'"));
  g_assert_nonnull (strstr (m1, ">°</span>"));

  g_assert_nonnull (strstr (m2, "65<span size='68%'"));
  g_assert_null (strstr (m2, "rise="));
  g_assert_nonnull (strstr (m2, ">%</span>"));

  g_assert_nonnull (strstr (m3, "21–24<span size='58%'"));
  g_assert_nonnull (strstr (m3, ">°C</span>"));

  g_assert_nonnull (strstr (m4, "--<span size='58%'"));
  g_assert_cmpstr (m5, ==, "A &amp; B");
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/type-scale/tile-hierarchy", test_tile_scale_hierarchy);
  g_test_add_func ("/type-scale/metric-markup", test_metric_markup_units_and_escaping);
  return g_test_run ();
}
