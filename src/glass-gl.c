#include "glass-gl.h"

#include <epoxy/gl.h>
#include <math.h>
#include <string.h>

typedef struct {
  gboolean attempted;
  gboolean failed;
  GdkGLContext *ctx;
  GLuint prog;
  GLuint vao;
  GLuint fbo;

  guint64 uploaded_wp_gen;
  GLuint tex_base;
  GLuint tex_soft;
  GLuint tex_glass;
  GLuint tex_deep;

  GLint u_sharp;
  GLint u_pri;
  GLint u_sec;
  GLint u_size;
  GLint u_origin_root;
  GLint u_radii;
  GLint u_optics;
  GLint u_flags;
  GLint u_stops_rgb[3];
  GLint u_stops_pos_a;
  GLint u_rim;
  GLint u_bounce;
  GLint u_pastel;
} HaGlassGLState;

static HaGlassGLState g_gl_state = {0};

typedef struct {
  GdkGLContext *ctx;
  GLuint        tex_id;
  GLsync        sync;
} GlTileDestroyData;

static const char *VERT_SRC =
  "#version 310 es\n"
  "precision highp float;\n"
  "void main() {\n"
  "  vec2 pos = vec2((gl_VertexID == 1) ? 3.0 : -1.0,\n"
  "                  (gl_VertexID == 2) ? 3.0 : -1.0);\n"
  "  gl_Position = vec4(pos, 0.0, 1.0);\n"
  "}\n";

static const char *FRAG_SRC =
  "#version 310 es\n"
  "precision highp float;\n"
  "uniform sampler2D u_sharp;\n"
  "uniform sampler2D u_pri;\n"
  "uniform sampler2D u_sec;\n"
  "uniform vec2 u_size;\n"
  "uniform vec4 u_origin_root;\n"
  "uniform vec4 u_radii;\n"
  "uniform vec4 u_optics;\n"
  "uniform vec4 u_flags;\n"
  "uniform vec4 u_stops_rgb[3];\n"
  "uniform vec4 u_stops_pos_a;\n"
  "uniform vec4 u_rim;\n"
  "uniform vec4 u_bounce;\n"
  "uniform vec4 u_pastel;\n"
  "layout(location = 0) out vec4 fragColor;\n"
  "\n"
  "float ign_dither(vec2 p) {\n"
  "  return fract(52.9829189 * fract(0.06711056 * p.x + 0.00583715 * p.y)) - 0.5;\n"
  "}\n"
  "\n"
  "vec3 sample_frosted(vec2 uv, float sec_blend) {\n"
  "  vec2 cuv = clamp(uv, vec2(0.0), vec2(1.0));\n"
  "  vec3 c0 = texture(u_pri, cuv).bgr;\n"
  "  if (sec_blend > 0.005) {\n"
  "    vec3 c1 = texture(u_sec, cuv).bgr;\n"
  "    c0 = mix(c0, c1, sec_blend);\n"
  "  }\n"
  "  return c0;\n"
  "}\n"
  "\n"
  "vec3 apply_sat(vec3 c, float sat) {\n"
  "  float lum = dot(c, vec3(0.2126, 0.7152, 0.0722));\n"
  "  return clamp(vec3(lum) + (c - vec3(lum)) * sat, vec3(0.0), vec3(1.0));\n"
  "}\n"
  "\n"
  "vec4 eval_grad(float gt, int n_stops) {\n"
  "  if (n_stops <= 0) return vec4(0.0);\n"
  "  if (n_stops == 1 || gt <= u_stops_rgb[0].w) return vec4(u_stops_rgb[0].rgb, u_stops_pos_a.x);\n"
  "  int last = min(n_stops - 1, 2);\n"
  "  float p_last = (last == 1) ? u_stops_rgb[1].w : u_stops_rgb[2].w;\n"
  "  float a_last = (last == 1) ? u_stops_pos_a.y : u_stops_pos_a.z;\n"
  "  vec3 c_last = (last == 1) ? u_stops_rgb[1].rgb : u_stops_rgb[2].rgb;\n"
  "  if (gt >= p_last) return vec4(c_last, a_last);\n"
  "  if (last == 2 && gt > u_stops_rgb[1].w) {\n"
  "    float f = clamp((gt - u_stops_rgb[1].w) / max(1e-4, u_stops_rgb[2].w - u_stops_rgb[1].w), 0.0, 1.0);\n"
  "    return mix(vec4(u_stops_rgb[1].rgb, u_stops_pos_a.y), vec4(u_stops_rgb[2].rgb, u_stops_pos_a.z), f);\n"
  "  }\n"
  "  float f = clamp((gt - u_stops_rgb[0].w) / max(1e-4, u_stops_rgb[1].w - u_stops_rgb[0].w), 0.0, 1.0);\n"
  "  return mix(vec4(u_stops_rgb[0].rgb, u_stops_pos_a.x), vec4(u_stops_rgb[1].rgb, u_stops_pos_a.y), f);\n"
  "}\n"
  "\n"
  "void sdf_and_normal(vec2 p, out float d_out, out vec2 n_out) {\n"
  "  vec2 half_s = u_size * 0.5;\n"
  "  vec2 l = p - half_s;\n"
  "  if (u_flags.x > 0.5) {\n"
  "    float rad = max(2.0, min(u_size.x, u_size.y) * 0.5 - 0.5);\n"
  "    float len = length(l);\n"
  "    d_out = len - rad;\n"
  "    n_out = (len > 1e-5) ? (l / len) : vec2(0.0, -1.0);\n"
  "    return;\n"
  "  }\n"
  "  vec2 hxy = max(vec2(1.0), half_s - vec2(0.5));\n"
  "  float r = (l.x < 0.0) ? ((l.y < 0.0) ? u_radii.x : u_radii.w) : ((l.y < 0.0) ? u_radii.y : u_radii.z);\n"
  "  r = min(r, min(hxy.x, hxy.y));\n"
  "  vec2 q = abs(l) - (hxy - vec2(r));\n"
  "  if (q.x > 0.0 && q.y > 0.0 && r > 0.5) {\n"
  "    float len = pow(pow(q.x, 2.4) + pow(q.y, 2.4), 1.0 / 2.4);\n"
  "    d_out = len - r;\n"
  "    vec2 sgn = vec2(l.x < 0.0 ? -1.0 : 1.0, l.y < 0.0 ? -1.0 : 1.0);\n"
  "    vec2 g = sgn * vec2(pow(q.x, 1.4), pow(q.y, 1.4));\n"
  "    float gn = length(g);\n"
  "    n_out = (gn > 1e-6) ? (g / gn) : vec2(0.0, sgn.y);\n"
  "    return;\n"
  "  }\n"
  "  d_out = max(q.x, q.y) - r;\n"
  "  if (q.x > q.y) {\n"
  "    n_out = vec2(l.x < 0.0 ? -1.0 : 1.0, 0.0);\n"
  "  } else {\n"
  "    n_out = vec2(0.0, l.y < 0.0 ? -1.0 : 1.0);\n"
  "  }\n"
  "}\n"
  "\n"
  "void main() {\n"
  "  vec2 p = gl_FragCoord.xy;\n"
  "  float d;\n"
  "  vec2 n;\n"
  "  sdf_and_normal(p, d, n);\n"
  "  float cov = clamp(0.5 - d / 1.15, 0.0, 1.0);\n"
  "  if (cov <= 0.002) {\n"
  "    fragColor = vec4(0.0);\n"
  "    return;\n"
  "  }\n"
  "  const vec2 l1 = vec2(-0.62, -0.78);\n"
  "  const vec2 l2 = vec2(0.62, 0.78);\n"
  "  if (u_flags.y > 0.5) {\n"
  "    float ob_t = (d + 0.70) / 0.85;\n"
  "    float outer_band = exp(-(ob_t * ob_t));\n"
  "    float dot1 = max(0.0, dot(n, l1));\n"
  "    float rim_a = outer_band * (0.28 + 0.72 * pow(dot1, 1.6)) * u_rim.w;\n"
  "    vec3 pc = clamp(mix(u_pastel.rgb, u_rim.rgb, rim_a), vec3(0.0), vec3(1.0));\n"
  "    float a = u_pastel.a * cov;\n"
  "    fragColor = vec4(pc * a, a);\n"
  "    return;\n"
  "  }\n"
  "  float rim_w = max(2.0, u_optics.x);\n"
  "  float sec_blend = clamp(u_stops_pos_a.w, 0.0, 1.0);\n"
  "  vec2 inv_r = vec2(1.0) / max(vec2(1.0), u_origin_root.zw);\n"
  "  float t = clamp(1.0 + d / rim_w, 0.0, 1.0);\n"
  "  float curve = t * t * (3.0 - 2.0 * t);\n"
  "  float z = sqrt(max(0.0, 1.0 - t * t));\n"
  "  float bend = clamp((1.0 - z) * t * 1.15, 0.0, 1.0);\n"
  "  float base_disp = -bend * u_optics.y;\n"
  "  float disp = bend * u_optics.z;\n"
  "  vec2 uv_g = (u_origin_root.xy + p + n * base_disp) * inv_r;\n"
  "  vec3 fr;\n"
  "  if (disp > 0.05) {\n"
  "    vec2 uv_r = (u_origin_root.xy + p + n * (base_disp + disp)) * inv_r;\n"
  "    vec2 uv_b = (u_origin_root.xy + p + n * (base_disp - disp)) * inv_r;\n"
  "    fr.r = sample_frosted(uv_r, sec_blend).r;\n"
  "    fr.g = sample_frosted(uv_g, sec_blend).g;\n"
  "    fr.b = sample_frosted(uv_b, sec_blend).b;\n"
  "    if (curve > 0.01) {\n"
  "      float sharp_mix = curve * (u_flags.z > 0.5 ? 0.72 : 0.45);\n"
  "      vec3 sr;\n"
  "      sr.r = texture(u_sharp, clamp(uv_r, vec2(0.0), vec2(1.0))).bgr.r;\n"
  "      sr.g = texture(u_sharp, clamp(uv_g, vec2(0.0), vec2(1.0))).bgr.g;\n"
  "      sr.b = texture(u_sharp, clamp(uv_b, vec2(0.0), vec2(1.0))).bgr.b;\n"
  "      fr = mix(fr, sr, sharp_mix);\n"
  "    }\n"
  "  } else {\n"
  "    fr = sample_frosted(uv_g, sec_blend);\n"
  "  }\n"
  "  fr = apply_sat(fr, u_optics.w);\n"
  "  bool night_glass = (int(u_flags.w) & 1) != 0;\n"
  "  bool is_unavail = (int(u_flags.w) & 2) != 0;\n"
  "  int n_stops = (int(u_flags.w) >> 2) & 3;\n"
  "  if (curve > 0.0) {\n"
  "    fr = clamp(fr + vec3((night_glass ? 0.03 : 0.06) * curve), vec3(0.0), vec3(1.0));\n"
  "  }\n"
  "  vec2 g_vec = vec2(0.75 * u_size.x, u_size.y);\n"
  "  float g_denom = dot(g_vec, g_vec);\n"
  "  float grad_t = clamp(dot(p, g_vec) / max(1e-4, g_denom), 0.0, 1.0);\n"
  "  vec4 wash = eval_grad(grad_t, n_stops);\n"
  "  float grain = ign_dither(p) * (2.4 / 255.0);\n"
  "  vec3 col = clamp(mix(fr, wash.rgb, wash.a) + vec3(grain), vec3(0.0), vec3(1.0));\n"
  "  if (d < -1.2 && d > -rim_w * 0.90) {\n"
  "    float opp = clamp(-dot(n, l1), 0.0, 1.0);\n"
  "    float sb = (d + 4.5) / 2.6;\n"
  "    float sh = exp(-(sb * sb)) * opp * (night_glass ? 0.06 : 0.10);\n"
  "    col *= (1.0 - sh);\n"
  "  }\n"
  "  float dot1 = max(0.0, dot(n, l1));\n"
  "  float dot2 = max(0.0, dot(n, l2));\n"
  "  float spec1 = pow(dot1, 2.2);\n"
  "  float spec2 = pow(dot2, 3.0);\n"
  "  float ob = (d + 0.75) / 0.90;\n"
  "  float ib = (d + 3.20) / 2.50;\n"
  "  float cb = (d + 4.00) / 2.80;\n"
  "  float outer_band = exp(-(ob * ob));\n"
  "  float inner_band = exp(-(ib * ib));\n"
  "  float caustic_pool = exp(-(cb * cb)) * pow(dot2, 2.6) * 0.22;\n"
  "  float k_spec = (outer_band * (0.09 + 0.86 * spec1) + inner_band * (0.18 * spec1)) * u_rim.w;\n"
  "  float b_spec = ((outer_band * 0.44 + inner_band * 0.14) * spec2 + caustic_pool) * u_bounce.w;\n"
  "  vec3 spec = k_spec * u_rim.rgb + b_spec * u_bounce.rgb;\n"
  "  if (!is_unavail) {\n"
  "    float pb = (d + 1.15) / 1.10;\n"
  "    float prism = exp(-(pb * pb)) * spec1 * 0.055;\n"
  "    float warm = clamp((d + 1.15) * 0.65 + 0.5, 0.0, 1.0);\n"
  "    spec.r += prism * warm;\n"
  "    spec.b += prism * (1.0 - warm);\n"
  "  }\n"
  "  col = clamp(col + spec * (vec3(1.0) - col * 0.35), vec3(0.0), vec3(1.0));\n"
  "  fragColor = vec4(col * cov, cov);\n"
  "}\n";

static GLuint
compile_shader (GLenum type, const char *src)
{
  GLuint sh = glCreateShader (type);
  GLint ok = 0;

  if (sh == 0)
    return 0;
  glShaderSource (sh, 1, &src, NULL);
  glCompileShader (sh);
  glGetShaderiv (sh, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[512] = {0};
    glGetShaderInfoLog (sh, sizeof (log) - 1, NULL, log);
    g_warning ("ha-shell glass GLSL compile failed: %s", log);
    glDeleteShader (sh);
    return 0;
  }
  return sh;
}

static gboolean
ensure_gl_state (GtkWidget *widget)
{
  if (g_gl_state.failed)
    return FALSE;
  if (g_gl_state.ctx != NULL)
    return TRUE;

  g_gl_state.attempted = TRUE;
  GdkDisplay *display = widget != NULL ? gtk_widget_get_display (widget) : gdk_display_get_default ();
  if (display == NULL) {
    g_gl_state.failed = TRUE;
    return FALSE;
  }

  g_autoptr (GError) err = NULL;
  GdkGLContext *ctx = gdk_display_create_gl_context (display, &err);
  if (ctx == NULL) {
    g_warning ("ha-shell: gdk_display_create_gl_context failed: %s", err ? err->message : "unknown");
    g_gl_state.failed = TRUE;
    return FALSE;
  }

  gdk_gl_context_set_allowed_apis (ctx, GDK_GL_API_GLES);
  gdk_gl_context_set_required_version (ctx, 3, 1);
  if (!gdk_gl_context_realize (ctx, &err)) {
    g_warning ("ha-shell: GdkGLContext realize failed: %s", err ? err->message : "unknown");
    g_object_unref (ctx);
    g_gl_state.failed = TRUE;
    return FALSE;
  }

  GdkGLContext *prev = gdk_gl_context_get_current ();
  if (prev != NULL)
    g_object_ref (prev);
  gdk_gl_context_make_current (ctx);

  GLuint vs = compile_shader (GL_VERTEX_SHADER, VERT_SRC);
  GLuint fs = compile_shader (GL_FRAGMENT_SHADER, FRAG_SRC);
  GLuint prog = 0;
  GLint linked = 0;

  if (vs != 0 && fs != 0) {
    prog = glCreateProgram ();
    glAttachShader (prog, vs);
    glAttachShader (prog, fs);
    glLinkProgram (prog);
    glGetProgramiv (prog, GL_LINK_STATUS, &linked);
    if (!linked) {
      char log[512] = {0};
      glGetProgramInfoLog (prog, sizeof (log) - 1, NULL, log);
      g_warning ("ha-shell glass GLSL link failed: %s", log);
      glDeleteProgram (prog);
      prog = 0;
    }
  }
  if (vs != 0)
    glDeleteShader (vs);
  if (fs != 0)
    glDeleteShader (fs);

  if (prog == 0) {
    if (prev != NULL) {
      gdk_gl_context_make_current (prev);
      g_object_unref (prev);
    } else {
      gdk_gl_context_clear_current ();
    }
    g_object_unref (ctx);
    g_gl_state.failed = TRUE;
    return FALSE;
  }

  glGenVertexArrays (1, &g_gl_state.vao);
  glGenFramebuffers (1, &g_gl_state.fbo);

  g_gl_state.ctx = ctx;
  g_gl_state.prog = prog;
  g_gl_state.u_sharp = glGetUniformLocation (prog, "u_sharp");
  g_gl_state.u_pri = glGetUniformLocation (prog, "u_pri");
  g_gl_state.u_sec = glGetUniformLocation (prog, "u_sec");
  g_gl_state.u_size = glGetUniformLocation (prog, "u_size");
  g_gl_state.u_origin_root = glGetUniformLocation (prog, "u_origin_root");
  g_gl_state.u_radii = glGetUniformLocation (prog, "u_radii");
  g_gl_state.u_optics = glGetUniformLocation (prog, "u_optics");
  g_gl_state.u_flags = glGetUniformLocation (prog, "u_flags");
  g_gl_state.u_stops_rgb[0] = glGetUniformLocation (prog, "u_stops_rgb[0]");
  g_gl_state.u_stops_rgb[1] = glGetUniformLocation (prog, "u_stops_rgb[1]");
  g_gl_state.u_stops_rgb[2] = glGetUniformLocation (prog, "u_stops_rgb[2]");
  g_gl_state.u_stops_pos_a = glGetUniformLocation (prog, "u_stops_pos_a");
  g_gl_state.u_rim = glGetUniformLocation (prog, "u_rim");
  g_gl_state.u_bounce = glGetUniformLocation (prog, "u_bounce");
  g_gl_state.u_pastel = glGetUniformLocation (prog, "u_pastel");

  if (prev != NULL) {
    gdk_gl_context_make_current (prev);
    g_object_unref (prev);
  } else {
    gdk_gl_context_clear_current ();
  }
  return TRUE;
}

static void
upload_cairo_surface (GLuint *tex_id, cairo_surface_t *surf)
{
  if (surf == NULL)
    return;
  cairo_surface_flush (surf);
  int w = cairo_image_surface_get_width (surf);
  int h = cairo_image_surface_get_height (surf);
  int stride = cairo_image_surface_get_stride (surf);
  const unsigned char *data = cairo_image_surface_get_data (surf);
  if (w <= 0 || h <= 0 || stride < w * 4 || data == NULL)
    return;

  if (*tex_id == 0)
    glGenTextures (1, tex_id);
  glBindTexture (GL_TEXTURE_2D, *tex_id);
  glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glPixelStorei (GL_UNPACK_ALIGNMENT, 4);
  glPixelStorei (GL_UNPACK_ROW_LENGTH, stride / 4);
  glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
  glPixelStorei (GL_UNPACK_ROW_LENGTH, 0);
}

static void
clamp_radii_pair_f (float *a, float *b, float edge_len)
{
  float sum = *a + *b;
  if (sum > edge_len * 0.96f && sum > 0.0f) {
    float k = (edge_len * 0.96f) / sum;
    *a *= k;
    *b *= k;
  }
}

static void
gl_tile_destroy_cb (gpointer user_data)
{
  GlTileDestroyData *d = user_data;
  if (d == NULL)
    return;
  if (d->ctx != NULL) {
    GdkGLContext *prev = gdk_gl_context_get_current ();
    if (prev != NULL)
      g_object_ref (prev);
    gdk_gl_context_make_current (d->ctx);
    if (d->sync != NULL)
      glDeleteSync (d->sync);
    if (d->tex_id != 0)
      glDeleteTextures (1, &d->tex_id);
    if (prev != NULL) {
      gdk_gl_context_make_current (prev);
      g_object_unref (prev);
    } else {
      gdk_gl_context_clear_current ();
    }
    g_object_unref (d->ctx);
  }
  g_free (d);
}

GdkTexture *
ha_glass_gl_render_tile (GtkWidget                 *widget,
                         HaWallpaper               *wp,
                         const HaGlassOpticsParams *p,
                         gboolean                   use_base_as_sharp,
                         gboolean                   use_soft_as_primary)
{
  if (p == NULL || p->width <= 0 || p->height <= 0 || wp == NULL)
    return NULL;
  if (!ensure_gl_state (widget))
    return NULL;

  cairo_surface_t *base_s = ha_wallpaper_get_base_surface (wp);
  cairo_surface_t *soft_s = ha_wallpaper_get_soft_surface (wp);
  cairo_surface_t *glass_s = ha_wallpaper_get_glass_surface (wp);
  cairo_surface_t *deep_s = ha_wallpaper_get_deep_glass_surface (wp);
  guint64 wp_gen = ha_wallpaper_get_generation (wp);

  GdkGLContext *prev = gdk_gl_context_get_current ();
  if (prev != NULL)
    g_object_ref (prev);
  gdk_gl_context_make_current (g_gl_state.ctx);

  if (g_gl_state.uploaded_wp_gen != wp_gen || g_gl_state.tex_glass == 0) {
    upload_cairo_surface (&g_gl_state.tex_base, base_s);
    upload_cairo_surface (&g_gl_state.tex_soft, soft_s);
    upload_cairo_surface (&g_gl_state.tex_glass, glass_s);
    upload_cairo_surface (&g_gl_state.tex_deep, deep_s);
    g_gl_state.uploaded_wp_gen = wp_gen;
  }

  GLuint sharp_tid = use_base_as_sharp
    ? (g_gl_state.tex_base ? g_gl_state.tex_base : g_gl_state.tex_glass)
    : (g_gl_state.tex_soft ? g_gl_state.tex_soft : g_gl_state.tex_glass);
  GLuint pri_tid = (use_soft_as_primary && g_gl_state.tex_soft != 0)
    ? g_gl_state.tex_soft
    : g_gl_state.tex_glass;
  GLuint sec_tid = use_base_as_sharp
    ? (g_gl_state.tex_glass ? g_gl_state.tex_glass : pri_tid)
    : (g_gl_state.tex_deep ? g_gl_state.tex_deep : pri_tid);

  if (pri_tid == 0) {
    if (prev != NULL) {
      gdk_gl_context_make_current (prev);
      g_object_unref (prev);
    } else {
      gdk_gl_context_clear_current ();
    }
    return NULL;
  }

  GLuint out_tex = 0;
  glGenTextures (1, &out_tex);
  glBindTexture (GL_TEXTURE_2D, out_tex);
  glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA8, p->width, p->height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);

  glBindFramebuffer (GL_FRAMEBUFFER, g_gl_state.fbo);
  glFramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, out_tex, 0);
  if (glCheckFramebufferStatus (GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
    glFramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
    glBindFramebuffer (GL_FRAMEBUFFER, 0);
    glDeleteTextures (1, &out_tex);
    if (prev != NULL) {
      gdk_gl_context_make_current (prev);
      g_object_unref (prev);
    } else {
      gdk_gl_context_clear_current ();
    }
    return NULL;
  }

  float w = (float) p->width;
  float h = (float) p->height;
  float tl = fmaxf (0.0f, p->r_tl), tr = fmaxf (0.0f, p->r_tr);
  float br = fmaxf (0.0f, p->r_br), bl = fmaxf (0.0f, p->r_bl);
  clamp_radii_pair_f (&tl, &tr, w);
  clamp_radii_pair_f (&bl, &br, w);
  clamp_radii_pair_f (&tl, &bl, h);
  clamp_radii_pair_f (&tr, &br, h);

  float zoom = p->backdrop_zoom > 0.1f ? p->backdrop_zoom : 1.0f;
  float rw = (p->root_w > 1.0f ? p->root_w : w) * zoom;
  float rh = (p->root_h > 1.0f ? p->root_h : h) * zoom;
  int n_stops = CLAMP (p->n_stops, 0, 3);
  int packed_flags = ((p->night_glass ? 1 : 0) << 0) |
                     ((p->is_unavail ? 1 : 0) << 1) |
                     ((n_stops & 3) << 2);

  glViewport (0, 0, p->width, p->height);
  glDisable (GL_BLEND);
  glDisable (GL_DEPTH_TEST);
  glDisable (GL_SCISSOR_TEST);
  glUseProgram (g_gl_state.prog);
  glBindVertexArray (g_gl_state.vao);

  glActiveTexture (GL_TEXTURE0);
  glBindTexture (GL_TEXTURE_2D, sharp_tid);
  glUniform1i (g_gl_state.u_sharp, 0);

  glActiveTexture (GL_TEXTURE1);
  glBindTexture (GL_TEXTURE_2D, pri_tid);
  glUniform1i (g_gl_state.u_pri, 1);

  glActiveTexture (GL_TEXTURE2);
  glBindTexture (GL_TEXTURE_2D, sec_tid);
  glUniform1i (g_gl_state.u_sec, 2);

  glUniform2f (g_gl_state.u_size, w, h);
  glUniform4f (g_gl_state.u_origin_root, p->origin_x, p->origin_y, rw, rh);
  glUniform4f (g_gl_state.u_radii, tl, tr, br, bl);
  glUniform4f (g_gl_state.u_optics, p->rim_width_px, p->refract_px, p->dispersion_px, p->saturation);
  glUniform4f (g_gl_state.u_flags,
               p->is_circle ? 1.0f : 0.0f,
               p->is_pastel ? 1.0f : 0.0f,
               p->is_liquid ? 1.0f : 0.0f,
               (float) packed_flags);
  for (int i = 0; i < 3; i++) {
    glUniform4f (g_gl_state.u_stops_rgb[i],
                 p->stops[i].r,
                 p->stops[i].g,
                 p->stops[i].b,
                 p->stops[i].pos);
  }
  glUniform4f (g_gl_state.u_stops_pos_a,
               p->stops[0].a,
               p->stops[1].a,
               p->stops[2].a,
               p->secondary_blend);
  glUniform4f (g_gl_state.u_rim, p->rim_r, p->rim_g, p->rim_b, p->rim_strength);
  glUniform4f (g_gl_state.u_bounce, p->bounce_r, p->bounce_g, p->bounce_b, p->bounce_strength);
  glUniform4f (g_gl_state.u_pastel, p->pastel_r, p->pastel_g, p->pastel_b, p->pastel_a);

  glDrawArrays (GL_TRIANGLES, 0, 3);

  glBindVertexArray (0);
  glFramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
  glBindFramebuffer (GL_FRAMEBUFFER, 0);

  GLsync sync = glFenceSync (GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
  glFlush ();

  if (prev != NULL) {
    gdk_gl_context_make_current (prev);
    g_object_unref (prev);
  } else {
    gdk_gl_context_clear_current ();
  }

  GlTileDestroyData *d = g_new0 (GlTileDestroyData, 1);
  d->ctx = g_object_ref (g_gl_state.ctx);
  d->tex_id = out_tex;
  d->sync = sync;

  g_autoptr (GdkGLTextureBuilder) builder = gdk_gl_texture_builder_new ();
  gdk_gl_texture_builder_set_context (builder, g_gl_state.ctx);
  gdk_gl_texture_builder_set_id (builder, out_tex);
  gdk_gl_texture_builder_set_width (builder, p->width);
  gdk_gl_texture_builder_set_height (builder, p->height);
  gdk_gl_texture_builder_set_format (builder, GDK_MEMORY_R8G8B8A8_PREMULTIPLIED);
  if (sync != NULL)
    gdk_gl_texture_builder_set_sync (builder, sync);

  return gdk_gl_texture_builder_build (builder, gl_tile_destroy_cb, d);
}
