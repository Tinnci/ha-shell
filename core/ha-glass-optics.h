#pragma once

#include <glib.h>
#include <stdint.h>

typedef struct {
  const uint8_t *data;
  int            width;
  int            height;
  int            stride;
} HaGlassImageView;

typedef struct {
  float pos;
  float r;
  float g;
  float b;
  float a;
} HaGlassGradientStop;

typedef struct {
  int   width;
  int   height;
  float origin_x;
  float origin_y;
  float root_w;
  float root_h;

  float    r_tl;
  float    r_tr;
  float    r_br;
  float    r_bl;
  gboolean is_circle;

  gboolean is_pastel;
  gboolean is_liquid;
  gboolean is_active;
  gboolean is_pending;
  gboolean is_unavail;
  gboolean night_glass;
  gboolean high_contrast;

  float rim_width_px;
  float refract_px;
  float dispersion_px;
  float saturation;
  float backdrop_zoom;
  float secondary_blend;

  HaGlassGradientStop stops[3];
  int                 n_stops;

  float rim_r;
  float rim_g;
  float rim_b;
  float rim_strength;

  float bounce_r;
  float bounce_g;
  float bounce_b;
  float bounce_strength;

  float pastel_r;
  float pastel_g;
  float pastel_b;
  float pastel_a;
} HaGlassOpticsParams;

void ha_glass_sdf_and_normal (float    x,
                              float    y,
                              float    w,
                              float    h,
                              float    r_tl,
                              float    r_tr,
                              float    r_br,
                              float    r_bl,
                              gboolean is_circle,
                              float   *dist_out,
                              float   *nx_out,
                              float   *ny_out);

void ha_glass_optics_render (uint8_t                   *dst_bgra,
                             int                        dst_stride,
                             const HaGlassOpticsParams *p,
                             const HaGlassImageView    *sharp_bg,
                             const HaGlassImageView    *primary_bg,
                             const HaGlassImageView    *secondary_bg);
