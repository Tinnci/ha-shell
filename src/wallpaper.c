#include "wallpaper.h"

#include <gtk/gtk.h>
#include <json-glib/json-glib.h>
#include <math.h>
#include <string.h>

#define GLASS_BLUR_DIVISOR 6
#define WALLPAPER_PI 3.14159265358979323846

typedef struct {
  guint id;
  HaWallpaperChangedCallback cb;
  gpointer user_data;
} WallpaperListener;

struct _HaWallpaper {
  int width;
  int height;
  HaWallpaperPreset preset;
  HaStandbyStyle standby_style;
  HaBentoLayout bento_layout;
  int hue;
  int lightness;
  gboolean night_glass;
  gboolean bedside_night_dim;
  gboolean high_contrast_care;
  gboolean reduced_motion;
  double animation_speed;
  int photo_rotate_s;
  int standby_timeout_s;
  GPtrArray *pinned_apps;
  char *photo_path;
  cairo_surface_t *base_surface;
  cairo_surface_t *soft_surface;
  cairo_surface_t *glass_surface;
  cairo_surface_t *deep_glass_surface;
  GdkTexture *base_texture;
  GdkTexture *soft_texture;
  GdkTexture *glass_texture;
  GdkTexture *deep_glass_texture;
  GArray *listeners;
  guint next_listener_id;
  guint64 generation;
  double seed_hue;
  gboolean dirty;
};

static void
notify_listeners (HaWallpaper *wp)
{
  if (wp->listeners == NULL)
    return;
  for (guint i = 0; i < wp->listeners->len; i++) {
    WallpaperListener *l = &g_array_index (wp->listeners, WallpaperListener, i);
    if (l->cb != NULL)
      l->cb (wp, l->user_data);
  }
}

static void
hsl_to_rgb (double h_deg, double s, double l, double *r, double *g, double *b)
{
  double c = (1.0 - fabs (2.0 * l - 1.0)) * s;
  double hp = fmod (h_deg / 60.0, 6.0);
  double x = c * (1.0 - fabs (fmod (hp, 2.0) - 1.0));
  double m = l - c / 2.0;
  double r1 = 0, g1 = 0, b1 = 0;

  if (hp < 0)
    hp += 6.0;
  if (hp < 1.0) { r1 = c; g1 = x; }
  else if (hp < 2.0) { r1 = x; g1 = c; }
  else if (hp < 3.0) { g1 = c; b1 = x; }
  else if (hp < 4.0) { g1 = x; b1 = c; }
  else if (hp < 5.0) { r1 = x; b1 = c; }
  else { r1 = c; b1 = x; }

  *r = CLAMP (r1 + m, 0.0, 1.0);
  *g = CLAMP (g1 + m, 0.0, 1.0);
  *b = CLAMP (b1 + m, 0.0, 1.0);
}

static void
draw_sculptural_fold (cairo_t *cr,
                      int      w,
                      int      h,
                      double   x0,
                      double   y0,
                      double   cx1,
                      double   cy1,
                      double   cx2,
                      double   cy2,
                      double   x1,
                      double   y1,
                      double   cr0,
                      double   cg0,
                      double   cb0,
                      double   ca0,
                      double   cr1,
                      double   cg1,
                      double   cb1,
                      double   ca1,
                      double   rim_r,
                      double   rim_g,
                      double   rim_b,
                      double   rim_a)
{
  cairo_pattern_t *grad;

  cairo_save (cr);
  cairo_move_to (cr, x0 * w, y0 * h);
  cairo_curve_to (cr, cx1 * w, cy1 * h, cx2 * w, cy2 * h, x1 * w, y1 * h);
  cairo_line_to (cr, x1 * w, h * 1.15);
  cairo_line_to (cr, x0 * w, h * 1.15);
  cairo_close_path (cr);

  grad = cairo_pattern_create_linear (x0 * w, MIN (y0, y1) * h, x1 * w, h * 1.05);
  cairo_pattern_add_color_stop_rgba (grad, 0.0, cr0, cg0, cb0, ca0);
  cairo_pattern_add_color_stop_rgba (grad, 0.52, (cr0 + cr1) * 0.5, (cg0 + cg1) * 0.5, (cb0 + cb1) * 0.5, (ca0 + ca1) * 0.5);
  cairo_pattern_add_color_stop_rgba (grad, 1.0, cr1, cg1, cb1, ca1);
  cairo_set_source (cr, grad);
  cairo_fill (cr);
  cairo_pattern_destroy (grad);

  /* Specular glass crest line */
  cairo_move_to (cr, x0 * w, y0 * h);
  cairo_curve_to (cr, cx1 * w, cy1 * h, cx2 * w, cy2 * h, x1 * w, y1 * h);
  cairo_set_source_rgba (cr, rim_r, rim_g, rim_b, rim_a);
  cairo_set_line_width (cr, MAX (1.5, h * 0.004));
  cairo_stroke (cr);
  cairo_restore (cr);
}

static void
render_procedural (HaWallpaper *wp, cairo_t *cr, int w, int h)
{
  cairo_pattern_t *sky = cairo_pattern_create_linear (0, 0, w * 0.72, h);
  cairo_pattern_t *glow;

  switch (wp->preset) {
  case HA_WALLPAPER_PRESET_ALPINE:
    /* Cobalt Glass (Apple HomeView blue Liquid Glass) */
    cairo_pattern_add_color_stop_rgb (sky, 0.0, 0.05, 0.08, 0.34);
    cairo_pattern_add_color_stop_rgb (sky, 0.48, 0.17, 0.26, 0.84);
    cairo_pattern_add_color_stop_rgb (sky, 1.0, 0.06, 0.10, 0.42);
    cairo_set_source (cr, sky);
    cairo_paint (cr);
    glow = cairo_pattern_create_radial (w * 0.62, h * 0.28, 12, w * 0.62, h * 0.28, w * 0.56);
    cairo_pattern_add_color_stop_rgba (glow, 0.0, 0.62, 0.74, 1.0, 0.62);
    cairo_pattern_add_color_stop_rgba (glow, 0.55, 0.28, 0.40, 0.96, 0.26);
    cairo_pattern_add_color_stop_rgba (glow, 1.0, 0.08, 0.12, 0.44, 0.0);
    cairo_set_source (cr, glow);
    cairo_paint (cr);
    cairo_pattern_destroy (glow);
    draw_sculptural_fold (cr, w, h, -0.05, 0.68, 0.22, 0.18, 0.58, 0.48, 1.08, 0.14,
                          0.58, 0.68, 1.0, 0.52, 0.08, 0.12, 0.48, 0.90,
                          0.82, 0.90, 1.0, 0.36);
    draw_sculptural_fold (cr, w, h, -0.04, 0.88, 0.34, 0.46, 0.68, 0.20, 1.06, 0.56,
                          0.34, 0.46, 0.98, 0.62, 0.04, 0.06, 0.30, 0.94,
                          0.72, 0.84, 1.0, 0.30);
    break;

  case HA_WALLPAPER_PRESET_MIDNIGHT:
    /* Amber Silk (Apple HomeView golden caramel Liquid Glass) */
    cairo_pattern_add_color_stop_rgb (sky, 0.0, 0.16, 0.09, 0.03);
    cairo_pattern_add_color_stop_rgb (sky, 0.46, 0.64, 0.36, 0.08);
    cairo_pattern_add_color_stop_rgb (sky, 1.0, 0.22, 0.11, 0.03);
    cairo_set_source (cr, sky);
    cairo_paint (cr);
    glow = cairo_pattern_create_radial (w * 0.36, h * 0.26, 10, w * 0.36, h * 0.26, w * 0.56);
    cairo_pattern_add_color_stop_rgba (glow, 0.0, 1.0, 0.82, 0.48, 0.58);
    cairo_pattern_add_color_stop_rgba (glow, 0.55, 0.78, 0.46, 0.10, 0.26);
    cairo_pattern_add_color_stop_rgba (glow, 1.0, 0.22, 0.11, 0.03, 0.0);
    cairo_set_source (cr, glow);
    cairo_paint (cr);
    cairo_pattern_destroy (glow);
    draw_sculptural_fold (cr, w, h, -0.05, 0.54, 0.28, 0.08, 0.62, 0.56, 1.08, 0.24,
                          0.98, 0.78, 0.46, 0.48, 0.28, 0.14, 0.04, 0.90,
                          1.0, 0.90, 0.70, 0.34);
    draw_sculptural_fold (cr, w, h, -0.05, 0.82, 0.36, 0.38, 0.72, 0.74, 1.06, 0.58,
                          0.78, 0.48, 0.14, 0.56, 0.14, 0.07, 0.02, 0.94,
                          0.98, 0.82, 0.54, 0.26);
    break;

  case HA_WALLPAPER_PRESET_FOREST:
    /* Emerald Glass (Apple HomeView deep teal-emerald sculptural glass) */
    cairo_pattern_add_color_stop_rgb (sky, 0.0, 0.02, 0.16, 0.14);
    cairo_pattern_add_color_stop_rgb (sky, 0.48, 0.06, 0.42, 0.38);
    cairo_pattern_add_color_stop_rgb (sky, 1.0, 0.02, 0.18, 0.16);
    cairo_set_source (cr, sky);
    cairo_paint (cr);
    glow = cairo_pattern_create_radial (w * 0.58, h * 0.24, 10, w * 0.58, h * 0.24, w * 0.54);
    cairo_pattern_add_color_stop_rgba (glow, 0.0, 0.48, 0.92, 0.84, 0.50);
    cairo_pattern_add_color_stop_rgba (glow, 0.55, 0.10, 0.52, 0.47, 0.24);
    cairo_pattern_add_color_stop_rgba (glow, 1.0, 0.02, 0.18, 0.16, 0.0);
    cairo_set_source (cr, glow);
    cairo_paint (cr);
    cairo_pattern_destroy (glow);
    draw_sculptural_fold (cr, w, h, -0.05, 0.62, 0.26, 0.12, 0.56, 0.52, 1.08, 0.18,
                          0.42, 0.88, 0.80, 0.44, 0.02, 0.20, 0.18, 0.90,
                          0.74, 0.98, 0.92, 0.34);
    draw_sculptural_fold (cr, w, h, -0.04, 0.86, 0.32, 0.42, 0.70, 0.22, 1.06, 0.62,
                          0.16, 0.64, 0.58, 0.54, 0.01, 0.13, 0.12, 0.94,
                          0.58, 0.94, 0.88, 0.28);
    break;

  case HA_WALLPAPER_PRESET_CUSTOM: {
    double r1, g1, b1, r2, g2, b2;
    double l = CLAMP (wp->lightness / 100.0, 0.14, 0.85);
    hsl_to_rgb ((double) wp->hue, 0.54, l, &r1, &g1, &b1);
    hsl_to_rgb (fmod ((double) wp->hue + 28.0, 360.0), 0.48, MAX (0.08, l * 0.52), &r2, &g2, &b2);
    cairo_pattern_add_color_stop_rgb (sky, 0.0, r1, g1, b1);
    cairo_pattern_add_color_stop_rgb (sky, 1.0, r2, g2, b2);
    cairo_set_source (cr, sky);
    cairo_paint (cr);
    glow = cairo_pattern_create_radial (w * 0.55, h * 0.22, 10, w * 0.55, h * 0.22, w * 0.52);
    cairo_pattern_add_color_stop_rgba (glow, 0.0, 1.0, 1.0, 1.0, 0.32);
    cairo_pattern_add_color_stop_rgba (glow, 1.0, r1, g1, b1, 0.0);
    cairo_set_source (cr, glow);
    cairo_paint (cr);
    cairo_pattern_destroy (glow);
    draw_sculptural_fold (cr, w, h, -0.05, 0.64, 0.28, 0.22, 0.64, 0.52, 1.06, 0.24,
                          MIN (1.0, r1 * 1.25), MIN (1.0, g1 * 1.25), MIN (1.0, b1 * 1.25), 0.45,
                          r2 * 0.72, g2 * 0.72, b2 * 0.72, 0.86,
                          1.0, 1.0, 1.0, 0.26);
    break;
  }

  case HA_WALLPAPER_PRESET_DUNES:
  case HA_WALLPAPER_PRESET_PHOTO:
  default:
    /* Champagne Silk (Official Apple HomeView dashboard.jpg pearl-stone-champagne glass folds) */
    cairo_pattern_add_color_stop_rgb (sky, 0.0, 0.24, 0.19, 0.14);
    cairo_pattern_add_color_stop_rgb (sky, 0.40, 0.55, 0.48, 0.41);
    cairo_pattern_add_color_stop_rgb (sky, 1.0, 0.22, 0.18, 0.14);
    cairo_set_source (cr, sky);
    cairo_paint (cr);
    glow = cairo_pattern_create_radial (w * 0.58, h * 0.24, 14, w * 0.58, h * 0.24, w * 0.58);
    cairo_pattern_add_color_stop_rgba (glow, 0.0, 0.96, 0.93, 0.88, 0.58);
    cairo_pattern_add_color_stop_rgba (glow, 0.52, 0.66, 0.59, 0.51, 0.26);
    cairo_pattern_add_color_stop_rgba (glow, 1.0, 0.22, 0.18, 0.14, 0.0);
    cairo_set_source (cr, glow);
    cairo_paint (cr);
    cairo_pattern_destroy (glow);
    draw_sculptural_fold (cr, w, h, -0.05, 0.58, 0.24, 0.10, 0.54, 0.52, 1.08, 0.16,
                          0.92, 0.88, 0.82, 0.52, 0.25, 0.21, 0.17, 0.88,
                          1.0, 0.97, 0.92, 0.38);
    draw_sculptural_fold (cr, w, h, -0.04, 0.84, 0.34, 0.36, 0.72, 0.20, 1.06, 0.58,
                          0.78, 0.72, 0.64, 0.58, 0.18, 0.14, 0.11, 0.94,
                          0.96, 0.92, 0.86, 0.32);
    break;
  }

  cairo_pattern_destroy (sky);
}

static gboolean
try_paint_photo (const char *path, cairo_t *cr, int target_w, int target_h)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GdkTexture) texture = NULL;
  cairo_surface_t *img;
  int tw, th, stride;
  guchar *data;
  double scale, x, y;

  if (path == NULL || *path == '\0' || !g_file_test (path, G_FILE_TEST_IS_REGULAR))
    return FALSE;

  texture = gdk_texture_new_from_filename (path, &error);
  if (texture == NULL)
    return FALSE;

  tw = gdk_texture_get_width (texture);
  th = gdk_texture_get_height (texture);
  if (tw <= 0 || th <= 0)
    return FALSE;

  img = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, tw, th);
  if (cairo_surface_status (img) != CAIRO_STATUS_SUCCESS) {
    cairo_surface_destroy (img);
    return FALSE;
  }

  data = cairo_image_surface_get_data (img);
  stride = cairo_image_surface_get_stride (img);
  gdk_texture_download (texture, data, (gsize) stride);
  cairo_surface_mark_dirty (img);

  scale = MAX ((double) target_w / (double) tw, (double) target_h / (double) th);
  x = (target_w - tw * scale) * 0.5;
  y = (target_h - th * scale) * 0.5;

  cairo_save (cr);
  cairo_translate (cr, x, y);
  cairo_scale (cr, scale, scale);
  cairo_set_source_surface (cr, img, 0, 0);
  cairo_pattern_set_filter (cairo_get_source (cr), CAIRO_FILTER_BILINEAR);
  cairo_paint (cr);
  cairo_restore (cr);

  cairo_surface_destroy (img);
  return TRUE;
}

static void
box_blur_pass (guint32 *src, guint32 *dst, int w, int h, int radius, gboolean horizontal)
{
  if (horizontal) {
    for (int y = 0; y < h; y++) {
      guint32 *srow = src + y * w;
      guint32 *drow = dst + y * w;
      for (int x = 0; x < w; x++) {
        int rs = 0, gs = 0, bs = 0, cnt = 0;
        int x0 = MAX (0, x - radius);
        int x1 = MIN (w - 1, x + radius);
        for (int kx = x0; kx <= x1; kx++) {
          guint32 px = srow[kx];
          rs += (px >> 16) & 0xff;
          gs += (px >> 8) & 0xff;
          bs += px & 0xff;
          cnt++;
        }
        drow[x] = 0xff000000u | ((guint32) (rs / cnt) << 16) | ((guint32) (gs / cnt) << 8) | (guint32) (bs / cnt);
      }
    }
  } else {
    for (int x = 0; x < w; x++) {
      for (int y = 0; y < h; y++) {
        int rs = 0, gs = 0, bs = 0, cnt = 0;
        int y0 = MAX (0, y - radius);
        int y1 = MIN (h - 1, y + radius);
        for (int ky = y0; ky <= y1; ky++) {
          guint32 px = src[ky * w + x];
          rs += (px >> 16) & 0xff;
          gs += (px >> 8) & 0xff;
          bs += px & 0xff;
          cnt++;
        }
        dst[y * w + x] = 0xff000000u | ((guint32) (rs / cnt) << 16) | ((guint32) (gs / cnt) << 8) | (guint32) (bs / cnt);
      }
    }
  }
}

static cairo_surface_t *
build_blurred_surface (cairo_surface_t *base,
                       int              src_w,
                       int              src_h,
                       int              divisor,
                       int              radius,
                       int              passes)
{
  int bw = MAX (32, src_w / MAX (1, divisor));
  int bh = MAX (32, src_h / MAX (1, divisor));
  cairo_surface_t *small = cairo_image_surface_create (CAIRO_FORMAT_RGB24, bw, bh);
  cairo_surface_t *tmp = cairo_image_surface_create (CAIRO_FORMAT_RGB24, bw, bh);
  cairo_t *cr = cairo_create (small);
  guint32 *sdata, *tdata;

  cairo_scale (cr, (double) bw / (double) src_w, (double) bh / (double) src_h);
  cairo_set_source_surface (cr, base, 0, 0);
  cairo_pattern_set_filter (cairo_get_source (cr), CAIRO_FILTER_BILINEAR);
  cairo_paint (cr);
  cairo_destroy (cr);

  cairo_surface_flush (small);
  sdata = (guint32 *) cairo_image_surface_get_data (small);
  tdata = (guint32 *) cairo_image_surface_get_data (tmp);

  for (int pass = 0; pass < passes; pass++) {
    box_blur_pass (sdata, tdata, bw, bh, radius, TRUE);
    box_blur_pass (tdata, sdata, bw, bh, radius, FALSE);
  }

  cairo_surface_mark_dirty (small);
  cairo_surface_destroy (tmp);
  return small;
}

static double
fallback_seed_hue (const HaWallpaper *wp)
{
  if (wp == NULL)
    return 248.0;
  switch (wp->preset) {
  case HA_WALLPAPER_PRESET_ALPINE:
    return 212.0;
  case HA_WALLPAPER_PRESET_MIDNIGHT:
    return 232.0;
  case HA_WALLPAPER_PRESET_FOREST:
    return 158.0;
  case HA_WALLPAPER_PRESET_CUSTOM:
    return (double) wp->hue;
  case HA_WALLPAPER_PRESET_DUNES:
  case HA_WALLPAPER_PRESET_PHOTO:
  default:
    return 34.0;
  }
}

static void
compute_seed_hue (HaWallpaper *wp)
{
  cairo_surface_t *surf = wp->glass_surface;
  int w, h, stride;
  const unsigned char *data;
  double sum_cos = 0.0, sum_sin = 0.0, total_w = 0.0;

  if (surf == NULL) {
    wp->seed_hue = fallback_seed_hue (wp);
    return;
  }

  cairo_surface_flush (surf);
  w = cairo_image_surface_get_width (surf);
  h = cairo_image_surface_get_height (surf);
  stride = cairo_image_surface_get_stride (surf);
  data = cairo_image_surface_get_data (surf);

  for (int y = 0; y < h; y++) {
    const guint32 *row = (const guint32 *) (const void *) (data + (size_t) y * (size_t) stride);
    for (int x = 0; x < w; x++) {
      guint32 px = row[x];
      double r = ((px >> 16) & 0xff) / 255.0;
      double g = ((px >> 8) & 0xff) / 255.0;
      double b = (px & 0xff) / 255.0;
      double cmax = MAX (r, MAX (g, b));
      double cmin = MIN (r, MIN (g, b));
      double delta = cmax - cmin;
      double lum = (cmax + cmin) * 0.5;
      double h_deg, rad, weight;

      if (delta <= 0.06 || lum <= 0.12 || lum >= 0.88)
        continue;

      if (cmax == r)
        h_deg = 60.0 * fmod ((g - b) / delta, 6.0);
      else if (cmax == g)
        h_deg = 60.0 * (((b - r) / delta) + 2.0);
      else
        h_deg = 60.0 * (((r - g) / delta) + 4.0);
      if (h_deg < 0.0)
        h_deg += 360.0;

      rad = h_deg * (WALLPAPER_PI / 180.0);
      weight = delta * delta;
      sum_cos += weight * cos (rad);
      sum_sin += weight * sin (rad);
      total_w += weight;
    }
  }

  if (total_w > 0.01) {
    double angle = atan2 (sum_sin, sum_cos) * (180.0 / WALLPAPER_PI);
    wp->seed_hue = fmod (angle + 360.0, 360.0);
  } else {
    wp->seed_hue = fallback_seed_hue (wp);
  }
}

static void
ensure_surfaces (HaWallpaper *wp)
{
  cairo_t *cr;

  if (!wp->dirty && wp->base_surface != NULL &&
      wp->soft_surface != NULL && wp->glass_surface != NULL && wp->deep_glass_surface != NULL)
    return;

  g_clear_pointer (&wp->base_surface, cairo_surface_destroy);
  g_clear_pointer (&wp->soft_surface, cairo_surface_destroy);
  g_clear_pointer (&wp->glass_surface, cairo_surface_destroy);
  g_clear_pointer (&wp->deep_glass_surface, cairo_surface_destroy);
  g_clear_object (&wp->base_texture);
  g_clear_object (&wp->soft_texture);
  g_clear_object (&wp->glass_texture);
  g_clear_object (&wp->deep_glass_texture);

  wp->base_surface = cairo_image_surface_create (CAIRO_FORMAT_RGB24, wp->width, wp->height);
  cr = cairo_create (wp->base_surface);
  if (!(wp->preset == HA_WALLPAPER_PRESET_PHOTO && try_paint_photo (wp->photo_path, cr, wp->width, wp->height)))
    render_procedural (wp, cr, wp->width, wp->height);
  cairo_destroy (cr);

  /* 3-tier Gaussian-approximated blur pyramid (3 passes each) for progressive blur */
  wp->soft_surface = build_blurred_surface (wp->base_surface, wp->width, wp->height, 4, 3, 3);
  wp->glass_surface = build_blurred_surface (wp->base_surface, wp->width, wp->height, GLASS_BLUR_DIVISOR, 5, 3);
  wp->deep_glass_surface = build_blurred_surface (wp->base_surface, wp->width, wp->height, 10, 6, 3);
  compute_seed_hue (wp);
  wp->dirty = FALSE;
  wp->generation++;
}

HaWallpaper *
ha_wallpaper_new (int width, int height)
{
  HaWallpaper *wp = g_new0 (HaWallpaper, 1);
  wp->width = MAX (128, width);
  wp->height = MAX (128, height);
  wp->preset = HA_WALLPAPER_PRESET_DUNES;
  wp->standby_style = HA_STANDBY_STYLE_MINIMAL;
  wp->bento_layout = HA_BENTO_LAYOUT_MODULAR;
  wp->hue = 218;
  wp->lightness = 42;
  wp->night_glass = FALSE;
  wp->bedside_night_dim = TRUE;
  wp->high_contrast_care = FALSE;
  wp->reduced_motion = FALSE;
  wp->animation_speed = 1.0;
  wp->photo_rotate_s = 300;
  wp->standby_timeout_s = 300;
  wp->pinned_apps = g_ptr_array_new_with_free_func (g_free);
  wp->listeners = g_array_new (FALSE, FALSE, sizeof (WallpaperListener));
  wp->next_listener_id = 1;
  wp->generation = 1;
  wp->seed_hue = 34.0;
  wp->dirty = TRUE;
  return wp;
}

void
ha_wallpaper_free (HaWallpaper *wp)
{
  if (wp == NULL)
    return;
  g_clear_pointer (&wp->base_surface, cairo_surface_destroy);
  g_clear_pointer (&wp->soft_surface, cairo_surface_destroy);
  g_clear_pointer (&wp->glass_surface, cairo_surface_destroy);
  g_clear_pointer (&wp->deep_glass_surface, cairo_surface_destroy);
  g_clear_object (&wp->base_texture);
  g_clear_object (&wp->soft_texture);
  g_clear_object (&wp->glass_texture);
  g_clear_object (&wp->deep_glass_texture);
  g_clear_pointer (&wp->photo_path, g_free);
  g_clear_pointer (&wp->pinned_apps, g_ptr_array_unref);
  if (wp->listeners != NULL)
    g_array_free (wp->listeners, TRUE);
  g_free (wp);
}

void
ha_wallpaper_set_size (HaWallpaper *wp, int width, int height)
{
  int nw = MAX (128, width);
  int nh = MAX (128, height);
  g_return_if_fail (wp != NULL);
  if (wp->width == nw && wp->height == nh)
    return;
  wp->width = nw;
  wp->height = nh;
  wp->dirty = TRUE;
  wp->generation++;
  notify_listeners (wp);
}

int ha_wallpaper_get_width (const HaWallpaper *wp) { return wp != NULL ? wp->width : 0; }
int ha_wallpaper_get_height (const HaWallpaper *wp) { return wp != NULL ? wp->height : 0; }

HaWallpaperPreset
ha_wallpaper_get_preset (const HaWallpaper *wp)
{
  g_return_val_if_fail (wp != NULL, HA_WALLPAPER_PRESET_DUNES);
  return wp->preset;
}

const char *
ha_wallpaper_get_preset_id (const HaWallpaper *wp)
{
  g_return_val_if_fail (wp != NULL, "dunes");
  switch (wp->preset) {
  case HA_WALLPAPER_PRESET_ALPINE: return "alpine";
  case HA_WALLPAPER_PRESET_MIDNIGHT: return "midnight";
  case HA_WALLPAPER_PRESET_FOREST: return "forest";
  case HA_WALLPAPER_PRESET_CUSTOM: return "custom";
  case HA_WALLPAPER_PRESET_PHOTO: return "photo";
  case HA_WALLPAPER_PRESET_DUNES:
  default: return "dunes";
  }
}

void
ha_wallpaper_set_preset (HaWallpaper *wp, HaWallpaperPreset preset)
{
  g_return_if_fail (wp != NULL);
  if (wp->preset == preset)
    return;
  wp->preset = preset;
  wp->dirty = TRUE;
  wp->generation++;
  notify_listeners (wp);
}

gboolean
ha_wallpaper_set_preset_id (HaWallpaper *wp, const char *preset_id)
{
  g_return_val_if_fail (wp != NULL, FALSE);
  if (g_strcmp0 (preset_id, "dunes") == 0) ha_wallpaper_set_preset (wp, HA_WALLPAPER_PRESET_DUNES);
  else if (g_strcmp0 (preset_id, "alpine") == 0) ha_wallpaper_set_preset (wp, HA_WALLPAPER_PRESET_ALPINE);
  else if (g_strcmp0 (preset_id, "midnight") == 0) ha_wallpaper_set_preset (wp, HA_WALLPAPER_PRESET_MIDNIGHT);
  else if (g_strcmp0 (preset_id, "forest") == 0) ha_wallpaper_set_preset (wp, HA_WALLPAPER_PRESET_FOREST);
  else if (g_strcmp0 (preset_id, "custom") == 0) ha_wallpaper_set_preset (wp, HA_WALLPAPER_PRESET_CUSTOM);
  else if (g_strcmp0 (preset_id, "photo") == 0) ha_wallpaper_set_preset (wp, HA_WALLPAPER_PRESET_PHOTO);
  else return FALSE;
  return TRUE;
}

void
ha_wallpaper_set_custom_color (HaWallpaper *wp, int hue, int lightness)
{
  g_return_if_fail (wp != NULL);
  wp->hue = CLAMP (hue, 0, 360);
  wp->lightness = CLAMP (lightness, 15, 85);
  wp->preset = HA_WALLPAPER_PRESET_CUSTOM;
  wp->dirty = TRUE;
  wp->generation++;
  notify_listeners (wp);
}

int ha_wallpaper_get_hue (const HaWallpaper *wp) { return wp != NULL ? wp->hue : 218; }
int ha_wallpaper_get_lightness (const HaWallpaper *wp) { return wp != NULL ? wp->lightness : 42; }
const char *ha_wallpaper_get_photo_path (const HaWallpaper *wp) { return wp != NULL ? wp->photo_path : NULL; }

gboolean
ha_wallpaper_set_photo_path (HaWallpaper *wp, const char *path)
{
  g_return_val_if_fail (wp != NULL, FALSE);
  if (path == NULL || *path == '\0' || !g_file_test (path, G_FILE_TEST_IS_REGULAR))
    return FALSE;
  g_free (wp->photo_path);
  wp->photo_path = g_strdup (path);
  wp->preset = HA_WALLPAPER_PRESET_PHOTO;
  wp->dirty = TRUE;
  wp->generation++;
  notify_listeners (wp);
  return TRUE;
}

gboolean ha_wallpaper_get_night_glass (const HaWallpaper *wp) { return wp != NULL && wp->night_glass; }

void
ha_wallpaper_set_night_glass (HaWallpaper *wp, gboolean night_glass)
{
  g_return_if_fail (wp != NULL);
  night_glass = !!night_glass;
  if (wp->night_glass == night_glass)
    return;
  wp->night_glass = night_glass;
  wp->generation++;
  notify_listeners (wp);
}

gboolean
ha_wallpaper_get_bedside_night_dim (const HaWallpaper *wp)
{
  return wp == NULL || wp->bedside_night_dim;
}

void
ha_wallpaper_set_bedside_night_dim (HaWallpaper *wp, gboolean enabled)
{
  g_return_if_fail (wp != NULL);
  enabled = !!enabled;
  if (wp->bedside_night_dim == enabled)
    return;
  wp->bedside_night_dim = enabled;
  notify_listeners (wp);
}

gboolean
ha_wallpaper_is_bedside_hours (int hour)
{
  return hour >= 22 || hour < 7;
}

gboolean
ha_wallpaper_get_high_contrast_care (const HaWallpaper *wp)
{
  return wp != NULL && wp->high_contrast_care;
}

void
ha_wallpaper_set_high_contrast_care (HaWallpaper *wp, gboolean enabled)
{
  g_return_if_fail (wp != NULL);
  enabled = !!enabled;
  if (wp->high_contrast_care == enabled)
    return;
  wp->high_contrast_care = enabled;
  wp->generation++;
  notify_listeners (wp);
}

gboolean
ha_wallpaper_get_reduced_motion (const HaWallpaper *wp)
{
  return wp != NULL && wp->reduced_motion;
}

void
ha_wallpaper_set_reduced_motion (HaWallpaper *wp, gboolean enabled)
{
  g_return_if_fail (wp != NULL);
  enabled = !!enabled;
  if (wp->reduced_motion == enabled)
    return;
  wp->reduced_motion = enabled;
  notify_listeners (wp);
}

static double
clamp_animation_speed (double speed)
{
  double clamped;
  if (!isfinite (speed))
    return 1.0;
  clamped = CLAMP (speed, 0.25, 2.50);
  return CLAMP (round (clamped * 20.0) / 20.0, 0.25, 2.50);
}

double
ha_wallpaper_get_animation_speed (const HaWallpaper *wp)
{
  return wp != NULL ? wp->animation_speed : 1.0;
}

void
ha_wallpaper_set_animation_speed (HaWallpaper *wp, double speed)
{
  double v;
  g_return_if_fail (wp != NULL);
  v = clamp_animation_speed (speed);
  if (fabs (wp->animation_speed - v) < 1e-4)
    return;
  wp->animation_speed = v;
  notify_listeners (wp);
}

HaStandbyStyle
ha_wallpaper_get_standby_style (const HaWallpaper *wp)
{
  g_return_val_if_fail (wp != NULL, HA_STANDBY_STYLE_MINIMAL);
  return wp->standby_style;
}

const char *
ha_wallpaper_get_standby_style_id (const HaWallpaper *wp)
{
  g_return_val_if_fail (wp != NULL, "minimal");
  switch (wp->standby_style) {
  case HA_STANDBY_STYLE_EDITORIAL: return "editorial";
  case HA_STANDBY_STYLE_PHOTO_FRAME: return "photo-frame";
  case HA_STANDBY_STYLE_ANALOG_FADE: return "analog-fade";
  case HA_STANDBY_STYLE_DIGITAL_STACKED: return "digital-stacked";
  case HA_STANDBY_STYLE_MINIMAL:
  default: return "minimal";
  }
}

void
ha_wallpaper_set_standby_style (HaWallpaper *wp, HaStandbyStyle style)
{
  g_return_if_fail (wp != NULL);
  if (style < HA_STANDBY_STYLE_MINIMAL || style > HA_STANDBY_STYLE_DIGITAL_STACKED)
    style = HA_STANDBY_STYLE_MINIMAL;
  if (wp->standby_style == style)
    return;
  wp->standby_style = style;
  notify_listeners (wp);
}

gboolean
ha_wallpaper_set_standby_style_id (HaWallpaper *wp, const char *style_id)
{
  g_return_val_if_fail (wp != NULL, FALSE);
  if (g_strcmp0 (style_id, "minimal") == 0) ha_wallpaper_set_standby_style (wp, HA_STANDBY_STYLE_MINIMAL);
  else if (g_strcmp0 (style_id, "editorial") == 0) ha_wallpaper_set_standby_style (wp, HA_STANDBY_STYLE_EDITORIAL);
  else if (g_strcmp0 (style_id, "photo-frame") == 0) ha_wallpaper_set_standby_style (wp, HA_STANDBY_STYLE_PHOTO_FRAME);
  else if (g_strcmp0 (style_id, "analog-fade") == 0) ha_wallpaper_set_standby_style (wp, HA_STANDBY_STYLE_ANALOG_FADE);
  else if (g_strcmp0 (style_id, "digital-stacked") == 0) ha_wallpaper_set_standby_style (wp, HA_STANDBY_STYLE_DIGITAL_STACKED);
  else return FALSE;
  return TRUE;
}

HaBentoLayout
ha_wallpaper_get_bento_layout (const HaWallpaper *wp)
{
  return wp != NULL ? wp->bento_layout : HA_BENTO_LAYOUT_MODULAR;
}

const char *
ha_wallpaper_get_bento_layout_id (const HaWallpaper *wp)
{
  g_return_val_if_fail (wp != NULL, "modular");
  switch (wp->bento_layout) {
  case HA_BENTO_LAYOUT_HOME_FOCUS: return "home-focus";
  case HA_BENTO_LAYOUT_GALLERY: return "gallery";
  case HA_BENTO_LAYOUT_CLASSIC: return "classic";
  case HA_BENTO_LAYOUT_CLOCK_STUDIO: return "clock-studio";
  case HA_BENTO_LAYOUT_CALENDAR: return "calendar";
  case HA_BENTO_LAYOUT_MODULAR:
  default: return "modular";
  }
}

void
ha_wallpaper_set_bento_layout (HaWallpaper *wp, HaBentoLayout layout)
{
  g_return_if_fail (wp != NULL);
  if (layout < HA_BENTO_LAYOUT_MODULAR || layout > HA_BENTO_LAYOUT_CALENDAR)
    layout = HA_BENTO_LAYOUT_MODULAR;
  if (wp->bento_layout == layout)
    return;
  wp->bento_layout = layout;
  notify_listeners (wp);
}

gboolean
ha_wallpaper_set_bento_layout_id (HaWallpaper *wp, const char *layout_id)
{
  g_return_val_if_fail (wp != NULL, FALSE);
  if (g_strcmp0 (layout_id, "modular") == 0) ha_wallpaper_set_bento_layout (wp, HA_BENTO_LAYOUT_MODULAR);
  else if (g_strcmp0 (layout_id, "home-focus") == 0) ha_wallpaper_set_bento_layout (wp, HA_BENTO_LAYOUT_HOME_FOCUS);
  else if (g_strcmp0 (layout_id, "gallery") == 0) ha_wallpaper_set_bento_layout (wp, HA_BENTO_LAYOUT_GALLERY);
  else if (g_strcmp0 (layout_id, "classic") == 0) ha_wallpaper_set_bento_layout (wp, HA_BENTO_LAYOUT_CLASSIC);
  else if (g_strcmp0 (layout_id, "clock-studio") == 0) ha_wallpaper_set_bento_layout (wp, HA_BENTO_LAYOUT_CLOCK_STUDIO);
  else if (g_strcmp0 (layout_id, "calendar") == 0) ha_wallpaper_set_bento_layout (wp, HA_BENTO_LAYOUT_CALENDAR);
  else return FALSE;
  return TRUE;
}

int
ha_wallpaper_get_photo_rotate_s (const HaWallpaper *wp)
{
  return wp != NULL ? wp->photo_rotate_s : 300;
}

void
ha_wallpaper_set_photo_rotate_s (HaWallpaper *wp, int seconds)
{
  int clamped;
  g_return_if_fail (wp != NULL);
  clamped = seconds <= 0 ? 0 : CLAMP (seconds, 10, 86400);
  if (wp->photo_rotate_s == clamped)
    return;
  wp->photo_rotate_s = clamped;
  notify_listeners (wp);
}

int
ha_wallpaper_get_standby_timeout_s (const HaWallpaper *wp)
{
  return wp != NULL ? wp->standby_timeout_s : 300;
}

void
ha_wallpaper_set_standby_timeout_s (HaWallpaper *wp, int seconds)
{
  int clamped;
  g_return_if_fail (wp != NULL);
  clamped = seconds <= 0 ? 0 : CLAMP (seconds, 10, 86400);
  if (wp->standby_timeout_s == clamped)
    return;
  wp->standby_timeout_s = clamped;
  notify_listeners (wp);
}

static int
cmp_str_ptr (gconstpointer a, gconstpointer b)
{
  const char *const *sa = a;
  const char *const *sb = b;
  return g_strcmp0 (*sa, *sb);
}

cairo_surface_t *
ha_wallpaper_get_base_surface (HaWallpaper *wp)
{
  g_return_val_if_fail (wp != NULL, NULL);
  ensure_surfaces (wp);
  return wp->base_surface;
}

cairo_surface_t *
ha_wallpaper_get_soft_surface (HaWallpaper *wp)
{
  g_return_val_if_fail (wp != NULL, NULL);
  ensure_surfaces (wp);
  return wp->soft_surface;
}

cairo_surface_t *
ha_wallpaper_get_glass_surface (HaWallpaper *wp)
{
  g_return_val_if_fail (wp != NULL, NULL);
  ensure_surfaces (wp);
  return wp->glass_surface;
}

cairo_surface_t *
ha_wallpaper_get_deep_glass_surface (HaWallpaper *wp)
{
  g_return_val_if_fail (wp != NULL, NULL);
  ensure_surfaces (wp);
  return wp->deep_glass_surface;
}

static GdkTexture *
texture_from_cairo (cairo_surface_t *surf)
{
  cairo_format_t fmt;
  GdkMemoryFormat gfmt;
  int w, h, stride;
  const unsigned char *data;
  g_autoptr (GBytes) bytes = NULL;

  if (surf == NULL)
    return NULL;

  cairo_surface_flush (surf);
  w = cairo_image_surface_get_width (surf);
  h = cairo_image_surface_get_height (surf);
  stride = cairo_image_surface_get_stride (surf);
  fmt = cairo_image_surface_get_format (surf);
  data = cairo_image_surface_get_data (surf);
  if (w <= 0 || h <= 0 || stride <= 0 || data == NULL)
    return NULL;

  /* Little-endian aarch64 Cairo 32-bit pixels: BGRA / BGRX in byte order */
  gfmt = (fmt == CAIRO_FORMAT_ARGB32)
    ? GDK_MEMORY_B8G8R8A8_PREMULTIPLIED
    : GDK_MEMORY_B8G8R8X8;

  bytes = g_bytes_new (data, (gsize) stride * (gsize) h);
  return gdk_memory_texture_new (w, h, gfmt, bytes, (gsize) stride);
}

GdkTexture *
ha_wallpaper_get_base_texture (HaWallpaper *wp)
{
  g_return_val_if_fail (wp != NULL, NULL);
  ensure_surfaces (wp);
  if (wp->base_texture == NULL && wp->base_surface != NULL)
    wp->base_texture = texture_from_cairo (wp->base_surface);
  return wp->base_texture;
}

GdkTexture *
ha_wallpaper_get_soft_texture (HaWallpaper *wp)
{
  g_return_val_if_fail (wp != NULL, NULL);
  ensure_surfaces (wp);
  if (wp->soft_texture == NULL && wp->soft_surface != NULL)
    wp->soft_texture = texture_from_cairo (wp->soft_surface);
  return wp->soft_texture;
}

GdkTexture *
ha_wallpaper_get_glass_texture (HaWallpaper *wp)
{
  g_return_val_if_fail (wp != NULL, NULL);
  ensure_surfaces (wp);
  if (wp->glass_texture == NULL && wp->glass_surface != NULL)
    wp->glass_texture = texture_from_cairo (wp->glass_surface);
  return wp->glass_texture;
}

GdkTexture *
ha_wallpaper_get_deep_glass_texture (HaWallpaper *wp)
{
  g_return_val_if_fail (wp != NULL, NULL);
  ensure_surfaces (wp);
  if (wp->deep_glass_texture == NULL && wp->deep_glass_surface != NULL)
    wp->deep_glass_texture = texture_from_cairo (wp->deep_glass_surface);
  return wp->deep_glass_texture;
}

guint64
ha_wallpaper_get_generation (const HaWallpaper *wp)
{
  return wp != NULL ? wp->generation : 0;
}

double
ha_wallpaper_get_seed_hue (HaWallpaper *wp)
{
  g_return_val_if_fail (wp != NULL, 248.0);
  ensure_surfaces (wp);
  return wp->seed_hue;
}

void
ha_wallpaper_get_tonal_rgb (HaWallpaper *wp,
                            double       hue_offset,
                            double       saturation,
                            double       lightness,
                            double      *r,
                            double      *g,
                            double      *b)
{
  double seed = wp != NULL ? ha_wallpaper_get_seed_hue (wp) : 248.0;
  double hue = fmod (seed + hue_offset + 360.0, 360.0);
  double rr = 0.0, gg = 0.0, bb = 0.0;

  hsl_to_rgb (hue, CLAMP (saturation, 0.0, 1.0), CLAMP (lightness, 0.0, 1.0), &rr, &gg, &bb);
  if (r != NULL)
    *r = rr;
  if (g != NULL)
    *g = gg;
  if (b != NULL)
    *b = bb;
}

static gboolean
has_image_ext (const char *name)
{
  g_autofree char *low = g_ascii_strdown (name, -1);
  return g_str_has_suffix (low, ".png") ||
         g_str_has_suffix (low, ".jpg") ||
         g_str_has_suffix (low, ".jpeg") ||
         g_str_has_suffix (low, ".webp");
}

GPtrArray *
ha_wallpaper_scan_photos (void)
{
  GPtrArray *list = g_ptr_array_new_with_free_func (g_free);
  const char *pics = g_get_user_special_dir (G_USER_DIRECTORY_PICTURES);
  g_autofree char *home_pics = g_build_filename (g_get_home_dir (), "Pictures", NULL);
  const char *base_pics = (pics != NULL && *pics != '\0') ? pics : home_pics;
  g_autofree char *homeview_dir = g_build_filename (base_pics, "HomeView", NULL);
  const char *dirs[3] = { homeview_dir, base_pics, NULL };

  for (int i = 0; dirs[i] != NULL; i++) {
    g_autoptr (GDir) dir = g_dir_open (dirs[i], 0, NULL);
    const char *entry;
    if (dir == NULL)
      continue;
    while ((entry = g_dir_read_name (dir)) != NULL) {
      g_autofree char *full = g_build_filename (dirs[i], entry, NULL);
      if (has_image_ext (entry) && g_file_test (full, G_FILE_TEST_IS_REGULAR))
        g_ptr_array_add (list, g_steal_pointer (&full));
    }
  }
  if (list->len > 1)
    g_ptr_array_sort (list, cmp_str_ptr);
  return list;
}

gboolean
ha_wallpaper_next_photo (HaWallpaper *wp)
{
  g_autoptr (GPtrArray) photos = NULL;
  guint next_idx = 0;

  g_return_val_if_fail (wp != NULL, FALSE);
  photos = ha_wallpaper_scan_photos ();
  if (photos == NULL || photos->len == 0)
    return FALSE;

  if (wp->photo_path != NULL) {
    for (guint i = 0; i < photos->len; i++) {
      if (g_strcmp0 (g_ptr_array_index (photos, i), wp->photo_path) == 0) {
        next_idx = (i + 1) % photos->len;
        break;
      }
    }
  }

  return ha_wallpaper_set_photo_path (wp, g_ptr_array_index (photos, next_idx));
}

const GPtrArray *
ha_wallpaper_get_pinned_apps (const HaWallpaper *wp)
{
  return wp != NULL ? wp->pinned_apps : NULL;
}

gboolean
ha_wallpaper_is_app_pinned (const HaWallpaper *wp, const char *app_id)
{
  if (wp == NULL || wp->pinned_apps == NULL || app_id == NULL || *app_id == '\0')
    return FALSE;
  for (guint i = 0; i < wp->pinned_apps->len; i++) {
    if (g_strcmp0 (g_ptr_array_index (wp->pinned_apps, i), app_id) == 0)
      return TRUE;
  }
  return FALSE;
}

gboolean
ha_wallpaper_toggle_pinned_app (HaWallpaper *wp, const char *app_id)
{
  g_return_val_if_fail (wp != NULL, FALSE);
  if (app_id == NULL || *app_id == '\0' || wp->pinned_apps == NULL)
    return FALSE;
  for (guint i = 0; i < wp->pinned_apps->len; i++) {
    if (g_strcmp0 (g_ptr_array_index (wp->pinned_apps, i), app_id) == 0) {
      g_ptr_array_remove_index (wp->pinned_apps, i);
      notify_listeners (wp);
      return FALSE;
    }
  }
  g_ptr_array_add (wp->pinned_apps, g_strdup (app_id));
  notify_listeners (wp);
  return TRUE;
}

char *
ha_wallpaper_default_prefs_path (void)
{
  return g_build_filename (g_get_user_config_dir (), "ha-shell", "prefs.json", NULL);
}

gboolean
ha_wallpaper_load_prefs_from (HaWallpaper *wp, const char *path)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  JsonObject *obj;

  g_return_val_if_fail (wp != NULL && path != NULL, FALSE);
  if (!json_parser_load_from_file (parser, path, NULL))
    return FALSE;
  if (!JSON_NODE_HOLDS_OBJECT (json_parser_get_root (parser)))
    return FALSE;

  obj = json_node_get_object (json_parser_get_root (parser));
  if (json_object_has_member (obj, "hue"))
    wp->hue = CLAMP ((int) json_object_get_int_member (obj, "hue"), 0, 360);
  if (json_object_has_member (obj, "lightness"))
    wp->lightness = CLAMP ((int) json_object_get_int_member (obj, "lightness"), 15, 85);
  if (json_object_has_member (obj, "night_glass"))
    wp->night_glass = json_object_get_boolean_member (obj, "night_glass");
  if (json_object_has_member (obj, "bedside_night_dim"))
    wp->bedside_night_dim = json_object_get_boolean_member (obj, "bedside_night_dim");
  if (json_object_has_member (obj, "high_contrast_care"))
    wp->high_contrast_care = json_object_get_boolean_member (obj, "high_contrast_care");
  if (json_object_has_member (obj, "reduced_motion"))
    wp->reduced_motion = json_object_get_boolean_member (obj, "reduced_motion");
  if (json_object_has_member (obj, "animation_speed"))
    wp->animation_speed = clamp_animation_speed (json_object_get_double_member (obj, "animation_speed"));
  if (json_object_has_member (obj, "photo_path")) {
    const char *p = json_object_get_string_member (obj, "photo_path");
    g_free (wp->photo_path);
    wp->photo_path = (p != NULL && *p != '\0') ? g_strdup (p) : NULL;
  }
  if (json_object_has_member (obj, "preset"))
    ha_wallpaper_set_preset_id (wp, json_object_get_string_member (obj, "preset"));
  if (json_object_has_member (obj, "standby_style"))
    ha_wallpaper_set_standby_style_id (wp, json_object_get_string_member (obj, "standby_style"));
  if (json_object_has_member (obj, "bento_layout"))
    ha_wallpaper_set_bento_layout_id (wp, json_object_get_string_member (obj, "bento_layout"));
  if (json_object_has_member (obj, "photo_rotate_s"))
    ha_wallpaper_set_photo_rotate_s (wp, (int) json_object_get_int_member (obj, "photo_rotate_s"));
  if (json_object_has_member (obj, "standby_timeout_s"))
    ha_wallpaper_set_standby_timeout_s (wp, (int) json_object_get_int_member (obj, "standby_timeout_s"));

  if (wp->pinned_apps != NULL) {
    g_ptr_array_set_size (wp->pinned_apps, 0);
    if (json_object_has_member (obj, "pinned_apps")) {
      JsonArray *arr = json_object_get_array_member (obj, "pinned_apps");
      for (guint i = 0; arr != NULL && i < json_array_get_length (arr); i++) {
        const char *aid = json_array_get_string_element (arr, i);
        if (aid != NULL && *aid != '\0' && !ha_wallpaper_is_app_pinned (wp, aid))
          g_ptr_array_add (wp->pinned_apps, g_strdup (aid));
      }
    }
  }

  wp->dirty = TRUE;
  wp->generation++;
  notify_listeners (wp);
  return TRUE;
}

gboolean
ha_wallpaper_load_prefs (HaWallpaper *wp)
{
  g_autofree char *path = ha_wallpaper_default_prefs_path ();
  return ha_wallpaper_load_prefs_from (wp, path);
}

gboolean
ha_wallpaper_save_prefs_to (const HaWallpaper *wp, const char *path)
{
  g_autoptr (JsonBuilder) b = json_builder_new ();
  g_autoptr (JsonNode) root = NULL;
  g_autofree char *dir = NULL;
  g_autofree char *json = NULL;

  g_return_val_if_fail (wp != NULL && path != NULL, FALSE);

  dir = g_path_get_dirname (path);
  if (g_mkdir_with_parents (dir, 0755) != 0)
    return FALSE;

  json_builder_begin_object (b);
  json_builder_set_member_name (b, "preset");
  json_builder_add_string_value (b, ha_wallpaper_get_preset_id (wp));
  json_builder_set_member_name (b, "photo_path");
  json_builder_add_string_value (b, wp->photo_path != NULL ? wp->photo_path : "");
  json_builder_set_member_name (b, "hue");
  json_builder_add_int_value (b, wp->hue);
  json_builder_set_member_name (b, "lightness");
  json_builder_add_int_value (b, wp->lightness);
  json_builder_set_member_name (b, "night_glass");
  json_builder_add_boolean_value (b, wp->night_glass);
  json_builder_set_member_name (b, "bedside_night_dim");
  json_builder_add_boolean_value (b, wp->bedside_night_dim);
  json_builder_set_member_name (b, "high_contrast_care");
  json_builder_add_boolean_value (b, wp->high_contrast_care);
  json_builder_set_member_name (b, "reduced_motion");
  json_builder_add_boolean_value (b, wp->reduced_motion);
  json_builder_set_member_name (b, "animation_speed");
  json_builder_add_double_value (b, wp->animation_speed);
  json_builder_set_member_name (b, "standby_style");
  json_builder_add_string_value (b, ha_wallpaper_get_standby_style_id (wp));
  json_builder_set_member_name (b, "bento_layout");
  json_builder_add_string_value (b, ha_wallpaper_get_bento_layout_id (wp));
  json_builder_set_member_name (b, "photo_rotate_s");
  json_builder_add_int_value (b, wp->photo_rotate_s);
  json_builder_set_member_name (b, "standby_timeout_s");
  json_builder_add_int_value (b, wp->standby_timeout_s);
  json_builder_set_member_name (b, "pinned_apps");
  json_builder_begin_array (b);
  for (guint i = 0; wp->pinned_apps != NULL && i < wp->pinned_apps->len; i++)
    json_builder_add_string_value (b, g_ptr_array_index (wp->pinned_apps, i));
  json_builder_end_array (b);
  json_builder_end_object (b);

  root = json_builder_get_root (b);
  json = json_to_string (root, TRUE);
  return g_file_set_contents (path, json, -1, NULL);
}

gboolean
ha_wallpaper_save_prefs (const HaWallpaper *wp)
{
  g_autofree char *path = ha_wallpaper_default_prefs_path ();
  return ha_wallpaper_save_prefs_to (wp, path);
}

guint
ha_wallpaper_add_listener (HaWallpaper                *wp,
                           HaWallpaperChangedCallback  cb,
                           gpointer                    user_data)
{
  WallpaperListener item;
  g_return_val_if_fail (wp != NULL && cb != NULL, 0);
  item.id = wp->next_listener_id++;
  item.cb = cb;
  item.user_data = user_data;
  g_array_append_val (wp->listeners, item);
  return item.id;
}

void
ha_wallpaper_remove_listener (HaWallpaper *wp, guint id)
{
  if (wp == NULL || wp->listeners == NULL || id == 0)
    return;
  for (guint i = 0; i < wp->listeners->len; i++) {
    WallpaperListener *l = &g_array_index (wp->listeners, WallpaperListener, i);
    if (l->id == id) {
      g_array_remove_index (wp->listeners, i);
      return;
    }
  }
}

void
ha_wallpaper_touch (HaWallpaper *wp)
{
  g_return_if_fail (wp != NULL);
  wp->generation++;
  notify_listeners (wp);
}
