#include "glass-icon.h"

#include "glass-card.h"

#include <math.h>
#include <string.h>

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

#define HA_TYPE_GLASS_ICON_BG (ha_glass_icon_bg_get_type ())
G_DECLARE_FINAL_TYPE (HaGlassIconBg, ha_glass_icon_bg, HA, GLASS_ICON_BG, GtkWidget)

struct _HaGlassIconBg {
  GtkWidget parent_instance;
  HaWallpaper *wp;
  GtkWidget *overlay;
  GtkWidget *root_ref;
  HaGlassTint tint;
  double radius;
  guint listener_id;
  gulong state_id;

  GdkTexture *cached_tex;
  int cached_w;
  int cached_h;
  int cached_ox;
  int cached_oy;
  int cached_rw;
  int cached_rh;
  guint64 cached_wp_gen;
  guint32 cached_state_mask;
};

G_DEFINE_TYPE (HaGlassIconBg, ha_glass_icon_bg, GTK_TYPE_WIDGET)

static GdkTexture *
bake_glass_icon_texture (HaGlassIconBg *self,
                         int            w,
                         int            h,
                         gboolean       prelight,
                         gboolean       active,
                         int            raw_ox,
                         int            raw_oy,
                         int            rw,
                         int            rh)
{
  const GlassTintSpec *spec = &TINT_SPECS[self->tint];
  cairo_surface_t *surf = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, w, h);
  cairo_t *cr = cairo_create (surf);
  cairo_surface_t *glass;
  cairo_pattern_t *body, *dome, *caustic, *backing, *bevel, *rim;
  double dw = (double) w;
  double dh = (double) h;
  double r = self->radius;
  double cr_h, cg_h, cb_h;

  if (active)
    r = MAX (self->radius * 0.76, 4.0);
  else if (prelight)
    r = MIN (self->radius * 1.12, MIN (dw, dh) * 0.34);

  cr_h = spec->cr;
  cg_h = spec->cg;
  cb_h = spec->cb;
  if (self->wp != NULL) {
    double wr, wg, wb;
    ha_wallpaper_get_tonal_rgb (self->wp, 0.0, 0.55, 0.78, &wr, &wg, &wb);
    cr_h = spec->cr * 0.88 + wr * 0.12;
    cg_h = spec->cg * 0.88 + wg * 0.12;
    cb_h = spec->cb * 0.88 + wb * 0.12;
  }

  cairo_save (cr);
  ha_cairo_smooth_rounded_rect (cr, 0.5, 0.5, dw - 1.0, dh - 1.0, r);
  cairo_clip (cr);

  glass = self->wp != NULL ? ha_wallpaper_get_glass_surface (self->wp) : NULL;
  if (glass != NULL && self->root_ref != NULL) {
    int gw = cairo_image_surface_get_width (glass);
    int gh = cairo_image_surface_get_height (glass);
    if (gw > 0 && gh > 0 && rw > 0 && rh > 0) {
      cairo_save (cr);
      cairo_translate (cr, dw * 0.5, dh * 0.5);
      cairo_scale (cr, 1.10, 1.10);
      cairo_translate (cr, -dw * 0.5 - (double) raw_ox, -dh * 0.5 - (double) raw_oy);
      cairo_scale (cr, (double) rw / (double) gw, (double) rh / (double) gh);
      cairo_set_source_surface (cr, glass, 0, 0);
      cairo_pattern_set_filter (cairo_get_source (cr), CAIRO_FILTER_BILINEAR);
      cairo_paint (cr);
      cairo_restore (cr);
    }
  } else {
    double br, bg_c, bb;
    ha_wallpaper_get_tonal_rgb (self->wp, 0.0, 0.24, 0.14, &br, &bg_c, &bb);
    cairo_set_source_rgba (cr, br, bg_c, bb, 0.76);
    cairo_paint (cr);
  }

  body = cairo_pattern_create_linear (0.0, 0.0, dw * 0.85, dh);
  cairo_pattern_add_color_stop_rgba (body, 0.0, spec->r0, spec->g0, spec->b0, spec->a0);
  cairo_pattern_add_color_stop_rgba (body, 0.48, spec->r1, spec->g1, spec->b1, spec->a1);
  cairo_pattern_add_color_stop_rgba (body, 1.0, spec->r2, spec->g2, spec->b2, spec->a2);
  cairo_set_source (cr, body);
  cairo_paint (cr);
  cairo_pattern_destroy (body);

  dome = cairo_pattern_create_radial (dw * 0.28, dh * 0.10, 0.0,
                                      dw * 0.28, dh * 0.10, dw * 0.52);
  cairo_pattern_add_color_stop_rgba (dome, 0.0, 1.0, 1.0, 1.0, prelight ? 0.44 : 0.32);
  cairo_pattern_add_color_stop_rgba (dome, 0.45, 1.0, 1.0, 1.0, prelight ? 0.12 : 0.08);
  cairo_pattern_add_color_stop_rgba (dome, 1.0, 1.0, 1.0, 1.0, 0.0);
  cairo_set_source (cr, dome);
  cairo_paint (cr);
  cairo_pattern_destroy (dome);

  caustic = cairo_pattern_create_radial (dw * 0.74, dh * 0.90, 0.0,
                                         dw * 0.74, dh * 0.90, dw * 0.56);
  cairo_pattern_add_color_stop_rgba (caustic, 0.0, cr_h, cg_h, cb_h, prelight ? 0.44 : 0.34);
  cairo_pattern_add_color_stop_rgba (caustic, 1.0, cr_h, cg_h, cb_h, 0.0);
  cairo_set_source (cr, caustic);
  cairo_paint (cr);
  cairo_pattern_destroy (caustic);

  backing = cairo_pattern_create_radial (dw * 0.50, dh * 0.53, 0.0,
                                         dw * 0.50, dh * 0.53, dw * 0.36);
  cairo_pattern_add_color_stop_rgba (backing, 0.0, 0.0, 0.0, 0.0, 0.10);
  cairo_pattern_add_color_stop_rgba (backing, 1.0, 0.0, 0.0, 0.0, 0.0);
  cairo_set_source (cr, backing);
  cairo_paint (cr);
  cairo_pattern_destroy (backing);

  if (active) {
    cairo_set_source_rgba (cr, 0.0, 0.0, 0.0, 0.16);
    cairo_paint (cr);
  }

  ha_cairo_smooth_rounded_rect (cr, 1.5, 1.5, dw - 3.0, dh - 3.0, MAX (r - 1.0, 1.0));
  bevel = cairo_pattern_create_linear (0.0, 0.0, dw * 0.65, dh * 0.65);
  cairo_pattern_add_color_stop_rgba (bevel, 0.0, 1.0, 1.0, 1.0, 0.24);
  cairo_pattern_add_color_stop_rgba (bevel, 0.55, 1.0, 1.0, 1.0, 0.0);
  cairo_set_source (cr, bevel);
  cairo_set_line_width (cr, 1.0);
  cairo_stroke (cr);
  cairo_pattern_destroy (bevel);

  cairo_restore (cr);

  ha_cairo_smooth_rounded_rect (cr, 0.75, 0.75, dw - 1.5, dh - 1.5, r);
  rim = cairo_pattern_create_linear (0.0, 0.0, dw, dh);
  cairo_pattern_add_color_stop_rgba (rim, 0.0, 1.0, 1.0, 1.0, prelight ? 0.94 : 0.84);
  cairo_pattern_add_color_stop_rgba (rim, 0.45, 0.94, 0.97, 1.0, 0.14);
  cairo_pattern_add_color_stop_rgba (rim, 1.0, cr_h, cg_h, cb_h, prelight ? 0.72 : 0.58);
  cairo_set_source (cr, rim);
  cairo_set_line_width (cr, 1.25);
  cairo_stroke (cr);
  cairo_pattern_destroy (rim);

  cairo_destroy (cr);
  cairo_surface_flush (surf);

  int stride = cairo_image_surface_get_stride (surf);
  const unsigned char *data = cairo_image_surface_get_data (surf);
  g_autoptr (GBytes) bytes = g_bytes_new (data, (gsize) stride * (gsize) h);
  GdkTexture *tex = gdk_memory_texture_new (w, h, GDK_MEMORY_B8G8R8A8_PREMULTIPLIED, bytes, (gsize) stride);
  cairo_surface_destroy (surf);
  return tex;
}

static void
ha_glass_icon_bg_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  HaGlassIconBg *self = HA_GLASS_ICON_BG (widget);
  int w = gtk_widget_get_width (widget);
  int h = gtk_widget_get_height (widget);

  if (w < 4 || h < 4 || self->overlay == NULL)
    return;

  GtkStateFlags flags = gtk_widget_get_state_flags (self->overlay);
  gboolean prelight = (flags & GTK_STATE_FLAG_PRELIGHT) != 0;
  gboolean active = (flags & GTK_STATE_FLAG_ACTIVE) != 0;
  guint32 state_mask = ((guint32) prelight << 0) | ((guint32) active << 1);
  guint64 wp_gen = self->wp != NULL ? ha_wallpaper_get_generation (self->wp) : 0;

  int rw = 0, rh = 0, raw_ox = 0, raw_oy = 0;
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

  graphene_rect_t rect = GRAPHENE_RECT_INIT (0.0f, 0.0f, (float) w, (float) h);

  if (self->cached_tex != NULL &&
      self->cached_w == w &&
      self->cached_h == h &&
      self->cached_ox == raw_ox &&
      self->cached_oy == raw_oy &&
      self->cached_rw == rw &&
      self->cached_rh == rh &&
      self->cached_wp_gen == wp_gen &&
      self->cached_state_mask == state_mask) {
    gtk_snapshot_append_texture (snapshot, self->cached_tex, &rect);
    return;
  }

  g_clear_object (&self->cached_tex);
  self->cached_tex = bake_glass_icon_texture (self, w, h, prelight, active, raw_ox, raw_oy, rw, rh);
  self->cached_w = w;
  self->cached_h = h;
  self->cached_ox = raw_ox;
  self->cached_oy = raw_oy;
  self->cached_rw = rw;
  self->cached_rh = rh;
  self->cached_wp_gen = wp_gen;
  self->cached_state_mask = state_mask;

  if (self->cached_tex != NULL)
    gtk_snapshot_append_texture (snapshot, self->cached_tex, &rect);
}

static void
on_wallpaper_changed (HaWallpaper *wp, gpointer user_data)
{
  HaGlassIconBg *self = HA_GLASS_ICON_BG (user_data);
  if (self->cached_tex != NULL && wp != NULL &&
      ha_wallpaper_get_generation (wp) == self->cached_wp_gen)
    return;
  g_clear_object (&self->cached_tex);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
on_icon_state_changed (GtkWidget     *widget,
                       GtkStateFlags  previous_flags,
                       gpointer       user_data)
{
  HaGlassIconBg *self = HA_GLASS_ICON_BG (user_data);
  (void) widget;
  (void) previous_flags;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
ha_glass_icon_bg_dispose (GObject *obj)
{
  HaGlassIconBg *self = HA_GLASS_ICON_BG (obj);
  if (self->wp != NULL && self->listener_id != 0) {
    ha_wallpaper_remove_listener (self->wp, self->listener_id);
    self->listener_id = 0;
  }
  if (self->overlay != NULL && self->state_id != 0) {
    g_signal_handler_disconnect (self->overlay, self->state_id);
    self->state_id = 0;
  }
  g_clear_object (&self->cached_tex);
  self->wp = NULL;
  self->overlay = NULL;
  self->root_ref = NULL;
  G_OBJECT_CLASS (ha_glass_icon_bg_parent_class)->dispose (obj);
}

static void
ha_glass_icon_bg_class_init (HaGlassIconBgClass *klass)
{
  GObjectClass *obj_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  obj_class->dispose = ha_glass_icon_bg_dispose;
  widget_class->snapshot = ha_glass_icon_bg_snapshot;
}

static void
ha_glass_icon_bg_init (HaGlassIconBg *self)
{
  gtk_widget_set_can_target (GTK_WIDGET (self), FALSE);
  gtk_widget_set_hexpand (GTK_WIDGET (self), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (self), TRUE);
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
  HaGlassIconBg *bg = g_object_new (HA_TYPE_GLASS_ICON_BG, NULL);
  HaGlassTint valid_tint = (tint >= HA_GLASS_TINT_AMBER && tint <= HA_GLASS_TINT_CLEAR)
    ? tint : HA_GLASS_TINT_CLEAR;

  bg->wp = wp;
  bg->overlay = overlay;
  bg->root_ref = root_ref;
  bg->tint = valid_tint;
  bg->radius = radius;

  gtk_widget_add_css_class (overlay, "ha-glass-icon");
  gtk_widget_set_size_request (overlay, size_px, size_px);
  gtk_widget_set_halign (overlay, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (overlay, GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (overlay, FALSE);
  gtk_widget_set_vexpand (overlay, FALSE);

  if (wp != NULL)
    bg->listener_id = ha_wallpaper_add_listener (wp, on_wallpaper_changed, bg);

  bg->state_id = g_signal_connect (overlay,
                                    "state-flags-changed",
                                    G_CALLBACK (on_icon_state_changed),
                                    bg);

  gtk_overlay_set_child (GTK_OVERLAY (overlay), GTK_WIDGET (bg));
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
