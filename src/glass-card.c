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

static void
on_glass_draw (GtkDrawingArea *area,
               cairo_t        *cr,
               int             w,
               int             h,
               gpointer        user_data)
{
  GlassSurfaceCtx *ctx = user_data;
  cairo_surface_t *glass;
  cairo_pattern_t *wash;
  gboolean is_active, is_unavail, is_pending, night_glass;

  if (w < 4 || h < 4)
    return;

  is_active = gtk_widget_has_css_class (ctx->overlay, "active");
  is_unavail = gtk_widget_has_css_class (ctx->overlay, "unavailable");
  is_pending = gtk_widget_has_css_class (ctx->overlay, "pending");
  night_glass = ctx->wp != NULL && ha_wallpaper_get_night_glass (ctx->wp);

  cairo_save (cr);
  ha_cairo_smooth_rounded_rect (cr, 0.5, 0.5, w - 1.0, h - 1.0, ctx->radius);
  cairo_clip (cr);

  glass = ctx->wp != NULL ? ha_wallpaper_get_glass_surface (ctx->wp) : NULL;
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
      cairo_save (cr);
      cairo_translate (cr, -bounds.origin.x, -bounds.origin.y);
      cairo_scale (cr, (double) rw / (double) gw, (double) rh / (double) gh);
      cairo_set_source_surface (cr, glass, 0, 0);
      cairo_pattern_set_filter (cairo_get_source (cr), CAIRO_FILTER_BILINEAR);
      cairo_paint_with_alpha (cr, night_glass ? 0.52 : 0.68);
      cairo_restore (cr);
    }
  } else {
    cairo_set_source_rgb (cr, 0.08, 0.13, 0.20);
    cairo_paint (cr);
  }

  /* Smoked glass wash inspired by HomeView-Pro8 widget-glass.css */
  wash = cairo_pattern_create_linear (0, 0, w * 0.65, h);
  if (is_active) {
    cairo_pattern_add_color_stop_rgba (wash, 0.0, 0.12, 0.44, 0.48, 0.58);
    cairo_pattern_add_color_stop_rgba (wash, 0.5, 0.09, 0.30, 0.36, 0.42);
    cairo_pattern_add_color_stop_rgba (wash, 1.0, 0.07, 0.24, 0.30, 0.56);
  } else if (is_unavail) {
    cairo_pattern_add_color_stop_rgba (wash, 0.0, 0.05, 0.08, 0.12, 0.62);
    cairo_pattern_add_color_stop_rgba (wash, 1.0, 0.04, 0.06, 0.10, 0.68);
  } else if (night_glass) {
    cairo_pattern_add_color_stop_rgba (wash, 0.0, 0.04, 0.07, 0.13, 0.52);
    cairo_pattern_add_color_stop_rgba (wash, 0.5, 0.04, 0.07, 0.13, 0.36);
    cairo_pattern_add_color_stop_rgba (wash, 1.0, 0.03, 0.06, 0.12, 0.52);
  } else {
    cairo_pattern_add_color_stop_rgba (wash, 0.0, 0.07, 0.11, 0.19, 0.38);
    cairo_pattern_add_color_stop_rgba (wash, 0.5, 0.06, 0.10, 0.18, 0.22);
    cairo_pattern_add_color_stop_rgba (wash, 1.0, 0.05, 0.08, 0.15, 0.38);
  }
  cairo_set_source (cr, wash);
  cairo_paint (cr);
  cairo_pattern_destroy (wash);
  cairo_restore (cr);

  /* Crisp directional Liquid Glass outer rim + top specular glint */
  ha_cairo_smooth_rounded_rect (cr, 0.5, 0.5, w - 1.0, h - 1.0, ctx->radius);
  if (is_pending) {
    cairo_set_source_rgba (cr, 0.53, 0.80, 1.0, 0.88);
  } else if (is_active) {
    cairo_set_source_rgba (cr, 0.48, 0.86, 0.84, 0.78);
  } else if (is_unavail) {
    cairo_set_source_rgba (cr, 0.91, 0.95, 1.0, 0.18);
  } else {
    cairo_pattern_t *rim = cairo_pattern_create_linear (0.0, 0.0, w, h);
    double s = night_glass ? 0.72 : 1.0;
    cairo_pattern_add_color_stop_rgba (rim, 0.0, 0.96, 0.98, 1.0, 0.60 * s);
    cairo_pattern_add_color_stop_rgba (rim, 0.48, 0.88, 0.94, 1.0, 0.15 * s);
    cairo_pattern_add_color_stop_rgba (rim, 1.0, 0.94, 0.97, 1.0, 0.36 * s);
    cairo_set_source (cr, rim);
    cairo_pattern_destroy (rim);
  }
  cairo_set_line_width (cr, (is_active || is_pending) ? 1.5 : 1.0);
  cairo_stroke (cr);

  double glint_inset = MIN (ctx->radius * 1.15, w * 0.45);
  if (w > glint_inset * 2.0 + 4.0) {
    cairo_move_to (cr, glint_inset, 1.5);
    cairo_line_to (cr, w - glint_inset, 1.5);
    cairo_set_source_rgba (cr, 0.97, 0.99, 1.0, is_unavail ? 0.12 : (night_glass ? 0.32 : 0.46));
    cairo_set_line_width (cr, 1.0);
    cairo_stroke (cr);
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
