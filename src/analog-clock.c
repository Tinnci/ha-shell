#include "analog-clock.h"

#include <math.h>

#define CLOCK_PI 3.14159265358979323846

typedef struct {
  HaAnalogClockStyle style;
  gboolean dark_ink;
} AnalogClockCtx;

static void
draw_hand (cairo_t *cr,
           double   cx,
           double   cy,
           double   angle_rad,
           double   back_len,
           double   fwd_len,
           double   width,
           double   r,
           double   g,
           double   b,
           double   a)
{
  double dx = sin (angle_rad);
  double dy = -cos (angle_rad);

  cairo_set_source_rgba (cr, r, g, b, a);
  cairo_set_line_width (cr, width);
  cairo_set_line_cap (cr, CAIRO_LINE_CAP_ROUND);
  cairo_move_to (cr, cx - dx * back_len, cy - dy * back_len);
  cairo_line_to (cr, cx + dx * fwd_len, cy + dy * fwd_len);
  cairo_stroke (cr);
}

static void
on_analog_clock_draw (GtkDrawingArea *area,
                      cairo_t        *cr,
                      int             w,
                      int             h,
                      gpointer        user_data)
{
  AnalogClockCtx *ctx = user_data;
  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  double cx = w * 0.5;
  double cy = h * 0.5;
  double rad = MIN (w, h) * 0.5 - 2.0;
  int hour = now != NULL ? g_date_time_get_hour (now) : 10;
  int minute = now != NULL ? g_date_time_get_minute (now) : 9;
  int second = now != NULL ? g_date_time_get_second (now) : 0;
  double sec_angle = ((double) second / 60.0) * 2.0 * CLOCK_PI;
  double min_angle = (((double) minute + (double) second / 60.0) / 60.0) * 2.0 * CLOCK_PI;
  double hour_angle = (((double) (hour % 12) + (double) minute / 60.0) / 12.0) * 2.0 * CLOCK_PI;
  double ir, ig, ib;

  (void) area;
  if (rad < 16.0)
    return;

  if (ctx->style == HA_ANALOG_CLOCK_LIQUID_GLASS) {
    ir = 1.0;
    ig = 1.0;
    ib = 1.0;
  } else if (ctx->dark_ink) {
    ir = 0.08;
    ig = 0.09;
    ib = 0.11;
  } else {
    ir = 1.0;
    ig = 1.0;
    ib = 1.0;
  }

  /* Dial face fill for Home Grid white/dark dial */
  if (ctx->style == HA_ANALOG_CLOCK_LIGHT_NUMERALS) {
    cairo_arc (cr, cx, cy, rad, 0.0, 2.0 * CLOCK_PI);
    if (ctx->dark_ink)
      cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, 0.98);
    else
      cairo_set_source_rgba (cr, 0.11, 0.12, 0.15, 0.96);
    cairo_fill_preserve (cr);
    cairo_set_source_rgba (cr, ctx->dark_ink ? 0.0 : 1.0, ctx->dark_ink ? 0.0 : 1.0,
                           ctx->dark_ink ? 0.0 : 1.0, ctx->dark_ink ? 0.08 : 0.14);
    cairo_set_line_width (cr, 1.0);
    cairo_stroke (cr);
  }

  /* Tick marks */
  if (ctx->style == HA_ANALOG_CLOCK_LIQUID_GLASS) {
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

    /* Crisp 1..12 numerals */
    cairo_select_font_face (cr, "Adwaita Sans", CAIRO_FONT_SLANT_NORMAL,
                            ctx->style == HA_ANALOG_CLOCK_BORDERLESS
                              ? CAIRO_FONT_WEIGHT_BOLD
                              : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size (cr, MAX (11.0, rad * 0.195));
    cairo_set_source_rgba (cr, ir, ig, ib, 0.92);
    for (int i = 1; i <= 12; i++) {
      char buf[4];
      cairo_text_extents_t ext;
      double ang = ((double) i / 12.0) * 2.0 * CLOCK_PI;
      double nr = rad * 0.72;
      double tx, ty;

      g_snprintf (buf, sizeof (buf), "%d", i);
      cairo_text_extents (cr, buf, &ext);
      tx = cx + sin (ang) * nr - (ext.x_bearing + ext.width * 0.5);
      ty = cy - cos (ang) * nr - (ext.y_bearing + ext.height * 0.5);
      cairo_move_to (cr, tx, ty);
      cairo_show_text (cr, buf);
    }
  }

  /* Subtle hand shadows for Liquid Glass depth */
  if (ctx->style == HA_ANALOG_CLOCK_LIQUID_GLASS) {
    draw_hand (cr, cx + 1.0, cy + 2.0, hour_angle, rad * 0.12, rad * 0.50,
               MAX (3.8, rad * 0.062), 0.0, 0.0, 0.0, 0.20);
    draw_hand (cr, cx + 1.0, cy + 2.0, min_angle, rad * 0.14, rad * 0.74,
               MAX (2.8, rad * 0.044), 0.0, 0.0, 0.0, 0.18);
  }

  /* Hour & Minute hands */
  draw_hand (cr, cx, cy, hour_angle, rad * 0.12, rad * 0.50,
             MAX (3.4, rad * 0.056), ir, ig, ib, 0.95);
  draw_hand (cr, cx, cy, min_angle, rad * 0.14, rad * 0.74,
             MAX (2.4, rad * 0.040), ir, ig, ib, 0.94);

  /* Slender second hand */
  if (ctx->style == HA_ANALOG_CLOCK_LIQUID_GLASS) {
    draw_hand (cr, cx, cy, sec_angle, rad * 0.18, rad * 0.80,
               MAX (1.4, rad * 0.018), 1.0, 1.0, 1.0, 0.70);
  } else {
    draw_hand (cr, cx, cy, sec_angle, rad * 0.18, rad * 0.82,
               MAX (1.3, rad * 0.016), 0.92, 0.36, 0.24, 0.92);
  }

  /* Crisp center arbor cap */
  cairo_arc (cr, cx, cy, MAX (3.2, rad * 0.048), 0.0, 2.0 * CLOCK_PI);
  cairo_set_source_rgba (cr, ir, ig, ib, 0.96);
  cairo_fill (cr);

  cairo_arc (cr, cx, cy, MAX (1.4, rad * 0.020), 0.0, 2.0 * CLOCK_PI);
  if (ctx->style == HA_ANALOG_CLOCK_LIQUID_GLASS)
    cairo_set_source_rgba (cr, 0.18, 0.22, 0.26, 0.55);
  else
    cairo_set_source_rgba (cr, 0.95, 0.42, 0.28, 0.95);
  cairo_fill (cr);
}

static void
on_clock_destroy (gpointer data)
{
  g_free (data);
}

GtkWidget *
ha_analog_clock_new (HaAnalogClockStyle style, gboolean dark_ink)
{
  GtkWidget *area = gtk_drawing_area_new ();
  AnalogClockCtx *ctx = g_new0 (AnalogClockCtx, 1);

  ctx->style = style;
  ctx->dark_ink = dark_ink;
  gtk_widget_set_hexpand (area, TRUE);
  gtk_widget_set_vexpand (area, TRUE);
  g_object_set_data_full (G_OBJECT (area), "ha-analog-clock-ctx", ctx, on_clock_destroy);
  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (area), on_analog_clock_draw, ctx, NULL);
  return area;
}

void
ha_analog_clock_set_dark_ink (GtkWidget *clock_widget, gboolean dark_ink)
{
  AnalogClockCtx *ctx;

  if (!GTK_IS_WIDGET (clock_widget))
    return;
  ctx = g_object_get_data (G_OBJECT (clock_widget), "ha-analog-clock-ctx");
  if (ctx == NULL || ctx->dark_ink == !!dark_ink)
    return;
  ctx->dark_ink = !!dark_ink;
  gtk_widget_queue_draw (clock_widget);
}

void
ha_analog_clock_tick (GtkWidget *clock_widget)
{
  if (GTK_IS_WIDGET (clock_widget))
    gtk_widget_queue_draw (clock_widget);
}
