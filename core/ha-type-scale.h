#pragma once

#include <glib.h>

typedef enum {
  HA_TILE_1X1_COMPACT = 0,
  HA_TILE_1X1_STANDARD,
  HA_TILE_2X1_WIDE,
  HA_TILE_2X2_HERO,
} HaTileClass;

typedef struct {
  int icon_px;
  double hero_numeral_pt;
  double unit_ratio;
  double title_pt;
  double subtitle_pt;
  int pad_h;
  int pad_v;
  int icon_to_title_gap;
} HaTileMetrics;

/* OpenType variable-font axis configurations for Roboto Flex */
#define HA_VAR_PHOTO_CLOCK    "wght=660,wdth=72,opsz=144,GRAD=0"
#define HA_VAR_STACKED_CLOCK  "wght=740,wdth=84,opsz=144,GRAD=15"
#define HA_VAR_THERMO_HERO    "wght=320,wdth=96,opsz=112,GRAD=25"
#define HA_VAR_CLOCK_NUMERAL  "wght=640,wdth=88,opsz=36,GRAD=10"
#define HA_VAR_CALENDAR_DAY   "wght=540,wdth=94,opsz=20,GRAD=0"
#define HA_VAR_CALENDAR_TODAY "wght=740,wdth=94,opsz=20,GRAD=10"
#define HA_VAR_UI_HEAD        "wght=700,opsz=20"
#define HA_VAR_UI_SUB         "wght=600,opsz=14"

void ha_type_scale_compute_tile (HaTileClass    cls,
                                 double         cell_w,
                                 double         cell_h,
                                 HaTileMetrics *out);

/* Escapes raw_value and scales/lifts trailing units (°C, °F, °, %) via Pango markup */
char *ha_type_format_metric_markup (const char *raw_value,
                                    int         unit_scale_pct,
                                    int         unit_rise_units);
