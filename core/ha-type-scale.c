#include "ha-type-scale.h"

#include <math.h>
#include <string.h>

void
ha_type_scale_compute_tile (HaTileClass    cls,
                            double         cell_w,
                            double         cell_h,
                            HaTileMetrics *out)
{
  double min_side = MIN (MAX (80.0, cell_w), MAX (80.0, cell_h));

  g_return_if_fail (out != NULL);
  memset (out, 0, sizeof (*out));
  out->unit_ratio = 0.58;

  switch (cls) {
  case HA_TILE_1X1_COMPACT:
    out->icon_px = (int) lround (CLAMP (min_side * 0.24, 30.0, 38.0));
    out->hero_numeral_pt = CLAMP (min_side * 0.28, 34.0, 48.0);
    out->title_pt = CLAMP (min_side * 0.11, 14.0, 17.0);
    out->subtitle_pt = CLAMP (min_side * 0.085, 11.0, 14.0);
    out->pad_h = 14;
    out->pad_v = 12;
    out->icon_to_title_gap = 4;
    break;

  case HA_TILE_2X1_WIDE:
    out->icon_px = (int) lround (CLAMP (min_side * 0.28, 34.0, 46.0));
    out->hero_numeral_pt = CLAMP (min_side * 0.34, 42.0, 62.0);
    out->title_pt = CLAMP (min_side * 0.13, 16.0, 20.0);
    out->subtitle_pt = CLAMP (min_side * 0.10, 13.0, 16.0);
    out->pad_h = 18;
    out->pad_v = 14;
    out->icon_to_title_gap = 6;
    break;

  case HA_TILE_2X2_HERO:
    out->icon_px = (int) lround (CLAMP (min_side * 0.14, 48.0, 68.0));
    out->hero_numeral_pt = CLAMP (min_side * 0.28, 86.0, 128.0);
    out->unit_ratio = 0.54;
    out->title_pt = CLAMP (min_side * 0.044, 16.0, 22.0);
    out->subtitle_pt = CLAMP (min_side * 0.035, 13.0, 16.0);
    out->pad_h = 20;
    out->pad_v = 18;
    out->icon_to_title_gap = 8;
    break;

  case HA_TILE_1X1_STANDARD:
  default:
    out->icon_px = (int) lround (CLAMP (min_side * 0.25, 38.0, 52.0));
    out->hero_numeral_pt = CLAMP (min_side * 0.27, 46.0, 64.0);
    out->title_pt = CLAMP (min_side * 0.095, 15.0, 18.0);
    out->subtitle_pt = CLAMP (min_side * 0.075, 12.0, 15.0);
    out->pad_h = 16;
    out->pad_v = 14;
    out->icon_to_title_gap = 6;
    break;
  }
}

static gboolean
has_numeric_lead (const char *s, gsize prefix_len)
{
  if (s == NULL || prefix_len == 0)
    return FALSE;

  for (gsize i = 0; i < prefix_len; i++) {
    unsigned char c = (unsigned char) s[i];
    if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.')
      return TRUE;
  }
  return g_str_has_prefix (s, "--");
}

char *
ha_type_format_metric_markup (const char *raw_value,
                              int         unit_scale_pct,
                              int         unit_rise_units)
{
  static const char *const SUFFIXES[] = { "°C", "°F", "°", "%" };
  const char *src = (raw_value != NULL && *raw_value != '\0') ? raw_value : "--";
  gsize slen = strlen (src);
  int pct = CLAMP (unit_scale_pct, 35, 95);

  for (guint i = 0; i < G_N_ELEMENTS (SUFFIXES); i++) {
    gsize ulen = strlen (SUFFIXES[i]);
    if (slen > ulen && strcmp (src + slen - ulen, SUFFIXES[i]) == 0) {
      gsize plen = slen - ulen;
      if (has_numeric_lead (src, plen)) {
        g_autofree char *prefix_raw = g_strndup (src, plen);
        g_autofree char *prefix_esc = g_markup_escape_text (prefix_raw, -1);
        g_autofree char *unit_esc = g_markup_escape_text (SUFFIXES[i], -1);

        if (unit_rise_units != 0) {
          return g_strdup_printf ("%s<span size='%d%%' weight='500' rise='%d' letter_spacing='-512'>%s</span>",
                                  prefix_esc, pct, unit_rise_units, unit_esc);
        }
        return g_strdup_printf ("%s<span size='%d%%' weight='500' letter_spacing='-512'>%s</span>",
                                prefix_esc, pct, unit_esc);
      }
    }
  }

  return g_markup_escape_text (src, -1);
}
