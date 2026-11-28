#include "ha-glass-optics.h"

#include <math.h>
#include <stdlib.h>

static void
test_sdf_continuity (void)
{
  float d_in = 0.0f, d_edge = 0.0f, d_out = 0.0f;
  float nx = 0.0f, ny = 0.0f;

  ha_glass_sdf_and_normal (100.0f, 80.0f, 200.0f, 160.0f, 34.0f, 20.0f, 20.0f, 20.0f,
                           FALSE, &d_in, &nx, &ny);
  g_assert_cmpfloat (d_in, <, -50.0f);

  ha_glass_sdf_and_normal (100.0f, 0.5f, 200.0f, 160.0f, 34.0f, 20.0f, 20.0f, 20.0f,
                           FALSE, &d_edge, &nx, &ny);
  g_assert_cmpfloat (fabsf (d_edge), <, 0.5f);
  g_assert_cmpfloat (fabsf (hypotf (nx, ny) - 1.0f), <, 1e-3f);
  g_assert_cmpfloat (ny, <, -0.95f);

  ha_glass_sdf_and_normal (2.0f, 2.0f, 200.0f, 160.0f, 34.0f, 20.0f, 20.0f, 20.0f,
                           FALSE, &d_out, &nx, &ny);
  g_assert_cmpfloat (d_out, >, 0.0f);

  /* Smooth normal continuity across top-left tangent transition (no discontinuous jump) */
  float prev_nx = 0.0f, prev_ny = -1.0f;
  for (int x = 1; x <= 60; x++) {
    ha_glass_sdf_and_normal ((float) x, 1.0f, 200.0f, 160.0f, 34.0f, 20.0f, 20.0f, 20.0f,
                             FALSE, &d_edge, &nx, &ny);
    g_assert_cmpfloat (fabsf (hypotf (nx, ny) - 1.0f), <, 1e-3f);
    if (x > 1) {
      float dot = prev_nx * nx + prev_ny * ny;
      g_assert_cmpfloat (dot, >, 0.90f);
    }
    prev_nx = nx;
    prev_ny = ny;
  }
}

static void
test_render_premul_and_fresnel (void)
{
  const int w = 240;
  const int h = 180;
  uint8_t *bg = g_malloc0 ((size_t) 128 * 128 * 4);
  uint8_t *out = g_malloc0 ((size_t) w * h * 4);

  for (int y = 0; y < 128; y++) {
    uint32_t *row = (uint32_t *) (void *) (bg + (size_t) y * 128 * 4);
    for (int x = 0; x < 128; x++)
      row[x] = 0xff304870u;
  }

  HaGlassImageView view = { bg, 128, 128, 128 * 4 };
  HaGlassOpticsParams p = {
    .width = w,
    .height = h,
    .origin_x = 100.0f,
    .origin_y = 80.0f,
    .root_w = 1280.0f,
    .root_h = 800.0f,
    .r_tl = 34.0f,
    .r_tr = 20.0f,
    .r_br = 20.0f,
    .r_bl = 20.0f,
    .is_circle = FALSE,
    .is_liquid = TRUE,
    .rim_width_px = 13.0f,
    .refract_px = 10.5f,
    .dispersion_px = 2.1f,
    .saturation = 1.18f,
    .backdrop_zoom = 1.03f,
    .secondary_blend = 0.45f,
    .n_stops = 2,
    .stops = {
      { 0.0f, 1.0f, 1.0f, 1.0f, 0.24f },
      { 1.0f, 0.08f, 0.08f, 0.10f, 0.18f },
    },
    .rim_r = 1.0f,
    .rim_g = 1.0f,
    .rim_b = 1.0f,
    .rim_strength = 0.85f,
    .bounce_r = 0.88f,
    .bounce_g = 0.94f,
    .bounce_b = 1.0f,
    .bounce_strength = 0.48f,
  };

  ha_glass_optics_render (out, w * 4, &p, &view, &view, &view);

  /* Premultiplied alpha invariant + transparent extreme corner */
  g_assert_cmpuint (out[3], ==, 0);
  for (int y = 0; y < h; y++) {
    const uint8_t *row = out + (size_t) y * w * 4;
    for (int x = 0; x < w; x++) {
      const uint8_t *px = row + (size_t) x * 4;
      g_assert_cmpuint (px[0], <=, px[3]);
      g_assert_cmpuint (px[1], <=, px[3]);
      g_assert_cmpuint (px[2], <=, px[3]);
    }
  }

  /* Directional Fresnel peak along top edge must exceed right perpendicular flank */
  const uint8_t *top_mid = out + 1 * (w * 4) + (w / 2) * 4;
  const uint8_t *right_mid = out + (h / 2) * (w * 4) + (w - 2) * 4;
  int top_lum = (int) top_mid[2] + (int) top_mid[1] + (int) top_mid[0];
  int right_lum = (int) right_mid[2] + (int) right_mid[1] + (int) right_mid[0];
  g_assert_cmpint (top_lum, >, right_lum);

  g_free (bg);
  g_free (out);
}

static void
test_chromatic_dispersion_edge (void)
{
  const int rw = 256;
  const int rh = 256;
  const int tw = 160;
  const int th = 160;
  uint8_t *bg = g_malloc0 ((size_t) rw * rh * 4);
  uint8_t *out = g_malloc0 ((size_t) tw * th * 4);

  /* Sharp high-contrast horizontal split inside the backdrop */
  for (int y = 0; y < rh; y++) {
    uint32_t *row = (uint32_t *) (void *) (bg + (size_t) y * rw * 4);
    uint32_t c = (y < 60) ? 0xfff0f0f0u : 0xff101010u;
    for (int x = 0; x < rw; x++)
      row[x] = c;
  }

  HaGlassImageView view = { bg, rw, rh, rw * 4 };
  HaGlassOpticsParams p = {
    .width = tw,
    .height = th,
    .origin_x = 48.0f,
    .origin_y = 50.0f,
    .root_w = (float) rw,
    .root_h = (float) rh,
    .r_tl = 24.0f,
    .r_tr = 24.0f,
    .r_br = 24.0f,
    .r_bl = 24.0f,
    .is_liquid = TRUE,
    .rim_width_px = 14.0f,
    .refract_px = 8.0f,
    .dispersion_px = 3.5f,
    .saturation = 1.0f,
    .backdrop_zoom = 1.0f,
    .n_stops = 1,
    .stops = {{ 0.0f, 0.0f, 0.0f, 0.0f, 0.0f }},
    .rim_r = 1.0f,
    .rim_g = 1.0f,
    .rim_b = 1.0f,
    .rim_strength = 0.0f,
    .bounce_strength = 0.0f,
  };

  ha_glass_optics_render (out, tw * 4, &p, &view, &view, NULL);

  int max_rb_diff = 0;
  for (int y = 0; y < 14; y++) {
    const uint8_t *px = out + (size_t) y * tw * 4 + (tw / 2) * 4;
    int diff = abs ((int) px[2] - (int) px[0]);
    if (diff > max_rb_diff)
      max_rb_diff = diff;
  }
  g_assert_cmpint (max_rb_diff, >, 20);

  g_free (bg);
  g_free (out);
}

static void
check_premul_buffer (const uint8_t *buf, int w, int h)
{
  for (int y = 0; y < h; y++) {
    const uint8_t *row = buf + (size_t) y * (size_t) w * 4;
    for (int x = 0; x < w; x++) {
      const uint8_t *px = row + (size_t) x * 4;
      g_assert_cmpuint (px[0], <=, px[3]);
      g_assert_cmpuint (px[1], <=, px[3]);
      g_assert_cmpuint (px[2], <=, px[3]);
    }
  }
}

static void
test_degenerate_and_variant_modes (void)
{
  static const int DIMS[][2] = {
    { 1, 1 },
    { 3, 3 },
    { 4, 300 },
    { 300, 4 },
    { 72, 72 },
  };

  uint8_t *out = g_malloc0 (300 * 300 * 4);
  for (guint d = 0; d < G_N_ELEMENTS (DIMS); d++) {
    int w = DIMS[d][0], h = DIMS[d][1];
    for (int mode = 0; mode < 4; mode++) {
      HaGlassOpticsParams p = {
        .width = w,
        .height = h,
        .origin_x = (mode == 2) ? -250.0f : 5000.0f,
        .origin_y = -40.0f,
        .root_w = 0.0f,
        .root_h = -10.0f,
        .r_tl = 999.0f,
        .r_tr = 999.0f,
        .r_br = 999.0f,
        .r_bl = 999.0f,
        .is_circle = (mode == 1),
        .is_pastel = (mode == 2),
        .is_unavail = (mode == 3),
        .night_glass = (mode == 3),
        .rim_width_px = 13.0f,
        .refract_px = 10.5f,
        .dispersion_px = 2.1f,
        .saturation = 1.18f,
        .backdrop_zoom = 1.03f,
        .n_stops = 2,
        .stops = { { 0.0f, 1.0f, 1.0f, 1.0f, 0.2f }, { 1.0f, 0.1f, 0.1f, 0.12f, 0.4f } },
        .rim_r = 1.0f,
        .rim_g = 1.0f,
        .rim_b = 1.0f,
        .rim_strength = 0.8f,
        .bounce_r = 0.9f,
        .bounce_g = 0.9f,
        .bounce_b = 1.0f,
        .bounce_strength = 0.5f,
        .pastel_r = 0.85f,
        .pastel_g = 0.86f,
        .pastel_b = 0.92f,
        .pastel_a = 1.0f,
      };
      if (mode == 0) {
        p.origin_x = NAN;
        p.origin_y = INFINITY;
      }
      ha_glass_optics_render (out, w * 4, &p, NULL, NULL, NULL);
      check_premul_buffer (out, w, h);
    }
  }
  g_free (out);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/glass-optics/sdf-continuity", test_sdf_continuity);
  g_test_add_func ("/glass-optics/render-premul-and-fresnel", test_render_premul_and_fresnel);
  g_test_add_func ("/glass-optics/chromatic-dispersion-edge", test_chromatic_dispersion_edge);
  g_test_add_func ("/glass-optics/degenerate-and-variant-modes", test_degenerate_and_variant_modes);
  return g_test_run ();
}
