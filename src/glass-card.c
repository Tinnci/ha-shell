#include "glass-card.h"

#include <math.h>

#define GLASS_PI 3.14159265358979323846

typedef struct {
  HaWallpaper *wp;
  GtkWidget *overlay;
  GtkWidget *root_ref;
  GtkWidget *bg_area;
  double radius;
  guint listener_id;
} GlassSurfaceCtx;

void
ha_cairo_smooth_rounded_rect (cairo_t *cr,
                              double   x,
                              double   y,
                              double   w,
                              double   h,
                              double   r)
{
  double right = x + w;
  double bottom = y + h;
  double s, d;

  if (w <= 0 || h <= 0)
    return;
  if (r <= 0.0) {
    cairo_rectangle (cr, x, y, w, h);
    return;
  }

  /* Continuous squircle-inspired corner: extends 1.24*r along edge, Bezier handle at 0.54*r */
  s = MIN (r * 1.24, MIN (w, h) * 0.49);
  d = s * (0.54 / 1.24);

  cairo_new_sub_path (cr);
  cairo_move_to (cr, x + s, y);
  cairo_line_to (cr, right - s, y);
  cairo_curve_to (cr, right - d, y, right, y + d, right, y + s);
  cairo_line_to (cr, right, bottom - s);
  cairo_curve_to (cr, right, bottom - d, right - d, bottom, right - s, bottom);
  cairo_line_to (cr, x + s, bottom);
  cairo_curve_to (cr, x + d, bottom, x, bottom - d, x, bottom - s);
  cairo_line_to (cr, x, y + s);
  cairo_curve_to (cr, x, y + d, x + d, y, x + s, y);
  cairo_close_path (cr);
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

static void
trace_glass_shape (cairo_t *cr, int w, int h, double radius, gboolean is_circle)
{
  if (is_circle) {
    double rad = MIN ((double) w, (double) h) * 0.5 - 1.0;
    cairo_new_sub_path (cr);
    cairo_arc (cr, (double) w * 0.5, (double) h * 0.5, MAX (2.0, rad), 0.0, 2.0 * GLASS_PI);
    cairo_close_path (cr);
  } else {
    ha_cairo_smooth_rounded_rect (cr, 0.5, 0.5, w - 1.0, h - 1.0, radius);
  }
}

static void
on_glass_draw (GtkDrawingArea *area,
               cairo_t        *cr,
               int             w,
               int             h,
               gpointer        user_data)
{
  GlassSurfaceCtx *ctx = user_data;
  cairo_surface_t *soft, *glass, *deep_glass;
  cairo_pattern_t *wash;
  gboolean is_active, is_unavail, is_pending, night_glass, high_contrast, light_surface;
  gboolean is_dock, is_media, is_voice, is_mini, is_circle, is_liquid, is_pastel;

  if (w < 4 || h < 4)
    return;

  is_active = gtk_widget_has_css_class (ctx->overlay, "active");
  is_unavail = gtk_widget_has_css_class (ctx->overlay, "unavailable");
  is_pending = gtk_widget_has_css_class (ctx->overlay, "pending");
  is_dock = gtk_widget_has_css_class (ctx->overlay, "hv-dock-glass");
  is_media = gtk_widget_has_css_class (ctx->overlay, "hv-media-accent");
  is_voice = gtk_widget_has_css_class (ctx->overlay, "hv-voice-accent");
  is_mini = gtk_widget_has_css_class (ctx->overlay, "hv-mini-tile");
  is_circle = gtk_widget_has_css_class (ctx->overlay, "hv-glass-circle");
  is_liquid = gtk_widget_has_css_class (ctx->overlay, "hv-liquid-tile") || is_circle;
  is_pastel = gtk_widget_has_css_class (ctx->overlay, "hv-pastel-tile");
  night_glass = ctx->wp != NULL && ha_wallpaper_get_night_glass (ctx->wp);
  high_contrast = ctx->wp != NULL && ha_wallpaper_get_high_contrast_care (ctx->wp);
  light_surface = ctx->root_ref != NULL && gtk_widget_has_css_class (ctx->root_ref, "ha-light-surface");

  cairo_save (cr);
  trace_glass_shape (cr, w, h, ctx->radius, is_circle);
  cairo_clip (cr);

  /* Crisp pastel tactile tiles (Apple HomeView Home Grid face) */
  if (is_pastel) {
    if (is_pending) {
      cairo_set_source_rgba (cr, 0.74, 0.84, 0.99, 1.0);
    } else if (night_glass) {
      if (is_active)
        cairo_set_source_rgba (cr, 0.29, 0.24, 0.56, 1.0);
      else if (is_voice)
        cairo_set_source_rgba (cr, 0.18, 0.21, 0.34, 1.0);
      else if (is_media)
        cairo_set_source_rgba (cr, 0.31, 0.15, 0.24, 1.0);
      else
        cairo_set_source_rgba (cr, 0.13, 0.14, 0.18, 1.0);
    } else {
      if (is_active)
        cairo_set_source_rgba (cr, 0.81, 0.78, 0.96, 1.0);
      else if (is_voice)
        cairo_set_source_rgba (cr, 0.86, 0.89, 0.98, 1.0);
      else if (is_media)
        cairo_set_source_rgba (cr, 0.96, 0.86, 0.91, 1.0);
      else
        cairo_set_source_rgba (cr, 0.91, 0.91, 0.94, 1.0);
    }
    cairo_paint (cr);
    cairo_restore (cr);

    trace_glass_shape (cr, w, h, ctx->radius, is_circle);
    if (night_glass)
      cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, is_active ? 0.32 : 0.14);
    else if (is_active)
      cairo_set_source_rgba (cr, 0.43, 0.36, 0.82, 0.36);
    else
      cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, 0.75);
    cairo_set_line_width (cr, is_active ? 1.5 : 1.0);
    cairo_stroke (cr);
    return;
  }

  soft = ctx->wp != NULL ? ha_wallpaper_get_soft_surface (ctx->wp) : NULL;
  glass = ctx->wp != NULL ? ha_wallpaper_get_glass_surface (ctx->wp) : NULL;
  deep_glass = ctx->wp != NULL ? ha_wallpaper_get_deep_glass_surface (ctx->wp) : NULL;
  if (glass != NULL && ctx->root_ref != NULL) {
    int gw = cairo_image_surface_get_width (glass);
    int gh = cairo_image_surface_get_height (glass);
    int rw = gtk_widget_get_width (ctx->root_ref);
    int rh = gtk_widget_get_height (ctx->root_ref);
    graphene_rect_t bounds = {0};

    if (rw < 10)
      rw = ha_wallpaper_get_width (ctx->wp);
    if (rh < 10)
      rh = ha_wallpaper_get_height (ctx->wp);

    if (gw > 0 && gh > 0 && rw > 0 && rh > 0) {
      if (!gtk_widget_compute_bounds (GTK_WIDGET (area), ctx->root_ref, &bounds)) {
        bounds.origin.x = 0.0f;
        bounds.origin.y = 0.0f;
      }
      if (is_liquid && soft != NULL) {
        cairo_pattern_t *liq_mask = cairo_pattern_create_linear (0.0, 0.0, (double) w, (double) h);
        cairo_pattern_add_color_stop_rgba (liq_mask, 0.0, 1.0, 1.0, 1.0, 0.25);
        cairo_pattern_add_color_stop_rgba (liq_mask, 1.0, 1.0, 1.0, 1.0, 0.65);
        ha_cairo_paint_surface_masked (cr, soft, bounds.origin.x, bounds.origin.y,
                                       (double) rw, (double) rh, NULL);
        ha_cairo_paint_surface_masked (cr, glass, bounds.origin.x, bounds.origin.y,
                                       (double) rw, (double) rh, liq_mask);
        cairo_pattern_destroy (liq_mask);
      } else {
        ha_cairo_paint_surface_masked (cr, glass, bounds.origin.x, bounds.origin.y,
                                       (double) rw, (double) rh, NULL);
        if (deep_glass != NULL) {
          cairo_pattern_t *prog_mask = cairo_pattern_create_linear (0.0, 0.0, 0.0, (double) h);
          cairo_pattern_set_extend (prog_mask, CAIRO_EXTEND_PAD);
          if (is_dock) {
            cairo_pattern_add_color_stop_rgba (prog_mask, 0.0, 1.0, 1.0, 1.0, 0.55);
            cairo_pattern_add_color_stop_rgba (prog_mask, 1.0, 1.0, 1.0, 1.0, 1.0);
          } else if (is_mini) {
            cairo_pattern_add_color_stop_rgba (prog_mask, 0.0, 1.0, 1.0, 1.0, 0.72);
            cairo_pattern_add_color_stop_rgba (prog_mask, 1.0, 1.0, 1.0, 1.0, 1.0);
          } else {
            cairo_pattern_add_color_stop_rgba (prog_mask, 0.0, 1.0, 1.0, 1.0, 0.0);
            cairo_pattern_add_color_stop_rgba (prog_mask, 0.38, 1.0, 1.0, 1.0, 0.35);
            cairo_pattern_add_color_stop_rgba (prog_mask, 0.90, 1.0, 1.0, 1.0, 1.0);
          }
          ha_cairo_paint_surface_masked (cr, deep_glass, bounds.origin.x, bounds.origin.y,
                                         (double) rw, (double) rh, prog_mask);
          cairo_pattern_destroy (prog_mask);
        }
      }
    }
  } else {
    cairo_set_source_rgb (cr, 0.08, 0.13, 0.20);
    cairo_paint (cr);
  }

  /* Apple Liquid Glass & Material 3 Expressive dynamic tonal glass container wash */
  wash = cairo_pattern_create_linear (0, 0, w * 0.75, h);
  if (is_liquid && is_active) {
    double ar0, ag0, ab0;
    ha_wallpaper_get_tonal_rgb (ctx->wp, 24.0, 0.42, 0.82, &ar0, &ag0, &ab0);
    cairo_pattern_add_color_stop_rgba (wash, 0.0, 1.0, 0.99, 0.97, night_glass ? 0.32 : 0.42);
    cairo_pattern_add_color_stop_rgba (wash, 0.5, ar0, ag0, ab0, night_glass ? 0.20 : 0.28);
    cairo_pattern_add_color_stop_rgba (wash, 1.0, 0.98, 0.96, 0.94, night_glass ? 0.28 : 0.36);
  } else if (is_active) {
    double ar0, ag0, ab0, ar1, ag1, ab1;
    ha_wallpaper_get_tonal_rgb (ctx->wp, 30.0, 0.54, 0.34, &ar0, &ag0, &ab0);
    ha_wallpaper_get_tonal_rgb (ctx->wp, 30.0, 0.54, 0.24, &ar1, &ag1, &ab1);
    cairo_pattern_add_color_stop_rgba (wash, 0.0, ar0, ag0, ab0, 0.62);
    cairo_pattern_add_color_stop_rgba (wash, 0.5, (ar0 + ar1) * 0.5, (ag0 + ag1) * 0.5, (ab0 + ab1) * 0.5, 0.46);
    cairo_pattern_add_color_stop_rgba (wash, 1.0, ar1, ag1, ab1, 0.60);
  } else if (is_unavail) {
    cairo_pattern_add_color_stop_rgba (wash, 0.0, 0.06, 0.07, 0.10, 0.64);
    cairo_pattern_add_color_stop_rgba (wash, 1.0, 0.04, 0.05, 0.08, 0.70);
  } else if (is_media) {
    double hc = high_contrast ? 0.10 : 0.0;
    cairo_pattern_add_color_stop_rgba (wash, 0.0, 0.88, 0.28, 0.52, MIN (0.94, (night_glass ? 0.52 : 0.62) + hc));
    cairo_pattern_add_color_stop_rgba (wash, 0.5, 0.62, 0.14, 0.36, MIN (0.94, (night_glass ? 0.42 : 0.50) + hc));
    cairo_pattern_add_color_stop_rgba (wash, 1.0, 0.30, 0.07, 0.19, MIN (0.94, (night_glass ? 0.62 : 0.70) + hc));
  } else if (is_voice) {
    double hc = high_contrast ? 0.10 : 0.0;
    cairo_pattern_add_color_stop_rgba (wash, 0.0, 0.48, 0.42, 0.94, MIN (0.94, (night_glass ? 0.48 : 0.58) + hc));
    cairo_pattern_add_color_stop_rgba (wash, 0.5, 0.30, 0.24, 0.74, MIN (0.94, (night_glass ? 0.38 : 0.46) + hc));
    cairo_pattern_add_color_stop_rgba (wash, 1.0, 0.15, 0.12, 0.44, MIN (0.94, (night_glass ? 0.58 : 0.66) + hc));
  } else if (is_liquid) {
    double hc = high_contrast ? 0.14 : 0.0;
    if (night_glass) {
      cairo_pattern_add_color_stop_rgba (wash, 0.0, 0.92, 0.95, 1.0, 0.14);
      cairo_pattern_add_color_stop_rgba (wash, 0.48, 0.06, 0.08, 0.12, 0.32 + hc);
      cairo_pattern_add_color_stop_rgba (wash, 1.0, 0.03, 0.04, 0.08, 0.48 + hc);
    } else {
      cairo_pattern_add_color_stop_rgba (wash, 0.0, 1.0, 1.0, 1.0, 0.26);
      cairo_pattern_add_color_stop_rgba (wash, 0.48, 0.18, 0.18, 0.22, 0.10 + hc);
      cairo_pattern_add_color_stop_rgba (wash, 1.0, 0.08, 0.08, 0.10, 0.18 + hc);
    }
  } else if (is_dock) {
    double dr0, dg0, db0, dr1, dg1, db1, dr2, dg2, db2;
    if (light_surface && !night_glass) {
      cairo_pattern_add_color_stop_rgba (wash, 0.0, 0.94, 0.95, 0.97, 0.88);
      cairo_pattern_add_color_stop_rgba (wash, 0.5, 0.90, 0.92, 0.94, 0.84);
      cairo_pattern_add_color_stop_rgba (wash, 1.0, 0.86, 0.88, 0.91, 0.88);
    } else if (night_glass) {
      ha_wallpaper_get_tonal_rgb (ctx->wp, 0.0, 0.20, 0.22, &dr0, &dg0, &db0);
      ha_wallpaper_get_tonal_rgb (ctx->wp, 0.0, 0.20, 0.16, &dr1, &dg1, &db1);
      ha_wallpaper_get_tonal_rgb (ctx->wp, 0.0, 0.20, 0.12, &dr2, &dg2, &db2);
      cairo_pattern_add_color_stop_rgba (wash, 0.0, dr0, dg0, db0, 0.50);
      cairo_pattern_add_color_stop_rgba (wash, 0.5, dr1, dg1, db1, 0.38);
      cairo_pattern_add_color_stop_rgba (wash, 1.0, dr2, dg2, db2, 0.52);
    } else {
      ha_wallpaper_get_tonal_rgb (ctx->wp, 0.0, 0.16, 0.94, &dr0, &dg0, &db0);
      ha_wallpaper_get_tonal_rgb (ctx->wp, 0.0, 0.16, 0.88, &dr1, &dg1, &db1);
      ha_wallpaper_get_tonal_rgb (ctx->wp, 0.0, 0.16, 0.82, &dr2, &dg2, &db2);
      cairo_pattern_add_color_stop_rgba (wash, 0.0, dr0, dg0, db0, 0.28);
      cairo_pattern_add_color_stop_rgba (wash, 0.5, dr1, dg1, db1, 0.18);
      cairo_pattern_add_color_stop_rgba (wash, 1.0, dr2, dg2, db2, 0.24);
    }
  } else if (is_mini) {
    double mr0, mg0, mb0, mr1, mg1, mb1;
    if (night_glass) {
      ha_wallpaper_get_tonal_rgb (ctx->wp, 0.0, 0.20, 0.18, &mr0, &mg0, &mb0);
      ha_wallpaper_get_tonal_rgb (ctx->wp, 0.0, 0.20, 0.12, &mr1, &mg1, &mb1);
      cairo_pattern_add_color_stop_rgba (wash, 0.0, mr0, mg0, mb0, 0.36);
      cairo_pattern_add_color_stop_rgba (wash, 1.0, mr1, mg1, mb1, 0.42);
    } else {
      ha_wallpaper_get_tonal_rgb (ctx->wp, 0.0, 0.12, 0.94, &mr0, &mg0, &mb0);
      ha_wallpaper_get_tonal_rgb (ctx->wp, 0.0, 0.12, 0.84, &mr1, &mg1, &mb1);
      cairo_pattern_add_color_stop_rgba (wash, 0.0, mr0, mg0, mb0, 0.18);
      cairo_pattern_add_color_stop_rgba (wash, 1.0, mr1, mg1, mb1, 0.10);
    }
  } else {
    double sr0, sg0, sb0, sr1, sg1, sb1, sr2, sg2, sb2;
    double hc = high_contrast ? 0.16 : 0.0;
    if (night_glass) {
      ha_wallpaper_get_tonal_rgb (ctx->wp, 0.0, 0.22, 0.12, &sr0, &sg0, &sb0);
      ha_wallpaper_get_tonal_rgb (ctx->wp, 0.0, 0.22, 0.09, &sr1, &sg1, &sb1);
      ha_wallpaper_get_tonal_rgb (ctx->wp, 0.0, 0.22, 0.07, &sr2, &sg2, &sb2);
      cairo_pattern_add_color_stop_rgba (wash, 0.0, sr0, sg0, sb0, MIN (0.90, 0.58 + hc));
      cairo_pattern_add_color_stop_rgba (wash, 0.5, sr1, sg1, sb1, MIN (0.90, 0.44 + hc));
      cairo_pattern_add_color_stop_rgba (wash, 1.0, sr2, sg2, sb2, MIN (0.92, 0.60 + hc));
    } else if (high_contrast) {
      ha_wallpaper_get_tonal_rgb (ctx->wp, 0.0, 0.18, 0.22, &sr0, &sg0, &sb0);
      ha_wallpaper_get_tonal_rgb (ctx->wp, 0.0, 0.20, 0.14, &sr1, &sg1, &sb1);
      ha_wallpaper_get_tonal_rgb (ctx->wp, 0.0, 0.22, 0.08, &sr2, &sg2, &sb2);
      cairo_pattern_add_color_stop_rgba (wash, 0.0, sr0, sg0, sb0, 0.46);
      cairo_pattern_add_color_stop_rgba (wash, 0.45, sr1, sg1, sb1, 0.42);
      cairo_pattern_add_color_stop_rgba (wash, 1.0, sr2, sg2, sb2, 0.60);
    } else {
      ha_wallpaper_get_tonal_rgb (ctx->wp, 0.0, 0.14, 0.90, &sr0, &sg0, &sb0);
      ha_wallpaper_get_tonal_rgb (ctx->wp, 0.0, 0.16, 0.20, &sr1, &sg1, &sb1);
      ha_wallpaper_get_tonal_rgb (ctx->wp, 0.0, 0.20, 0.09, &sr2, &sg2, &sb2);
      cairo_pattern_add_color_stop_rgba (wash, 0.0, sr0, sg0, sb0, 0.20);
      cairo_pattern_add_color_stop_rgba (wash, 0.45, sr1, sg1, sb1, 0.20);
      cairo_pattern_add_color_stop_rgba (wash, 1.0, sr2, sg2, sb2, 0.38);
    }
  }
  cairo_set_source (cr, wash);
  cairo_paint (cr);
  cairo_pattern_destroy (wash);
  cairo_restore (cr);

  /* Crisp directional Apple Liquid Glass specular rim */
  trace_glass_shape (cr, w, h, ctx->radius, is_circle);
  if (is_pending) {
    cairo_set_source_rgba (cr, 0.53, 0.80, 1.0, 0.88);
  } else if (is_liquid && !is_media && !is_voice) {
    cairo_pattern_t *rim = cairo_pattern_create_linear (0.0, 0.0, w, h);
    cairo_pattern_add_color_stop_rgba (rim, 0.0, 1.0, 1.0, 1.0, is_active ? 0.94 : 0.84);
    cairo_pattern_add_color_stop_rgba (rim, 0.45, 0.96, 0.98, 1.0, 0.24);
    cairo_pattern_add_color_stop_rgba (rim, 1.0, 1.0, 1.0, 1.0, is_active ? 0.72 : 0.58);
    cairo_set_source (cr, rim);
    cairo_pattern_destroy (rim);
  } else if (is_active) {
    double br, bg_c, bb;
    ha_wallpaper_get_tonal_rgb (ctx->wp, 30.0, 0.72, 0.74, &br, &bg_c, &bb);
    cairo_set_source_rgba (cr, br, bg_c, bb, 0.84);
  } else if (is_unavail) {
    cairo_set_source_rgba (cr, 0.91, 0.95, 1.0, 0.18);
  } else if (is_media) {
    cairo_pattern_t *rim = cairo_pattern_create_linear (0.0, 0.0, w, h);
    cairo_pattern_add_color_stop_rgba (rim, 0.0, 1.0, 0.88, 0.94, 0.72);
    cairo_pattern_add_color_stop_rgba (rim, 0.48, 0.96, 0.74, 0.84, 0.22);
    cairo_pattern_add_color_stop_rgba (rim, 1.0, 1.0, 0.68, 0.80, 0.54);
    cairo_set_source (cr, rim);
    cairo_pattern_destroy (rim);
  } else if (is_voice) {
    cairo_pattern_t *rim = cairo_pattern_create_linear (0.0, 0.0, w, h);
    cairo_pattern_add_color_stop_rgba (rim, 0.0, 0.94, 0.93, 1.0, 0.72);
    cairo_pattern_add_color_stop_rgba (rim, 0.48, 0.84, 0.80, 1.0, 0.22);
    cairo_pattern_add_color_stop_rgba (rim, 1.0, 0.76, 0.72, 1.0, 0.54);
    cairo_set_source (cr, rim);
    cairo_pattern_destroy (rim);
  } else {
    double rr, rg, rb;
    double s = night_glass ? 0.72 : 1.0;
    cairo_pattern_t *rim = cairo_pattern_create_linear (0.0, 0.0, w, h);
    ha_wallpaper_get_tonal_rgb (ctx->wp, 0.0, 0.42, 0.84, &rr, &rg, &rb);
    if (is_dock && !night_glass) {
      cairo_pattern_add_color_stop_rgba (rim, 0.0, 0.99, 0.99, 1.0, 0.74);
      cairo_pattern_add_color_stop_rgba (rim, 0.48, 0.92, 0.95, 1.0, 0.24);
      cairo_pattern_add_color_stop_rgba (rim, 1.0, rr, rg, rb, 0.48);
    } else {
      cairo_pattern_add_color_stop_rgba (rim, 0.0, 0.98, 0.99, 1.0, (high_contrast ? 0.78 : 0.64) * s);
      cairo_pattern_add_color_stop_rgba (rim, 0.48, 0.90, 0.94, 1.0, 0.16 * s);
      cairo_pattern_add_color_stop_rgba (rim, 1.0, rr, rg, rb, 0.42 * s);
    }
    cairo_set_source (cr, rim);
    cairo_pattern_destroy (rim);
  }
  cairo_set_line_width (cr, (is_active || is_pending || is_liquid) ? 1.5 : 1.0);
  cairo_stroke (cr);

  if (!is_circle) {
    double glint_inset = MIN (ctx->radius * 1.15, w * 0.45);
    if (w > glint_inset * 2.0 + 4.0) {
      cairo_move_to (cr, glint_inset, 1.5);
      cairo_line_to (cr, w - glint_inset, 1.5);
      cairo_set_source_rgba (cr, 0.97, 0.99, 1.0, is_unavail ? 0.12 : (night_glass ? 0.32 : 0.48));
      cairo_set_line_width (cr, 1.0);
      cairo_stroke (cr);
    }
  }
}

static void
on_wallpaper_changed (HaWallpaper *wp, gpointer user_data)
{
  GlassSurfaceCtx *ctx = user_data;
  (void) wp;
  if (GTK_IS_WIDGET (ctx->bg_area))
    gtk_widget_queue_draw (ctx->bg_area);
}

static void
on_overlay_destroy (GtkWidget *widget, gpointer user_data)
{
  GlassSurfaceCtx *ctx = user_data;
  (void) widget;
  if (ctx->wp != NULL && ctx->listener_id != 0) {
    ha_wallpaper_remove_listener (ctx->wp, ctx->listener_id);
    ctx->listener_id = 0;
  }
  g_free (ctx);
}

GtkWidget *
ha_glass_wrap (HaWallpaper *wp,
               GtkWidget   *root_ref,
               double       radius,
               GtkWidget   *child)
{
  GtkWidget *overlay = gtk_overlay_new ();
  GtkWidget *bg = gtk_drawing_area_new ();
  GlassSurfaceCtx *ctx = g_new0 (GlassSurfaceCtx, 1);

  ctx->wp = wp;
  ctx->overlay = overlay;
  ctx->root_ref = root_ref;
  ctx->bg_area = bg;
  ctx->radius = radius;

  gtk_widget_set_can_target (bg, FALSE);
  gtk_widget_set_hexpand (bg, TRUE);
  gtk_widget_set_vexpand (bg, TRUE);
  gtk_widget_set_hexpand (overlay, child != NULL && gtk_widget_get_hexpand (child));
  gtk_widget_set_vexpand (overlay, child != NULL && gtk_widget_get_vexpand (child));
  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (bg), on_glass_draw, ctx, NULL);

  if (wp != NULL)
    ctx->listener_id = ha_wallpaper_add_listener (wp, on_wallpaper_changed, ctx);

  g_signal_connect (overlay, "destroy", G_CALLBACK (on_overlay_destroy), ctx);

  gtk_widget_set_overflow (overlay, GTK_OVERFLOW_HIDDEN);
  gtk_overlay_set_child (GTK_OVERLAY (overlay), bg);
  if (child != NULL) {
    gtk_overlay_add_overlay (GTK_OVERLAY (overlay), child);
    gtk_overlay_set_measure_overlay (GTK_OVERLAY (overlay), child, TRUE);
    gtk_overlay_set_clip_overlay (GTK_OVERLAY (overlay), child, TRUE);
  }

  return overlay;
}
