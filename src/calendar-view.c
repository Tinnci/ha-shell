#include "calendar-view.h"

#include "glass-card.h"
#include "ha-i18n.h"
#include "ha-type-scale.h"

#include <math.h>

#define HA_TYPE_CALENDAR_WIDGET (ha_calendar_widget_get_type ())
G_DECLARE_FINAL_TYPE (HaCalendarWidget, ha_calendar_widget, HA, CALENDAR_WIDGET, GtkWidget)

struct _HaCalendarWidget {
  GtkWidget parent_instance;
  gboolean dark_mode;
  gboolean red_mode;
  double accent_r;
  double accent_g;
  double accent_b;

  GdkTexture *cached_tex;
  int cached_w;
  int cached_h;
  int cached_year;
  int cached_month;
  int cached_today;
  gboolean cached_dark;
  gboolean cached_red;
  gboolean cached_zh;
  int cached_acc_key;
};

G_DEFINE_TYPE (HaCalendarWidget, ha_calendar_widget, GTK_TYPE_WIDGET)

static void
draw_pango_text (cairo_t    *cr,
                 double      x,
                 double      y,
                 gboolean    centered,
                 const char *family,
                 double      font_px,
                 const char *variations,
                 const char *txt)
{
  PangoLayout *layout = pango_cairo_create_layout (cr);
  PangoFontDescription *desc = pango_font_description_new ();
  PangoAttrList *attrs = pango_attr_list_new ();
  PangoRectangle ink = {0};

  pango_font_description_set_family (desc, family);
  pango_font_description_set_absolute_size (desc, font_px * PANGO_SCALE);
  if (variations != NULL && *variations != '\0')
    pango_font_description_set_variations (desc, variations);
  pango_layout_set_font_description (layout, desc);
  pango_attr_list_insert (attrs, pango_attr_font_features_new ("tnum=1"));
  pango_layout_set_attributes (layout, attrs);
  pango_layout_set_text (layout, txt, -1);
  pango_layout_get_pixel_extents (layout, &ink, NULL);

  if (centered) {
    cairo_move_to (cr,
                   x - ((double) ink.x + (double) ink.width * 0.5),
                   y - ((double) ink.y + (double) ink.height * 0.5));
  } else {
    cairo_move_to (cr, x, y);
  }
  pango_cairo_show_layout (cr, layout);
  pango_attr_list_unref (attrs);
  pango_font_description_free (desc);
  g_object_unref (layout);
}

static int
days_in_month (int year, int month)
{
  static const int MDAYS[13] = { 0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
  gboolean leap;

  if (month < 1 || month > 12)
    return 30;
  if (month != 2)
    return MDAYS[month];
  leap = ((year % 4 == 0) && (year % 100 != 0)) || (year % 400 == 0);
  return leap ? 29 : 28;
}

static GdkTexture *
bake_calendar_texture (HaCalendarWidget *self,
                       int               w,
                       int               h,
                       int               year,
                       int               month,
                       int               today,
                       gboolean          zh)
{
  cairo_surface_t *surf = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, w, h);
  cairo_t *cr = cairo_create (surf);
  g_autoptr (GDateTime) first = g_date_time_new_local (year, month, 1, 12, 0, 0);
  int first_dow = first != NULL ? CLAMP (g_date_time_get_day_of_week (first), 1, 7) : 1;
  int dim = days_in_month (year, month);
  int prev_dim = days_in_month (month == 1 ? year - 1 : year, month == 1 ? 12 : month - 1);
  double pad_x = 8.0;
  double header_h = 38.0;
  double wd_h = 26.0;
  double grid_w = (double) w - pad_x * 2.0;
  double grid_h = (double) h - header_h - wd_h - 6.0;
  double cell_w, cell_h;
  double fg_r, fg_g, fg_b, acc_r, acc_g, acc_b;

  if (self->red_mode) {
    fg_r = 0.88; fg_g = 0.36; fg_b = 0.27;
    acc_r = 0.78; acc_g = 0.24; acc_b = 0.18;
  } else if (self->dark_mode) {
    fg_r = 0.96; fg_g = 0.98; fg_b = 1.00;
    acc_r = self->accent_r; acc_g = self->accent_g; acc_b = self->accent_b;
  } else {
    fg_r = 0.08; fg_g = 0.10; fg_b = 0.13;
    acc_r = self->accent_r; acc_g = self->accent_g; acc_b = self->accent_b;
  }

  /* Month & Year title */
  {
    g_autofree char *title = zh
      ? g_strdup_printf ("%d年%d月", year, month)
      : (first != NULL ? g_date_time_format (first, "%B %Y") : g_strdup_printf ("%d-%02d", year, month));
    cairo_set_source_rgba (cr, acc_r, acc_g, acc_b, 0.96);
    draw_pango_text (cr, pad_x, 4.0, FALSE,
                     "Adwaita Sans, Noto Sans CJK SC",
                     CLAMP (h * 0.072, 13.0, 20.0),
                     HA_VAR_UI_HEAD,
                     title);
  }

  cell_w = grid_w / 7.0;
  cell_h = grid_h / 6.0;

  /* 7-column weekday row (Monday-first) */
  for (int col = 0; col < 7; col++) {
    static const char *const WD_ZH[7] = { "一", "二", "三", "四", "五", "六", "日" };
    static const char *const WD_EN[7] = { "M", "T", "W", "T", "F", "S", "S" };
    gboolean weekend = (col >= 5);
    cairo_set_source_rgba (cr, fg_r, fg_g, fg_b, weekend ? 0.42 : 0.62);
    draw_pango_text (cr,
                     pad_x + cell_w * (col + 0.5),
                     header_h + wd_h * 0.5,
                     TRUE,
                     "Adwaita Sans, Noto Sans CJK SC",
                     CLAMP (cell_h * 0.34, 10.0, 14.0),
                     HA_VAR_UI_SUB,
                     zh ? WD_ZH[col] : WD_EN[col]);
  }

  /* 6x7 Day cells */
  for (int slot = 0; slot < 42; slot++) {
    int row = slot / 7;
    int col = slot % 7;
    int day_num = slot - (first_dow - 1) + 1;
    gboolean in_month = (day_num >= 1 && day_num <= dim);
    gboolean is_today = in_month && (day_num == today);
    gboolean weekend = (col >= 5);
    int display_num = day_num;
    double cx = pad_x + cell_w * (col + 0.5);
    double cy = header_h + wd_h + cell_h * (row + 0.5);
    const char *vars = HA_VAR_CALENDAR_DAY;
    char buf[8];

    if (day_num < 1)
      display_num = prev_dim + day_num;
    else if (day_num > dim)
      display_num = day_num - dim;

    if (is_today) {
      double pw = MIN (cell_w - 4.0, cell_h - 4.0);
      double ph = pw;
      ha_cairo_smooth_rounded_rect (cr, cx - pw * 0.5, cy - ph * 0.5, pw, ph, pw * 0.34);
      cairo_set_source_rgba (cr, acc_r, acc_g, acc_b, 0.96);
      cairo_fill (cr);
      vars = HA_VAR_CALENDAR_TODAY;
      cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, 0.98);
    } else if (!in_month) {
      cairo_set_source_rgba (cr, fg_r, fg_g, fg_b, 0.24);
    } else {
      cairo_set_source_rgba (cr, fg_r, fg_g, fg_b, weekend ? 0.58 : 0.92);
    }

    g_snprintf (buf, sizeof (buf), "%d", display_num);
    draw_pango_text (cr,
                     cx,
                     cy,
                     TRUE,
                     "Roboto Flex",
                     CLAMP (MIN (cell_w, cell_h) * 0.44, 12.0, 18.0),
                     vars,
                     buf);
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
ha_calendar_widget_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  HaCalendarWidget *self = HA_CALENDAR_WIDGET (widget);
  int w = gtk_widget_get_width (widget);
  int h = gtk_widget_get_height (widget);

  if (w < 80 || h < 80)
    return;

  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  gboolean zh = ha_i18n_language_is_zh ();
  int year = now != NULL ? g_date_time_get_year (now) : 2026;
  int month = now != NULL ? g_date_time_get_month (now) : 11;
  int today = now != NULL ? g_date_time_get_day_of_month (now) : 27;
  int acc_key = ((int) lround (self->accent_r * 255.0) << 16) |
                ((int) lround (self->accent_g * 255.0) << 8) |
                (int) lround (self->accent_b * 255.0);
  graphene_rect_t rect = GRAPHENE_RECT_INIT (0.0f, 0.0f, (float) w, (float) h);

  if (self->cached_tex != NULL &&
      self->cached_w == w &&
      self->cached_h == h &&
      self->cached_year == year &&
      self->cached_month == month &&
      self->cached_today == today &&
      self->cached_dark == self->dark_mode &&
      self->cached_red == self->red_mode &&
      self->cached_zh == zh &&
      self->cached_acc_key == acc_key) {
    gtk_snapshot_append_texture (snapshot, self->cached_tex, &rect);
    return;
  }

  g_clear_object (&self->cached_tex);
  self->cached_tex = bake_calendar_texture (self, w, h, year, month, today, zh);
  self->cached_w = w;
  self->cached_h = h;
  self->cached_year = year;
  self->cached_month = month;
  self->cached_today = today;
  self->cached_dark = self->dark_mode;
  self->cached_red = self->red_mode;
  self->cached_zh = zh;
  self->cached_acc_key = acc_key;

  if (self->cached_tex != NULL)
    gtk_snapshot_append_texture (snapshot, self->cached_tex, &rect);
}

static void
ha_calendar_widget_dispose (GObject *obj)
{
  HaCalendarWidget *self = HA_CALENDAR_WIDGET (obj);
  g_clear_object (&self->cached_tex);
  G_OBJECT_CLASS (ha_calendar_widget_parent_class)->dispose (obj);
}

static void
ha_calendar_widget_class_init (HaCalendarWidgetClass *klass)
{
  GObjectClass *obj_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  obj_class->dispose = ha_calendar_widget_dispose;
  widget_class->snapshot = ha_calendar_widget_snapshot;
}

static void
ha_calendar_widget_init (HaCalendarWidget *self)
{
  self->dark_mode = TRUE;
  self->red_mode = FALSE;
  self->accent_r = 0.95;
  self->accent_g = 0.45;
  self->accent_b = 0.26;
  gtk_widget_set_hexpand (GTK_WIDGET (self), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (self), TRUE);
}

GtkWidget *
ha_calendar_view_new (void)
{
  return g_object_new (HA_TYPE_CALENDAR_WIDGET, NULL);
}

void
ha_calendar_view_set_palette (GtkWidget *cal,
                              gboolean   dark_mode,
                              gboolean   red_mode,
                              double     accent_r,
                              double     accent_g,
                              double     accent_b)
{
  if (!HA_IS_CALENDAR_WIDGET (cal))
    return;
  HaCalendarWidget *self = HA_CALENDAR_WIDGET (cal);
  gboolean nd = !!dark_mode;
  gboolean nr = !!red_mode;
  double ar = CLAMP (accent_r, 0.0, 1.0);
  double ag = CLAMP (accent_g, 0.0, 1.0);
  double ab = CLAMP (accent_b, 0.0, 1.0);

  if (self->dark_mode == nd && self->red_mode == nr &&
      fabs (self->accent_r - ar) < 1e-3 &&
      fabs (self->accent_g - ag) < 1e-3 &&
      fabs (self->accent_b - ab) < 1e-3)
    return;

  self->dark_mode = nd;
  self->red_mode = nr;
  self->accent_r = ar;
  self->accent_g = ag;
  self->accent_b = ab;
  gtk_widget_queue_draw (cal);
}

void
ha_calendar_view_refresh (GtkWidget *cal)
{
  if (!HA_IS_CALENDAR_WIDGET (cal))
    return;
  HaCalendarWidget *self = HA_CALENDAR_WIDGET (cal);
  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  int year = now != NULL ? g_date_time_get_year (now) : 2026;
  int month = now != NULL ? g_date_time_get_month (now) : 11;
  int today = now != NULL ? g_date_time_get_day_of_month (now) : 27;

  if (self->cached_tex != NULL &&
      self->cached_year == year &&
      self->cached_month == month &&
      self->cached_today == today)
    return;

  gtk_widget_queue_draw (cal);
}
