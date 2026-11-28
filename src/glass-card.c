#include "glass-card.h"

#include "glass-gl.h"
#include "ha-glass-optics.h"

#include <math.h>
#include <string.h>

#define GLASS_PI 3.14159265358979323846

static void
clamp_edge_pair (double *a, double *b, double edge_len)
{
  double sum = *a + *b;
  if (sum > edge_len * 0.96 && sum > 0.0) {
    double k = (edge_len * 0.96) / sum;
    *a *= k;
    *b *= k;
  }
}

void
ha_cairo_smooth_rounded_rect_corners (cairo_t *cr,
                                      double   x,
                                      double   y,
                                      double   w,
                                      double   h,
                                      double   r_tl,
                                      double   r_tr,
                                      double   r_br,
                                      double   r_bl)
{
  double right = x + w;
  double bottom = y + h;
  double s_tl, s_tr, s_br, s_bl;
  const double k = 0.54 / 1.24;

  if (w <= 0 || h <= 0)
    return;

  s_tl = MAX (0.0, r_tl) * 1.24;
  s_tr = MAX (0.0, r_tr) * 1.24;
  s_br = MAX (0.0, r_br) * 1.24;
  s_bl = MAX (0.0, r_bl) * 1.24;

  if (s_tl <= 0.0 && s_tr <= 0.0 && s_br <= 0.0 && s_bl <= 0.0) {
    cairo_rectangle (cr, x, y, w, h);
    return;
  }

  /* Scale adjacent corner spans proportionally so asymmetric squircles never overlap */
  clamp_edge_pair (&s_tl, &s_tr, w);
  clamp_edge_pair (&s_bl, &s_br, w);
  clamp_edge_pair (&s_tl, &s_bl, h);
  clamp_edge_pair (&s_tr, &s_br, h);

  cairo_new_sub_path (cr);
  cairo_move_to (cr, x + s_tl, y);
  cairo_line_to (cr, right - s_tr, y);
  if (s_tr > 0.0) {
    double d = s_tr * k;
    cairo_curve_to (cr, right - d, y, right, y + d, right, y + s_tr);
  }
  cairo_line_to (cr, right, bottom - s_br);
  if (s_br > 0.0) {
    double d = s_br * k;
    cairo_curve_to (cr, right, bottom - d, right - d, bottom, right - s_br, bottom);
  }
  cairo_line_to (cr, x + s_bl, bottom);
  if (s_bl > 0.0) {
    double d = s_bl * k;
    cairo_curve_to (cr, x + d, bottom, x, bottom - d, x, bottom - s_bl);
  }
  cairo_line_to (cr, x, y + s_tl);
  if (s_tl > 0.0) {
    double d = s_tl * k;
    cairo_curve_to (cr, x, y + d, x + d, y, x + s_tl, y);
  }
  cairo_close_path (cr);
}

void
ha_cairo_smooth_rounded_rect (cairo_t *cr,
                              double   x,
                              double   y,
                              double   w,
                              double   h,
                              double   r)
{
  ha_cairo_smooth_rounded_rect_corners (cr, x, y, w, h, r, r, r, r);
}

void
ha_cairo_paint_surface_masked (cairo_t         *cr,
                               cairo_surface_t *surf,
                               double           offset_x,
                               double           offset_y,
                               double           target_w,
                               double           target_h,
                               cairo_pattern_t *mask_pat)
{
  int sw, sh;
  cairo_pattern_t *pat;
  cairo_matrix_t mat;

  if (surf == NULL || target_w <= 0.0 || target_h <= 0.0)
    return;
  sw = cairo_image_surface_get_width (surf);
  sh = cairo_image_surface_get_height (surf);
  if (sw <= 0 || sh <= 0)
    return;

  pat = cairo_pattern_create_for_surface (surf);
  cairo_pattern_set_filter (pat, CAIRO_FILTER_BILINEAR);
  cairo_pattern_set_extend (pat, CAIRO_EXTEND_PAD);
  cairo_matrix_init_scale (&mat, (double) sw / target_w, (double) sh / target_h);
  cairo_matrix_translate (&mat, offset_x, offset_y);
  cairo_pattern_set_matrix (pat, &mat);

  cairo_set_source (cr, pat);
  if (mask_pat != NULL)
    cairo_mask (cr, mask_pat);
  else
    cairo_paint (cr);
  cairo_pattern_destroy (pat);
}

void
ha_cairo_paint_progressive_blur (cairo_t     *cr,
                                 HaWallpaper *wp,
                                 double       offset_x,
                                 double       offset_y,
                                 double       target_w,
                                 double       target_h,
                                 double       y_sharp,
                                 double       y_deep,
                                 double       max_alpha)
{
  cairo_surface_t *tiers[3];
  double starts[3];
  double ends[3];
  double dy, a;

  if (wp == NULL || target_w <= 0.0 || target_h <= 0.0)
    return;

  dy = y_deep - y_sharp;
  a = CLAMP (max_alpha, 0.0, 1.0);
  if (fabs (dy) < 1.0 || a <= 0.0)
    return;

  tiers[0] = ha_wallpaper_get_soft_surface (wp);
  tiers[1] = ha_wallpaper_get_glass_surface (wp);
  tiers[2] = ha_wallpaper_get_deep_glass_surface (wp);

  starts[0] = y_sharp;
  ends[0]   = y_sharp + dy * 0.48;
  starts[1] = y_sharp + dy * 0.22;
  ends[1]   = y_sharp + dy * 0.78;
  starts[2] = y_sharp + dy * 0.50;
  ends[2]   = y_deep;

  for (int i = 0; i < 3; i++) {
    cairo_pattern_t *mask;
    if (tiers[i] == NULL)
      continue;
    mask = cairo_pattern_create_linear (0.0, starts[i], 0.0, ends[i]);
    cairo_pattern_set_extend (mask, CAIRO_EXTEND_PAD);
    cairo_pattern_add_color_stop_rgba (mask, 0.0, 1.0, 1.0, 1.0, 0.0);
    cairo_pattern_add_color_stop_rgba (mask, 1.0, 1.0, 1.0, 1.0, a);
    ha_cairo_paint_surface_masked (cr, tiers[i], offset_x, offset_y, target_w, target_h, mask);
    cairo_pattern_destroy (mask);
  }
}

/* ------------------------------------------------------------------------- */
/* Cached Physically-Based Liquid Glass GdkTexture Surface                   */
/* ------------------------------------------------------------------------- */

#define HA_TYPE_GLASS_SURFACE (ha_glass_surface_get_type ())
G_DECLARE_FINAL_TYPE (HaGlassSurface, ha_glass_surface, HA, GLASS_SURFACE, GtkWidget)

struct _HaGlassSurface {
  GtkWidget parent_instance;
  HaWallpaper *wp;
  GtkWidget *overlay;
  GtkWidget *root_ref;
  double r_tl;
  double r_tr;
  double r_br;
  double r_bl;
  guint listener_id;
  gulong overlay_css_id;
  GdkTexture *cached_tex;
  int cached_w;
  int cached_h;
  int cached_ox;
  int cached_oy;
  int cached_rw;
  int cached_rh;
  guint64 cached_wp_gen;
  guint32 cached_state_key;
};

static guint64 g_glass_total_bakes = 0;
static guint64 g_glass_gl_bakes = 0;

guint64
ha_glass_surface_get_total_bakes (void)
{
  return g_glass_total_bakes;
}

guint64
ha_glass_surface_get_gl_bakes (void)
{
  return g_glass_gl_bakes;
}

G_DEFINE_TYPE (HaGlassSurface, ha_glass_surface, GTK_TYPE_WIDGET)

static inline HaGlassGradientStop
stop_f (float pos, double r, double g, double b, double a)
{
  return (HaGlassGradientStop) { pos, (float) r, (float) g, (float) b, (float) a };
}

static HaGlassImageView
surface_to_view (cairo_surface_t *surf)
{
  HaGlassImageView v = { NULL, 0, 0, 0 };
  if (surf == NULL)
    return v;
  cairo_surface_flush (surf);
  v.data = cairo_image_surface_get_data (surf);
  v.width = cairo_image_surface_get_width (surf);
  v.height = cairo_image_surface_get_height (surf);
  v.stride = cairo_image_surface_get_stride (surf);
  if (v.width <= 0 || v.height <= 0 || v.stride <= 0)
    v.data = NULL;
  return v;
}

static void
ha_glass_surface_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  HaGlassSurface *self = HA_GLASS_SURFACE (widget);
  int w = gtk_widget_get_width (widget);
  int h = gtk_widget_get_height (widget);
  gboolean is_active, is_unavail, is_pending, night_glass, high_contrast, light_surface;
  gboolean is_dock, is_media, is_voice, is_mini, is_circle, is_liquid, is_pastel;
  guint32 state_key = 0;
  guint64 wp_gen;
  int rw = 0, rh = 0, raw_ox = 0, raw_oy = 0;
  graphene_rect_t full_rect;

  if (w < 4 || h < 4 || self->overlay == NULL)
    return;

  is_active = gtk_widget_has_css_class (self->overlay, "active");
  is_unavail = gtk_widget_has_css_class (self->overlay, "unavailable");
  is_pending = gtk_widget_has_css_class (self->overlay, "pending");
  is_dock = gtk_widget_has_css_class (self->overlay, "hv-dock-glass");
  is_media = gtk_widget_has_css_class (self->overlay, "hv-media-accent");
  is_voice = gtk_widget_has_css_class (self->overlay, "hv-voice-accent");
  is_mini = gtk_widget_has_css_class (self->overlay, "hv-mini-tile");
  is_circle = gtk_widget_has_css_class (self->overlay, "hv-glass-circle");
  is_liquid = gtk_widget_has_css_class (self->overlay, "hv-liquid-tile") || is_circle;
  is_pastel = gtk_widget_has_css_class (self->overlay, "hv-pastel-tile");
  night_glass = self->wp != NULL && ha_wallpaper_get_night_glass (self->wp);
  high_contrast = self->wp != NULL && ha_wallpaper_get_high_contrast_care (self->wp);
  light_surface = self->root_ref != NULL && gtk_widget_has_css_class (self->root_ref, "ha-light-surface");

  state_key =
    ((guint32) is_active << 0) |
    ((guint32) is_unavail << 1) |
    ((guint32) is_pending << 2) |
    ((guint32) is_dock << 3) |
    ((guint32) is_media << 4) |
    ((guint32) is_voice << 5) |
    ((guint32) is_mini << 6) |
    ((guint32) is_circle << 7) |
    ((guint32) is_liquid << 8) |
    ((guint32) is_pastel << 9) |
    ((guint32) night_glass << 10) |
    ((guint32) high_contrast << 11) |
    ((guint32) (light_surface && is_dock) << 12);

  if (self->root_ref != NULL) {
    graphene_rect_t bounds = GRAPHENE_RECT_INIT (0, 0, 0, 0);
    rw = gtk_widget_get_width (self->root_ref);
    rh = gtk_widget_get_height (self->root_ref);
    if (rw < 10 && self->wp != NULL)
      rw = ha_wallpaper_get_width (self->wp);
    if (rh < 10 && self->wp != NULL)
      rh = ha_wallpaper_get_height (self->wp);
    if (gtk_widget_compute_bounds (widget, self->root_ref, &bounds)) {
      raw_ox = (int) lroundf (bounds.origin.x);
      raw_oy = (int) lroundf (bounds.origin.y);
    }
  } else if (self->wp != NULL) {
    rw = ha_wallpaper_get_width (self->wp);
    rh = ha_wallpaper_get_height (self->wp);
  }
  if (rw <= 0)
    rw = MAX (w, 1280);
  if (rh <= 0)
    rh = MAX (h, 800);

  wp_gen = self->wp != NULL ? ha_wallpaper_get_generation (self->wp) : 0;
  full_rect = GRAPHENE_RECT_INIT (0.0f, 0.0f, (float) w, (float) h);

  /* Fast Cache Hit: 1 GPU textured quad, 0 CPU math, 0 offscreen FBOs */
  if (self->cached_tex != NULL &&
      self->cached_w == w &&
      self->cached_h == h &&
      self->cached_ox == raw_ox &&
      self->cached_oy == raw_oy &&
      self->cached_rw == rw &&
      self->cached_rh == rh &&
      self->cached_wp_gen == wp_gen &&
      self->cached_state_key == state_key) {
    gtk_snapshot_append_texture (snapshot, self->cached_tex, &full_rect);
    return;
  }

  /* Cache Miss: bake physically-inspired optical Liquid Glass texture once */
  HaGlassOpticsParams params = {0};
  double zoom = (is_liquid || is_dock) ? 1.03 : 1.0;

  params.width = w;
  params.height = h;
  params.origin_x = (float) ((double) raw_ox * zoom + (double) w * (zoom - 1.0) * 0.5);
  params.origin_y = (float) ((double) raw_oy * zoom + (double) h * (zoom - 1.0) * 0.5);
  params.root_w = (float) rw;
  params.root_h = (float) rh;
  params.r_tl = (float) self->r_tl;
  params.r_tr = (float) self->r_tr;
  params.r_br = (float) self->r_br;
  params.r_bl = (float) self->r_bl;
  params.is_circle = is_circle;

  params.is_pastel = is_pastel;
  params.is_liquid = is_liquid;
  params.is_active = is_active;
  params.is_pending = is_pending;
  params.is_unavail = is_unavail;
  params.night_glass = night_glass;
  params.high_contrast = high_contrast;
  params.backdrop_zoom = (float) zoom;
  params.saturation = night_glass ? 1.08f : 1.18f;
  params.rim_width_px = is_liquid ? 13.0f : (is_mini ? 9.5f : 11.5f);
  params.refract_px = is_liquid ? 10.5f : 7.0f;
  params.dispersion_px = is_liquid ? 2.1f : 1.4f;
  params.secondary_blend = is_liquid ? 0.45f : (is_dock ? 0.72f : (is_mini ? 0.80f : 0.48f));

  if (is_pastel) {
    if (is_pending) {
      params.pastel_r = 0.74f; params.pastel_g = 0.84f; params.pastel_b = 0.99f; params.pastel_a = 1.0f;
    } else if (night_glass) {
      if (is_active) {
        params.pastel_r = 0.29f; params.pastel_g = 0.24f; params.pastel_b = 0.56f; params.pastel_a = 0.78f;
      } else if (is_voice) {
        params.pastel_r = 0.18f; params.pastel_g = 0.21f; params.pastel_b = 0.34f; params.pastel_a = 0.88f;
      } else if (is_media) {
        params.pastel_r = 0.31f; params.pastel_g = 0.15f; params.pastel_b = 0.24f; params.pastel_a = 0.88f;
      } else {
        params.pastel_r = 0.13f; params.pastel_g = 0.14f; params.pastel_b = 0.18f; params.pastel_a = 0.92f;
      }
    } else {
      if (is_active) {
        params.pastel_r = 0.81f; params.pastel_g = 0.78f; params.pastel_b = 0.96f; params.pastel_a = 1.0f;
      } else if (is_voice) {
        params.pastel_r = 0.86f; params.pastel_g = 0.89f; params.pastel_b = 0.98f; params.pastel_a = 1.0f;
      } else if (is_media) {
        params.pastel_r = 0.96f; params.pastel_g = 0.86f; params.pastel_b = 0.91f; params.pastel_a = 1.0f;
      } else {
        params.pastel_r = 0.91f; params.pastel_g = 0.91f; params.pastel_b = 0.94f; params.pastel_a = 1.0f;
      }
    }

    if (night_glass) {
      params.rim_r = 1.0f; params.rim_g = 1.0f; params.rim_b = 1.0f;
      params.rim_strength = is_active ? 0.34f : 0.16f;
    } else if (is_active) {
      params.rim_r = 0.43f; params.rim_g = 0.36f; params.rim_b = 0.82f;
      params.rim_strength = 0.42f;
    } else {
      params.rim_r = 1.0f; params.rim_g = 1.0f; params.rim_b = 1.0f;
      params.rim_strength = 0.78f;
    }
  } else {
    /* Semantic CoreMaterial tonal wash gradient */
    if (is_liquid && is_active) {
      double ar0, ag0, ab0;
      ha_wallpaper_get_tonal_rgb (self->wp, 24.0, 0.42, 0.82, &ar0, &ag0, &ab0);
      params.n_stops = 3;
      params.stops[0] = stop_f (0.0f, 1.0, 0.99, 0.97, night_glass ? 0.26 : 0.42);
      params.stops[1] = stop_f (0.5f, ar0, ag0, ab0, night_glass ? 0.18 : 0.28);
      params.stops[2] = stop_f (1.0f, 0.98, 0.96, 0.94, night_glass ? 0.24 : 0.36);
    } else if (is_active) {
      double ar0, ag0, ab0, ar1, ag1, ab1;
      ha_wallpaper_get_tonal_rgb (self->wp, 30.0, 0.54, 0.34, &ar0, &ag0, &ab0);
      ha_wallpaper_get_tonal_rgb (self->wp, 30.0, 0.54, 0.24, &ar1, &ag1, &ab1);
      params.n_stops = 3;
      params.stops[0] = stop_f (0.0f, ar0, ag0, ab0, night_glass ? 0.38 : 0.62);
      params.stops[1] = stop_f (0.5f, (ar0 + ar1) * 0.5, (ag0 + ag1) * 0.5, (ab0 + ab1) * 0.5, night_glass ? 0.30 : 0.46);
      params.stops[2] = stop_f (1.0f, ar1, ag1, ab1, night_glass ? 0.36 : 0.60);
    } else if (is_unavail) {
      params.n_stops = 2;
      params.stops[0] = stop_f (0.0f, 0.06, 0.07, 0.10, 0.64);
      params.stops[1] = stop_f (1.0f, 0.04, 0.05, 0.08, 0.70);
    } else if (is_media) {
      double hc = high_contrast ? 0.10 : 0.0;
      params.n_stops = 3;
      params.stops[0] = stop_f (0.0f, 0.88, 0.28, 0.52, MIN (0.94, (night_glass ? 0.44 : 0.62) + hc));
      params.stops[1] = stop_f (0.5f, 0.62, 0.14, 0.36, MIN (0.94, (night_glass ? 0.36 : 0.50) + hc));
      params.stops[2] = stop_f (1.0f, 0.30, 0.07, 0.19, MIN (0.94, (night_glass ? 0.52 : 0.70) + hc));
    } else if (is_voice) {
      double hc = high_contrast ? 0.10 : 0.0;
      params.n_stops = 3;
      params.stops[0] = stop_f (0.0f, 0.48, 0.42, 0.94, MIN (0.94, (night_glass ? 0.42 : 0.58) + hc));
      params.stops[1] = stop_f (0.5f, 0.30, 0.24, 0.74, MIN (0.94, (night_glass ? 0.34 : 0.46) + hc));
      params.stops[2] = stop_f (1.0f, 0.15, 0.12, 0.44, MIN (0.94, (night_glass ? 0.50 : 0.66) + hc));
    } else if (is_liquid) {
      double hc = high_contrast ? 0.14 : 0.0;
      params.n_stops = 3;
      if (night_glass) {
        params.stops[0] = stop_f (0.0f, 0.35, 0.37, 0.40, 0.20);
        params.stops[1] = stop_f (0.48f, 0.08, 0.10, 0.14, 0.28 + hc);
        params.stops[2] = stop_f (1.0f, 0.04, 0.05, 0.09, 0.40 + hc);
      } else {
        params.stops[0] = stop_f (0.0f, 1.0, 1.0, 1.0, 0.22);
        params.stops[1] = stop_f (0.48f, 0.18, 0.18, 0.22, 0.08 + hc);
        params.stops[2] = stop_f (1.0f, 0.08, 0.08, 0.10, 0.16 + hc);
      }
    } else if (is_dock) {
      double dr0, dg0, db0, dr1, dg1, db1, dr2, dg2, db2;
      params.n_stops = 3;
      if (light_surface && !night_glass) {
        params.stops[0] = stop_f (0.0f, 0.94, 0.95, 0.97, 0.88);
        params.stops[1] = stop_f (0.5f, 0.90, 0.92, 0.94, 0.84);
        params.stops[2] = stop_f (1.0f, 0.86, 0.88, 0.91, 0.88);
      } else if (night_glass) {
        ha_wallpaper_get_tonal_rgb (self->wp, 0.0, 0.20, 0.22, &dr0, &dg0, &db0);
        ha_wallpaper_get_tonal_rgb (self->wp, 0.0, 0.20, 0.16, &dr1, &dg1, &db1);
        ha_wallpaper_get_tonal_rgb (self->wp, 0.0, 0.20, 0.12, &dr2, &dg2, &db2);
        params.stops[0] = stop_f (0.0f, dr0, dg0, db0, 0.50);
        params.stops[1] = stop_f (0.5f, dr1, dg1, db1, 0.38);
        params.stops[2] = stop_f (1.0f, dr2, dg2, db2, 0.52);
      } else {
        ha_wallpaper_get_tonal_rgb (self->wp, 0.0, 0.16, 0.94, &dr0, &dg0, &db0);
        ha_wallpaper_get_tonal_rgb (self->wp, 0.0, 0.16, 0.88, &dr1, &dg1, &db1);
        ha_wallpaper_get_tonal_rgb (self->wp, 0.0, 0.16, 0.82, &dr2, &dg2, &db2);
        params.stops[0] = stop_f (0.0f, dr0, dg0, db0, 0.28);
        params.stops[1] = stop_f (0.5f, dr1, dg1, db1, 0.18);
        params.stops[2] = stop_f (1.0f, dr2, dg2, db2, 0.24);
      }
    } else if (is_mini) {
      double mr0, mg0, mb0, mr1, mg1, mb1;
      params.n_stops = 2;
      if (night_glass) {
        ha_wallpaper_get_tonal_rgb (self->wp, 0.0, 0.20, 0.18, &mr0, &mg0, &mb0);
        ha_wallpaper_get_tonal_rgb (self->wp, 0.0, 0.20, 0.12, &mr1, &mg1, &mb1);
        params.stops[0] = stop_f (0.0f, mr0, mg0, mb0, 0.36);
        params.stops[1] = stop_f (1.0f, mr1, mg1, mb1, 0.42);
      } else {
        ha_wallpaper_get_tonal_rgb (self->wp, 0.0, 0.12, 0.94, &mr0, &mg0, &mb0);
        ha_wallpaper_get_tonal_rgb (self->wp, 0.0, 0.12, 0.84, &mr1, &mg1, &mb1);
        params.stops[0] = stop_f (0.0f, mr0, mg0, mb0, 0.18);
        params.stops[1] = stop_f (1.0f, mr1, mg1, mb1, 0.10);
      }
    } else {
      double sr0, sg0, sb0, sr1, sg1, sb1, sr2, sg2, sb2;
      double hc = high_contrast ? 0.16 : 0.0;
      params.n_stops = 3;
      if (night_glass) {
        ha_wallpaper_get_tonal_rgb (self->wp, 0.0, 0.22, 0.12, &sr0, &sg0, &sb0);
        ha_wallpaper_get_tonal_rgb (self->wp, 0.0, 0.22, 0.09, &sr1, &sg1, &sb1);
        ha_wallpaper_get_tonal_rgb (self->wp, 0.0, 0.22, 0.07, &sr2, &sg2, &sb2);
        params.stops[0] = stop_f (0.0f, sr0, sg0, sb0, MIN (0.90, 0.58 + hc));
        params.stops[1] = stop_f (0.5f, sr1, sg1, sb1, MIN (0.90, 0.44 + hc));
        params.stops[2] = stop_f (1.0f, sr2, sg2, sb2, MIN (0.92, 0.60 + hc));
      } else if (high_contrast) {
        ha_wallpaper_get_tonal_rgb (self->wp, 0.0, 0.18, 0.22, &sr0, &sg0, &sb0);
        ha_wallpaper_get_tonal_rgb (self->wp, 0.0, 0.20, 0.14, &sr1, &sg1, &sb1);
        ha_wallpaper_get_tonal_rgb (self->wp, 0.0, 0.22, 0.08, &sr2, &sg2, &sb2);
        params.stops[0] = stop_f (0.0f, sr0, sg0, sb0, 0.46);
        params.stops[1] = stop_f (0.45f, sr1, sg1, sb1, 0.42);
        params.stops[2] = stop_f (1.0f, sr2, sg2, sb2, 0.60);
      } else {
        ha_wallpaper_get_tonal_rgb (self->wp, 0.0, 0.14, 0.90, &sr0, &sg0, &sb0);
        ha_wallpaper_get_tonal_rgb (self->wp, 0.0, 0.16, 0.20, &sr1, &sg1, &sb1);
        ha_wallpaper_get_tonal_rgb (self->wp, 0.0, 0.20, 0.09, &sr2, &sg2, &sb2);
        params.stops[0] = stop_f (0.0f, sr0, sg0, sb0, 0.20);
        params.stops[1] = stop_f (0.45f, sr1, sg1, sb1, 0.20);
        params.stops[2] = stop_f (1.0f, sr2, sg2, sb2, 0.38);
      }
    }

    /* Smooth continuous Fresnel specular & caustic bounce tint */
    double night_scale = night_glass ? 0.68 : 1.0;
    if (is_pending) {
      params.rim_r = 0.58f; params.rim_g = 0.84f; params.rim_b = 1.0f; params.rim_strength = 0.92f;
      params.bounce_r = 0.53f; params.bounce_g = 0.80f; params.bounce_b = 1.0f; params.bounce_strength = 0.62f;
    } else if (is_liquid && !is_media && !is_voice) {
      double tr, tg, tb;
      ha_wallpaper_get_tonal_rgb (self->wp, 0.0, 0.36, 0.86, &tr, &tg, &tb);
      params.rim_r = 1.0f; params.rim_g = 1.0f; params.rim_b = 1.0f;
      params.rim_strength = (float) ((is_active ? 0.92 : 0.80) * night_scale);
      params.bounce_r = (float) (0.72 + tr * 0.28);
      params.bounce_g = (float) (0.76 + tg * 0.24);
      params.bounce_b = (float) (0.82 + tb * 0.18);
      params.bounce_strength = (float) ((is_active ? 0.56 : 0.44) * night_scale);
    } else if (is_active) {
      double br, bg_c, bb;
      ha_wallpaper_get_tonal_rgb (self->wp, 30.0, 0.68, 0.78, &br, &bg_c, &bb);
      params.rim_r = 1.0f; params.rim_g = 0.99f; params.rim_b = 0.96f;
      params.rim_strength = (float) (0.86 * night_scale);
      params.bounce_r = (float) br; params.bounce_g = (float) bg_c; params.bounce_b = (float) bb;
      params.bounce_strength = (float) (0.58 * night_scale);
    } else if (is_unavail) {
      params.rim_r = 0.91f; params.rim_g = 0.95f; params.rim_b = 1.0f; params.rim_strength = 0.18f;
      params.bounce_r = 0.78f; params.bounce_g = 0.84f; params.bounce_b = 0.92f; params.bounce_strength = 0.10f;
    } else if (is_media) {
      params.rim_r = 1.0f; params.rim_g = 0.92f; params.rim_b = 0.96f;
      params.rim_strength = (float) (0.76 * night_scale);
      params.bounce_r = 1.0f; params.bounce_g = 0.70f; params.bounce_b = 0.82f;
      params.bounce_strength = (float) (0.48 * night_scale);
    } else if (is_voice) {
      params.rim_r = 0.96f; params.rim_g = 0.95f; params.rim_b = 1.0f;
      params.rim_strength = (float) (0.76 * night_scale);
      params.bounce_r = 0.78f; params.bounce_g = 0.74f; params.bounce_b = 1.0f;
      params.bounce_strength = (float) (0.48 * night_scale);
    } else {
      double rr, rg, rb;
      ha_wallpaper_get_tonal_rgb (self->wp, 0.0, 0.38, 0.86, &rr, &rg, &rb);
      params.rim_r = 0.99f; params.rim_g = 0.995f; params.rim_b = 1.0f;
      params.rim_strength = (float) ((is_dock && !night_glass ? 0.76 : (high_contrast ? 0.78 : 0.64)) * night_scale);
      params.bounce_r = (float) rr; params.bounce_g = (float) rg; params.bounce_b = (float) rb;
      params.bounce_strength = (float) (0.40 * night_scale);
    }
  }

  cairo_surface_t *base_s = (!is_pastel && self->wp != NULL) ? ha_wallpaper_get_base_surface (self->wp) : NULL;
  cairo_surface_t *soft_s = (!is_pastel && self->wp != NULL) ? ha_wallpaper_get_soft_surface (self->wp) : NULL;
  cairo_surface_t *glass_s = (!is_pastel && self->wp != NULL) ? ha_wallpaper_get_glass_surface (self->wp) : NULL;
  cairo_surface_t *deep_s = (!is_pastel && self->wp != NULL) ? ha_wallpaper_get_deep_glass_surface (self->wp) : NULL;

  g_clear_object (&self->cached_tex);
  self->cached_tex = ha_glass_gl_render_tile (widget,
                                              self->wp,
                                              &params,
                                              is_liquid,
                                              is_liquid && soft_s != NULL);
  if (self->cached_tex != NULL) {
    g_glass_gl_bakes++;
    g_glass_total_bakes++;
  } else {
    HaGlassImageView sharp_view = surface_to_view (is_liquid ? base_s : soft_s);
    HaGlassImageView pri_view = surface_to_view ((is_liquid && soft_s != NULL) ? soft_s : glass_s);
    HaGlassImageView sec_view = surface_to_view (is_liquid ? glass_s : deep_s);

    int stride = w * 4;
    gsize buf_len = (gsize) stride * (gsize) h;
    uint8_t *pixels = g_malloc (buf_len);

    ha_glass_optics_render (pixels,
                            stride,
                            &params,
                            sharp_view.data != NULL ? &sharp_view : NULL,
                            pri_view.data != NULL ? &pri_view : NULL,
                            sec_view.data != NULL ? &sec_view : NULL);
    g_glass_total_bakes++;

    {
      g_autoptr (GBytes) bytes = g_bytes_new_take (pixels, buf_len);
      self->cached_tex = gdk_memory_texture_new (w,
                                                 h,
                                                 GDK_MEMORY_B8G8R8A8_PREMULTIPLIED,
                                                 bytes,
                                                 (gsize) stride);
    }
  }
  self->cached_w = w;
  self->cached_h = h;
  self->cached_ox = raw_ox;
  self->cached_oy = raw_oy;
  self->cached_rw = rw;
  self->cached_rh = rh;
  self->cached_wp_gen = wp_gen;
  self->cached_state_key = state_key;

  if (self->cached_tex != NULL)
    gtk_snapshot_append_texture (snapshot, self->cached_tex, &full_rect);
}

static void
on_wallpaper_changed (HaWallpaper *wp, gpointer user_data)
{
  HaGlassSurface *self = HA_GLASS_SURFACE (user_data);
  if (self->cached_tex != NULL && wp != NULL &&
      ha_wallpaper_get_generation (wp) == self->cached_wp_gen)
    return;
  g_clear_object (&self->cached_tex);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
on_overlay_css_changed (GObject *obj, GParamSpec *pspec, gpointer user_data)
{
  HaGlassSurface *self = HA_GLASS_SURFACE (user_data);
  (void) obj;
  (void) pspec;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
ha_glass_surface_dispose (GObject *obj)
{
  HaGlassSurface *self = HA_GLASS_SURFACE (obj);
  if (self->wp != NULL && self->listener_id != 0) {
    ha_wallpaper_remove_listener (self->wp, self->listener_id);
    self->listener_id = 0;
  }
  if (self->overlay != NULL && self->overlay_css_id != 0) {
    g_signal_handler_disconnect (self->overlay, self->overlay_css_id);
    self->overlay_css_id = 0;
  }
  g_clear_object (&self->cached_tex);
  self->wp = NULL;
  self->overlay = NULL;
  self->root_ref = NULL;
  G_OBJECT_CLASS (ha_glass_surface_parent_class)->dispose (obj);
}

static void
ha_glass_surface_class_init (HaGlassSurfaceClass *klass)
{
  GObjectClass *obj_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  obj_class->dispose = ha_glass_surface_dispose;
  widget_class->snapshot = ha_glass_surface_snapshot;
}

static void
ha_glass_surface_init (HaGlassSurface *self)
{
  gtk_widget_set_can_target (GTK_WIDGET (self), FALSE);
  gtk_widget_set_hexpand (GTK_WIDGET (self), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (self), TRUE);
}

GtkWidget *
ha_glass_wrap_corners (HaWallpaper *wp,
                       GtkWidget   *root_ref,
                       double       r_tl,
                       double       r_tr,
                       double       r_br,
                       double       r_bl,
                       GtkWidget   *child)
{
  GtkWidget *overlay = gtk_overlay_new ();
  HaGlassSurface *bg = g_object_new (HA_TYPE_GLASS_SURFACE, NULL);

  bg->wp = wp;
  bg->overlay = overlay;
  bg->root_ref = root_ref;
  bg->r_tl = r_tl;
  bg->r_tr = r_tr;
  bg->r_br = r_br;
  bg->r_bl = r_bl;

  gtk_widget_set_hexpand (overlay, child != NULL && gtk_widget_get_hexpand (child));
  gtk_widget_set_vexpand (overlay, child != NULL && gtk_widget_get_vexpand (child));

  if (wp != NULL)
    bg->listener_id = ha_wallpaper_add_listener (wp, on_wallpaper_changed, bg);
  bg->overlay_css_id = g_signal_connect (overlay,
                                         "notify::css-classes",
                                         G_CALLBACK (on_overlay_css_changed),
                                         bg);

  gtk_widget_set_overflow (overlay, GTK_OVERFLOW_HIDDEN);
  gtk_overlay_set_child (GTK_OVERLAY (overlay), GTK_WIDGET (bg));
  if (child != NULL) {
    gtk_overlay_add_overlay (GTK_OVERLAY (overlay), child);
    gtk_overlay_set_measure_overlay (GTK_OVERLAY (overlay), child, TRUE);
    gtk_overlay_set_clip_overlay (GTK_OVERLAY (overlay), child, TRUE);
  }

  return overlay;
}

GtkWidget *
ha_glass_wrap (HaWallpaper *wp,
               GtkWidget   *root_ref,
               double       radius,
               GtkWidget   *child)
{
  return ha_glass_wrap_corners (wp, root_ref, radius, radius, radius, radius, child);
}
