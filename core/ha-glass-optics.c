#include "ha-glass-optics.h"

#include <math.h>
#include <string.h>

static inline float
safe_f (float v, float fallback)
{
  return isfinite (v) ? v : fallback;
}

static inline float
clampf (float v, float lo, float hi)
{
  if (!isfinite (v))
    return lo;
  return v < lo ? lo : (v > hi ? hi : v);
}

static inline float
ign_dither (float x, float y)
{
  float dot = 0.06711056f * x + 0.00583715f * y;
  float frac1 = dot - floorf (dot);
  float prod = 52.9829189f * frac1;
  return (prod - floorf (prod)) - 0.5f;
}

static inline float
lerpf (float a, float b, float t)
{
  return a + (b - a) * t;
}

static void
clamp_radii_pair (float *a, float *b, float edge_len)
{
  float sum = *a + *b;
  if (sum > edge_len * 0.96f && sum > 0.0f) {
    float k = (edge_len * 0.96f) / sum;
    *a *= k;
    *b *= k;
  }
}

static void
clamp_corners (float  w,
               float  h,
               float *r_tl,
               float *r_tr,
               float *r_br,
               float *r_bl)
{
  *r_tl = fmaxf (0.0f, *r_tl);
  *r_tr = fmaxf (0.0f, *r_tr);
  *r_br = fmaxf (0.0f, *r_br);
  *r_bl = fmaxf (0.0f, *r_bl);
  clamp_radii_pair (r_tl, r_tr, w);
  clamp_radii_pair (r_bl, r_br, w);
  clamp_radii_pair (r_tl, r_bl, h);
  clamp_radii_pair (r_tr, r_br, h);
}

/**
 * Compute continuous L2.4 superellipse signed distance and outward unit normal.
 */
void
ha_glass_sdf_and_normal (float    x,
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
                         float   *ny_out)
{
  float cx = w * 0.5f;
  float cy = h * 0.5f;
  float lx = x - cx;
  float ly = y - cy;

  if (is_circle) {
    float rad = fmaxf (2.0f, fminf (w, h) * 0.5f - 0.5f);
    float len = hypotf (lx, ly);
    if (dist_out != NULL)
      *dist_out = len - rad;
    if (nx_out != NULL && ny_out != NULL) {
      if (len > 1e-5f) {
        *nx_out = lx / len;
        *ny_out = ly / len;
      } else {
        *nx_out = 0.0f;
        *ny_out = -1.0f;
      }
    }
    return;
  }

  float tl = r_tl, tr = r_tr, br = r_br, bl = r_bl;
  clamp_corners (w, h, &tl, &tr, &br, &bl);

  float hx = fmaxf (1.0f, cx - 0.5f);
  float hy = fmaxf (1.0f, cy - 0.5f);
  float r = (lx < 0.0f) ? ((ly < 0.0f) ? tl : bl) : ((ly < 0.0f) ? tr : br);
  r = fminf (r, fminf (hx, hy));

  float qx = fabsf (lx) - (hx - r);
  float qy = fabsf (ly) - (hy - r);

  if (qx > 0.0f && qy > 0.0f && r > 0.5f) {
    const float e = 2.4f;
    const float inv_e = 1.0f / 2.4f;
    float px = powf (qx, e);
    float py = powf (qy, e);
    float len = powf (px + py, inv_e);

    if (dist_out != NULL)
      *dist_out = len - r;

    if (nx_out != NULL && ny_out != NULL) {
      float gx = copysignf (powf (qx, e - 1.0f), lx);
      float gy = copysignf (powf (qy, e - 1.0f), ly);
      float gn = hypotf (gx, gy);
      if (gn > 1e-6f) {
        *nx_out = gx / gn;
        *ny_out = gy / gn;
      } else {
        *nx_out = 0.0f;
        *ny_out = copysignf (1.0f, ly);
      }
    }
    return;
  }

  if (dist_out != NULL)
    *dist_out = fmaxf (qx, qy) - r;

  if (nx_out != NULL && ny_out != NULL) {
    if (qx > qy) {
      *nx_out = copysignf (1.0f, lx);
      *ny_out = 0.0f;
    } else {
      *nx_out = 0.0f;
      *ny_out = copysignf (1.0f, ly);
    }
  }
}

static inline void
sample_view_bilinear (const HaGlassImageView *view,
                      float                   u,
                      float                   v,
                      float                  *r_out,
                      float                  *g_out,
                      float                  *b_out)
{
  if (view == NULL || view->data == NULL || view->width <= 0 || view->height <= 0) {
    *r_out = 0.08f;
    *g_out = 0.13f;
    *b_out = 0.20f;
    return;
  }

  float fx = clampf (u, 0.0f, 1.0f) * (float) view->width - 0.5f;
  float fy = clampf (v, 0.0f, 1.0f) * (float) view->height - 0.5f;
  fx = clampf (fx, 0.0f, (float) (view->width - 1));
  fy = clampf (fy, 0.0f, (float) (view->height - 1));

  int x0 = (int) fx;
  int y0 = (int) fy;
  int x1 = (x0 + 1 < view->width) ? x0 + 1 : x0;
  int y1 = (y0 + 1 < view->height) ? y0 + 1 : y0;
  float tx = fx - (float) x0;
  float ty = fy - (float) y0;

  const uint32_t *row0 = (const uint32_t *) (const void *) (view->data + (size_t) y0 * (size_t) view->stride);
  const uint32_t *row1 = (const uint32_t *) (const void *) (view->data + (size_t) y1 * (size_t) view->stride);

  uint32_t p00 = row0[x0];
  uint32_t p10 = row0[x1];
  uint32_t p01 = row1[x0];
  uint32_t p11 = row1[x1];

  const float inv255 = 1.0f / 255.0f;
  float w00 = (1.0f - tx) * (1.0f - ty) * inv255;
  float w10 = tx * (1.0f - ty) * inv255;
  float w01 = (1.0f - tx) * ty * inv255;
  float w11 = tx * ty * inv255;

  *r_out = (float) ((p00 >> 16) & 0xff) * w00 +
           (float) ((p10 >> 16) & 0xff) * w10 +
           (float) ((p01 >> 16) & 0xff) * w01 +
           (float) ((p11 >> 16) & 0xff) * w11;
  *g_out = (float) ((p00 >> 8) & 0xff) * w00 +
           (float) ((p10 >> 8) & 0xff) * w10 +
           (float) ((p01 >> 8) & 0xff) * w01 +
           (float) ((p11 >> 8) & 0xff) * w11;
  *b_out = (float) (p00 & 0xff) * w00 +
           (float) (p10 & 0xff) * w10 +
           (float) (p01 & 0xff) * w01 +
           (float) (p11 & 0xff) * w11;
}

static inline void
apply_saturation (float sat, float *r, float *g, float *b)
{
  if (fabsf (sat - 1.0f) < 1e-3f)
    return;
  float lum = 0.2126f * (*r) + 0.7152f * (*g) + 0.0722f * (*b);
  *r = clampf (lum + (*r - lum) * sat, 0.0f, 1.0f);
  *g = clampf (lum + (*g - lum) * sat, 0.0f, 1.0f);
  *b = clampf (lum + (*b - lum) * sat, 0.0f, 1.0f);
}

static inline void
eval_gradient (const HaGlassOpticsParams *p,
               float                      grad_t,
               float                     *r_out,
               float                     *g_out,
               float                     *b_out,
               float                     *a_out)
{
  if (p->n_stops <= 0) {
    *r_out = 0.0f;
    *g_out = 0.0f;
    *b_out = 0.0f;
    *a_out = 0.0f;
    return;
  }
  if (p->n_stops == 1 || grad_t <= p->stops[0].pos) {
    *r_out = p->stops[0].r;
    *g_out = p->stops[0].g;
    *b_out = p->stops[0].b;
    *a_out = p->stops[0].a;
    return;
  }

  int last = MIN (p->n_stops - 1, 2);
  if (grad_t >= p->stops[last].pos) {
    *r_out = p->stops[last].r;
    *g_out = p->stops[last].g;
    *b_out = p->stops[last].b;
    *a_out = p->stops[last].a;
    return;
  }

  int i0 = 0;
  int i1 = 1;
  if (last == 2 && grad_t > p->stops[1].pos) {
    i0 = 1;
    i1 = 2;
  }
  float span = fmaxf (1e-4f, p->stops[i1].pos - p->stops[i0].pos);
  float f = clampf ((grad_t - p->stops[i0].pos) / span, 0.0f, 1.0f);
  *r_out = lerpf (p->stops[i0].r, p->stops[i1].r, f);
  *g_out = lerpf (p->stops[i0].g, p->stops[i1].g, f);
  *b_out = lerpf (p->stops[i0].b, p->stops[i1].b, f);
  *a_out = lerpf (p->stops[i0].a, p->stops[i1].a, f);
}

static inline void
pack_bgra_premul (uint8_t *dst_px, float r, float g, float b, float a)
{
  float ca = clampf (a, 0.0f, 1.0f);
  uint8_t a8 = (uint8_t) (ca * 255.0f + 0.5f);
  float fa = (float) a8;
  uint8_t r8 = (uint8_t) clampf (r * fa + 0.5f, 0.0f, fa);
  uint8_t g8 = (uint8_t) clampf (g * fa + 0.5f, 0.0f, fa);
  uint8_t b8 = (uint8_t) clampf (b * fa + 0.5f, 0.0f, fa);

  dst_px[0] = b8;
  dst_px[1] = g8;
  dst_px[2] = r8;
  dst_px[3] = a8;
}

static inline void
sample_frosted_mix (const HaGlassImageView *primary_bg,
                    const HaGlassImageView *secondary_bg,
                    float                   sec_blend,
                    float                   u,
                    float                   v,
                    float                  *r_out,
                    float                  *g_out,
                    float                  *b_out)
{
  float r0 = 0.08f, g0 = 0.13f, b0 = 0.20f;
  sample_view_bilinear (primary_bg, u, v, &r0, &g0, &b0);
  if (secondary_bg != NULL && sec_blend > 0.005f) {
    float r1 = r0, g1 = g0, b1 = b0;
    sample_view_bilinear (secondary_bg, u, v, &r1, &g1, &b1);
    r0 = lerpf (r0, r1, sec_blend);
    g0 = lerpf (g0, g1, sec_blend);
    b0 = lerpf (b0, b1, sec_blend);
  }
  *r_out = r0;
  *g_out = g0;
  *b_out = b0;
}

void
ha_glass_optics_render (uint8_t                   *dst_bgra,
                        int                        dst_stride,
                        const HaGlassOpticsParams *p,
                        const HaGlassImageView    *sharp_bg,
                        const HaGlassImageView    *primary_bg,
                        const HaGlassImageView    *secondary_bg)
{
  if (dst_bgra == NULL || p == NULL || p->width <= 0 || p->height <= 0 || dst_stride < p->width * 4)
    return;

  float w = (float) p->width;
  float h = (float) p->height;
  float ox = safe_f (p->origin_x, 0.0f);
  float oy = safe_f (p->origin_y, 0.0f);
  float tl = safe_f (p->r_tl, 0.0f);
  float tr = safe_f (p->r_tr, 0.0f);
  float br = safe_f (p->r_br, 0.0f);
  float bl = safe_f (p->r_bl, 0.0f);
  clamp_corners (w, h, &tl, &tr, &br, &bl);

  float rim_w = fmaxf (2.0f, (isfinite (p->rim_width_px) && p->rim_width_px > 0.0f) ? p->rim_width_px : 11.0f);
  float rim_margin = rim_w + 2.0f;
  float zoom = (isfinite (p->backdrop_zoom) && p->backdrop_zoom > 0.1f) ? p->backdrop_zoom : 1.0f;
  float root_w = (isfinite (p->root_w) && p->root_w > 1.0f) ? p->root_w : w;
  float root_h = (isfinite (p->root_h) && p->root_h > 1.0f) ? p->root_h : h;
  float rw = root_w * zoom;
  float rh = root_h * zoom;
  float inv_rw = 1.0f / rw;
  float inv_rh = 1.0f / rh;
  float sec_blend = clampf (p->secondary_blend, 0.0f, 1.0f);
  float sat = (isfinite (p->saturation) && p->saturation > 0.0f) ? p->saturation : 1.0f;
  float refract_px = safe_f (p->refract_px, 0.0f);
  float dispersion_px = safe_f (p->dispersion_px, 0.0f);

  /* Match GTK gradient direction (0, 0) -> (0.75 * w, h) */
  float gx_vec = 0.75f * w;
  float gy_vec = h;
  float g_denom = gx_vec * gx_vec + gy_vec * gy_vec;
  float inv_g_denom = g_denom > 1e-4f ? 1.0f / g_denom : 0.0f;

  /* Key light from top-left (-128 deg), soft bounce at bottom-right (+52 deg) */
  const float l1x = -0.62f;
  const float l1y = -0.78f;
  const float l2x = 0.62f;
  const float l2y = 0.78f;

  float cr_tl = tl + rim_margin;
  float cr_tr = tr + rim_margin;
  float cr_br = br + rim_margin;
  float cr_bl = bl + rim_margin;

  for (int yi = 0; yi < p->height; yi++) {
    uint8_t *dst_row = dst_bgra + (size_t) yi * (size_t) dst_stride;
    float y = (float) yi + 0.5f;
    gboolean y_edge = (y < rim_margin || y > h - rim_margin);
    float v_base = (oy + y) * inv_rh;

    for (int xi = 0; xi < p->width; xi++) {
      uint8_t *dst_px = dst_row + (size_t) xi * 4;
      float x = (float) xi + 0.5f;

      /* Fast flat-interior short-circuit: skips SDF math and edge optics for ~80% of pixels */
      gboolean in_corner_box = FALSE;
      if (!y_edge && x >= rim_margin && x <= w - rim_margin) {
        if (!p->is_circle) {
          if ((x < cr_tl && y < cr_tl) ||
              (x > w - cr_tr && y < cr_tr) ||
              (x > w - cr_br && y > h - cr_br) ||
              (x < cr_bl && y > h - cr_bl)) {
            in_corner_box = TRUE;
          }
        } else {
          float rad = fmaxf (2.0f, fminf (w, h) * 0.5f - 0.5f);
          float dx_c = x - w * 0.5f;
          float dy_c = y - h * 0.5f;
          float safe_r = rad - rim_margin;
          if (safe_r <= 0.0f || (dx_c * dx_c + dy_c * dy_c) > safe_r * safe_r)
            in_corner_box = TRUE;
        }
      } else {
        in_corner_box = TRUE;
      }

      if (!in_corner_box) {
        if (p->is_pastel) {
          pack_bgra_premul (dst_px, p->pastel_r, p->pastel_g, p->pastel_b, p->pastel_a);
          continue;
        }

        float u_base = (ox + x) * inv_rw;
        float r, g, b;
        sample_frosted_mix (primary_bg, secondary_bg, sec_blend, u_base, v_base, &r, &g, &b);
        apply_saturation (sat, &r, &g, &b);

        float grad_t = clampf ((x * gx_vec + y * gy_vec) * inv_g_denom, 0.0f, 1.0f);
        float wr, wg, wb, wa;
        float grain = ign_dither (x, y) * (2.4f / 255.0f);
        eval_gradient (p, grad_t, &wr, &wg, &wb, &wa);
        r = clampf (lerpf (r, wr, wa) + grain, 0.0f, 1.0f);
        g = clampf (lerpf (g, wg, wa) + grain, 0.0f, 1.0f);
        b = clampf (lerpf (b, wb, wa) + grain, 0.0f, 1.0f);
        pack_bgra_premul (dst_px, r, g, b, 1.0f);
        continue;
      }

      float d = 0.0f, nx = 0.0f, ny = 0.0f;
      ha_glass_sdf_and_normal (x, y, w, h, tl, tr, br, bl, p->is_circle, &d, &nx, &ny);

      float cov = clampf (0.5f - d / 1.15f, 0.0f, 1.0f);
      if (cov <= 0.002f) {
        dst_px[0] = 0;
        dst_px[1] = 0;
        dst_px[2] = 0;
        dst_px[3] = 0;
        continue;
      }

      /* Pastel tile path: smooth superellipse coverage + delicate continuous specular edge */
      if (p->is_pastel) {
        float outer_band = expf (-powf ((d + 0.70f) / 0.85f, 2.0f));
        float dot1 = fmaxf (0.0f, nx * l1x + ny * l1y);
        float rim_a = outer_band * (0.28f + 0.72f * powf (dot1, 1.6f)) * p->rim_strength;
        float r = clampf (lerpf (p->pastel_r, p->rim_r, rim_a), 0.0f, 1.0f);
        float g = clampf (lerpf (p->pastel_g, p->rim_g, rim_a), 0.0f, 1.0f);
        float b = clampf (lerpf (p->pastel_b, p->rim_b, rim_a), 0.0f, 1.0f);
        pack_bgra_premul (dst_px, r, g, b, p->pastel_a * cov);
        continue;
      }

      /* 3D plano-convex meniscus heightfield + Snell refraction + Abbe dispersion */
      float t = clampf (1.0f + d / rim_w, 0.0f, 1.0f);
      float z = sqrtf (fmaxf (0.0f, 1.0f - t * t));
      float curve = t * t * (3.0f - 2.0f * t);
      float bend = clampf ((1.0f - z) * t * 1.15f, 0.0f, 1.0f);

      float base_disp = -bend * refract_px;
      float disp = bend * dispersion_px;

      float dx_g = nx * base_disp;
      float dy_g = ny * base_disp;
      float ug = (ox + x + dx_g) * inv_rw;
      float vg = (oy + y + dy_g) * inv_rh;

      float fr_r = 0.0f, fr_g = 0.0f, fr_b = 0.0f;
      if (disp > 0.05f) {
        float ur = (ox + x + nx * (base_disp + disp)) * inv_rw;
        float vr = (oy + y + ny * (base_disp + disp)) * inv_rh;
        float ub = (ox + x + nx * (base_disp - disp)) * inv_rw;
        float vb = (oy + y + ny * (base_disp - disp)) * inv_rh;
        float tmp1, tmp2;

        sample_frosted_mix (primary_bg, secondary_bg, sec_blend, ur, vr, &fr_r, &tmp1, &tmp2);
        sample_frosted_mix (primary_bg, secondary_bg, sec_blend, ug, vg, &tmp1, &fr_g, &tmp2);
        sample_frosted_mix (primary_bg, secondary_bg, sec_blend, ub, vb, &tmp1, &tmp2, &fr_b);

        if (sharp_bg != NULL && curve > 0.01f) {
          float sharp_mix = curve * (p->is_liquid ? 0.72f : 0.45f);
          float sr = fr_r, sg = fr_g, sb = fr_b;
          sample_view_bilinear (sharp_bg, ur, vr, &sr, &tmp1, &tmp2);
          sample_view_bilinear (sharp_bg, ug, vg, &tmp1, &sg, &tmp2);
          sample_view_bilinear (sharp_bg, ub, vb, &tmp1, &tmp2, &sb);
          fr_r = lerpf (fr_r, sr, sharp_mix);
          fr_g = lerpf (fr_g, sg, sharp_mix);
          fr_b = lerpf (fr_b, sb, sharp_mix);
        }
      } else {
        sample_frosted_mix (primary_bg, secondary_bg, sec_blend, ug, vg, &fr_r, &fr_g, &fr_b);
      }

      apply_saturation (sat, &fr_r, &fr_g, &fr_b);
      if (curve > 0.0f) {
        float boost = (p->night_glass ? 0.03f : 0.06f) * curve;
        fr_r = clampf (fr_r + boost, 0.0f, 1.0f);
        fr_g = clampf (fr_g + boost, 0.0f, 1.0f);
        fr_b = clampf (fr_b + boost, 0.0f, 1.0f);
      }

      float grad_t = clampf ((x * gx_vec + y * gy_vec) * inv_g_denom, 0.0f, 1.0f);
      float wr, wg, wb, wa;
      float grain = ign_dither (x, y) * (2.4f / 255.0f);
      eval_gradient (p, grad_t, &wr, &wg, &wb, &wa);
      float r = clampf (lerpf (fr_r, wr, wa) + grain, 0.0f, 1.0f);
      float g = clampf (lerpf (fr_g, wg, wa) + grain, 0.0f, 1.0f);
      float b = clampf (lerpf (fr_b, wb, wa) + grain, 0.0f, 1.0f);

      /* Soft inner thickness absorption shadow opposite key light */
      if (d < -1.2f && d > -rim_w * 0.90f) {
        float opp = clampf (-(nx * l1x + ny * l1y), 0.0f, 1.0f);
        float sh_band = expf (-powf ((d + 4.5f) / 2.6f, 2.0f));
        float sh = sh_band * opp * (p->night_glass ? 0.06f : 0.10f);
        r *= (1.0f - sh);
        g *= (1.0f - sh);
        b *= (1.0f - sh);
      }

      /* Continuous Dual-Lobe Fresnel Specular Reflection + Caustic Concentration Pool */
      float dot1 = fmaxf (0.0f, nx * l1x + ny * l1y);
      float dot2 = fmaxf (0.0f, nx * l2x + ny * l2y);
      float spec1 = powf (dot1, 2.2f);
      float spec2 = powf (dot2, 3.0f);

      float outer_band = expf (-powf ((d + 0.75f) / 0.90f, 2.0f));
      float inner_band = expf (-powf ((d + 3.20f) / 2.50f, 2.0f));
      float caustic_pool = expf (-powf ((d + 4.00f) / 2.80f, 2.0f)) * powf (dot2, 2.6f) * 0.22f;

      float k_spec = (outer_band * (0.09f + 0.86f * spec1) + inner_band * (0.18f * spec1)) * p->rim_strength;
      float b_spec = ((outer_band * 0.44f + inner_band * 0.14f) * spec2 + caustic_pool) * p->bounce_strength;

      float spec_r = k_spec * p->rim_r + b_spec * p->bounce_r;
      float spec_g = k_spec * p->rim_g + b_spec * p->bounce_g;
      float spec_b = k_spec * p->rim_b + b_spec * p->bounce_b;

      if (!p->is_unavail) {
        float prism = expf (-powf ((d + 1.15f) / 1.10f, 2.0f)) * spec1 * 0.055f;
        float warm_side = clampf ((d + 1.15f) * 0.65f + 0.5f, 0.0f, 1.0f);
        spec_r += prism * warm_side;
        spec_b += prism * (1.0f - warm_side);
      }

      r = clampf (r + spec_r * (1.0f - r * 0.35f), 0.0f, 1.0f);
      g = clampf (g + spec_g * (1.0f - g * 0.35f), 0.0f, 1.0f);
      b = clampf (b + spec_b * (1.0f - b * 0.35f), 0.0f, 1.0f);

      pack_bgra_premul (dst_px, r, g, b, cov);
    }
  }
}
