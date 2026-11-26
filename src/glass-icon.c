#include "glass-icon.h"

#include "glass-card.h"

#include <math.h>
#include <string.h>

typedef struct {
  HaWallpaper *wp;
  GtkWidget *overlay;
  GtkWidget *root_ref;
  GtkWidget *bg_area;
  HaGlassTint tint;
  double radius;
  guint listener_id;
} GlassIconCtx;

typedef struct {
  double r0, g0, b0, a0; /* Top-left luminous tint */
  double r1, g1, b1, a1; /* Mid translucent glass */
  double r2, g2, b2, a2; /* Bottom-right saturated depth */
  double cr, cg, cb;     /* Caustic bounce highlight */
  const char *glyph_cls; /* M3E pastel on-container glyph CSS class */
} GlassTintSpec;

/* Material 3 Expressive (M3E) dark-theme tonal glass container pairs */
static const GlassTintSpec TINT_SPECS[] = {
  [HA_GLASS_TINT_AMBER] = {
    0.94, 0.64, 0.39, 0.62,
    0.78, 0.42, 0.18, 0.44,
    0.49, 0.24, 0.07, 0.72,
    1.00, 0.86, 0.66,
    "ha-glyph-amber",
  },
  [HA_GLASS_TINT_ROSE] = {
    0.93, 0.42, 0.61, 0.62,
    0.73, 0.20, 0.41, 0.44,
    0.43, 0.09, 0.23, 0.72,
    1.00, 0.76, 0.85,
    "ha-glyph-rose",
  },
  [HA_GLASS_TINT_INDIGO] = {
    0.60, 0.55, 1.00, 0.62,
    0.37, 0.31, 0.83, 0.44,
    0.20, 0.15, 0.54, 0.72,
    0.87, 0.84, 1.00,
    "ha-glyph-indigo",
  },
  [HA_GLASS_TINT_TEAL] = {
    0.26, 0.80, 0.70, 0.62,
    0.11, 0.54, 0.48, 0.44,
    0.05, 0.32, 0.29, 0.72,
    0.66, 0.98, 0.91,
    "ha-glyph-teal",
  },
  [HA_GLASS_TINT_BLUE] = {
    0.40, 0.65, 1.00, 0.62,
    0.19, 0.42, 0.84, 0.44,
    0.10, 0.24, 0.54, 0.72,
    0.77, 0.87, 1.00,
    "ha-glyph-blue",
  },
  [HA_GLASS_TINT_SLATE] = {
    0.56, 0.56, 0.66, 0.58,
    0.34, 0.34, 0.43, 0.42,
    0.17, 0.18, 0.24, 0.70,
    0.86, 0.86, 0.93,
    "ha-glyph-slate",
  },
  [HA_GLASS_TINT_CLEAR] = {
    0.24, 0.25, 0.33, 0.54,
    0.15, 0.16, 0.22, 0.40,
    0.10, 0.11, 0.16, 0.62,
    0.85, 0.88, 0.98,
    "ha-glyph-clear",
  },
};

HaGlassTint
ha_glass_tint_from_class (const char *badge_class)
{
  if (badge_class == NULL)
    return HA_GLASS_TINT_CLEAR;
  if (strcmp (badge_class, "badge-amber") == 0)
    return HA_GLASS_TINT_AMBER;
  if (strcmp (badge_class, "badge-rose") == 0)
    return HA_GLASS_TINT_ROSE;
  if (strcmp (badge_class, "badge-indigo") == 0)
    return HA_GLASS_TINT_INDIGO;
  if (strcmp (badge_class, "badge-teal") == 0)
    return HA_GLASS_TINT_TEAL;
  if (strcmp (badge_class, "badge-blue") == 0)
    return HA_GLASS_TINT_BLUE;
  if (strcmp (badge_class, "badge-slate") == 0)
    return HA_GLASS_TINT_SLATE;
  return HA_GLASS_TINT_CLEAR;
}

static void
on_glass_icon_draw (GtkDrawingArea *area,
                    cairo_t        *cr,
                    int             w,
                    int             h,
                    gpointer        user_data)
{
  GlassIconCtx *ctx = user_data;
  const GlassTintSpec *spec;
  cairo_surface_t *glass;
  cairo_pattern_t *body, *dome, *caustic, *backing, *bevel, *rim;
  GtkStateFlags flags;
  gboolean night_glass, prelight, active;
  double dw = (double) w;
  double dh = (double) h;
  double r;
  double cr_h, cg_h, cb_h;

  if (w < 4 || h < 4)
    return;

  spec = &TINT_SPECS[ctx->tint];
  night_glass = ctx->wp != NULL && ha_wallpaper_get_night_glass (ctx->wp);
  flags = gtk_widget_get_state_flags (ctx->overlay);
  prelight = (flags & GTK_STATE_FLAG_PRELIGHT) != 0;
  active = (flags & GTK_STATE_FLAG_ACTIVE) != 0;

  /* M3E tactile shape morphing on press / hover */
  r = ctx->radius;
  if (active)
    r = MAX (ctx->radius * 0.76, 4.0);
  else if (prelight)
    r = MIN (ctx->radius * 1.12, MIN (dw, dh) * 0.34);

  /* M3E ambient wallpaper harmonization blended subtly (12%) into caustics & rim */
  cr_h = spec->cr;
  cg_h = spec->cg;
  cb_h = spec->cb;
  if (ctx->wp != NULL) {
    double wr, wg, wb;
    ha_wallpaper_get_tonal_rgb (ctx->wp, 0.0, 0.55, 0.78, &wr, &wg, &wb);
    cr_h = spec->cr * 0.88 + wr * 0.12;
    cg_h = spec->cg * 0.88 + wg * 0.12;
    cb_h = spec->cb * 0.88 + wb * 0.12;
  }

  /* Clip interior optical layers cleanly to the continuous-squircle silhouette */
  cairo_save (cr);
  ha_cairo_smooth_rounded_rect (cr, 0.5, 0.5, dw - 1.0, dh - 1.0, r);
  cairo_clip (cr);

  /* 1. Refracted live wallpaper lens with subtle 1.10x optical magnification */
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
      cairo_translate (cr, dw * 0.5, dh * 0.5);
      cairo_scale (cr, 1.10, 1.10);
      cairo_translate (cr, -dw * 0.5 - bounds.origin.x, -dh * 0.5 - bounds.origin.y);
      cairo_scale (cr, (double) rw / (double) gw, (double) rh / (double) gh);
      cairo_set_source_surface (cr, glass, 0, 0);
      cairo_pattern_set_filter (cairo_get_source (cr), CAIRO_FILTER_BILINEAR);
      cairo_paint_with_alpha (cr, night_glass ? 0.65 : 0.84);
      cairo_restore (cr);
    }
  } else {
    double br, bg_c, bb;
    ha_wallpaper_get_tonal_rgb (ctx->wp, 0.0, 0.24, 0.14, &br, &bg_c, &bb);
    cairo_set_source_rgba (cr, br, bg_c, bb, 0.76);
    cairo_paint (cr);
  }

  /* 2. Translucent M3E tonal jewel glass gradient */
  body = cairo_pattern_create_linear (0.0, 0.0, dw * 0.85, dh);
  cairo_pattern_add_color_stop_rgba (body, 0.0, spec->r0, spec->g0, spec->b0, spec->a0);
  cairo_pattern_add_color_stop_rgba (body, 0.48, spec->r1, spec->g1, spec->b1, spec->a1);
  cairo_pattern_add_color_stop_rgba (body, 1.0, spec->r2, spec->g2, spec->b2, spec->a2);
  cairo_set_source (cr, body);
  cairo_paint (cr);
  cairo_pattern_destroy (body);

  /* 3a. Top-left curved lens specular dome */
  dome = cairo_pattern_create_radial (dw * 0.28, dh * 0.14, 0.0,
                                      dw * 0.28, dh * 0.14, dw * 0.68);
  cairo_pattern_add_color_stop_rgba (dome, 0.0, 1.0, 1.0, 1.0, prelight ? 0.52 : 0.40);
  cairo_pattern_add_color_stop_rgba (dome, 0.45, 1.0, 1.0, 1.0, prelight ? 0.16 : 0.10);
  cairo_pattern_add_color_stop_rgba (dome, 1.0, 1.0, 1.0, 1.0, 0.0);
  cairo_set_source (cr, dome);
  cairo_paint (cr);
  cairo_pattern_destroy (dome);

  /* 3b. Bottom-right internal caustic light bounce (harmonized with wallpaper) */
  caustic = cairo_pattern_create_radial (dw * 0.74, dh * 0.90, 0.0,
                                         dw * 0.74, dh * 0.90, dw * 0.56);
  cairo_pattern_add_color_stop_rgba (caustic, 0.0, cr_h, cg_h, cb_h, prelight ? 0.44 : 0.34);
  cairo_pattern_add_color_stop_rgba (caustic, 1.0, cr_h, cg_h, cb_h, 0.0);
  cairo_set_source (cr, caustic);
  cairo_paint (cr);
  cairo_pattern_destroy (caustic);

  /* 3c. Subtle center contrast pocket for M3E on-container glyph readability */
  backing = cairo_pattern_create_radial (dw * 0.50, dh * 0.53, 0.0,
                                         dw * 0.50, dh * 0.53, dw * 0.36);
  cairo_pattern_add_color_stop_rgba (backing, 0.0, 0.0, 0.0, 0.0, 0.20);
  cairo_pattern_add_color_stop_rgba (backing, 1.0, 0.0, 0.0, 0.0, 0.0);
  cairo_set_source (cr, backing);
  cairo_paint (cr);
  cairo_pattern_destroy (backing);

  if (active) {
    cairo_set_source_rgba (cr, 0.0, 0.0, 0.0, 0.16);
    cairo_paint (cr);
  }

  /* 4. Inner glass wall bevel */
  ha_cairo_smooth_rounded_rect (cr, 1.5, 1.5, dw - 3.0, dh - 3.0, MAX (r - 1.0, 1.0));
  bevel = cairo_pattern_create_linear (0.0, 0.0, dw * 0.65, dh * 0.65);
  cairo_pattern_add_color_stop_rgba (bevel, 0.0, 1.0, 1.0, 1.0, 0.24);
  cairo_pattern_add_color_stop_rgba (bevel, 0.55, 1.0, 1.0, 1.0, 0.0);
  cairo_set_source (cr, bevel);
  cairo_set_line_width (cr, 1.0);
  cairo_stroke (cr);
  cairo_pattern_destroy (bevel);

  cairo_restore (cr);

  /* 5. Outer prismatic specular rim (45-deg bright white TL -> soft mid -> caustic BR) */
  ha_cairo_smooth_rounded_rect (cr, 0.75, 0.75, dw - 1.5, dh - 1.5, r);
  rim = cairo_pattern_create_linear (0.0, 0.0, dw, dh);
  cairo_pattern_add_color_stop_rgba (rim, 0.0, 1.0, 1.0, 1.0, prelight ? 0.94 : 0.84);
  cairo_pattern_add_color_stop_rgba (rim, 0.45, 0.94, 0.97, 1.0, 0.14);
  cairo_pattern_add_color_stop_rgba (rim, 1.0, cr_h, cg_h, cb_h, prelight ? 0.72 : 0.58);
  cairo_set_source (cr, rim);
  cairo_set_line_width (cr, 1.25);
  cairo_stroke (cr);
  cairo_pattern_destroy (rim);
}

static void
on_wallpaper_changed (HaWallpaper *wp, gpointer user_data)
{
  GlassIconCtx *ctx = user_data;
  (void) wp;
  if (GTK_IS_WIDGET (ctx->bg_area))
    gtk_widget_queue_draw (ctx->bg_area);
}

static void
on_icon_state_changed (GtkWidget     *widget,
                       GtkStateFlags  previous_flags,
                       gpointer       user_data)
{
  GlassIconCtx *ctx = user_data;
  (void) widget;
  (void) previous_flags;
  if (GTK_IS_WIDGET (ctx->bg_area))
    gtk_widget_queue_draw (ctx->bg_area);
}

static void
on_icon_destroy (GtkWidget *widget, gpointer user_data)
{
  GlassIconCtx *ctx = user_data;
  (void) widget;
  if (ctx->wp != NULL && ctx->listener_id != 0) {
    ha_wallpaper_remove_listener (ctx->wp, ctx->listener_id);
    ctx->listener_id = 0;
  }
  g_free (ctx);
}

static GtkWidget *
build_glass_icon_widget (HaWallpaper *wp,
                       GtkWidget   *root_ref,
                       GtkWidget   *img,
                       HaGlassTint  tint,
                       int          size_px,
                       int          glyph_px,
                       double       radius)
{
  GtkWidget *overlay = gtk_overlay_new ();
  GtkWidget *bg = gtk_drawing_area_new ();
  GlassIconCtx *ctx = g_new0 (GlassIconCtx, 1);
  HaGlassTint valid_tint = (tint >= HA_GLASS_TINT_AMBER && tint <= HA_GLASS_TINT_CLEAR)
    ? tint : HA_GLASS_TINT_CLEAR;

  ctx->wp = wp;
  ctx->overlay = overlay;
  ctx->root_ref = root_ref;
  ctx->bg_area = bg;
  ctx->tint = valid_tint;
  ctx->radius = radius;

  gtk_widget_add_css_class (overlay, "ha-glass-icon");
  gtk_widget_set_size_request (overlay, size_px, size_px);
  gtk_widget_set_halign (overlay, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (overlay, GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (overlay, FALSE);
  gtk_widget_set_vexpand (overlay, FALSE);

  gtk_widget_set_can_target (bg, FALSE);
  gtk_widget_set_hexpand (bg, TRUE);
  gtk_widget_set_vexpand (bg, TRUE);
  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (bg), on_glass_icon_draw, ctx, NULL);

  if (wp != NULL)
    ctx->listener_id = ha_wallpaper_add_listener (wp, on_wallpaper_changed, ctx);

  g_signal_connect (overlay, "state-flags-changed", G_CALLBACK (on_icon_state_changed), ctx);
  g_signal_connect (overlay, "destroy", G_CALLBACK (on_icon_destroy), ctx);

  gtk_overlay_set_child (GTK_OVERLAY (overlay), bg);
  if (img != NULL) {
    gtk_image_set_pixel_size (GTK_IMAGE (img), glyph_px);
    gtk_widget_set_halign (img, GTK_ALIGN_CENTER);
    gtk_widget_set_valign (img, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class (img, TINT_SPECS[valid_tint].glyph_cls);
    gtk_overlay_add_overlay (GTK_OVERLAY (overlay), img);
  }

  return overlay;
}

GtkWidget *
ha_glass_icon_new (HaWallpaper *wp,
                   GtkWidget   *root_ref,
                   const char  *icon_name,
                   HaGlassTint  tint,
                   int          size_px,
                   int          glyph_px,
                   double       radius)
{
  GtkWidget *img = gtk_image_new_from_icon_name (icon_name);
  return build_glass_icon_widget (wp, root_ref, img, tint, size_px, glyph_px, radius);
}

GtkWidget *
ha_glass_icon_new_from_gicon (HaWallpaper *wp,
                              GtkWidget   *root_ref,
                              GIcon       *gicon,
                              HaGlassTint  tint,
                              int          size_px,
                              int          glyph_px,
                              double       radius)
{
  GtkWidget *img = gicon != NULL
    ? gtk_image_new_from_gicon (gicon)
    : gtk_image_new_from_icon_name ("application-x-executable-symbolic");
  return build_glass_icon_widget (wp, root_ref, img, tint, size_px, glyph_px, radius);
}
