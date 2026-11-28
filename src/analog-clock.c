#include "analog-clock.h"

#include "ha-type-scale.h"

#include <math.h>

#define CLOCK_PI 3.14159265358979323846

#define HA_TYPE_ANALOG_CLOCK (ha_analog_clock_get_type ())
G_DECLARE_FINAL_TYPE (HaAnalogClock, ha_analog_clock, HA, ANALOG_CLOCK, GtkWidget)

struct _HaAnalogClock {
  GtkWidget parent_instance;
  HaAnalogClockStyle style;
  gboolean dark_ink;
  gboolean red_mode;
  double accent_r;
  double accent_g;
  double accent_b;

  GdkTexture *dial_tex;
  int cached_w;
  int cached_h;
  HaAnalogClockStyle cached_style;
  gboolean cached_dark_ink;
  gboolean cached_red_mode;
  int cached_acc_key;
};

G_DEFINE_TYPE (HaAnalogClock, ha_analog_clock, GTK_TYPE_WIDGET)

static inline GdkRGBA
clk_rgba (double r, double g, double b, double a)
{
  return (GdkRGBA) { (float) r, (float) g, (float) b, (float) a };
}

static void
draw_pango_numeral (cairo_t    *cr,
                    double      cx,
                    double      cy,
                    double      font_px,
                    const char *variations,
                    const char *txt)
{
  PangoLayout *layout = pango_cairo_create_layout (cr);
  PangoFontDescription *desc = pango_font_description_new ();
  PangoAttrList *attrs = pango_attr_list_new ();
  PangoRectangle ink = {0};

  pango_font_description_set_family (desc, "Roboto Flex");
  pango_font_description_set_absolute_size (desc, font_px * PANGO_SCALE);
  if (variations != NULL && *variations != '\0')
    pango_font_description_set_variations (desc, variations);
  pango_layout_set_font_description (layout, desc);
  pango_attr_list_insert (attrs, pango_attr_font_features_new ("tnum=1"));
  pango_layout_set_attributes (layout, attrs);
  pango_layout_set_text (layout, txt, -1);
  pango_layout_get_pixel_extents (layout, &ink, NULL);
  cairo_move_to (cr,
                 cx - ((double) ink.x + (double) ink.width * 0.5),
                 cy - ((double) ink.y + (double) ink.height * 0.5));
  pango_cairo_show_layout (cr, layout);
  pango_attr_list_unref (attrs);
  pango_font_description_free (desc);
  g_object_unref (layout);
}

static GdkTexture *
bake_clock_dial (HaAnalogClock *self, int w, int h)
{
  cairo_surface_t *surf = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, w, h);
  cairo_t *cr = cairo_create (surf);
  double cx = w * 0.5;
  double cy = h * 0.5;
  double rad = MIN (w, h) * 0.5 - 2.0;
  double ar = self->red_mode ? 0.85 : self->accent_r;
  double ag = self->red_mode ? 0.34 : self->accent_g;
  double ab = self->red_mode ? 0.26 : self->accent_b;

  if (rad >= 16.0) {
    if (self->style == HA_ANALOG_CLOCK_DIMENSIONAL_FADE) {
      cairo_pattern_t *dial, *ring;
      double mark_r, mark_g, mark_b;

      if (self->red_mode) {
        mark_r = 0.86; mark_g = 0.35; mark_b = 0.26;
      } else if (self->dark_ink) {
        mark_r = 0.12; mark_g = 0.14; mark_b = 0.17;
      } else {
        mark_r = 0.96; mark_g = 0.97; mark_b = 1.00;
      }

      /* Directional ambient-light dial gradient (LightEstimation) */
      dial = cairo_pattern_create_radial (cx - rad * 0.26, cy - rad * 0.28, rad * 0.08,
                                          cx, cy, rad);
      if (self->red_mode) {
        cairo_pattern_add_color_stop_rgba (dial, 0.0, 0.14, 0.04, 0.03, 0.94);
        cairo_pattern_add_color_stop_rgba (dial, 0.65, 0.06, 0.02, 0.02, 0.96);
        cairo_pattern_add_color_stop_rgba (dial, 1.0, 0.03, 0.01, 0.01, 0.98);
      } else if (self->dark_ink) {
        cairo_pattern_add_color_stop_rgba (dial, 0.0, 0.98, 0.98, 0.99, 0.96);
        cairo_pattern_add_color_stop_rgba (dial, 0.72, 0.90, 0.91, 0.93, 0.96);
        cairo_pattern_add_color_stop_rgba (dial, 1.0, 0.82, 0.84, 0.87, 0.98);
      } else {
        cairo_pattern_add_color_stop_rgba (dial, 0.0, 0.16 + ar * 0.16, 0.18 + ag * 0.16, 0.22 + ab * 0.16, 0.86);
        cairo_pattern_add_color_stop_rgba (dial, 0.68, 0.08 + ar * 0.08, 0.09 + ag * 0.08, 0.12 + ab * 0.08, 0.90);
        cairo_pattern_add_color_stop_rgba (dial, 1.0, 0.04, 0.05, 0.07, 0.94);
      }
      cairo_arc (cr, cx, cy, rad, 0.0, 2.0 * CLOCK_PI);
      cairo_set_source (cr, dial);
      cairo_fill (cr);
      cairo_pattern_destroy (dial);

      /* Specular rim bevel */
      ring = cairo_pattern_create_linear (cx - rad, cy - rad, cx + rad, cy + rad);
      if (self->red_mode) {
        cairo_pattern_add_color_stop_rgba (ring, 0.0, 0.85, 0.35, 0.26, 0.42);
        cairo_pattern_add_color_stop_rgba (ring, 1.0, 0.45, 0.12, 0.08, 0.18);
      } else if (self->dark_ink) {
        cairo_pattern_add_color_stop_rgba (ring, 0.0, 1.0, 1.0, 1.0, 0.90);
        cairo_pattern_add_color_stop_rgba (ring, 1.0, 0.08, 0.10, 0.14, 0.20);
      } else {
        cairo_pattern_add_color_stop_rgba (ring, 0.0, 1.0, 1.0, 1.0, 0.56);
        cairo_pattern_add_color_stop_rgba (ring, 0.5, 0.85, 0.90, 0.98, 0.16);
        cairo_pattern_add_color_stop_rgba (ring, 1.0, ar, ag, ab, 0.36);
      }
      cairo_arc (cr, cx, cy, rad - 0.75, 0.0, 2.0 * CLOCK_PI);
      cairo_set_source (cr, ring);
      cairo_set_line_width (cr, 1.5);
      cairo_stroke (cr);
      cairo_pattern_destroy (ring);

      /* Inner stepped chapter ring */
      cairo_arc (cr, cx, cy, rad * 0.83, 0.0, 2.0 * CLOCK_PI);
      cairo_set_source_rgba (cr, mark_r, mark_g, mark_b, self->red_mode ? 0.16 : 0.10);
      cairo_set_line_width (cr, 1.0);
      cairo_stroke (cr);

      for (int i = 0; i < 60; i++) {
        double ang = ((double) i / 60.0) * 2.0 * CLOCK_PI;
        double sx = sin (ang);
        double sy = -cos (ang);
        gboolean major = (i % 5 == 0);
        double r0 = rad * (major ? 0.83 : 0.90);
        double r1 = rad * 0.94;
        cairo_set_source_rgba (cr, mark_r, mark_g, mark_b, major ? 0.82 : 0.26);
        cairo_set_line_width (cr, major ? MAX (2.4, rad * 0.026) : 1.0);
        cairo_set_line_cap (cr, CAIRO_LINE_CAP_ROUND);
        cairo_move_to (cr, cx + sx * r0, cy + sy * r0);
        cairo_line_to (cr, cx + sx * r1, cy + sy * r1);
        cairo_stroke (cr);
      }

      cairo_set_source_rgba (cr, mark_r, mark_g, mark_b, self->red_mode ? 0.82 : 0.88);
      for (int i = 0; i < 4; i++) {
        static const int NUMS[4] = { 12, 3, 6, 9 };
        char buf[4];
        double ang = ((double) i / 4.0) * 2.0 * CLOCK_PI;
        double nr = rad * 0.67;
        g_snprintf (buf, sizeof (buf), "%d", NUMS[i]);
        draw_pango_numeral (cr, cx + sin (ang) * nr, cy - cos (ang) * nr,
                            MAX (13.0, rad * 0.19), HA_VAR_CLOCK_NUMERAL, buf);
      }
    } else {
      double ir, ig, ib;

      if (self->red_mode) {
        ir = 0.85; ig = 0.35; ib = 0.26;
      } else if (self->style == HA_ANALOG_CLOCK_LIQUID_GLASS) {
        ir = 1.0; ig = 1.0; ib = 1.0;
      } else if (self->dark_ink) {
        ir = 0.08; ig = 0.09; ib = 0.11;
      } else {
        ir = 1.0; ig = 1.0; ib = 1.0;
      }

      if (self->style == HA_ANALOG_CLOCK_LIGHT_NUMERALS) {
        cairo_arc (cr, cx, cy, rad, 0.0, 2.0 * CLOCK_PI);
        if (self->dark_ink && !self->red_mode)
          cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, 0.98);
        else
          cairo_set_source_rgba (cr, 0.11, 0.12, 0.15, 0.96);
        cairo_fill_preserve (cr);
        cairo_set_source_rgba (cr, self->dark_ink ? 0.0 : 1.0, self->dark_ink ? 0.0 : 1.0,
                               self->dark_ink ? 0.0 : 1.0, self->dark_ink ? 0.08 : 0.14);
        cairo_set_line_width (cr, 1.0);
        cairo_stroke (cr);
      }

      if (self->style == HA_ANALOG_CLOCK_LIQUID_GLASS) {
        for (int i = 0; i < 12; i++) {
          double ang = ((double) i / 12.0) * 2.0 * CLOCK_PI;
          double sx = sin (ang);
          double sy = -cos (ang);
          gboolean major = (i % 3 == 0);
          double r0 = rad * (major ? 0.72 : 0.79);
          double r1 = rad * 0.91;
          cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, major ? 0.94 : 0.62);
          cairo_set_line_width (cr, major ? MAX (2.2, rad * 0.036) : MAX (1.3, rad * 0.020));
          cairo_set_line_cap (cr, CAIRO_LINE_CAP_ROUND);
          cairo_move_to (cr, cx + sx * r0, cy + sy * r0);
          cairo_line_to (cr, cx + sx * r1, cy + sy * r1);
          cairo_stroke (cr);
        }
      } else {
        for (int i = 0; i < 60; i++) {
          double ang = ((double) i / 60.0) * 2.0 * CLOCK_PI;
          double sx = sin (ang);
          double sy = -cos (ang);
          gboolean major = (i % 5 == 0);
          double r0 = rad * (major ? 0.89 : 0.92);
          double r1 = rad * 0.96;
          cairo_set_source_rgba (cr, ir, ig, ib, major ? 0.72 : 0.28);
          cairo_set_line_width (cr, major ? MAX (1.6, rad * 0.022) : 1.0);
          cairo_set_line_cap (cr, CAIRO_LINE_CAP_ROUND);
          cairo_move_to (cr, cx + sx * r0, cy + sy * r0);
          cairo_line_to (cr, cx + sx * r1, cy + sy * r1);
          cairo_stroke (cr);
        }

        cairo_set_source_rgba (cr, ir, ig, ib, 0.92);
        for (int i = 1; i <= 12; i++) {
          char buf[4];
          double ang = ((double) i / 12.0) * 2.0 * CLOCK_PI;
          double nr = rad * 0.72;
          const char *vars = self->style == HA_ANALOG_CLOCK_BORDERLESS
            ? HA_VAR_CLOCK_NUMERAL
            : "wght=480,wdth=92,opsz=28,GRAD=0";

          g_snprintf (buf, sizeof (buf), "%d", i);
          draw_pango_numeral (cr, cx + sin (ang) * nr, cy - cos (ang) * nr,
                              MAX (12.0, rad * 0.20), vars, buf);
        }
      }
    }
  }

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
append_gpu_hand (GtkSnapshot   *snapshot,
                 double         cx,
                 double         cy,
                 double         angle_deg,
                 double         back_len,
                 double         fwd_len,
                 double         width,
                 const GdkRGBA *col)
{
  double len = back_len + fwd_len;
  GskRoundedRect rr;
  graphene_rect_t rect = GRAPHENE_RECT_INIT ((float) (-width * 0.5),
                                             (float) (-fwd_len),
                                             (float) width,
                                             (float) len);
  GskTransform *tf;

  gtk_snapshot_save (snapshot);
  tf = gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT ((float) cx, (float) cy));
  tf = gsk_transform_rotate (tf, (float) angle_deg);
  gtk_snapshot_transform (snapshot, tf);
  gsk_transform_unref (tf);

  gsk_rounded_rect_init_from_rect (&rr, &rect, (float) (width * 0.5));
  gtk_snapshot_push_rounded_clip (snapshot, &rr);
  gtk_snapshot_append_color (snapshot, col, &rect);
  gtk_snapshot_pop (snapshot);

  gtk_snapshot_restore (snapshot);
}

static void
append_gpu_faceted_hand (GtkSnapshot   *snapshot,
                         double         cx,
                         double         cy,
                         double         angle_deg,
                         double         back_len,
                         double         fwd_len,
                         double         width,
                         const GdkRGBA *lit,
                         const GdkRGBA *shaded,
                         const GdkRGBA *shadow)
{
  double len = back_len + fwd_len;
  GskRoundedRect rr;
  graphene_rect_t rect = GRAPHENE_RECT_INIT ((float) (-width * 0.5),
                                             (float) (-fwd_len),
                                             (float) width,
                                             (float) len);
  graphene_rect_t left_half = GRAPHENE_RECT_INIT ((float) (-width * 0.5),
                                                  (float) (-fwd_len),
                                                  (float) (width * 0.5),
                                                  (float) len);
  graphene_rect_t right_half = GRAPHENE_RECT_INIT (0.0f,
                                                   (float) (-fwd_len),
                                                   (float) (width * 0.5),
                                                   (float) len);
  GskTransform *tf;

  append_gpu_hand (snapshot, cx + 2.0, cy + 3.2, angle_deg, back_len, fwd_len, width, shadow);

  gtk_snapshot_save (snapshot);
  tf = gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT ((float) cx, (float) cy));
  tf = gsk_transform_rotate (tf, (float) angle_deg);
  gtk_snapshot_transform (snapshot, tf);
  gsk_transform_unref (tf);

  gsk_rounded_rect_init_from_rect (&rr, &rect, (float) (width * 0.45));
  gtk_snapshot_push_rounded_clip (snapshot, &rr);
  gtk_snapshot_append_color (snapshot, lit, &left_half);
  gtk_snapshot_append_color (snapshot, shaded, &right_half);
  gtk_snapshot_pop (snapshot);

  gtk_snapshot_restore (snapshot);
}

static void
append_gpu_circle (GtkSnapshot *snapshot, double cx, double cy, double rad, const GdkRGBA *col)
{
  GskRoundedRect rr;
  graphene_rect_t rect = GRAPHENE_RECT_INIT ((float) (cx - rad),
                                             (float) (cy - rad),
                                             (float) (rad * 2.0),
                                             (float) (rad * 2.0));
  gsk_rounded_rect_init_from_rect (&rr, &rect, (float) rad);
  gtk_snapshot_push_rounded_clip (snapshot, &rr);
  gtk_snapshot_append_color (snapshot, col, &rect);
  gtk_snapshot_pop (snapshot);
}

static void
ha_analog_clock_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  HaAnalogClock *self = HA_ANALOG_CLOCK (widget);
  int w = gtk_widget_get_width (widget);
  int h = gtk_widget_get_height (widget);
  double cx = w * 0.5;
  double cy = h * 0.5;
  double rad = MIN (w, h) * 0.5 - 2.0;

  if (w < 8 || h < 8 || rad < 16.0)
    return;

  int acc_key = ((int) lround (self->accent_r * 255.0) << 16) |
                ((int) lround (self->accent_g * 255.0) << 8) |
                (int) lround (self->accent_b * 255.0);
  graphene_rect_t full = GRAPHENE_RECT_INIT (0.0f, 0.0f, (float) w, (float) h);

  if (self->dial_tex == NULL ||
      self->cached_w != w ||
      self->cached_h != h ||
      self->cached_style != self->style ||
      self->cached_dark_ink != self->dark_ink ||
      self->cached_red_mode != self->red_mode ||
      self->cached_acc_key != acc_key) {
    g_clear_object (&self->dial_tex);
    self->dial_tex = bake_clock_dial (self, w, h);
    self->cached_w = w;
    self->cached_h = h;
    self->cached_style = self->style;
    self->cached_dark_ink = self->dark_ink;
    self->cached_red_mode = self->red_mode;
    self->cached_acc_key = acc_key;
  }

  if (self->dial_tex != NULL)
    gtk_snapshot_append_texture (snapshot, self->dial_tex, &full);

  /* Live GPU-Transformed Clock Hands (0 CPU Cairo per second!) */
  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  int hour = now != NULL ? g_date_time_get_hour (now) : 10;
  int minute = now != NULL ? g_date_time_get_minute (now) : 9;
  int second = now != NULL ? g_date_time_get_second (now) : 0;
  double sec_deg = ((double) second / 60.0) * 360.0;
  double min_deg = (((double) minute + (double) second / 60.0) / 60.0) * 360.0;
  double hour_deg = (((double) (hour % 12) + (double) minute / 60.0) / 12.0) * 360.0;

  if (self->style == HA_ANALOG_CLOCK_DIMENSIONAL_FADE) {
    double ar = self->red_mode ? 0.85 : self->accent_r;
    double ag = self->red_mode ? 0.34 : self->accent_g;
    double ab = self->red_mode ? 0.26 : self->accent_b;
    GdkRGBA lit, shaded, sh, sec_c, cap_in;

    if (self->red_mode) {
      lit = clk_rgba (0.88, 0.36, 0.27, 0.98);
      shaded = clk_rgba (0.44, 0.14, 0.10, 0.98);
    } else if (self->dark_ink) {
      lit = clk_rgba (0.24, 0.26, 0.30, 0.98);
      shaded = clk_rgba (0.10, 0.11, 0.14, 0.98);
    } else {
      lit = clk_rgba (0.98, 0.99, 1.00, 0.98);
      shaded = clk_rgba (0.56, 0.60, 0.66, 0.98);
    }
    sh = clk_rgba (0.0, 0.0, 0.0, 0.28);
    sec_c = clk_rgba (ar, ag, ab, 0.96);
    cap_in = clk_rgba (ar, ag, ab, 0.98);

    append_gpu_faceted_hand (snapshot, cx, cy, hour_deg, rad * 0.10, rad * 0.50,
                             MAX (5.4, rad * 0.072), &lit, &shaded, &sh);
    append_gpu_faceted_hand (snapshot, cx, cy, min_deg, rad * 0.12, rad * 0.74,
                             MAX (3.8, rad * 0.052), &lit, &shaded, &sh);
    append_gpu_hand (snapshot, cx, cy, sec_deg, rad * 0.18, rad * 0.82,
                     MAX (1.6, rad * 0.016), &sec_c);
    append_gpu_circle (snapshot, cx, cy, MAX (4.0, rad * 0.056), &lit);
    append_gpu_circle (snapshot, cx, cy, MAX (2.0, rad * 0.026), &cap_in);
    return;
  }

  GdkRGBA ink, sec_c, cap_in;
  if (self->red_mode)
    ink = clk_rgba (0.85, 0.35, 0.26, 0.96);
  else if (self->style == HA_ANALOG_CLOCK_LIQUID_GLASS || !self->dark_ink)
    ink = clk_rgba (1.0, 1.0, 1.0, 0.95);
  else
    ink = clk_rgba (0.08, 0.09, 0.11, 0.95);

  if (self->style == HA_ANALOG_CLOCK_LIQUID_GLASS) {
    GdkRGBA sh = clk_rgba (0.0, 0.0, 0.0, 0.20);
    append_gpu_hand (snapshot, cx + 1.0, cy + 2.0, hour_deg, rad * 0.12, rad * 0.50,
                     MAX (3.8, rad * 0.062), &sh);
    append_gpu_hand (snapshot, cx + 1.0, cy + 2.0, min_deg, rad * 0.14, rad * 0.74,
                     MAX (2.8, rad * 0.044), &sh);
    sec_c = clk_rgba (1.0, 1.0, 1.0, 0.72);
    cap_in = clk_rgba (0.18, 0.22, 0.26, 0.55);
  } else {
    sec_c = clk_rgba (0.92, 0.36, 0.24, 0.92);
    cap_in = clk_rgba (0.95, 0.42, 0.28, 0.95);
  }

  append_gpu_hand (snapshot, cx, cy, hour_deg, rad * 0.12, rad * 0.50,
                   MAX (3.4, rad * 0.056), &ink);
  append_gpu_hand (snapshot, cx, cy, min_deg, rad * 0.14, rad * 0.74,
                   MAX (2.4, rad * 0.040), &ink);
  append_gpu_hand (snapshot, cx, cy, sec_deg, rad * 0.18, rad * 0.80,
                   MAX (1.4, rad * 0.018), &sec_c);
  append_gpu_circle (snapshot, cx, cy, MAX (3.2, rad * 0.048), &ink);
  append_gpu_circle (snapshot, cx, cy, MAX (1.4, rad * 0.020), &cap_in);
}

static void
ha_analog_clock_dispose (GObject *obj)
{
  HaAnalogClock *self = HA_ANALOG_CLOCK (obj);
  g_clear_object (&self->dial_tex);
  G_OBJECT_CLASS (ha_analog_clock_parent_class)->dispose (obj);
}

static void
ha_analog_clock_class_init (HaAnalogClockClass *klass)
{
  GObjectClass *obj_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  obj_class->dispose = ha_analog_clock_dispose;
  widget_class->snapshot = ha_analog_clock_snapshot;
}

static void
ha_analog_clock_init (HaAnalogClock *self)
{
  self->style = HA_ANALOG_CLOCK_LIQUID_GLASS;
  self->dark_ink = FALSE;
  self->red_mode = FALSE;
  self->accent_r = 0.95;
  self->accent_g = 0.42;
  self->accent_b = 0.28;
  gtk_widget_set_hexpand (GTK_WIDGET (self), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (self), TRUE);
}

GtkWidget *
ha_analog_clock_new (HaAnalogClockStyle style, gboolean dark_ink)
{
  HaAnalogClock *self = g_object_new (HA_TYPE_ANALOG_CLOCK, NULL);
  self->style = style;
  self->dark_ink = dark_ink;
  return GTK_WIDGET (self);
}

void
ha_analog_clock_set_dark_ink (GtkWidget *clock_widget, gboolean dark_ink)
{
  if (!HA_IS_ANALOG_CLOCK (clock_widget))
    return;
  HaAnalogClock *self = HA_ANALOG_CLOCK (clock_widget);
  if (self->dark_ink == !!dark_ink)
    return;
  self->dark_ink = !!dark_ink;
  gtk_widget_queue_draw (clock_widget);
}

void
ha_analog_clock_set_red_mode (GtkWidget *clock_widget, gboolean red_mode)
{
  if (!HA_IS_ANALOG_CLOCK (clock_widget))
    return;
  HaAnalogClock *self = HA_ANALOG_CLOCK (clock_widget);
  if (self->red_mode == !!red_mode)
    return;
  self->red_mode = !!red_mode;
  gtk_widget_queue_draw (clock_widget);
}

void
ha_analog_clock_set_accent_rgb (GtkWidget *clock_widget, double r, double g, double b)
{
  if (!HA_IS_ANALOG_CLOCK (clock_widget))
    return;
  HaAnalogClock *self = HA_ANALOG_CLOCK (clock_widget);
  double ar = CLAMP (r, 0.0, 1.0);
  double ag = CLAMP (g, 0.0, 1.0);
  double ab = CLAMP (b, 0.0, 1.0);
  if (fabs (self->accent_r - ar) < 1e-3 &&
      fabs (self->accent_g - ag) < 1e-3 &&
      fabs (self->accent_b - ab) < 1e-3)
    return;
  self->accent_r = ar;
  self->accent_g = ag;
  self->accent_b = ab;
  gtk_widget_queue_draw (clock_widget);
}

void
ha_analog_clock_tick (GtkWidget *clock_widget)
{
  if (HA_IS_ANALOG_CLOCK (clock_widget) && gtk_widget_get_mapped (clock_widget))
    gtk_widget_queue_draw (clock_widget);
}
