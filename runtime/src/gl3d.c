/* The high-resolution 3D picture drawn on the graphics card (OpenGL 3.3).
 *
 * The same polygon list the software renderer draws (gpu3d.c), with the DS's rules:
 * vertex colour and texture combined in 6-bit steps (modulate, decal, toon,
 * highlight), alpha test, translucent blending that replaces where nothing was
 * drawn yet, translucent polygon IDs that never draw twice on a pixel, shadow
 * volumes, w-buffering, depth-equal decals, fog and edge marking. The DS's
 * anti-aliasing is done with multisampling. The finished picture is read back into
 * the same buffers the software renderer fills (g_3d_hd), so the rest of the
 * presentation doesn't change. The software renderer stays as the reference; this
 * one is only used for the high-resolution picture, and anything that goes wrong
 * here (no OpenGL 3.3, a shader the driver won't take) switches back to software.
 *
 * Kept outside the save states (link_order.mk): the graphics card's objects belong
 * to this run.
 *
 * Per pixel the buffers hold:
 *   colour 0  RGB the colour (DS 5-bit / 31), A 1 where anything was drawn
 *   colour 1  R the DS alpha / 31, G 1 = no fog, B the opaque polygon ID / 63,
 *             A 1 = polygon edge (for edge marking)
 *   stencil   bit 7 shadow volume mask, bit 6 last drawn by a translucent polygon,
 *             bits 0-5 that polygon's ID
 */
#include "gl3d_internal.h"

int g_gl3d = 1;
int g_tex_filter;   /* Settings > Display > Texture filter (texfilter.h); off by default */

#ifndef PH_SDL
int gl3d_render(const Poly *const *order, int n, const GlFrame *f) { (void)order; (void)n; (void)f; return 0; }
int gl3d_available(void) { return 0; }
int g_stack_rows;
int glshow_hd_stack(int half, int slot, int ds_w, int *w, int *h) { (void)half; (void)slot; (void)ds_w; (void)w; (void)h; return 0; }
const char *gl3d_info(void) { return "not in this build"; }
int glshow_start(void *w) { (void)w; return 0; }
int glshow_active(void) { return 0; }
const char *glshow_error(void) { return "not in this build"; }
int glshow_hd_compose(int slot, const u32 *lo, int W, int ext, const u8 *mk, const u8 *bl, int *w, int *h, int *scale) {
    (void)slot; (void)lo; (void)W; (void)ext; (void)mk; (void)bl; (void)w; (void)h; (void)scale; return 0;
}
const u32 *glshow_hd_pixels(int *w, int *h) { (void)w; (void)h; return NULL; }
void glshow_mini_upload(const u32 *px, int w, int h, int stride, u32 ver, int dy0, int dy1) { (void)px; (void)w; (void)h; (void)stride; (void)ver; (void)dy0; (void)dy1; }
void glshow_mini_style(u32 rim_rgb, u32 sh_rgb, int sh_alpha, float outer_rad) { (void)rim_rgb; (void)sh_rgb; (void)sh_alpha; (void)outer_rad; }
void glshow_mini_draw(float dx, float dy, float dw, float dh, float r, float b, float shx, float shy, int alpha, int smooth) { (void)dx; (void)dy; (void)dw; (void)dh; (void)r; (void)b; (void)shx; (void)shy; (void)alpha; (void)smooth; }
int g_sun_shadows; float g_sun_clip[3], g_sun_reach; int g_sun_game; int g_glow; SceneCam g_scene_cam[3];
int g_new_light = 1, g_living = 1;
int gl3d_fetch(int slot, u16 *out, u8 *out_alpha, int stride, int *w, int *S, int *ext) { (void)slot; (void)out; (void)out_alpha; (void)stride; (void)w; (void)S; (void)ext; return 0; }
int gl3d_fetch_ds(int slot, int x, int y, int w, int h, u32 *out, size_t cap, int *S_out) { (void)slot; (void)x; (void)y; (void)w; (void)h; (void)out; (void)cap; (void)S_out; return 0; }
u64 g_hd_cpu_used = ~(u64)999;
void gl3d_warmup(void) {}
void gl3d_clear_deferred(int slot) { (void)slot; }
int gl3d_render_now(const Poly *const *order, int n, const GlFrame *f) { (void)order; (void)n; (void)f; return 0; }
#else
u64 g_hd_cpu_used = ~(u64)999;

#define X(ret, name, args) ret (APIENTRY *q##name) args;
GLFUNCS
#undef X

static SDL_Window *g_win;
static SDL_GLContext g_ctx;
SDL_Window *g_swin;         /* the game window and its context, when the window is drawn */
SDL_GLContext g_sctx;       /* with OpenGL too (glshow_start): the 3D is then drawn there */
static int g_funcs_ok;
static int g_state = -1;           /* -1 not tried, 0 failed, 1 working */
static char g_info[160] = "not started yet";
int gl3d_available(void) { return g_state; }
const char *gl3d_info(void) { return g_info; }

static void fail(const char *why) {
    snprintf(g_info, sizeof g_info, "%s", why);
    fprintf(stderr, "[gl3d] %s: the high-resolution 3D is drawn in software\n", why);
    g_state = 0;
}

/* ---------------------------------------------------------------- shaders */
static const char *k_shadow_vs =
    "#version 330 core\n"
    "layout(location=2) in vec2 a_st;\n"
    "layout(location=3) in vec3 a_pp;\n"
    "uniform vec4 u_lm[3];\n"
    "out vec2 v_st;\n"
    "void main() {\n"
    "  v_st = a_st;\n"
    "  vec4 p = vec4(a_pp, 1.0);\n"
    "  gl_Position = vec4(dot(u_lm[0], p), dot(u_lm[1], p), dot(u_lm[2], p), 1.0);\n"
    "}\n";

static const char *k_shadow_fs =
    "#version 330 core\n"
    "in vec2 v_st;\n"
    "uniform sampler2D u_tex;\n"
    "uniform int u_mode, u_fmt, u_wrap, u_light;\n"
    "uniform ivec2 u_tsize, u_rsize;\n"
    "int wrap(int c, int n, bool rep, bool mir) {\n"
    "  if (!rep) return clamp(c, 0, n - 1);\n"
    "  int m = mir ? 2 * n : n;\n"
    "  c = c - m * int(floor(float(c) / float(m)));\n"
    "  if (mir && c >= n) c = 2 * n - 1 - c;\n"
    "  return c;\n"
    "}\n"
    "void main() {\n"
    "  if (u_fmt != 0 && u_mode != 1) {\n"
    "    ivec2 R = u_rsize.x > 0 ? u_rsize : u_tsize;\n"
    "    bool rx = (u_wrap & 1) != 0, ry = (u_wrap & 2) != 0, mx = (u_wrap & 4) != 0, my = (u_wrap & 8) != 0;\n"
    "    int x, y;\n"
    "    if (u_rsize.x > 0) {\n"
    "      x = int(floor(v_st.x * float(R.x) / (16.0 * float(u_tsize.x))));\n"
    "      y = int(floor(v_st.y * float(R.y) / (16.0 * float(u_tsize.y))));\n"
    "    } else { x = int(floor(v_st.x)) >> 4; y = int(floor(v_st.y)) >> 4; }\n"
    "    float a = texelFetch(u_tex, ivec2(wrap(x, R.x, rx, mx), wrap(y, R.y, ry, my)), 0).a;\n"
    "    if (a < 0.5) discard;\n"
    "  }\n"
    "  float slope = u_light == 2 ? min(0.006, 2.5 * fwidth(gl_FragCoord.z)) : 0.0;\n"
    "  gl_FragDepth = gl_FragCoord.z + slope;\n"
    "}\n";

static const char *k_poly_vs =
    "#version 330 core\n"
    "layout(location=0) in vec4 a_pos;\n"     /* screen x, y (DS pixels), depth, w */
    "layout(location=1) in vec3 a_col;\n"
    "layout(location=2) in vec2 a_st;\n"
    "layout(location=4) in vec3 a_own; out vec3 v_own;\n"   /* a seam (D_SEAM): the polygon's own place in its picture, how near its side */
    "layout(location=3) in vec3 a_pp;\n"     /* the vertex before the divide (clip x, y, w): the sun's shadows are worked out there */
    "layout(location=5) in vec4 a_edist;\n"
    "layout(location=6) in vec2 a_ydist;\n"
    "layout(location=7) in vec4 a_strect;\n"
    "layout(location=8) in vec2 a_raya;\n"
    "uniform vec2 u_size;\n"
    "out vec3 v_col; out vec2 v_st; noperspective out float v_z; out vec3 v_pp;\n"
    "noperspective out vec4 v_edist; noperspective out vec2 v_ydist;\n"
    "flat out vec4 v_strect; flat out vec2 v_raya;\n"
    "void main() {\n"
    "  float w = max(a_pos.w, 1.0);\n"
    "  v_col = a_col; v_st = a_st; v_z = a_pos.z; v_pp = a_pp; v_own = a_own;\n"
    "  v_edist = a_edist; v_ydist = a_ydist; v_strect = a_strect; v_raya = a_raya;\n"
    "  gl_Position = vec4((a_pos.x / u_size.x * 2.0 - 1.0) * w, (a_pos.y / u_size.y * 2.0 - 1.0) * w, 0.0, w);\n"
    "}\n";

static const char *k_poly_fs =
    "#version 330 core\n"
    "#extension GL_ARB_sample_shading : enable\n"   /* (gl_SampleMask: a cut-out's edge covers part of a pixel) */
    "in vec3 v_col; in vec2 v_st; noperspective in float v_z; in vec3 v_pp;\n"
    "noperspective in vec4 v_edist; noperspective in vec2 v_ydist;\n"
    "flat in vec4 v_strect; flat in vec2 v_raya;\n"
    "in vec3 v_own; uniform sampler2D u_propia; uniform vec2 u_junta, u_lado; uniform vec4 u_borde; uniform ivec4 u_rect2; uniform int u_corta; float g_junta = 0.0;\n"   /* (u_junta: the smaller version of each picture two DS texels wide) */
    "layout(location=0) out vec4 o0;\n"
    "layout(location=1) out vec4 o1;\n"
    "layout(location=2) out vec4 o2;\n"   /* light that glows (the glow pass): see-through polygons' bright colours */
    "uniform float u_glowlo, u_glowon;\n"
    "uniform sampler2D u_tex; uniform int u_filt;\n"   /* (u_filt: an HD picture, read through the card's own filter: mipmaps, anisotropy) */
    "uniform int u_pass;\n"     /* 0 opaque, 1 blend, 2 fill empty, 3 attributes, 4 stencil only, 5 replace, 7 what an outline behind it keeps */
    "uniform int u_tint; uniform vec4 u_tm[3];\n"   /* the picture in other colours (tinted()) */
    "uniform int u_ms; float g_cov = 1.0;\n"     /* samples a pixel; how much of it this polygon's picture covers */
    "float recorte(float a) {\n"   /* an on / off picture's edge: sharp, one pixel wide whatever its size on the screen */
    "  if (u_pass == 4) return a >= 0.5 ? 1.0 : 0.0;\n"
    "  g_cov = clamp((a - 0.5) / max(fwidth(a), 1e-3) + 0.5, 0.0, 1.0);\n"
    "  return g_cov * float(u_ms) >= 0.5 ? 1.0 : 0.0;\n"
    "}\n"
    "uniform int u_mode, u_alpha, u_polyid, u_fmt, u_wrap, u_disp, u_aref, u_wbuf, u_zbias, u_nofog, u_S, u_nedge;\n"
    "uniform ivec2 u_tsize, u_rsize;\n"
    "uniform int u_smooth, u_hard;\n"
    "uniform vec2 u_raya;\n"   /* from the only line of texels a polygon uses to its middle (0: it uses more) */
    "uniform ivec4 u_strect;\n"   /* the polygon's own texels (1/16 texel), when they lie within one tile of the texture */   /* the DS texture's size; the picture's (a replacement's) */
    "uniform int u_toon[32];\n"
    "uniform vec3 u_edge[10];\n"
    "uniform vec2 u_yr;\n"
    "uniform int u_sun; uniform vec4 u_lm[3]; uniform sampler2DShadow u_smap; uniform float u_sdark, u_stex, u_sbias, u_sreach;\n"
    "float sunlit() {\n"   /* how much of the sun reaches this point: 5 x 5 looks around it in the shadow map (soft edges) */
    "  if (u_sreach > 0.0 && v_pp.z > u_sreach) return 1.0;\n"
    "  vec4 p = vec4(v_pp, 1.0);\n"
    "  vec3 l = vec3(dot(u_lm[0], p), dot(u_lm[1], p), dot(u_lm[2], p)) * 0.5 + 0.5;\n"
    "  if (any(lessThan(l, vec3(0.0))) || any(greaterThan(l, vec3(1.0)))) return 1.0;\n"
    "  float s = 0.0, lz = l.z - u_sbias;\n"
    "  for (int j = -2; j <= 2; j++) for (int i = -2; i <= 2; i++) s += texture(u_smap, vec3(l.xy + vec2(i, j) * u_stex, lz));\n"
    "  float fade = u_sun == 2 ? smoothstep(0.75 * u_sreach, u_sreach, v_pp.z) : 0.0;\n"
    "  vec2 edgeDist = min(l.xy, 1.0 - l.xy);\n"
    "  if (u_sun == 2) fade = max(fade, 1.0 - smoothstep(2.5*u_stex, 0.025, min(edgeDist.x, edgeDist.y)));\n"
    "  return mix(s / 25.0, 1.0, fade);\n"
    "}\n"
    "int wrap(int c, int n, bool rep, bool mir) {\n"
    "  if (!rep) return clamp(c, 0, n - 1);\n"
    "  int m = mir ? 2 * n : n;\n"
    "  c = c - m * int(floor(float(c) / float(m)));\n"
    "  if (mir && c >= n) c = 2 * n - 1 - c;\n"
    "  return c;\n"
    "}\n"
    "uniform int u_mat, u_fx, u_out; uniform float u_time; uniform vec4 u_wm[3]; uniform vec3 u_eye, u_sunw; uniform sampler2D u_agua, u_brotes, u_suelo, u_mar; uniform vec3 u_maru, u_marv; uniform vec4 u_marc; uniform float u_sealevel;\n"
    "uint hash2(ivec2 p) { uint h = uint(p.x) * 374761393u + uint(p.y) * 668265263u; h = (h ^ (h >> 13)) * 1274126177u; return h ^ (h >> 16); }\n"
    "float rnd(ivec2 p) { return float(hash2(p) & 0xFFFFu) / 65535.0; }\n"
    "float vn(vec2 p) { ivec2 i = ivec2(floor(p)); vec2 f = fract(p); f = f * f * (3.0 - 2.0 * f); return mix(mix(rnd(i), rnd(i + ivec2(1, 0)), f.x), mix(rnd(i + ivec2(0, 1)), rnd(i + ivec2(1, 1)), f.x), f.y); }\n"
    "vec3 world() { vec4 p = vec4(v_pp, 1.0); return vec3(dot(u_wm[0], p), dot(u_wm[1], p), dot(u_wm[2], p)); }\n"
    "vec4 brote(vec2 xz, float lado, float dens, int salt, vec2 gx, vec2 gy) {\n"
    "  vec2 q = xz / lado; ivec2 id = ivec2(floor(q)); uint h = hash2(id + ivec2(salt, salt * 7));\n"
    "  float a = float(h & 255u) / 255.0, b = float((h >> 8) & 255u) / 255.0, c = float((h >> 16) & 255u) / 255.0;\n"
    "  float grupo = vn(xz * 0.31 + float(salt));\n"
    "  if (c > dens * smoothstep(0.30, 0.72, grupo) * 1.7) return vec4(0.0);\n"
    "  float s = mix(0.46, 0.74, b); vec2 ce = mix(vec2(s * 0.5), vec2(1.0 - s * 0.5), vec2(a, fract(b * 7.3)));\n"
    "  vec2 uv = (fract(q) - ce) / s + 0.5;\n"
    "  if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return vec4(0.0);\n"
    "  int k = int((h >> 24) & 7u); if (k >= 5 && grupo < 0.62) k -= 5;\n"
    "  if ((h & 0x10000u) != 0u) uv.x = 1.0 - uv.x;\n"
    "  vec2 e = vec2(lado * s) * vec2(4.0, 2.0);\n"
    "  return textureGrad(u_brotes, (vec2(k & 3, k >> 2) + uv) / vec2(4.0, 2.0), gx / e, gy / e);\n"
    "}\n"
    "float esc() { return u_out == 2 ? 3.4 : 1.0; }\n"   /* (the train's realms are built smaller than the places walked on foot) */
    "vec3 pradera(vec3 col, vec3 w, vec3 n, float dist, vec2 gx, vec2 gy) {\n"
    "  w *= esc(); gx *= esc(); gy *= esc(); dist *= esc();\n"
    "  float g = smoothstep(0.13, 0.23, col.g - col.r);\n"
    "  float a = vn(w.xz * 0.17), b = vn(w.xz * 0.53 + 11.0), c = vn(w.xz * 1.9 + 5.0);\n"
    "  float m = a * 0.6 + b * 0.4;\n"
    "  vec3 t = mix(vec3(0.80, 0.93, 0.83), vec3(1.04, 1.02, 0.95), smoothstep(0.25, 0.75, m));\n"
    "  col *= mix(vec3(1.0), t * (0.95 + 0.10 * c), g);\n"
    "  float llano = smoothstep(0.72, 0.9, abs(n.y));\n"
    "  if (u_mat == 1 && dist < 60.0) {\n"
    "    float f = g * llano * (1.0 - smoothstep(30.0, 60.0, dist));\n"
    "    vec4 d = brote(w.xz, 1.55, 0.74, 3, gx, gy); vec4 e = brote(w.xz + 0.55, 1.05, 0.50, 9, gx, gy);\n"
    "    vec3 lum = mix(vec3(1.0), col * 1.45, 0.35);\n"
    "    col = mix(col, d.rgb * lum, d.a * f); col = mix(col, e.rgb * lum, e.a * f);\n"
    "  }\n"
    "  if (u_out > 0) {\n"
    "    float v = vn(vec2(w.x * 0.16 + w.z * 0.07 - u_time * 0.55, w.z * 0.55 - w.x * 0.12));\n"
    "    col *= 1.0 + g * 0.13 * smoothstep(0.60, 0.92, v);\n"
    "  }\n"
    "  return col;\n"
    "}\n"
    /* sand and snow: the DS paints them as a plain colour. Relief the light of the sun picks out: wide drifts, and up close the wind's
     * ripples (from suelo.png, whose smaller versions flatten them by themselves far away). k: how much of the ground is that. */
    "vec3 relieve(vec3 col, vec3 w, vec3 n, float dist, vec2 gx, vec2 gy, bool nieve, float k) {\n"
    "  float e = esc(); vec2 q = w.xz * e; gx *= e; gy *= e; dist *= e;\n"
    "  mat2 g1 = mat2(0.921, 0.390, -0.390, 0.921), g2 = mat2(0.643, -0.766, 0.766, 0.643);\n"
    "  vec4 A = textureGrad(u_suelo, q / 7.0, gx / 7.0, gy / 7.0), B = textureGrad(u_suelo, g1 * q / 23.0, g1 * gx / 23.0, g1 * gy / 23.0), C = textureGrad(u_suelo, g2 * q / 81.0, g2 * gx / 81.0, g2 * gy / 81.0);\n"
    "  vec4 D = textureGrad(u_suelo, g2 * q / 2.3, g2 * gx / 2.3, g2 * gy / 2.3);\n"
    "  vec2 a = (nieve ? A.ba : A.rg) - 0.5, b = ((nieve ? B.ba : B.rg) - 0.5) * g1, c = (C.ba - 0.5) * g2, g = (D.ba - 0.5) * g2;\n"
    "  float m = smoothstep(0.28, 0.66, vn(q * 0.11 + 3.0)), cerca = 1.0 - smoothstep(10.0, nieve ? 110.0 : 40.0, dist);\n"
    "  vec2 s = nieve ? a * 0.55 + b * 1.05 + c * 1.3 + (A.rg - 0.5) * mix(0.05, 0.42, m) + g * 0.12 * cerca : a * mix(0.20, 0.85, m) + b * 0.40 + c * 1.0 + g * 0.12 * cerca;\n"
    "  s *= smoothstep(0.55, 0.9, abs(n.y)) * k;\n"
    "  float d = dot(s, normalize(u_sunw.xz)) * 2.0;\n"
    "  vec3 V = normalize(u_eye - w);\n"
    "  if (nieve) {\n"
    "    col *= mix(vec3(1.0), vec3(0.925, 0.945, 0.980), k);\n"
    "    col = d < 0.0 ? mix(col, col * mix(vec3(0.76, 0.85, 0.985), vec3(0.65, 0.785, 0.975), cerca), 1.0 - exp(d * 1.7)) : mix(col, vec3(1.0, 0.995, 0.97), 1.0 - exp(-d * 2.2));\n"
    "  } else col = min(col * mix(vec3(1.0), vec3(1.035, 1.03, 1.04), k), 1.0), col = d < 0.0 ? mix(col, col * vec3(0.78, 0.67, 0.56), 1.0 - exp(d * 1.2)) : mix(col, min(col * vec3(1.16, 1.14, 1.18) + 0.04, 1.0), 1.0 - exp(-d * 1.4));\n"
    "  float f = 1.0 - smoothstep(8.0, 34.0, dist); vec2 r = q * 9.0; ivec2 id = ivec2(floor(r)); float h = rnd(id);\n"   /* (glints: a grain here and there, by where it is seen from) */
    "  if (nieve && f > 0.0 && h > 0.965) { vec2 p = abs(fract(r) - 0.5); float g = pow(max(sin(h * 900.0 + dot(V, vec3(31.0, 17.0, 23.0))), 0.0), 10.0) * (1.0 - smoothstep(0.0, 0.30, length(p))); col = mix(col, vec3(1.0), g * f * k * 0.45 * (1.0 - smoothstep(0.12, 0.4, max(length(gx),length(gy))*9.0))); }\n"
    "  return min(col, vec3(1.0));\n"
    "}\n"
    /* the sea under the rails keeps the game's own picture (its cells are some seven units wide there, a dozen times the net used on foot): only the swell, the glints and the sky's reflection are added */
    "vec3 mar_tren(vec3 c, vec3 w, float dist, vec2 gx, vec2 gy) {\n"
    "  float k = esc() / 3.4, t = u_time; w *= k; gx *= k; gy *= k; dist *= k; vec2 f = w.xz * 1.06, fx = gx * 1.06, fy = gy * 1.06; float cerca = 1.0 - smoothstep(6.0, 30.0, dist), linea = u_out == 2 ? smoothstep(0.30, 0.65, c.r) : smoothstep(0.55, 0.72, c.r);\n"
    "  vec2 n = textureGrad(u_agua, f * 0.6 + vec2(0.021, 0.013) * t, fx * 0.6, fy * 0.6).ba + textureGrad(u_agua, f.yx * 1.3 - vec2(0.031, 0.017) * t, fx.yx * 1.3, fy.yx * 1.3).ba - 1.0;\n"
    "  float gran = vn(w.xz * 0.21 + t * 0.05) * 0.6 + vn(w.xz * 0.57 - t * 0.08) * 0.4;\n"
    "  c *= mix(0.93 + 0.13 * gran, 1.0, linea); c += vec3(0.035, 0.085, 0.050) * (n.x + n.y) * cerca * (1.0 - 0.6 * linea);\n"
    "  c = mix(c, vec3(0.45, 0.78, 1.0), textureGrad(u_agua, f * 0.42 + n * 0.05 + vec2(0.010, -0.007) * t, fx * 0.42, fy * 0.42).r * 0.12 * cerca * (1.0 - linea));\n"
    "  vec3 V = normalize(u_eye * k - w), N = normalize(vec3(n.x * 0.55, 1.0, n.y * 0.55));\n"
    "  c = mix(c, vec3(0.42, 0.74, 0.99), pow(1.0 - clamp(dot(V, N), 0.0, 1.0), 5.0) * 0.26);\n"
    /* Filter the specular lobe with the water normals. A grid of point
     * glints toggled at subpixel scale on every step of the train. */
    "  float shine = max(dot(normalize(V + u_sunw), N), 0.0);\n"
    "  c += vec3(1.0, 0.98, 0.88) * smoothstep(0.968, 1.0, shine) * (0.055 + 0.105 * cerca);\n"
    "  return min(u_out == 2 ? c : c * mix(vec3(0.74, 0.895, 1.03), vec3(0.965, 0.985, 1.025), linea * 0.7), vec3(1.0));\n"
    "}\n"
    "vec3 mar(vec3 tinte, vec3 w, float dist, vec2 uv, vec2 dx, vec2 dy) {\n"
    "  float t = u_time; dist *= esc();\n"
    "  vec2 h1 = textureGrad(u_agua, uv + vec2(0.021, 0.013) * t, dx, dy).ba, h2 = textureGrad(u_agua, uv.yx * 2.0 - vec2(0.031, 0.017) * t, dx.yx * 2.0, dy.yx * 2.0).ba;\n"
    "  vec2 n = h1 + h2 - 1.0;\n"
    "  vec4 r1 = textureGrad(u_agua, uv + n * 0.055, dx, dy);\n"
    "  vec4 r2 = textureGrad(u_agua, uv.yx * vec2(1.0, -1.0) + vec2(0.37, 0.11) + n * 0.075 + vec2(0.010, -0.007) * t, dx.yx * vec2(1.0, -1.0), dy.yx * vec2(1.0, -1.0));\n"
    "  float lejos = smoothstep(14.0, 70.0, dist);\n"
    "  float gran = vn(w.xz * 0.09 + t * 0.03) * 0.6 + vn(w.xz * 0.31 - t * 0.05) * 0.4;\n"
    "  vec3 c = mix(vec3(0.21, 0.47, 0.91), vec3(0.33, 0.62, 0.97), smoothstep(0.25, 0.75, gran));\n"
    "  c += vec3(0.05, 0.17, 0.13) * (r1.g * 0.8 + r2.g * 0.35);\n"
    "  c = mix(c, vec3(0.70, 0.93, 1.0), r1.r * mix(0.78, 0.10, lejos));\n"
    "  c = mix(c, vec3(0.42, 0.78, 1.0), r2.r * mix(0.26, 0.04, lejos));\n"
    "  vec3 V = normalize(u_eye - w), N = normalize(vec3(n.x * 0.55, 1.0, n.y * 0.55));\n"
    "  float fr = pow(1.0 - clamp(dot(V, N), 0.0, 1.0), 4.0);\n"
    "  c = mix(c, vec3(0.50, 0.80, 0.98), fr * 0.62);\n"
    "  float s = max(dot(normalize(V + u_sunw), N), 0.0);\n"
    "  c += vec3(1.0, 0.98, 0.88) * smoothstep(0.968, 1.0, s) * mix(0.19, 0.055, lejos);\n"
    "  return min(c, vec3(1.0)) * tinte;\n"
    "}\n"
    "void main() {\n"   /* colours are kept whole (0..1), not cut to the DS's 32 steps: an HD picture's shades and the light's gradients stay smooth */
    "  if (u_pass == 4) {\n"
    "    float dz = u_wbuf != 0 ? 1.0 / gl_FragCoord.w : v_z;\n"
    "    int iz = clamp(int(max(dz, 0.0)) + u_zbias, 0, 0xFFFFFF);\n"
    "    gl_FragDepth = float(iz) / 16777216.0;\n"
    "    o0 = vec4(0.0); o1 = vec4(0.0); o2 = vec4(0.0); return;\n"
    "  }\n"
    "  bool need_col = u_pass != 7 && (u_pass != 3 || u_glowon > 0.0);\n"
    "  int vr = clamp(int(v_col.r + 0.5), 0, 31), ca = u_alpha; float fa = float(u_alpha);\n"
    "  vec3 col = clamp(v_col / 31.0, 0.0, 1.0);\n"
    "  if (need_col && u_mode == 2) {\n"
    "    int t = u_toon[vr];\n"
    "    if ((u_disp & 2) != 0) col = col.rrr;\n"
    "    else col = vec3(float(t & 31), float((t >> 5) & 31), float((t >> 10) & 31)) / 31.0;\n"
    "  }\n"
    "  vec3 wp = vec3(0.0); bool has_wp = false;\n"
    "  if (u_fmt != 0) {\n"
    "    vec4 tx;\n"   /* the texel, 0..31 each */
    "    ivec2 R = u_rsize.x > 0 ? u_rsize : u_tsize;\n"   /* (an enlarged picture is sampled at its own size) */
    "    bool rx = (u_wrap & 1) != 0, ry = (u_wrap & 2) != 0, mx = (u_wrap & 4) != 0, my = (u_wrap & 8) != 0;\n"
    "    bool use_vst = (u_strect.x == 0 && u_strect.z == -2);\n"
    "    vec4 sr = use_vst ? v_strect : vec4(u_strect);\n"
    "    vec2 ra = use_vst ? v_raya : u_raya;\n"
    "    if (u_filt != 0) {\n"
    "      vec2 ts = vec2(u_tsize), uv = (v_st + ra) / 16.0 / ts, dx = dFdx(uv), dy = dFdy(uv), dentro = uv; bool entera = false;\n"
    "      if (sr.z >= sr.x) {\n"   /* (a texture holding several parts: no colour from the parts beside this polygon's) */
    "        vec2 sz = vec2(R), reg = (sr.zw - sr.xy) / 16.0 / ts * sz;\n"   /* (nor from them through the smaller versions: none whose texels are over a quarter of the part) */
    "        float k = min(1.0, max(min(reg.x, reg.y) * 0.25, 1.0) / max(max(length(dx * sz), length(dy * sz)), 1e-6));\n"
    "        bvec2 whole = bvec2(rx && fract(sr.x / 16.0 / ts.x) == 0.0 && fract(sr.z / 16.0 / ts.x) == 0.0, ry && fract(sr.y / 16.0 / ts.y) == 0.0 && fract(sr.w / 16.0 / ts.y) == 0.0);\n"   /* (a whole tile that repeats runs on into the next one) */
    "        if (!all(whole)) { dx *= k; dy *= k; }\n"
    "        vec2 m = vec2(0.5 * clamp(min(length(dx * sz), length(dy * sz)), 1.0, 8.0)) / sz;\n"
    "        if (u_corta != 0) m = 0.5 * clamp(max(abs(dx * sz), abs(dy * sz)), 1.0, 32.0) / sz;\n"
    "        vec2 a = sr.xy / 16.0 / ts, b = sr.zw / 16.0 / ts, lo = a + m, hi = b - m;\n"
    "        vec2 c = mix(clamp(uv, lo, max(lo, hi)), (a + b) * 0.5, lessThan(hi, lo));\n"
    "        entera = any(whole); dentro = c; if (u_corta == 0) uv = mix(c, uv, whole); else uv = c;\n"
    "      }\n"
    "      if (u_mat == 2 && rx && ry && (u_fx & 1) != 0) {\n"
    "        float footprint = max(length(dx * vec2(R)), length(dy * vec2(R)));\n"
    "        float bias = 1.0 + 0.65 * smoothstep(2.0, 12.0, footprint); dx *= bias; dy *= bias;\n"
    "      }\n"
    "      tx = textureGrad(u_tex, uv, dx, dy);\n"
    "      if (need_col && u_mat == 1 && (u_fx & 1) != 0 && rx && ry) {\n"   /* (a meadow's tile: patches of it moved aside, so its repeating isn't seen) */
    "        wp = world(); has_wp = true;\n"
    "        vec2 w = wp.xz * esc(); float q = smoothstep(0.38, 0.62, vn(w * 0.83 + 3.0) * 0.75 + vn(w * 2.7) * 0.25);\n"
    "        tx = mix(tx, textureGrad(u_tex, uv + vec2(0.37, 0.61), dx, dy), q);\n"
    "      }\n"
    "      if (u_hard != 0 && entera && tx.a < 0.996) tx.a = textureGrad(u_tex, dentro, dx, dy).a;\n"   /* (a cut-out: nothing of its opposite side shows as a line along its border) */
    "      if (u_hard != 0) tx.a = recorte(tx.a);\n"
    "      if (u_pass == 8) {\n"
    "        vec2 ox = dFdx(v_own.xy), oy = dFdy(v_own.xy), os = vec2(textureSize(u_propia, 0)), op = v_own.xy;\n"
    "        if (u_rect2.z >= u_rect2.x) { vec2 mg = 0.5 * clamp(max(abs(ox * os), abs(oy * os)), 1.0, 32.0) / os, ot = 16.0 * u_lado, oa = vec2(u_rect2.xy) / ot + mg, ob = vec2(u_rect2.zw) / ot - mg; op = clamp(op, oa, max(oa, ob)); }\n"
    "        vec4 own = textureGrad(u_propia, op, ox, oy);\n"
    "        vec2 qm = uv, om = v_own.xy;\n"   /* (are the two alike here? looked at a DS texel from the border: nothing of the opposite side) */
    "        if (sr.z >= sr.x) qm = clamp(uv, (sr.xy / 16.0 + 1.0) / ts, (sr.zw / 16.0 - 1.0) / ts);\n"
    "        if (u_rect2.z >= u_rect2.x) om = clamp(om, (vec2(u_rect2.xy) / 16.0 + 1.0) / u_lado, (vec2(u_rect2.zw) / 16.0 - 1.0) / u_lado);\n"
    "        vec2 qe = v_st / 16.0 / ts + (1.0 - v_own.z) * u_borde.zw, oe = v_own.xy + (1.0 - v_own.z) * u_borde.xy;\n"   /* (what each has at the joint itself, straight across from here: lines that already meet are left alone) */
    "        if (sr.z >= sr.x) qe = clamp(qe, (sr.xy / 16.0 + 0.5) / ts, (sr.zw / 16.0 - 0.5) / ts);\n"
    "        if (u_rect2.z >= u_rect2.x) oe = clamp(oe, (vec2(u_rect2.xy) / 16.0 + 0.5) / u_lado, (vec2(u_rect2.zw) / 16.0 - 0.5) / u_lado);\n"
    "        float roto = distance(textureLod(u_tex, qe, u_junta.x - 1.5).rgb, textureLod(u_propia, oe, u_junta.y - 1.5).rgb);\n"
    "        float d = distance(textureLod(u_tex, qm, u_junta.x).rgb, textureLod(u_propia, om, u_junta.y).rgb);\n"
    "        g_junta = smoothstep(0.0, 1.0, clamp(v_own.z, 0.0, 1.0)) * (1.0 - smoothstep(0.10, 0.20, d)) * smoothstep(0.02, 0.09, roto) * clamp(0.5 + 3.0 * dot(tx.rgb - own.rgb, vec3(0.3, 0.5, 0.2)), 0.0, 1.0);\n"
    "        if (own.a < 0.99 || tx.a < 0.99) g_junta = 0.0;\n"
    "      }\n"
    "    } else if (u_smooth != 0) {\n"   /* texture filter: the four nearest texels blended; see-through ones lend no colour */
    "      vec2 q = (v_st + ra) / 16.0 * vec2(R) / vec2(u_tsize) - 0.5;\n"
    "      if (sr.z >= sr.x) {\n"   /* (no blending in texels the polygon doesn't use: a texture holding several parts) */
    "        vec2 k = vec2(R) / vec2(u_tsize) / 16.0, lo = sr.xy * k, hi = sr.zw * k;\n"
    "        q = clamp(q, lo, max(lo, hi - 1.0));\n"
    "      }\n"
    "      ivec2 i0 = ivec2(floor(q)); vec2 fr = q - floor(q);\n"
    "      int x0 = wrap(i0.x, R.x, rx, mx), x1 = wrap(i0.x + 1, R.x, rx, mx), y0 = wrap(i0.y, R.y, ry, my), y1 = wrap(i0.y + 1, R.y, ry, my);\n"
    "      vec4 a = vec4(texelFetch(u_tex, ivec2(x0, y0), 0)), b = vec4(texelFetch(u_tex, ivec2(x1, y0), 0));\n"
    "      vec4 c = vec4(texelFetch(u_tex, ivec2(x0, y1), 0)), d = vec4(texelFetch(u_tex, ivec2(x1, y1), 0));\n"
    "      vec4 w = vec4((1.0 - fr.x) * (1.0 - fr.y), fr.x * (1.0 - fr.y), (1.0 - fr.x) * fr.y, fr.x * fr.y);\n"
    "      vec4 v = w * vec4(a.a > 0.0, b.a > 0.0, c.a > 0.0, d.a > 0.0);\n"
    "      float sv = v.x + v.y + v.z + v.w;\n"
    "      tx.rgb = sv > 0.0 ? (a.rgb * v.x + b.rgb * v.y + c.rgb * v.z + d.rgb * v.w) / sv : a.rgb;\n"
    "      tx.a = a.a * w.x + b.a * w.y + c.a * w.z + d.a * w.w;\n"
    "      if (u_hard != 0) tx.a = recorte(tx.a);\n"   /* (on / off transparency stays on / off) */
    "    } else {\n"
    "      int x, y;\n"
    "      if (u_rsize.x > 0) {\n"
    "        x = int(floor(v_st.x * float(R.x) / (16.0 * float(u_tsize.x))));\n"
    "        y = int(floor(v_st.y * float(R.y) / (16.0 * float(u_tsize.y))));\n"
    "      } else { x = int(floor(v_st.x)) >> 4; y = int(floor(v_st.y)) >> 4; }\n"
    "      tx = vec4(texelFetch(u_tex, ivec2(wrap(x, R.x, rx, mx), wrap(y, R.y, ry, my)), 0));\n"
    "    }\n"
    "    if (need_col && u_tint != 0) { vec4 q = vec4(tx.rgb, 1.0); tx.rgb = clamp(vec3(dot(u_tm[0], q), dot(u_tm[1], q), dot(u_tm[2], q)), 0.0, 1.0); }\n"
    "    if (u_mode == 1) { if (need_col) col = mix(col, tx.rgb, tx.a); }\n"
    "    else {\n"
    "      if (need_col) col *= tx.rgb;\n"
    "      fa = tx.a * float(u_alpha);\n"
    "      ca = ((int(tx.a * 31.0 + 0.5) + 1) * (u_alpha + 1) - 1) >> 5;\n"
    "      if (u_filt == 0) fa = float(ca);\n"
    "    }\n"
    "  }\n"
    "  if (need_col && u_mode == 2 && (u_disp & 2) != 0) {\n"
    "    int t = u_toon[vr];\n"
    "    col = min(col + vec3(float(t & 31), float((t >> 5) & 31), float((t >> 10) & 31)) / 31.0, 1.0);\n"
    "  }\n"
    "  vec3 wn = vec3(0.0, 1.0, 0.0); float wd = 0.0;\n"
    "  if (need_col && u_fx != 0) {\n"
    "    if (!has_wp) wp = world();\n"
    "    vec3 gx = dFdx(wp), gy = dFdy(wp); wn = normalize(cross(gx, gy) + vec3(0.0, 1e-9, 0.0)); wd = distance(wp, u_eye);\n"
    "    if (dot(wn, u_eye - wp) < 0.0) wn = -wn;\n"
    "    if ((u_fx & 1) != 0) {\n"
    "      if (u_mat == 4 || u_mat == 3 || u_mat == 10) { vec2 w = wp.xz * esc(); float o = vn(w * 0.5); col *= mix(vec3(1.0), mix(vec3(0.945, 0.945, 0.96), vec3(1.0, 0.995, 0.985), vn(w * 0.23 + 4.0)) * (0.985 + 0.03 * sin((w.y * 1.0 + w.x * 0.35 + o * 3.0) * 5.0) * smoothstep(0.35, 0.7, vn(w * 0.4 + 8.0))), u_mat == 4 ? 1.0 : smoothstep(0.10, 0.25, col.r - col.b) * smoothstep(0.02, 0.08, col.r - col.g)); }\n"
    "      if ((u_fx & 4) != 0 && (u_mat == 4 || u_mat == 8 || u_mat >= 10)) col = relieve(col, wp, wn, wd, gx.xz, gy.xz, u_mat == 8 || u_mat == 11, (u_mat == 10 ? 1.0 - smoothstep(-0.01, 0.07, col.g - col.r) : u_mat == 11 ? smoothstep(0.50, 0.72, min(col.r, min(col.g, col.b))) : 1.0) * (u_out == 2 ? 1.0 : 0.55));\n"
    "      if (u_mat == 1 || u_mat == 3 || u_mat == 10) col = pradera(col, wp, wn, wd, gx.xz, gy.xz);\n"
    "      else if (u_mat == 2 || u_mat == 7) {\n"
    /* The foam and the shallow gradient sit above the sea. Project the
     * view ray to the actual water plane before sampling the moving net.
     * Composite once per surface instead of clipping the net at the sand. */
    "        if (u_marc.a > 0.0 && u_out != 2 && (u_alpha == 31 || u_mat == 7) && abs(wn.y) > 0.6) {\n"
    "          mat2 m = mat2(u_maru.x, u_marv.x, u_maru.y, u_marv.y);\n"
    "          vec3 ray = wp - u_eye; float h = min(ray.y, -0.001), k = (u_sealevel - u_eye.y) / h;\n"
    "          vec2 uv = m * (u_eye.xz + ray.xz * k) + vec2(u_maru.z, u_marv.z);\n"
    "          vec2 dx = m * (gx.xz - ray.xz * (gx.y / h)) * k, dy = m * (gy.xz - ray.xz * (gy.y / h)) * k;\n"
    "          vec2 msz = vec2(textureSize(u_mar, 0));\n"
    "          float mfp = max(length(dx * msz), length(dy * msz)), mb = 1.0 + 0.65 * smoothstep(2.0, 12.0, mfp);\n"
    "          vec3 r = textureGrad(u_mar, uv, dx * mb, dy * mb).rgb * u_marc.rgb;\n"
    "          float foam = u_mat == 7 ? smoothstep(0.45, 0.80, col.r) : 0.0;\n"
    "          col = mix(col, r, u_marc.a * (1.0 + 0.4 * smoothstep(0.30, 0.70, r.r)) * (1.0 - foam)); }\n"
    "        else if (u_mat == 2 && u_out != 2 && u_alpha < 31) fa *= 1.0 + 0.4 * smoothstep(0.30, 0.70, col.r);\n"
    "        vec3 espuma = col; vec2 wuv = v_st / 16.0 / vec2(u_tsize);\n"
    "        vec2 wx = dFdx(wuv), wy = dFdy(wuv); float level = smoothstep(0.45, 0.75, abs(wn.y));\n"
    "        if (level > 0.0) col = mar_tren(espuma, wp, wd, gx.xz, gy.xz);\n"
    "        if (level < 1.0) col = mix(mar(clamp(v_col / 31.0, 0.0, 1.0), wp, wd, wuv, wx, wy), col, level);\n"
    "        if (u_mat == 7) col = mix(col, espuma, smoothstep(0.42, 0.72, espuma.r)); }\n"   /* (the surf: its blue is this same water) */
    "    }\n"
    "  }\n"
    "  if (u_mat == 2 && (u_wrap & 3) == 3 && u_alpha < 31 && u_zbias != 0 && (u_fx & 1) != 0 && u_out != 2 && u_marc.a > 0.0) discard;\n"
    /* The shallow strip slopes through the sand. Keep a continuous blue
     * body beneath the foam while preserving the dry and deep ends. */
    "  if (u_mat == 7 && u_marc.a > 0.0 && (u_fx & 1) != 0 && u_out != 2) {\n"
    "    float af = float(u_alpha) / 31.0, blue = smoothstep(0.10, 0.38, v_st.y / (16.0 * float(u_tsize.y)));\n"
    "    fa = mix(fa, 30.0 * af, blue * smoothstep(3.0 * af, 23.0 * af, fa)); }\n"
    "  if (ca == 0) discard;\n"
    "  if ((u_disp & 4) != 0 && ca <= u_aref) discard;\n"
    "  if (u_pass == 0 || u_pass == 8 ? ca < 31 : ca == 31) discard;\n"
    "#ifdef GL_ARB_sample_shading\n"
    "  if (g_cov < 1.0) { int m = 0, n = int(g_cov * float(u_ms) + 0.5); for (int k = 0; k < n; k++) m |= 1 << k; gl_SampleMask[0] = m; }\n"
    "  else gl_SampleMask[0] = -1;\n"
    "#else\n"
    "  if (g_cov < 0.5) discard;\n"
    "#endif\n"
    "  float dz = u_wbuf != 0 ? 1.0 / gl_FragCoord.w : v_z;\n"
    "  int iz = clamp(int(max(dz, 0.0)) + u_zbias, 0, 0xFFFFFF);\n"
    "  gl_FragDepth = float(iz) / 16777216.0;\n"
    "  vec3 c = col;\n"
    "  if (u_sun == 2 && u_mat != 6 && (u_pass == 0 || u_pass == 8)) {\n"
    "    float luz = u_mat == 9 ? 1.0 : sunlit();\n"   /* (9: the glow of a doorway, light itself: only its solid middle would take the shadow, with a ragged edge) */
    "    if ((u_fx & 2) != 0 && u_mat != 6 && u_mat != 9) {\n"
    "      if (u_out > 0) { float nb = vn(wp.xz * 0.045 + vec2(0.035, 0.018) * u_time) * 0.62 + vn(wp.xz * 0.12 + vec2(0.06, 0.02) * u_time + 9.0) * 0.38;\n"
    "        luz = min(luz, 1.0 - 0.48 * smoothstep(0.56, 0.76, nb) * (1.0 - smoothstep(90.0, 160.0, wd))); }\n"
    "      float ns = dot(wn, u_sunw), pared = u_mat == 5 ? 0.0 : 1.0 - smoothstep(0.35, 0.7, abs(wn.y));\n"
    "      if (u_mat == 1 || u_mat == 3 || u_mat == 4 || u_mat == 8 || u_mat == 10 || u_mat == 11) luz = mix(1.0, luz, smoothstep(0.05, 0.35, ns));\n"   /* (a bank turned away from the sun: its own shadow's edge is ragged, and the game's picture is already darker there) */
    "      float cara = u_mat == 5 || u_mat == 2 || u_mat == 7 ? 1.0 : mix(0.84, 1.0, smoothstep(-0.35, 0.55, ns));\n"
    "      c *= mix(mix(u_mat == 5 ? vec3(0.78, 0.73, 0.76) : vec3(0.60, 0.69, 0.82), vec3(0.83, 0.82, 0.81), pared), vec3(1.045, 1.015, 0.965) * cara, luz);\n"
    "    } else {\n"
    "      vec3 shade = mix(vec3(u_sdark), vec3(1.0), vec3(0.0, 0.10, 0.28));\n"
    "      c *= mix(shade, vec3(1.0), luz);\n"
    "    }\n"
    "  } else if (u_sun == 1 && need_col && u_pass != 3) c *= mix(u_sdark, 1.0, sunlit());\n"
    "  float edge = 0.0;\n"
    "  if (u_pass == 0) {\n"
    "    if (u_nedge < 0) {\n"
    "      if (v_ydist.x < 1.0 || v_ydist.y <= 1.0 || min(min(v_edist.x, v_edist.y), min(v_edist.z, v_edist.w)) < 1.0) edge = 1.0;\n"
    "    } else if (u_nedge > 0 || u_yr.x > -1e8) {\n"
    "      vec2 p = gl_FragCoord.xy / float(u_S);\n"
    "      if (p.y < u_yr.x + 1.0 || p.y >= u_yr.y - 1.0) edge = 1.0;\n"
    "      for (int k = 0; k < u_nedge; k++) if (dot(u_edge[k], vec3(p, 1.0)) < 1.0) edge = 1.0;\n"
    "    }\n"
    "  }\n"
    "  o2 = vec4(0.0);\n"
    "  if (u_pass == 3 && u_glowon > 0.0) {\n"   /* (glow: how bright the light is, past a threshold, times how much of it shows) */
    "    float lum = max(max(c.r, c.g), c.b) * 0.6 + dot(c, vec3(0.3, 0.5, 0.2)) * 0.4;\n"
    "    o2 = vec4(c * smoothstep(u_glowlo, 1.0, lum) * pow(float(ca) / 31.0, 2.0) * u_glowon, 1.0);\n"
    "  }\n"
    "  if (u_pass == 0) { o0 = vec4(c, 1.0); o1 = vec4(1.0, u_mat == 5 ? 0.2 + 0.6 * float(u_nofog) : float(u_nofog), float(u_polyid) / 63.0, edge); }\n"
    "  else if (u_pass == 8) { o0 = vec4(c, g_junta); o1 = vec4(0.0); }\n"
    "  else if (u_pass == 1) { float k = (fa + 1.0) / 32.0; o0 = vec4(c * k, k); o1 = vec4(0.0, 0.0, 0.0, 1.0 - 0.45 * float(ca) / 31.0); }\n"
    "  else if (u_pass == 3) { o0 = vec4(0.0); o1 = vec4(float(ca) / 31.0, float(u_nofog), 0.0, float(u_polyid) / 255.0); }\n"   /* (alpha: a translucent polygon's ID, under 0.5; an opaque pixel's edge flag is 1 and stays: the larger is kept) */
    "  else if (u_pass == 7) { o0 = vec4(0.0); o1 = vec4(0.0, 0.0, 0.0, 1.0 - 0.45 * float(ca) / 31.0); }\n"   /* (GL_MIN over an opaque pixel's edge flag, 1: stays over 0.5; an ID, under 0.5, is left as it was) */
    "  else { o0 = vec4(c, 1.0); o1 = vec4(0.0); }\n"
    "}\n";

const char *k_post_vs =
    "#version 330 core\n"
    "void main() { vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2); gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); }\n";

/* edge marking, fog, the samples averaged; out: RGB555 | 0x8000 (low, high byte), alpha */
static const char *k_post_fs =
    "#version 330 core\n"
    "uniform sampler2DMS u_c0, u_c1, u_z;\n"
    "uniform int u_ns, u_S, u_disp, u_cid, u_fogshift, u_fogofs, u_fino;\n"
    "uniform ivec2 u_dim;\n"
    "uniform vec3 u_edgec[8];\n"
    "uniform int u_fogd[32];\n"
    "uniform vec4 u_fogc;\n"
    "uniform sampler2D u_ao; uniform int u_aoon, u_wb; uniform vec4 u_lens; uniform vec2 u_ldir;\n"   /* new light: the soft shade where things meet, and a lit rim on people */
    "float prof(ivec2 p, int i) { float r = texelFetch(u_z, clamp(p, ivec2(0), u_dim - 1), i).r; return u_wb != 0 ? r * 4096.0 : u_lens.w / min(r * 2.0 - (16383.0 / 16384.0 - u_lens.z), -1e-5); }\n"
    "layout(location=0) out vec4 o; layout(location=1) out vec4 o_full;\n"   /* (o: RGB555 for what reads the picture in memory; o_full: every shade, for the window) */
    "vec4 fog(vec4 ca, float z) {\n"   /* ca: rgb, alpha 0..31 */
    "  int dz = int(z * 16777216.0) >> 9, rel = dz - u_fogofs, sh = max(10 - u_fogshift, 0), d;\n"
    "  if (rel < 0) d = u_fogd[0];\n"
    "  else { int i = rel >> sh; if (i >= 31) d = u_fogd[31]; else { int df = u_fogd[i + 1] - u_fogd[i], rem = rel & ((1 << sh) - 1); d = u_fogd[i] + (df >= 0 ? (df * rem) >> sh : -((-df * rem) >> sh)); } }\n"
    "  if (d >= 127) d = 128;\n"
    "  float f = float(d);\n"
    "  if ((u_disp & 0x40) == 0) ca.rgb = (u_fogc.rgb * f + ca.rgb * (128.0 - f)) * (1.0 / 128.0);\n"
    "  ca.a = floor((u_fogc.a * f + ca.a * (128.0 - f)) * (1.0 / 128.0));\n"
    "  return ca;\n"
    "}\n"
    "const vec2 k_dir[16] = vec2[16](\n"
    "  vec2( 1.0000000,  0.0000000), vec2( 0.7071068,  0.7071068), vec2( 0.0000000,  1.0000000), vec2(-0.7071068,  0.7071068),\n"
    "  vec2(-1.0000000,  0.0000000), vec2(-0.7071068, -0.7071068), vec2( 0.0000000, -1.0000000), vec2( 0.7071068, -0.7071068),\n"
    "  vec2( 0.9238795,  0.3826834), vec2( 0.3826834,  0.9238795), vec2(-0.3826834,  0.9238795), vec2(-0.9238795,  0.3826834),\n"
    "  vec2(-0.9238795, -0.3826834), vec2(-0.3826834, -0.9238795), vec2( 0.3826834, -0.9238795), vec2( 0.9238795, -0.3826834)\n"
    ");\n"
    "void main() {\n"
    "  ivec2 p = ivec2(gl_FragCoord.xy);\n"
    "  int ns = (u_disp & 0x10) != 0 || u_fino != 0 ? u_ns : 1;\n"
    "  vec3 acc = vec3(0.0); float wn = 0.0, asum = 0.0, fS = float(u_S);\n"
    "  vec3 ao = vec3(1.0);\n"
    "  if (u_aoon != 0) ao = mix(vec3(0.40, 0.42, 0.56), vec3(1.0), texture(u_ao, gl_FragCoord.xy / vec2(u_dim)).r);\n"
    "  vec4 k1 = vec4(0.0);\n"
    "  for (int i = 0; i < ns; i++) {\n"
    "    vec4 c0 = texelFetch(u_c0, p, i), c1 = texelFetch(u_c1, p, i);\n"
    "    if (i == 0) k1 = c1;\n"
    "    float z = texelFetch(u_z, p, i).r;\n"
    "    vec4 c = vec4(c0.rgb * 31.0 * ao, floor(c1.r * 31.0 + 0.5));\n"
    "    if (u_aoon != 0 && abs(abs(c1.g - 0.5) - 0.3) < 0.08 && c1.a > 0.0) {\n"
    "      float w = prof(p, i), q = prof(p + ivec2(round(u_ldir * clamp(fS * 9.0 / w, 1.0, fS * 1.3))), i);\n"
    "      if (q > w + 0.45) c.rgb = min(c.rgb * 1.16 + vec3(5.6, 5.2, 3.9), vec3(31.0));\n"
    "    }\n"
    "    bool e = false; vec4 nc = vec4(0.0);\n"
    "    if (u_fino != 0 && (u_disp & 0x20) != 0 && c1.a > 0.5) {\n"   /* the remaster's outline: round, and each sample reaches a little farther, so that it fades at its inner side */
    "      int id = int(c1.b * 63.0 + 0.5), base = (i & 1) << 3; float r = fS * mix(0.35, 0.85, (float(i) + 0.5) / float(ns)), r2 = r + max(0.45 * fS, 2.0); bool m = false;\n"
    "      for (int k = 0; k < 8 && !m; k++) {\n"
    "        vec2 d = k_dir[base + k]; ivec2 q = p + ivec2(round(d * r)), l = p + ivec2(round(d * r2));\n"
    "        if (q.x < 0 || q.y < 0 || q.x >= u_dim.x || q.y >= u_dim.y) continue;\n"
    "        m = int(texelFetch(u_c1, q, i).b * 63.0 + 0.5) != id && z < texelFetch(u_z, q, i).r;\n"   /* (and still farther: a gap a pixel wide would be repeated around itself as dots) */
    "        if (m && l.x >= 0 && l.y >= 0 && l.x < u_dim.x && l.y < u_dim.y) m = int(texelFetch(u_c1, l, i).b * 63.0 + 0.5) != id;\n"
    "      }\n"
    "      if (m) c.rgb = mix(c.rgb, u_edgec[id >> 3], 0.62 * clamp((c1.a - 0.55) / 0.45, 0.0, 1.0));\n"   /* (seen through a beam of light or a sheet of water: only as much as they let through) */
    "    } else if ((u_disp & 0x20) != 0 && c1.a > 0.5) {\n"
    "      int id = int(c1.b * 63.0 + 0.5);\n"
    "      for (int k = 0; k < 4 && !e; k++) {\n"
    "        ivec2 q = p + (k == 0 ? ivec2(-u_S, 0) : k == 1 ? ivec2(u_S, 0) : k == 2 ? ivec2(0, -u_S) : ivec2(0, u_S));\n"
    "        if (q.x < 0 || q.y < 0 || q.x >= u_dim.x || q.y >= u_dim.y) { if (id != u_cid) e = true; continue; }\n"
    "        vec4 n1 = texelFetch(u_c1, q, i);\n"
    "        if (int(n1.b * 63.0 + 0.5) != id && z < texelFetch(u_z, q, i).r) {\n"
    "          e = true; nc = vec4(texelFetch(u_c0, q, i).rgb * 31.0, floor(n1.r * 31.0 + 0.5));\n"
    "        }\n"
    "      }\n"
    "      if (e) c.rgb = u_edgec[id >> 3];\n"
    "    }\n"
    "    if ((u_disp & 0x80) != 0 && c1.g < 0.5) c = fog(c, z);\n"
    "    if (e && (u_disp & 0x10) != 0) {\n"   /* the DS: an edge-marked pixel is half covered */
    "      if (nc.a > 0.0) c.rgb = (c.rgb * 17.0 + nc.rgb * 15.0) / 32.0;\n"
    "      c.a = floor((c.a * 17.0 + nc.a * 15.0) / 32.0);\n"
    "    }\n"
    "    if (c.a > 0.0) { acc += c.rgb; wn += 1.0; }\n"
    "    asum += c.a;\n"
    "  }\n"
    "  int a = int(asum / float(ns) + 0.5);\n"
    "  ivec3 ci = wn > 0.0 ? clamp(ivec3(acc / wn + 0.5), 0, 31) : ivec3(0);\n"
    "  o_full = vec4(wn > 0.0 ? clamp(acc / wn / 31.0, 0.0, 1.0) : vec3(0.0), 1.0);\n"
    "  int v = a > 0 ? (ci.r | ci.g << 5 | ci.b << 10 | 0x8000) : 0;\n"
    "  int tid = k1.a < 0.5 ? int(k1.a * 255.0 + 0.5) : 0;\n"
    "  o = vec4(float(v & 255), float(v >> 8), float(a), float(tid != 0 ? tid : int(k1.b * 63.0 + 0.5))) / 255.0;\n"
    "}\n";

GLuint g_vao, g_vbo;
static GLuint g_ibo;
static GLuint g_evbo;
static GLuint g_prog, g_post, g_sprog, g_jvao, g_jvbo;
PolyUniforms g_poly_uniforms;
static struct { GLint lm, mode, fmt, wrap, light, tsize, rsize; } SH;
static struct { GLint c1, z, ns, S, disp, cid, fogshift, fogofs, dim, edgec, fogd, fogc, ao, aoon, wb, lens, ldir, fino; } P;

static GLuint compile(GLenum kind, const char *src) {
    GLuint s = qCreateShader(kind);
    qShaderSource(s, 1, &src, NULL);
    qCompileShader(s);
    GLint ok = 0; qGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { char log[2048]; qGetShaderInfoLog(s, sizeof log, NULL, log); fprintf(stderr, "[gl3d] shader: %s\n", log); return 0; }
    return s;
}
GLuint gl3d_link(const char *vs, const char *fs) {
    GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) return 0;
    GLuint p = qCreateProgram();
    qAttachShader(p, v); qAttachShader(p, f); qLinkProgram(p);
    qDeleteShader(v); qDeleteShader(f);
    GLint ok = 0; qGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { char log[2048]; qGetProgramInfoLog(p, sizeof log, NULL, log); fprintf(stderr, "[gl3d] link: %s\n", log); return 0; }
    return p;
}

static void (APIENTRY *qBlendEquationSeparate)(GLenum, GLenum);
const char *g_missing;
int gl3d_load_funcs(void) {
    if (g_funcs_ok) return 1;
#define X(ret, name, args) q##name = (ret (APIENTRY *) args)SDL_GL_GetProcAddress("gl" #name); if (!q##name) { g_missing = "gl" #name; return 0; }
    GLFUNCS
#undef X
    qBlendEquationSeparate = (void (APIENTRY *)(GLenum, GLenum))SDL_GL_GetProcAddress("glBlendEquationSeparate");
    g_funcs_ok = 1;
    return 1;
}

void gl3d_attributes(int double_buffer) {
    SDL_GL_ResetAttributes();
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, double_buffer);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);
}

void gl3d_vertices(GLuint *vao, GLuint *vbo, int seam) {
    static const int widths[] = {4, 3, 2, 3, 3};
    int stride = (VTXF + (seam ? 3 : 0)) * sizeof(float);
    qGenVertexArrays(1, vao);
    qBindVertexArray(*vao);
    qGenBuffers(1, vbo);
    qBindBuffer(GL_ARRAY_BUFFER, *vbo);
    for (int i = 0, at = 0; i < 4 + seam; i++) {
        qVertexAttribPointer(i, widths[i], GL_FLOAT, GL_FALSE, stride, (void *)(at * sizeof(float)));
        qEnableVertexAttribArray(i);
        at += widths[i];
    }
}

static void samplers_make(void);
static int init(void) {
    if (!SDL_WasInit(SDL_INIT_VIDEO) && SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) { fail("no video"); return 0; }
    if (g_sctx) {   /* the game window's context */
        g_win = g_swin; g_ctx = g_sctx;
        SDL_GL_MakeCurrent(g_win, g_ctx);
        goto have_context;
    }
    gl3d_attributes(0);
    SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 0);
    SDL_GLContext before = SDL_GL_GetCurrentContext(); SDL_Window *bwin = SDL_GL_GetCurrentWindow();
    g_win = SDL_CreateWindow("ph-gl3d", 0, 0, 16, 16, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (g_win) g_ctx = SDL_GL_CreateContext(g_win);
    SDL_GL_ResetAttributes();
    if (!g_win || !g_ctx) {
        char why[128]; snprintf(why, sizeof why, "no OpenGL 3.3 (%s)", SDL_GetError()); fail(why);
        if (g_win) SDL_DestroyWindow(g_win);
        g_win = NULL;
        if (before) SDL_GL_MakeCurrent(bwin, before);
        return 0;
    }
have_context:
    if (!gl3d_load_funcs()) { char why[96]; snprintf(why, sizeof why, "OpenGL is missing %s", g_missing); fail(why); return 0; }
    g_prog = gl3d_link(k_poly_vs, k_poly_fs);
    g_post = gl3d_link(k_post_vs, k_post_fs);
    g_sprog = gl3d_link(k_shadow_vs, k_shadow_fs);
    if (!g_prog || !g_post || !g_sprog) { fail("the shaders didn't compile"); return 0; }
#define L(f) g_poly_uniforms.f = qGetUniformLocation(g_prog, "u_" #f);
    L(size) L(pass) L(mode) L(alpha) L(polyid) L(fmt) L(wrap) L(disp) L(aref) L(wbuf) L(zbias) L(nofog) L(S) L(nedge)
    L(tsize) L(rsize) L(toon) L(edge) L(yr) L(smooth) L(hard) L(strect) L(raya) L(lm) L(sun) L(smap) L(sdark) L(stex) L(sbias) L(sreach) L(glowlo) L(glowon) L(filt)
    L(mat) L(mar) L(sealevel) L(maru) L(marv) L(marc) L(fx) L(out) L(time) L(wm) L(eye) L(sunw) L(agua) L(brotes) L(suelo) L(ms) L(tint) L(tm) L(propia) L(junta) L(lado) L(borde) L(rect2) L(corta)
#undef L
#define L(f) SH.f = qGetUniformLocation(g_sprog, "u_" #f);
    L(lm) L(mode) L(fmt) L(wrap) L(light) L(tsize) L(rsize)
#undef L
#define L(f) P.f = qGetUniformLocation(g_post, "u_" #f);
    L(c1) L(z) L(ns) L(S) L(disp) L(cid) L(fogshift) L(fogofs) L(dim) L(edgec) L(fogd) L(fogc) L(ao) L(aoon) L(wb) L(lens) L(ldir) L(fino)
#undef L
    /* Sampler units are fixed for the life of each program. Unit zero is the link default. */
    qUseProgram(g_prog);
    qUniform1i(g_poly_uniforms.smap, 5);
    qUniform1i(g_poly_uniforms.propia, 10); qUniform1i(g_poly_uniforms.mar, 9); qUniform1i(g_poly_uniforms.suelo, 8);
    qUniform1i(g_poly_uniforms.agua, 6); qUniform1i(g_poly_uniforms.brotes, 7);
    qUniform1f(g_poly_uniforms.glowlo, 0.42f);
    qUseProgram(g_post);
    qUniform1i(P.c1, 1); qUniform1i(P.z, 2); qUniform1i(P.ao, 3);
    qUseProgram(0);
    samplers_make();
    gl3d_vertices(&g_vao, &g_vbo, 0);
    qGenBuffers(1, &g_ibo);
    qGenBuffers(1, &g_evbo);
    qBindBuffer(GL_ARRAY_BUFFER, g_evbo);
    qVertexAttribPointer(5, 4, GL_FLOAT, GL_FALSE, 12 * sizeof(float), (void *)0);
    qEnableVertexAttribArray(5);
    qVertexAttribPointer(6, 2, GL_FLOAT, GL_FALSE, 12 * sizeof(float), (void *)(4 * sizeof(float)));
    qEnableVertexAttribArray(6);
    qVertexAttribPointer(7, 4, GL_FLOAT, GL_FALSE, 12 * sizeof(float), (void *)(6 * sizeof(float)));
    qEnableVertexAttribArray(7);
    qVertexAttribPointer(8, 2, GL_FLOAT, GL_FALSE, 12 * sizeof(float), (void *)(10 * sizeof(float)));
    qEnableVertexAttribArray(8);
    qBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    gl3d_vertices(&g_jvao, &g_jvbo, 1);
    snprintf(g_info, sizeof g_info, "%s", (const char *)qGetString(GL_RENDERER));
    fprintf(stderr, "[gl3d] %s, OpenGL %s\n", g_info, (const char *)qGetString(GL_VERSION));
    g_state = 1;
    return 1;
}

/* ---------------------------------------------------------------- targets */
static GLuint g_fbo, g_t0, g_t1;
GLuint g_tz, g_t2, g_ofbo[3], g_otex[3], g_ofull[3];
int g_tw, g_th;
static int g_ns;
GlPicture g_opic[3];
/* the full-colour picture beside a packed one (attachment 1 of the bound framebuffer) */
void gl3d_full_target(GLuint tex, int w, int h) {
    static const GLenum two[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
    qBindTexture(GL_TEXTURE_2D, tex);
    qTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    qFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, tex, 0);
    qDrawBuffers(2, two);
}
static int targets(int w, int h, int S) {
    int ns = S <= 6 ? 4 : 2;   /* (the DS's anti-aliasing; fewer samples where pixels are small) */
    GLint maxs = 1; qGetIntegerv(GL_MAX_COLOR_TEXTURE_SAMPLES, &maxs);
    GLint maxd = 1; qGetIntegerv(GL_MAX_DEPTH_TEXTURE_SAMPLES, &maxd);
    if (ns > maxs) ns = maxs;
    if (ns > maxd) ns = maxd;
    if (ns < 1) ns = 1;
    if (w == g_tw && h == g_th && ns == g_ns) return 1;
    if (g_fbo) { qDeleteFramebuffers(1, &g_fbo); qDeleteFramebuffers(3, g_ofbo); GLuint t[10] = {g_t0, g_t1, g_tz, g_otex[0], g_otex[1], g_otex[2], g_t2, g_ofull[0], g_ofull[1], g_ofull[2]}; qDeleteTextures(10, t); }
    memset(g_opic, 0, sizeof g_opic);
    qGenFramebuffers(1, &g_fbo); qBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
    GLuint *tex[4] = {&g_t0, &g_t1, &g_tz, &g_t2};
    GLenum fmt[4] = {GL_RGBA8, GL_RGBA8, GL_DEPTH32F_STENCIL8, GL_RGBA8}, at[4] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_DEPTH_STENCIL_ATTACHMENT, GL_COLOR_ATTACHMENT2};
    for (int i = 0; i < 4; i++) {
        qGenTextures(1, tex[i]);
        qBindTexture(GL_TEXTURE_2D_MULTISAMPLE, *tex[i]);
        qTexImage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, ns, fmt[i], w, h, GL_TRUE);
        qFramebufferTexture2D(GL_FRAMEBUFFER, at[i], GL_TEXTURE_2D_MULTISAMPLE, *tex[i], 0);
    }
    GLenum bufs[3] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2};
    qDrawBuffers(3, bufs);
    if (qCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { fail("the graphics card won't draw into the picture buffers"); return 0; }
    qGenFramebuffers(3, g_ofbo); qGenTextures(3, g_otex); qGenTextures(3, g_ofull);
    for (int i = 0; i < 3; i++) {
        qBindFramebuffer(GL_FRAMEBUFFER, g_ofbo[i]);
        qBindTexture(GL_TEXTURE_2D, g_otex[i]);
        qTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        qFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_otex[i], 0);
        gl3d_full_target(g_ofull[i], w, h);
        if (qCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { fail("the graphics card won't draw into the output picture"); return 0; }
    }
    g_tw = w; g_th = h; g_ns = ns;
    return 1;
}

/* ---------------------------------------------------------------- textures
 * Each texture is decoded once (the DS's own decoder, gpu3d.c) and kept on the card,
 * found again by what it looks like (its hash), so a texture that changes in VRAM is
 * decoded again and one that moves isn't. */
enum { NCACHE = 8192, NMEMO = 1024 };
typedef struct { u64 hash; GLuint id; int w, h; u64 used; size_t bytes; u8 big, rim, opaque; } CTex;   /* big: enlarged (a pack's picture or a filter): sampled by its own size; rim: see soft_rim; opaque: every texel has alpha 255 */
static CTex g_cache[NCACHE];
static int g_ncached;
static u32 g_evict_gen;
static struct { u32 key, pltt; u64 frame; const TexRepl *repl; CTex *t; } g_memo[NMEMO];
u64 g_pictures;                               /* pictures drawn (never goes back, as g_frames does with a loaded state) */
static size_t g_tex_bytes;                       /* what they take on the card (mipmaps included) */
#define TEX_BUDGET ((size_t)1536 << 20)          /* over this, the ones unused for two seconds go, the oldest first */
static u8 *g_dec;
static size_t g_decsz;

static CTex *cache_find(u64 h) {
    for (u32 i = (u32)h & (NCACHE - 1), n = 0; n < NCACHE; i = (i + 1) & (NCACHE - 1), n++) {
        if (!g_cache[i].id) return &g_cache[i];
        if (g_cache[i].hash == h) return &g_cache[i];
    }
    return NULL;
}
/* Rounding, seams, animated palettes and uploads read the same VRAM
 * during a draw. Share the result only within that picture. tex_hash
 * ignores UV generation and wrapping, but uses the format and palette. */
typedef struct { u32 key, pltt; u64 at, value; } PictureHash;
static PictureHash *picture_slot(const Poly *p) {
    static PictureHash memo[NMEMO];
    u32 key = p->tex & 0x3FF0FFFFu;
    u32 h = key * 2654435761u ^ p->pltt * 40503u;
    h ^= h >> 16;
    for (int i = 0; i < 8; i++) {
        PictureHash *e = &memo[(h + i) & (NMEMO - 1)];
        if (e->at != g_pictures || (e->key == key && e->pltt == p->pltt)) return e;
    }
    return NULL;   /* crowded bucket: use the original calculation */
}
u64 gl3d_picture_hash(const Poly *p, const GlFrame *f) {
    PictureHash *e = picture_slot(p);
    if (!e) return f->hash(p);
    if (e->at != g_pictures) {
        e->key = p->tex & 0x3FF0FFFFu; e->pltt = p->pltt; e->at = g_pictures;
        e->value = f->hash(p);
    }
    return e->value;
}

/* The render thread owns the table and GL. Workers only read the frozen
 * texture pages and write one distinct value each. pool_run_n joins them
 * before any draw, palette update or texture upload can consult the table. */
void pool_run_n(void (*fn)(void *, int, int), void *ctx, int bands);
typedef struct { const Poly *p; PictureHash *slot; } HashJob;
typedef struct { const GlFrame *frame; HashJob job[512]; } HashBatch;
static void hash_texture(void *data, int i, int count) {
    HashBatch *batch = data;
    const HashJob *job = &batch->job[i];
    (void)count;
    job->slot->value = batch->frame->hash(job->p);
}
static void prepare_hashes(const Poly *const *order, int n, const GlFrame *f) {
    if (n < 64 || !(f->disp3d & 1)) return;
    HashBatch batch;
    batch.frame = f;
    int count = 0;
    for (int i = 0; i < n && count < 512; i++) {
        const Poly *p = order[i];
        if (!((p->tex >> 26) & 7)) continue;
        PictureHash *e = picture_slot(p);
        if (!e || e->at == g_pictures) continue;
        e->key = p->tex & 0x3FF0FFFFu; e->pltt = p->pltt; e->at = g_pictures;
        batch.job[count++] = (HashJob){p, e};
    }
    if (count >= 8) pool_run_n(hash_texture, &batch, count);
    else for (int i = 0; i < count; i++) hash_texture(&batch, i, count);
}

static void cache_evict(u64 idle) {   /* the ones not used for `idle` frames */
    static CTex keep[NCACHE]; int n = 0;
    for (int i = 0; i < NCACHE; i++) {
        if (!g_cache[i].id) continue;
        if (g_pictures - g_cache[i].used > idle) { qDeleteTextures(1, &g_cache[i].id); g_tex_bytes -= g_cache[i].bytes; }
        else keep[n++] = g_cache[i];
    }
    memset(g_cache, 0, sizeof g_cache); g_ncached = 0;
    for (int i = 0; i < n; i++) { CTex *c = cache_find(keep[i].hash); *c = keep[i]; g_ncached++; }
    memset(g_memo, 0, sizeof g_memo);
    g_evict_gen++;
}
/* An enlarged picture's see-through texels take the colour of the solid ones near them (push and pull: averages of
 * halved pictures, then back up), so the card's filter and the mipmaps don't draw dark rims around cut-outs. */
void tex_bleed(u8 *d, int w, int h) {
    int any = 0;
    for (size_t i = 0, n = (size_t)w * h; i < n; i++) if (!d[i * 4 + 3]) { any = 1; break; }
    if (!any || (w < 2 && h < 2)) return;
    int W = (w + 1) / 2, H = (h + 1) / 2;
    u8 *s = malloc((size_t)W * H * 4); if (!s) return;
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        u32 r = 0, g = 0, b = 0, a = 0;
        for (int j = 0; j < 2; j++) for (int i = 0; i < 2; i++) {
            int px = x * 2 + i < w ? x * 2 + i : w - 1, py = y * 2 + j < h ? y * 2 + j : h - 1;
            const u8 *q = &d[((size_t)py * w + px) * 4]; r += q[0] * q[3]; g += q[1] * q[3]; b += q[2] * q[3]; a += q[3];
        }
        u8 *o = &s[((size_t)y * W + x) * 4];
        o[0] = a ? (u8)(r / a) : 0; o[1] = a ? (u8)(g / a) : 0; o[2] = a ? (u8)(b / a) : 0; o[3] = a ? (u8)(a / 4 ? a / 4 : 1) : 0;
    }
    tex_bleed(s, W, H);
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        u8 *o = &d[((size_t)y * w + x) * 4];
        if (!o[3]) memcpy(o, &s[((size_t)(y / 2) * W + x / 2) * 4], 3);
    }
    free(s);
}
/* the DS's 0..31 colours and alpha as 0..255 (what the card keeps) */
static void widen(u8 *d, size_t n) {
    static u8 t[32]; if (!t[31]) for (int i = 0; i < 32; i++) t[i] = (u8)((i * 255 + 15) / 31);
    for (size_t i = 0; i < n * 4; i++) d[i] = t[d[i] & 31];
}
/* the bound texture's picture; big: an enlarged one, with its smaller versions for the distance */
static void tex_send(CTex *c, const u8 *d, int w, int h, int last_mip, int known_opaque) {
    int big = last_mip > 0;
    u8 opq = known_opaque >= 0 ? (u8)known_opaque : 1;
    if (known_opaque < 0)
        for (size_t i = 0, n = (size_t)w * h; i < n; i++) if (d[i * 4 + 3] != 255) { opq = 0; break; }
    qPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, big ? GL_LINEAR_MIPMAP_LINEAR : GL_NEAREST);
    qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, big ? GL_LINEAR : GL_NEAREST);
    qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, last_mip);
    qTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, d);
    if (big) qGenerateMipmap(GL_TEXTURE_2D);
    g_tex_bytes -= c->bytes; c->bytes = (size_t)w * h * 4 * (big ? 4 : 3) / 3; g_tex_bytes += c->bytes;
    c->w = w; c->h = h; c->big = (u8)big; c->opaque = opq;
}
/* how the card reads an enlarged picture, for each way the DS repeats a texture (across, down: clamp, repeat, mirror) */
static GLuint g_samp[3][3], g_samp_now;
static void samplers_make(void) {
    static const GLint w[3] = {GL_CLAMP_TO_EDGE, GL_REPEAT, GL_MIRRORED_REPEAT};
    while (qGetError() != GL_NO_ERROR) {}
    GLfloat an = 0; qGetFloatv(0x84FF /* GL_MAX_TEXTURE_MAX_ANISOTROPY */, &an);
    if (qGetError() != GL_NO_ERROR || an < 1) an = 1;
    if (an > 16) an = 16;
    qGenSamplers(9, &g_samp[0][0]);
    for (int x = 0; x < 3; x++) for (int y = 0; y < 3; y++) {
        GLuint s = g_samp[x][y];
        qSamplerParameteri(s, GL_TEXTURE_WRAP_S, w[x]); qSamplerParameteri(s, GL_TEXTURE_WRAP_T, w[y]);
        qSamplerParameteri(s, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR); qSamplerParameteri(s, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        if (an > 1) qSamplerParameterf(s, 0x84FE /* GL_TEXTURE_MAX_ANISOTROPY */, an);
    }
}
static void samp_set(int on, u32 tp) {   /* tp: the texture word's repeat (bits 16, 17) and mirror (18, 19) bits */
    GLuint s = on ? g_samp[tp >> 16 & 1 ? (tp >> 18 & 1 ? 2 : 1) : 0][tp >> 17 & 1 ? (tp >> 19 & 1 ? 2 : 1) : 0] : 0;
    if (s != g_samp_now) { g_samp_now = s; qBindSampler(0, s); }
}
static int g_uploads, g_draws;
static double g_tf_ms; static int g_tf_n;   /* time spent enlarging textures (PH_HDPROF) */
double g_tf_frame_ms;   /* ... and since gpu3d.c last looked (the speed check leaves it out) */
/* Textures that keep changing (animated ones: water, fire, flashing; the game rewrites the same
 * place in VRAM): a filter enlarges each new picture on the processor, many times a second,
 * which stutters. A place whose picture changed twice within two seconds is left unfiltered. */
static struct { u32 key, pltt; u64 h, at; u8 n; } g_place[1024];
static int changing(u32 key, u32 pltt, u64 h) {
    u32 i = ((key * 2654435761u) ^ (pltt * 2246822519u)) >> 22;
    if (g_place[i].key != key || g_place[i].pltt != pltt) {
        g_place[i].key = key; g_place[i].pltt = pltt; g_place[i].h = h; g_place[i].at = g_frames; g_place[i].n = 0;
        return 0;
    }
    if (g_place[i].h != h) {
        g_place[i].n = g_frames - g_place[i].at < 120 ? (g_place[i].n < 255 ? g_place[i].n + 1 : 255) : 1;
        g_place[i].h = h; g_place[i].at = g_frames;
    }
    return g_place[i].n >= 2;
}
/* debug: PH_TFDUMP=DIR writes each texture before and after its filter (KEY_PLTT_in / _out.png) */
static void tf_dump(const u8 *d, int w, int h, u32 key, u32 pltt, const char *what) {
    static const char *dir = (const char *)1;
    if (dir == (const char *)1) dir = getenv("PH_TFDUMP");
    if (!dir) return;
    int write_png_alpha(const char *path, const u32 *argb, int w, int h);
    u32 *px = malloc((size_t)w * h * 4); char fn[512];
    if (!px) return;
    for (int i = 0; i < w * h; i++)
        px[i] = ((u32)(d[i * 4 + 3] * 255 / 31) << 24) | ((u32)(d[i * 4] * 255 / 31) << 16) | ((u32)(d[i * 4 + 1] * 255 / 31) << 8) | (u32)(d[i * 4 + 2] * 255 / 31);
    snprintf(fn, sizeof fn, "%s/%08x_%05x_%s.png", dir, key, pltt, what);
    write_png_alpha(fn, px, w, h);
    free(px);
}
/* HD textures done in the background (texfilter.c) replace the plain ones they were made for */
static int hd_async(void) { static int e = -1; if (e < 0) { const char *v = getenv("PH_TFSYNC"); e = !(v && atoi(v)); } return e; }   /* (PH_TFSYNC=1: at once, for tests) */
static void hd_collect(void) {
    u64 tag; u8 *out; int ow, oh;
    double t0 = host_seconds();
    while (host_seconds() - t0 < 0.004 && texfilter_collect(&tag, &out, &ow, &oh)) {   /* (a few ms of uploads a frame) */
        CTex *c = NULL;
        for (u32 i = (u32)tag & (NCACHE - 1), n = 0; n < NCACHE; i = (i + 1) & (NCACHE - 1), n++) {
            if (!g_cache[i].id) break;
            if (g_cache[i].hash == tag) { c = &g_cache[i]; break; }
        }
        if (c && !c->big) {   /* (still cached: not dropped as unused meanwhile) */
            qActiveTexture(GL_TEXTURE0);
            qBindTexture(GL_TEXTURE_2D, c->id);
            widen(out, (size_t)ow * oh); tex_bleed(out, ow, oh);
            tex_send(c, out, ow, oh, 5, -1); g_uploads++;
        }
        free(out);
    }
}
/* ---- pictures in changing colours ----
 * The game makes some things glow by changing their palette every frame (Zelda as a spirit): each shade is another
 * texture to the pack, which knows the picture in one set of colours only, so the DS's own showed. The shades are all
 * but a linear change of colour, so the pack's picture is used and the card changes its colours: for a texture with no
 * picture, of the size of one listed in textures/fx/tintes.txt, the change that takes that one's colours to these is
 * worked out (least squares over its texels); if it explains them, it is that picture. A shade is worked out once. */
typedef struct { u64 h; TexRepl r; int which; u64 used; } Tinted;   /* which: -1 none of them */
static Tinted g_tinted[1024];
static int solve4(double a[4][7]) {   /* 4 equations, 3 right sides */
    for (int i = 0; i < 4; i++) {
        int b = i; for (int j = i + 1; j < 4; j++) if (fabs(a[j][i]) > fabs(a[b][i])) b = j;
        if (fabs(a[b][i]) < 1e-9) return 0;
        if (b != i) for (int k = 0; k < 7; k++) { double t = a[i][k]; a[i][k] = a[b][k]; a[b][k] = t; }
        for (int j = 0; j < 4; j++) if (j != i) { double m = a[j][i] / a[i][i]; for (int k = i; k < 7; k++) a[j][k] -= m * a[i][k]; }
    }
    for (int i = 0; i < 4; i++) for (int k = 4; k < 7; k++) a[i][k] /= a[i][i];
    return 1;
}
/* a texture's drawing without its colours: which of its palette every dot takes (4x4 compressed ones only, w*h <= 64*64) */
void vram_tex_pages(int pal, u8 **tab, int n);
static u64 tex_shape(const Poly *p, int w, int h) {
    if ((p->tex >> 26 & 7) != 5 || w * h > 64 * 64) return 0;
    u8 *tx[32]; vram_tex_pages(0, tx, 32);
    u32 base = (p->tex & 0xFFFF) << 3, pi = 0x20000 + ((base & 0x1FFFF) >> 1) + (base >= 0x40000 ? 0x10000 : 0);
    u64 z = 0xCBF29CE484222325ull ^ 5ull << 32 ^ (u64)w << 40 ^ (u64)h << 48;
    for (int k = 0; k < 2; k++) for (u32 j = 0, o = k ? pi : base, n = (u32)(w * h) / (k ? 8 : 4); j < n; j++, o++) z = (z ^ tx[o >> 14 & 31][o & 0x3FFF]) * 0x100000001B3ull;
    return z;
}
static int tint_fit(const Poly *p, const GlFrame *f, const TexRepl *hd, int w, int h, int same, float *m) {   /* (same: it's known to be this drawing) */
    Poly q = *p; q.tex &= ~(0xFu << 16);
    int kx = hd->w / w, ky = hd->h / h; if (kx < 1 || ky < 1 || w * h > 128 * 128) return 0;
    static float src[128 * 128][3], dst[128 * 128][3]; int n = 0, other = 0;
    double a[4][7] = {{0}}, mean[3] = {0}, var = 0, err = 0;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        int al; u16 c = f->sample(&q, x << 4, y << 4, &al);
        if (al < 16) { other += ((const u8 *)hd->rgba)[((size_t)(y * ky + ky / 2) * hd->w + x * kx + kx / 2) * 4 + 3] >= 160; continue; }
        int s[3] = {0}; const u8 *hp = (const u8 *)hd->rgba; int cut = 0, in = 0;
        for (int j = 0; j < ky; j += 2) for (int i = 0; i < kx; i += 2) { const u8 *o = &hp[((size_t)(y * ky + j) * hd->w + x * kx + i) * 4]; if (o[3] < 128) { cut = 1; continue; } s[0] += o[0]; s[1] += o[1]; s[2] += o[2]; in++; }
        if (same ? !in : cut) continue;
        float k = 1.0f / (255.0f * in);
        float v[4] = { s[0] * k, s[1] * k, s[2] * k, 1 }, d[3] = { (c & 31) / 31.0f, ((c >> 5) & 31) / 31.0f, ((c >> 10) & 31) / 31.0f };
        for (int i = 0; i < 4; i++) { for (int j = 0; j < 4; j++) a[i][j] += v[i] * v[j]; for (int j = 0; j < 3; j++) a[i][4 + j] += v[i] * d[j]; }
        for (int j = 0; j < 3; j++) { src[n][j] = v[j]; dst[n][j] = d[j]; mean[j] += d[j]; }
        n++;
    }
    if (n < (same ? 8 : 256) || (!same && other > n / 8)) return 0;   /* (a few lights on nothing count too, if they are where the picture's are) */
    for (int i = 0; i < 4; i++) a[i][i] += 1e-4 * n;   /* (few colours: no wild numbers) */
    if (!solve4(a)) return 0;
    for (int j = 0; j < 3; j++) { mean[j] /= n; for (int i = 0; i < 4; i++) m[j * 4 + i] = (float)a[i][4 + j]; }
    for (int i = 0; i < n; i++) for (int j = 0; j < 3; j++) {
        double e = m[j * 4] * src[i][0] + m[j * 4 + 1] * src[i][1] + m[j * 4 + 2] * src[i][2] + m[j * 4 + 3] - dst[i][j], d = dst[i][j] - mean[j];
        err += e * e; var += d * d;
    }
    static int dbg = -1; if (dbg < 0) dbg = getenv("PH_TINTLOG") != NULL;
    if (dbg) fprintf(stderr, "[tint] %016llx %dx%d error %.2f spread %.2f of 255\n", (unsigned long long)gl3d_picture_hash(p, f), w, h, sqrt(err / n / 3) * 255, sqrt(var / n / 3) * 255);
    if (same) return err / n / 3 < 0.05;
    if (n < w * h / 4) return err < var * 0.16 && err / n / 3 < 0.0047;   /* (lights on nothing: they burn out to white, which isn't linear) */
    return err < var * 0.10 && err / n / 3 < 0.0025;   /* (a tenth of what the colours vary, and under 13 of 255) */
}
static void tinted(const Poly *const *order, int n, const GlFrame *f) {
    const u64 *list, *shape; int nl = texpack_tints(&list, &shape);
    if (!nl || f->slot > 1 || g_compare_ds || !g_tex_packs || !(f->disp3d & 1)) return;
    const TexRepl *base[64]; for (int i = 0; i < nl; i++) base[i] = NULL;
    static struct { u32 tex, pltt; const TexRepl *r; } memo[32]; int nm = 0;
    static int last_tp = -1, last_thd = -1;
    static u32 last_gen = ~0u;
    int cur_tp = texpack_count();
    u32 cur_gen = texpack_generation();
    if (cur_tp != last_tp || g_terrain_hd != last_thd || cur_gen != last_gen) {
        memset(g_tinted, 0, sizeof g_tinted);
        last_tp = cur_tp; last_thd = g_terrain_hd; last_gen = cur_gen;
    }
    for (int i = 0; i < n; i++) {
        Poly *p = (Poly *)order[i];
        if (p->repl || !((p->tex >> 26) & 7)) continue;
        u32 key = p->tex & 0x3FF0FFFFu; int k = 0;
        while (k < nm && (memo[k].tex != key || memo[k].pltt != p->pltt)) k++;
        if (k == nm) {
            const TexRepl *r = NULL; u64 h = gl3d_picture_hash(p, f);
            if (!texpack_has(h)) {   /* (its own picture, still being read: wait for it) */
                Tinted *t = NULL, *old = NULL;
                for (int j = 0; j < 8; j++) { Tinted *q = &g_tinted[((u32)(h >> 20) + j) & 1023]; if (q->used && q->h == h) { t = q; break; } if (!old || q->used < old->used) old = q; }
                int w = 8 << ((p->tex >> 20) & 7), hh = 8 << ((p->tex >> 23) & 7), ready = 1;
                if (!t) {
                    float m[12]; int which = -1, same = -1; u64 z = tex_shape(p, w, hh);
                    for (int j = 0; z && j < nl && same < 0; j++) if (shape[j] == z && texpack_has(list[j])) same = j;
                    for (int j = 0; j < nl && which < 0; j++) {
                        if (same >= 0 ? j != same : shape[j] || !texpack_has(list[j])) continue;
                        if (!base[j]) base[j] = texpack_find(list[j]);
                        if (!base[j] || !base[j]->rgba) { ready = 0; continue; }
                        if (tint_fit(p, f, base[j], w, hh, same >= 0, m)) which = j;
                    }
                    if (which >= 0 || ready) { t = old; t->h = h; t->which = which; if (which >= 0) memcpy(t->r.tint, m, sizeof m); }
                }
                if (t) {
                    t->used = g_pictures + 1;
                    if (t->which >= 0 && t->which < nl) {
                        int j = t->which; if (!base[j]) base[j] = texpack_find(list[j]);
                        if (base[j] && base[j]->rgba) {
                            const TexRepl *b = base[j];
                            t->r.rgba = b->rgba; t->r.w = b->w; t->r.h = b->h; t->r.serial = b->serial; t->r.terrain = b->terrain; t->r.mat = b->mat; t->r.opaque = b->opaque; t->r.base = b;
                            r = &t->r;
                        }
                    }
                }
            }
            if (nm == 32) nm = 0;
            k = nm++; memo[k].tex = key; memo[k].pltt = p->pltt; memo[k].r = r;
        }
        p->repl = memo[k].r;
    }
}

/* The story's drawn pictures (the opening's and the ending's) are 256 x 192 in a texture of 256 x 256: the rows left over
 * hold whatever was in memory, and with it the texture's name changed from game to game and the pack's picture wasn't
 * found. Those are looked for again with the rows left over taken as empty, as the pack names them. */
static void story_pictures(const Poly *const *order, int n, const GlFrame *f) {
    if (g_compare_ds || !g_tex_packs || !(f->disp3d & 1)) return;
    static struct { u64 h; u64 z; } known[8]; static int nk;
    u32 key = 0, pltt = 0; const TexRepl *r = NULL;
    for (int i = 0; i < n; i++) {
        Poly *p = (Poly *)order[i];
        if (p->repl || (p->tex >> 20 & 0x3FF & ~0x200) != (4 << 6 | 5 << 3 | 5)) continue;   /* (256 colours, 256 x 256) */
        if (key != (p->tex & 0x3FF0FFFFu) || pltt != p->pltt) {
            key = p->tex & 0x3FF0FFFFu; pltt = p->pltt; r = NULL;
            u64 h = gl3d_picture_hash(p, f), z = 0; int k = 0;
            while (k < 8 && known[k].h != h) k++;
            if (k < 8) z = known[k].z;
            else {
                u8 *tx[32], *pa[8]; vram_tex_pages(0, tx, 32); vram_tex_pages(1, pa, 8);
                u32 base = (p->tex & 0xFFFF) << 3, used[8] = { 1 }, c0 = p->tex >> 29 & 1;
                z = 0xCBF29CE484222325ull ^ 4ull << 32 ^ 256ull << 40 ^ 256ull << 48 ^ (u64)c0 << 56;   /* (as gpu3d.c tex_hash) */
                for (u32 j = 0; j < 256 * 256; j++) {
                    u32 o = (base + j) & 0x7FFFF; u8 v = j < 256 * 192 ? tx[o >> 14][o & 0x3FFF] : 0;
                    used[v >> 5] |= 1u << (v & 31); z = (z ^ v) * 0x100000001B3ull;
                }
                if (c0) used[0] &= ~1u;
                for (u32 j = 0; j < 256; j++) if (used[j >> 5] >> (j & 31) & 1) {
                    u32 o = ((p->pltt << 4) + j * 2) & 0x1FFFF; u16 v; memcpy(&v, pa[o >> 14] + (o & 0x3FFF), 2);
                    z = (z ^ (v & 0x7FFF)) * 0x100000001B3ull;
                }
                known[nk].h = h; known[nk].z = z; nk = (nk + 1) & 7;
            }
            if (texpack_has(z)) r = texpack_find(z);
        }
        p->repl = r;
    }
}

/* A cut-out leaf in a see-through format: all or nothing on the DS, but enlarged its edge is soft. Those few pixels
 * are drawn as see-through ones, and the DS lets no two see-through polygons of one ID cover each other: a beam of
 * light in front left them out, a dark line along every leaf. Such an edge takes nobody's place (gl3d_draw). */
static int soft_rim(const Poly *p, const GlFrame *f) {
    int fmt = (p->tex >> 26) & 7, w = 8 << ((p->tex >> 20) & 7), h = 8 << ((p->tex >> 23) & 7);
    if (fmt != 1 && fmt != 6) return 0;
    Poly q = *p; q.tex &= ~(0xFu << 16);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) { int a; f->sample(&q, x << 4, y << 4, &a); if (a > 0 && a < 31) return 0; }
    return 1;
}
static double g_up_budget_end;
static int g_up_hd_count, g_skip_tf;
static size_t g_up_hd_bytes;
static CTex *texture(const Poly *p, const GlFrame *f) {
    const TexRepl *repl = g_compare_ds ? NULL : p->repl;
    u32 key = p->tex & 0x3FF0FFFFu;
    u32 mkey = p->tex & 0x3FFFFFFFu;   /* (the memo also tells the repeat modes apart: the HD filter's edges differ) */
    u32 hkey = mkey * 2654435761u ^ p->pltt * 40503u;
    u32 k = (hkey ^ (hkey >> 16)) & (NMEMO - 1);
    if (g_memo[k].frame == g_pictures && g_memo[k].key == mkey && g_memo[k].pltt == p->pltt && g_memo[k].repl == repl) return g_memo[k].t;
    int on = (g_compare_ds || g_skip_tf) ? TF_OFF : g_tex_filter, tf = repl ? 0 : texfilter_scale(on) > 1 ? on : 0;   /* (a pack's picture is used as it is) */
    if (repl && repl->base && !repl->base->rgba) { Poly q = *p; q.repl = NULL; return texture(&q, f); }
    u64 h0 = repl && repl->base ? 0 : gl3d_picture_hash(p, f);   /* (one picture for all its shades) */
    if (tf && changing(key, p->pltt, h0)) tf = 0;   /* (one that keeps changing isn't enlarged: smooth sampling instead) */
    int wrap = ((p->tex >> 16) & 1 ? TEXHD_WRAP_X : 0) | ((p->tex >> 17) & 1 ? TEXHD_WRAP_Y : 0)
             | ((p->tex >> 18) & 1 ? TEXHD_MIRROR_X : 0) | ((p->tex >> 19) & 1 ? TEXHD_MIRROR_Y : 0);   /* (how it repeats: the HD filter's edges) */
    if (tf != TF_HD4 && tf != TF_HD6) wrap = 0;
    u64 h = h0 ^ (repl ? 0x9E3779B97F4A7C15ull * (2 * (u64)repl->serial + 1) : 0) ^ ((u64)tf * 0xC2B2AE3D27D4EB4Full) ^ ((u64)wrap * 0x165667B19E3779F9ull);
    static u64 last;   /* (at most once a picture) */
    if ((g_ncached > NCACHE * 3 / 4 || g_tex_bytes > TEX_BUDGET) && g_pictures != last) {
        last = g_pictures;
        cache_evict(120);
        if (g_ncached > NCACHE * 3 / 4 || g_tex_bytes > TEX_BUDGET) cache_evict(4);
    }
    CTex *c = cache_find(h);
    if (!c) return NULL;
    if (!c->id && repl && !repl->rgba) {   /* (its picture was dropped since: the DS's own) */
        Poly q = *p; q.repl = NULL; return texture(&q, f);
    }
    if (!c->id && repl && hd_async() && g_up_hd_count >= 4 &&
        (g_up_hd_bytes >= ((size_t)16 << 20) || host_seconds() >= g_up_budget_end)) {
        Poly q = *p; q.repl = NULL;
        g_skip_tf = 1;
        CTex *fb = texture(&q, f);
        g_skip_tf = 0;
        g_memo[k].key = mkey; g_memo[k].pltt = p->pltt; g_memo[k].frame = g_pictures; g_memo[k].repl = repl; g_memo[k].t = fb;
        return fb;
    }
    if (!c->id) {
        int w = 8 << ((p->tex >> 20) & 7), hh = 8 << ((p->tex >> 23) & 7);
        if (repl) { const TexRepl *src = repl->base ? repl->base : repl; w = src->w; hh = src->h; }
        size_t need = (size_t)w * hh * 4;
        if (need > g_decsz) { free(g_dec); g_dec = malloc(need); g_decsz = g_dec ? need : 0; if (!g_dec) return NULL; }
        u8 *d = g_dec;
        if (repl) d = (u8 *)(repl->base ? repl->base->rgba : repl->rgba);   /* (sent as it is: every shade) */
        else {
            Poly tmp = *p; tmp.tex &= ~(0xFu << 16);   /* (no repeat: every texel as it is) */
            for (int y = 0; y < hh; y++)
                for (int x = 0; x < w; x++) {
                    int a; u16 cc = f->sample(&tmp, x << 4, y << 4, &a);
                    u8 *o = &d[(y * w + x) * 4];
                    o[0] = cc & 31; o[1] = (cc >> 5) & 31; o[2] = (cc >> 10) & 31; o[3] = (u8)a;
                }
        }
        c->big = repl != NULL; c->rim = (u8)soft_rim(p, f);
        if (tf && hd_async() && (tf == TF_HD4 || tf == TF_HD6)) {   /* the HD filters run in the background: */
            int fmt = (p->tex >> 26) & 7;                                 /* the plain texture now, the HD one when ready */
            texfilter_async(tf, d, w, hh, fmt != 1 && fmt != 6, wrap, h);
            tf = 0;
        }
        if (tf) {   /* enlarged by the chosen filter (texfilter.c) */
            int fmt = (p->tex >> 26) & 7, ow, oh; u8 *big;
            double t0 = host_seconds();
            tf_dump(d, w, hh, key, p->pltt, "in");
            if (texfilter_run(tf, d, w, hh, fmt != 1 && fmt != 6, wrap, &big, &ow, &oh)) { d = big; w = ow; hh = oh; c->big = 1; tf_dump(d, w, hh, key, p->pltt, "out"); }
            { double d = (host_seconds() - t0) * 1e3; g_tf_ms += d; g_tf_frame_ms += d; } g_tf_n++;
        }
        if (!repl) { widen(d, (size_t)w * hh); if (c->big) tex_bleed(d, w, hh); }
        qGenTextures(1, &c->id);
        qBindTexture(GL_TEXTURE_2D, c->id);
        c->bytes = 0;
        /* Stop near 1/8 of the original DS dimensions for any enlarged
         * replacement texture, including 8x/16x rails and terrain. */
        int last_mip = c->big ? 5 : 0;
        if (repl) {
            int ds_w = 8 << ((p->tex >> 20) & 7), ds_h = 8 << ((p->tex >> 23) & 7);
            for (int k = 8; w >= ds_w*k && hh >= ds_h*k; k *= 2) last_mip++;
        }
        /* Ocean tiles repeat all the way to the horizon. Keep the full
         * mip chain there, without mixing neighbouring atlas regions. */
        if (c->big && repl && repl->mat == MAT_WATER && ((p->tex >> 16) & 3) == 3)
            for (int dim = w > hh ? w : hh; (dim >> last_mip) > 1; ) last_mip++;
        tex_send(c, d, w, hh, last_mip, repl ? (int)(repl->base ? repl->base->opaque : repl->opaque) : -1);
        if (repl) { g_up_hd_count++; g_up_hd_bytes += c->bytes; }
        c->hash = h;
        g_ncached++; g_uploads++;
    }
    c->used = g_pictures;
    g_memo[k].key = mkey; g_memo[k].pltt = p->pltt; g_memo[k].frame = g_pictures; g_memo[k].repl = repl; g_memo[k].t = c;
    return c;
}

/* ---------------------------------------------------------------- drawing */
static float *g_vtx;
static int g_vtxcap, g_idxcap;
u32 *g_indices;

/* A failed attempt to append off-screen casters must preserve the main mesh. */
float *gl3d_reserve_vertices(int count) {
    if (count > g_vtxcap) {
        float *buf = realloc(g_vtx, (size_t)(count + 1024) * VTXF * sizeof *buf);
        if (!buf) return NULL;
        g_vtx = buf; g_vtxcap = count + 1024;
    }
    return g_vtx;
}

static inline void draw_indexed(GLenum prim, int first, int count) {
    qDrawElements(prim, count, GL_UNSIGNED_INT, (const void *)((size_t)first * sizeof(u32)));
}
static int g_prev_mask;

static inline u32 reg32(const GlFrame *f, u32 a) { u32 v; memcpy(&v, &f->regs[a - 0x300], 4); return v; }

/* What the card was last told while one picture is drawn: most polygons repeat the
 * state of the one before, and every call not made is time the driver doesn't spend
 * (a picture is ~1,000 draws, and was ~25,000 calls). */
enum { K_PASS, K_MODE, K_ALPHA, K_ID, K_WBUF, K_ZBIAS, K_NOFOG, K_FMT, K_WRAP, K_NEDGE, K_TSIZE, K_RSIZE, K_SMOOTH, K_HARD, K_SUN, K_FILT, K_MAT, K_FX, K_TINT, K_N };
#define GS_NONE 0x7FFFFFF1
static struct { float glowon; int u[K_N][2]; GLuint tex; int yr_open, cm[2], dmask, smask, dfunc, sfunc[3], sop[3], blend, beq, bfunc[4]; } GS;
static void gs_reset(void) {   /* (nothing is known) */
    for (int i = 0; i < K_N; i++) GS.u[i][0] = GS.u[i][1] = GS_NONE;
    GS.tex = 0xFFFFFFFFu; GS.yr_open = 0; GS.glowon = -1; GS.cm[0] = GS.cm[1] = GS_NONE;
    GS.dmask = GS.smask = GS.dfunc = GS.blend = GS.beq = GS_NONE;
    for (int i = 0; i < 3; i++) GS.sfunc[i] = GS.sop[i] = GS_NONE;
    for (int i = 0; i < 4; i++) GS.bfunc[i] = GS_NONE;
}
static inline void u1(int k, GLint loc, int v) { if (GS.u[k][0] != v) { GS.u[k][0] = v; qUniform1i(loc, v); } }
static inline void u2(int k, GLint loc, int a, int b) { if (GS.u[k][0] != a || GS.u[k][1] != b) { GS.u[k][0] = a; GS.u[k][1] = b; qUniform2i(loc, a, b); } }
/* the color masks of the two color buffers (bit 0 red ... bit 3 alpha) */
static int g_gmask = -1;
static inline void s_gmask(int on) { if (g_gmask != on) { g_gmask = on; qColorMaski(2, (GLboolean)on, (GLboolean)on, (GLboolean)on, (GLboolean)on); } }
static inline void s_cmask(int m0, int m1) {
    if (GS.cm[0] != m0) { GS.cm[0] = m0; qColorMaski(0, m0 & 1, (m0 >> 1) & 1, (m0 >> 2) & 1, (m0 >> 3) & 1); }
    if (GS.cm[1] != m1) { GS.cm[1] = m1; qColorMaski(1, m1 & 1, (m1 >> 1) & 1, (m1 >> 2) & 1, (m1 >> 3) & 1); }
}
static inline void s_dmask(int m) { m = m != 0; if (GS.dmask != m) { GS.dmask = m; qDepthMask((GLboolean)m); } }
static inline void s_smask(int m) { if (GS.smask != m) { GS.smask = m; qStencilMask((GLuint)m); } }
static inline void s_dfunc(GLenum f) { if (GS.dfunc != (int)f) { GS.dfunc = (int)f; qDepthFunc(f); } }
static inline void s_sfunc(GLenum f, int ref, int mask) {
    if (GS.sfunc[0] != (int)f || GS.sfunc[1] != ref || GS.sfunc[2] != mask) { GS.sfunc[0] = (int)f; GS.sfunc[1] = ref; GS.sfunc[2] = mask; qStencilFunc(f, ref, (GLuint)mask); }
}
static inline void s_sop(GLenum a, GLenum b, GLenum c) {
    if (GS.sop[0] != (int)a || GS.sop[1] != (int)b || GS.sop[2] != (int)c) { GS.sop[0] = (int)a; GS.sop[1] = (int)b; GS.sop[2] = (int)c; qStencilOp(a, b, c); }
}
static inline void s_blend(int on) { if (GS.blend != on) { GS.blend = on; if (on) qEnable(GL_BLEND); else qDisable(GL_BLEND); } }
static inline void s_beq(GLenum e) { if (GS.beq != (int)e) { GS.beq = (int)e; qBlendEquation(e); } }
/* D_BLEND writes RGB to target 0 and D_MARK writes only the alpha of
 * target 1. Both use the same depth and stencil tests, with no writes to
 * either. The masks preserve target 0 alpha for the optional fill pass. */
static inline void blend_and_mark(void) {
    s_cmask(7, 8);
    qBlendEquationSeparate(GL_FUNC_ADD, GL_MIN);
    GS.beq = GS_NONE;   /* the next uniform equation must reset both channels */
}
static inline void s_bfunc(GLenum a, GLenum b, GLenum c, GLenum d) {
    if (GS.bfunc[0] != (int)a || GS.bfunc[1] != (int)b || GS.bfunc[2] != (int)c || GS.bfunc[3] != (int)d) {
        GS.bfunc[0] = (int)a; GS.bfunc[1] = (int)b; GS.bfunc[2] = (int)c; GS.bfunc[3] = (int)d; qBlendFuncSeparate(a, b, c, d);
    }
}

/* the state for one draw of a polygon */
enum { D_OPAQUE, D_BLEND, D_FILL, D_ATTR, D_STENCIL, D_REPLACE, D_MARK = 7, D_SEAM };
int *g_first, *g_count;
static u8 *g_is_tri;
static CTex **g_ptex;
typedef struct { int st[4]; float ra[2]; u8 has_st, persp, mat, cut, glow_on; } OPCache;
static OPCache *g_opcache;
static int *g_draw_ord, *g_op_buf, *g_op_tmp, *g_dec_buf, *g_tr_batch_len, *g_tr_next;
static u64 *g_okey;
typedef struct {
    float x0, y0, x1, y1;
} TrBox;
static TrBox *g_tr_box;
typedef struct {
    GLuint tex; u32 tex_meta; int rw, rh; const TexRepl *tint;
    u8 can_opaque, rim, persp, mat, mode, alpha, id, wbuf, depth_eq, nofog, dwrite, glow_on, fmt, big, cut;
} TrState;
typedef struct {
    TrState st; TrBox ubox; int head, tail, count;
} TrBatch;
static TrBatch *g_tr_bat; static int g_tr_batcap;
static inline int tr_box_overlap(const TrBox *a, const TrBox *b) {
    return a->x0 < b->x1 && b->x0 < a->x1 && a->y0 < b->y1 && b->y0 < a->y1;
}
static inline int tr_state_eq(const TrState *a, const TrState *b) {
    return a->can_opaque == b->can_opaque && a->rim == b->rim && a->persp == b->persp && a->mat == b->mat
        && a->mode == b->mode && a->alpha == b->alpha && a->id == b->id && a->wbuf == b->wbuf
        && a->depth_eq == b->depth_eq && a->nofog == b->nofog && a->dwrite == b->dwrite && a->glow_on == b->glow_on
        && a->fmt == b->fmt && (!a->fmt || (a->tex == b->tex && a->big == b->big && a->tex_meta == b->tex_meta
            && a->rw == b->rw && a->rh == b->rh && a->tint == b->tint && a->cut == b->cut));
}
typedef struct { int after_ord, poly_i; } SeamRun;
static SeamRun *g_srun; static int g_sruncap;
static float *g_evtx;
static int g_firstcap, g_evtxcap, g_evbo_cap;   /* each polygon's corners in the buffer */
static void stable_sort_op(int *a, int *tmp, int n, const u64 *key) {
    for (int w = 1; w < n; w <<= 1) {
        for (int i = 0; i < n; i += 2 * w) {
            int l = i, m = i + w < n ? i + w : n, r = i + 2 * w < n ? i + 2 * w : n;
            int p = l, q = m, o = l;
            while (p < m && q < r) {
                if (key[a[p]] <= key[a[q]]) tmp[o++] = a[p++];
                else tmp[o++] = a[q++];
            }
            while (p < m) tmp[o++] = a[p++];
            while (q < r) tmp[o++] = a[q++];
        }
        memcpy(a, tmp, (size_t)n * sizeof(int));
    }
}
static void draw(const Poly *p, int i, int pass, GLenum prim) {   /* i: its place in the order */
    g_draws++; (void)p;
    u1(K_PASS, g_poly_uniforms.pass, pass);
    draw_indexed(g_is_tri[i] && prim == GL_TRIANGLE_FAN ? GL_TRIANGLES : prim, g_first[i], g_count[i]);
}

/* A see-through sheet right in front of the camera (the blizzard's veil) made to cover the DS's screen: on a wider one its sides
 * showed. The same sheet, its picture (which repeats) carried on to both sides. */
static int velo(const Poly *p, int ext, Vtx *o) {
    if (p->nv != 4 || ((p->attr >> 16) & 31) == 31 || ((p->attr >> 16) & 31) == 0) return 0;
    int fmt = (p->tex >> 26) & 7; if (fmt && !(p->tex >> 16 & 1)) return 0;   /* (its picture must repeat sideways) */
    float W = 256.0f + 2 * ext, x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
    for (int k = 0; k < 4; k++) {
        const Vtx *v = &p->v[k]; if (v->w != p->v[0].w || v->w > 1024) return 0;
        if (v->sx < x0) x0 = v->sx;
        if (v->sx > x1) x1 = v->sx;
        if (v->sy < y0) y0 = v->sy;
        if (v->sy > y1) y1 = v->sy;
    }
    if (y0 > 0.5f || y1 < 191.5f || x0 > ext + 0.5f || x1 < ext + 255.5f || (x0 <= 0 && x1 >= W)) return 0;
    for (int k = 0; k < 4; k++) if ((fabsf(p->v[k].sx - x0) > 0.1f && fabsf(p->v[k].sx - x1) > 0.1f) || (fabsf(p->v[k].sy - y0) > 0.1f && fabsf(p->v[k].sy - y1) > 0.1f)) return 0;
    for (int k = 0; k < 4; k++) {
        const Vtx *a = &p->v[k], *b = NULL; o[k] = *a;
        for (int j = 0; j < 4; j++) if (fabsf(p->v[j].sy - a->sy) < 0.1f && fabsf(p->v[j].sx - a->sx) > 1.0f) b = &p->v[j];
        if (!b) return 0;
        float nx = a->sx < b->sx ? (x0 < 0 ? x0 : 0) : (x1 > W ? x1 : W), d = (nx - a->sx) / (b->sx - a->sx);
        o[k].sx = nx; o[k].x = a->x + (s32)((b->x - a->x) * d); o[k].s = a->s + (s32)((b->s - a->s) * d); o[k].t = a->t + (s32)((b->t - a->t) * d);
    }
    return 1;
}

void gl3d_shadow_begin(const float *lm) {
    qUseProgram(g_sprog);
    gs_reset();
    qUniform1i(SH.light, g_game_ph ? 1 : 2);
    qUniform4fv(SH.lm, 3, lm);
    qActiveTexture(GL_TEXTURE0);
}

static CTex *draw_texture(const Poly *p, const GlFrame *f) {
    int up = g_uploads;
    CTex *t = texture(p, f);
    if (g_uploads != up) GS.tex = 0xFFFFFFFFu;
    return t;
}

GLuint gl3d_shadow_tex(const Poly *p, const GlFrame *f, int *rw, int *rh) {
    CTex *t = draw_texture(p, f);
    if (!t || t->opaque) { *rw = *rh = 0; return 0; }
    *rw = t->big ? t->w : 0; *rh = t->big ? t->h : 0;
    return t->id;
}
GLuint gl3d_shadow_tex_at(int i, int n, const Poly *p, const GlFrame *f, int *rw, int *rh) {
    CTex *t = (i >= 0 && i < n) ? g_ptex[i] : draw_texture(p, f);
    if (!t || t->opaque) { *rw = *rh = 0; return 0; }
    *rw = t->big ? t->w : 0; *rh = t->big ? t->h : 0;
    return t->id;
}

void gl3d_shadow_batch(int mode, int fmt, GLuint tex, int tw, int th, int rw, int rh, int wrap, int first, int count) {
    u1(K_MODE, SH.mode, mode); u1(K_FMT, SH.fmt, fmt);
    if (fmt && mode != 1 && tex) {
        if (GS.tex != tex) { GS.tex = tex; qBindTexture(GL_TEXTURE_2D, tex); }
        u2(K_TSIZE, SH.tsize, tw, th);
        u2(K_RSIZE, SH.rsize, rw, rh);
        u1(K_WRAP, SH.wrap, wrap);
    }
    g_draws++;
    draw_indexed(GL_TRIANGLES, first, count);
}

void gl3d_shadow_draw(const Poly *p, const GlFrame *f, int i, int fmt, int own, int first, int count) {
    int mode = (p->attr >> 4) & 3;
    CTex *t = fmt && mode != 1 ? draw_texture(p, f) : NULL;
    if (!t) fmt = 0;
    u1(K_MODE, SH.mode, mode); u1(K_FMT, SH.fmt, fmt);
    if (t) {
        if (GS.tex != t->id) { GS.tex = t->id; qBindTexture(GL_TEXTURE_2D, t->id); }
        u2(K_TSIZE, SH.tsize, 8 << ((p->tex >> 20) & 7), 8 << ((p->tex >> 23) & 7));
        u2(K_RSIZE, SH.rsize, t->big ? t->w : 0, t->big ? t->h : 0);
        u1(K_WRAP, SH.wrap, (int)((p->tex >> 16) & 15));
    }
    g_draws++;
    if (own) qDrawArrays(GL_TRIANGLE_FAN, first, count);
    else draw_indexed(g_count[i] >= RV ? GL_TRIANGLES : GL_TRIANGLE_FAN, g_first[i], g_count[i]);
}

int gl3d_sea(const Poly *sea, const GlFrame *f) {
    if (!sea) return 0;
    qActiveTexture(GL_TEXTURE0);
    CTex *st = texture(sea, f);
    if (!st || !st->big) return 0;
    qActiveTexture(GL_TEXTURE0 + 9);
    qBindTexture(GL_TEXTURE_2D, st->id);
    qBindSampler(9, g_samp[(sea->tex >> 18 & 1) + 1][(sea->tex >> 19 & 1) + 1]);
    return 1;
}

/* the read-back picture into the software renderer's buffers, in bands of rows */
typedef struct { const u8 *rb; const GlFrame *f; int PW, PH; } RbJob;
static void rb_band(void *ctx, int k, int n) {
    const RbJob *J = ctx;
    for (int y = J->PH * k / n; y < J->PH * (k + 1) / n; y++) {
        const u8 *s = J->rb + (size_t)y * J->PW * 4;
        u16 *o = J->f->out + (size_t)y * J->f->stride; u8 *oa = J->f->out_alpha + (size_t)y * J->f->stride;
        for (int x = 0; x < J->PW; x++) { o[x] = (u16)(s[x * 4] | s[x * 4 + 1] << 8); oa[x] = s[x * 4 + 2]; }
    }
}
/* the bound picture (PW x PH) into out / out_alpha */
static int read_bound(u16 *out, u8 *out_alpha, int stride, int PW, int PH) {
    static u8 *rb; static size_t rbsz;
    size_t need = (size_t)PW * PH * 4;
    if (need > rbsz) { free(rb); rb = malloc(need); rbsz = rb ? need : 0; if (!rb) return 0; }
    qPixelStorei(GL_PACK_ALIGNMENT, 4);
    qReadPixels(0, 0, PW, PH, GL_RGBA, GL_UNSIGNED_BYTE, rb);
    GlFrame f = {0}; f.out = out; f.out_alpha = out_alpha; f.stride = stride;
    RbJob J = {rb, &f, PW, PH};
    void pool_run(void (*fn)(void *, int, int), void *ctx);
    pool_run(rb_band, &J);   /* (on every core: millions of pixels at 6x-8x) */
    return 1;
}
/* A picture that was kept on the card (GlFrame.readback 0) is wanted in memory after
 * all (a scene that draws with it began): bring output picture `slot` back now.
 * 1 and its size / scale / widening when there was one. */
int gl3d_fetch(int slot, u16 *out, u8 *out_alpha, int stride, int *w, int *S, int *ext) {
    slot &= 1;
    gl3d_ensure_slot(slot);
    if (g_state != 1 || g_opic[slot].S < 2 || g_opic[slot].w > stride) return 0;   /* (a wide one stays on the card, see gl3d_render) */
    SDL_GLContext before = SDL_GL_GetCurrentContext(); SDL_Window *bwin = SDL_GL_GetCurrentWindow();
    if (before != g_ctx && SDL_GL_MakeCurrent(g_win, g_ctx) != 0) return 0;
    double t0 = host_seconds();
    qBindFramebuffer(GL_FRAMEBUFFER, g_ofbo[slot]);
    int ok = read_bound(out, out_alpha, stride, g_opic[slot].w, g_opic[slot].h);
    qBindFramebuffer(GL_FRAMEBUFFER, 0);
    perf_add(PF_GL_READ, host_seconds() - t0);
    if (before && before != g_ctx) SDL_GL_MakeCurrent(bwin, before);
    *w = g_opic[slot].w; *S = g_opic[slot].S; *ext = g_opic[slot].ext;
    return ok;
}
/* A piece of output picture `slot`, given in DS pixels of the screen (x may run into
 * the widescreen margins): each pixel as 0xIIRRGGBB, II = 0x80 | polygon ID where
 * something was drawn, 0 where nothing was. The piece is w*S x h*S; S is returned. */
int gl3d_fetch_ds(int slot, int x, int y, int w, int h, u32 *out, size_t cap, int *S_out) {
    slot &= 1;
    gl3d_ensure_slot(slot);
    int S = g_opic[slot].S;
    if (g_state != 1 || S < 2) return 0;
    int px = (x + g_opic[slot].ext) * S, py = y * S, pw = w * S, ph = h * S;
    if (px < 0 || py < 0 || px + pw > g_opic[slot].w || py + ph > g_opic[slot].h || (size_t)pw * ph > cap) return 0;
    SDL_GLContext before = SDL_GL_GetCurrentContext(); SDL_Window *bwin = SDL_GL_GetCurrentWindow();
    if (before != g_ctx && SDL_GL_MakeCurrent(g_win, g_ctx) != 0) return 0;
    double t0 = host_seconds();
    qBindFramebuffer(GL_FRAMEBUFFER, g_ofbo[slot]);
    qPixelStorei(GL_PACK_ALIGNMENT, 4);
    qReadPixels(px, py, pw, ph, GL_RGBA, GL_UNSIGNED_BYTE, out);
    qBindFramebuffer(GL_FRAMEBUFFER, 0);
    for (size_t i = 0, n = (size_t)pw * ph; i < n; i++) {
        const u8 *s = (const u8 *)&out[i];
        u32 v = (u32)s[0] | (u32)s[1] << 8, id = s[3] & 63;
        if (!(v & 0x8000)) { out[i] = 0; continue; }
        u32 r = v & 31, g = (v >> 5) & 31, b = (v >> 10) & 31;
        out[i] = (0x80u | id) << 24 | (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
    }
    perf_add(PF_GL_READ, host_seconds() - t0);
    if (before && before != g_ctx) SDL_GL_MakeCurrent(bwin, before);
    *S_out = S;
    return 1;
}
static int g_raya_ok, g_strect_ok, g_strect[4], g_corta;
static float g_raya[2];
static inline void calc_strect_raya(const Poly *p, const CTex *t, int can_drop_whole, int st[4], float ra[2]) {
    int whole = !g_game_ph && !g_compare_ds && p->nin >= 3 && p->nin <= 4;
    const Vtx *v = whole ? p->in : p->v;
    int nv = whole ? p->nin : p->nv;
    int s0 = v[0].s, s1 = s0, t0 = v[0].t, t1 = t0;
    for (int k = 1; k < nv; k++) { int a = v[k].s, b = v[k].t; if (a < s0) s0 = a; if (a > s1) s1 = a; if (b < t0) t0 = b; if (b > t1) t1 = b; }
    int TW = (8 << ((p->tex >> 20) & 7)) * 16, TH = (8 << ((p->tex >> 23) & 7)) * 16;
    #define FDIV(a, b) ((a) >= 0 ? (a) / (b) : -((-(a) + (b) - 1) / (b)))
    int one = FDIV(s0, TW) == FDIV(s1 - 1, TW) && FDIV(t0, TH) == FDIV(t1 - 1, TH) && s1 > s0 && t1 > t0;
    int row = !one && t->big && p->repl && p->repl->mat == MAT_SKY && (p->tex >> 16 & 1) && t1 > t0 && FDIV(t0, TH) == FDIV(t1 - 1, TH);
    #undef FDIV
    /* Scrolling ocean UVs move through tile boundaries. Never switch
     * between atlas clamping and repeat based on the animation phase. */
    if (whole && p->repl && p->repl->mat == MAT_WATER && ((p->tex >> 16) & 3) == 3) one = 0;
    if (row) { s0 = 0; s1 = TW; }
    if (can_drop_whole && one && t->big && t->opaque && (p->tex & (1u << 16)) && (p->tex & (1u << 17))
        && (s0 % TW) == 0 && (s1 % TW) == 0 && (t0 % TH) == 0 && (t1 % TH) == 0) {
        one = 0;
    }
    st[0] = (one || row) ? s0 : 0; st[1] = (one || row) ? t0 : 0; st[2] = (one || row) ? s1 : -1; st[3] = (one || row) ? t1 : -1;
    ra[0] = !row && s0 == s1 ? (float)((s0 & ~15) + 8 - s0) : 0.0f;
    ra[1] = t0 == t1 ? (float)((t0 & ~15) + 8 - t0) : 0.0f;
}
static void picture_core(const Poly *p, CTex *t, int fmt) {
    if (GS.tex != t->id) { GS.tex = t->id; qBindTexture(GL_TEXTURE_2D, t->id); }
    u2(K_TSIZE, g_poly_uniforms.tsize, 8 << ((p->tex >> 20) & 7), 8 << ((p->tex >> 23) & 7));
    u2(K_RSIZE, g_poly_uniforms.rsize, t->big ? t->w : 0, t->big ? t->h : 0);
    u1(K_WRAP, g_poly_uniforms.wrap, (int)((p->tex >> 16) & 15));
    u1(K_SMOOTH, g_poly_uniforms.smooth, g_tex_filter != TF_OFF && !g_compare_ds);
    u1(K_HARD, g_poly_uniforms.hard, fmt != 1 && fmt != 6 && !t->opaque);
    u1(K_FILT, g_poly_uniforms.filt, t->big); samp_set(t->big, p->tex);
    {   const TexRepl *r = t->big && p->repl && p->repl->base ? p->repl : NULL; static const TexRepl *last;
        if (r && (last != r || GS.u[K_TINT][0] != 1)) { last = r; qUniform4fv(g_poly_uniforms.tm, 3, r->tint); }
        u1(K_TINT, g_poly_uniforms.tint, r != NULL); }
}
static void picture_vtx(const Poly *p, CTex *t, int fmt) {
    picture_core(p, t, fmt);
    if (!g_strect_ok || g_strect[0] != 0 || g_strect[2] != -2) {
        g_strect[0] = 0; g_strect[1] = 0; g_strect[2] = -2; g_strect[3] = -2; g_strect_ok = 1;
        qUniform4i(g_poly_uniforms.strect, 0, 0, -2, -2);
    }
}
static void picture(const Poly *p, CTex *t, int fmt) {   /* the picture the next polygon is drawn with (uniform strect/raya, e.g. D_SEAM) */
    picture_core(p, t, fmt);
    if ((g_tex_filter != TF_OFF && !g_compare_ds) || t->big) {   /* the texels this polygon covers, if within one tile */
        int st[4]; float ra[2];
        calc_strect_raya(p, t, 0, st, ra);
        if (!g_strect_ok || g_strect[0] != st[0] || g_strect[1] != st[1] || g_strect[2] != st[2] || g_strect[3] != st[3]) {
            g_strect[0] = st[0]; g_strect[1] = st[1]; g_strect[2] = st[2]; g_strect[3] = st[3]; g_strect_ok = 1;
            qUniform4i(g_poly_uniforms.strect, st[0], st[1], st[2], st[3]);
        }
        if (!g_raya_ok || ra[0] != g_raya[0] || ra[1] != g_raya[1]) {
            g_raya[0] = ra[0]; g_raya[1] = ra[1]; g_raya_ok = 1;
            qUniform2f(g_poly_uniforms.raya, ra[0], ra[1]);
        }
    }
}
/* ---- seams between tiles ----
 * The ground is made of tiles laid side by side, many of them next to a different one. At the DS's size the step
 * from one drawing to the other was lost among its texels; with clean drawings it shows as a straight cut through the
 * stones. A tile can't know its neighbour, the picture does: along a side two of them share, each goes on a little way
 * (SEAM texels) into the other, reflected, the lighter stone over the darker gap. Both sides reach the same mixture at the
 * joint; where the two drawings already meet nothing changes. Only where both are alike there (seam_alike, and the shader at each point): a border that was drawn stays sharp. */
#define SEAM 3.0f
typedef struct { int with, first, next; float to[4]; } Seam;   /* the polygon beside it; its corners in the buffer; the next of the same polygon */
typedef struct { float w[4][3], n[3]; int i, nv; } Tile;
static Seam *g_seam; static int g_nseam, g_seamcap, *g_seamof, g_seamofcap; static u8 *g_seamcut;   /* g_seamcut: this polygon's picture isn't read past its border */
static Tile *g_tile; static int *g_sidehash, *g_sidenext;
static float *g_jvtx; static int g_jcap, g_njvtx;
static float dot3(const float *a, const float *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static int seam_tile(const Poly *p, const GlFrame *f) {   /* a solid polygon with a picture that repeats both ways */
    int fmt = p->tex >> 26 & 7;
    return (p->attr >> 16 & 31) == 31 && !(p->attr >> 4 & 3) && !(p->attr >> 14 & 1) && fmt && fmt != 1 && fmt != 6 && (f->disp3d & 1) && (p->tex >> 16 & 3) == 3
        && p->repl && p->repl->terrain && !p->repl->base && p->repl->rgba && (p->nin == 3 || p->nin == 4)
        && (p->repl->mat == MAT_NONE || p->repl->mat == MAT_INSIDE) && persp(p);
}
static int seam_fold(int c, int n, int mir) { int m = mir ? 2 * n : n; c %= m; if (c < 0) c += m; if (mir && c > n) c = 2 * n - c; return c; }
static int seam_same(const Poly *a, const Vtx *u, const Vtx *v) {   /* the same place of the same picture */
    int W = (8 << (a->tex >> 20 & 7)) * 16, H = (8 << (a->tex >> 23 & 7)) * 16, mx = a->tex >> 18 & 1, my = a->tex >> 19 & 1;
    int x = abs(seam_fold(u->s, W, mx) - seam_fold(v->s, W, mx)), y = abs(seam_fold(u->t, H, my) - seam_fold(v->t, H, my));
    if (!mx && x > W / 2) x = W - x;
    if (!my && y > H / 2) y = H - y;
    return x <= 6 && y <= 6;
}
/* the picture of a tile from its side a-b: along it (0..len) and inwards */
static int seam_axes(const Tile *t, const Poly *p, int k, int back, float a[3], float e[3], float in[3], float *len, float uv[2][3]) {
    int ka = back ? (k + 1) % t->nv : k, kb = back ? k : (k + 1) % t->nv; float d[3], best = 0; int c = -1;
    for (int j = 0; j < 3; j++) { a[j] = t->w[ka][j]; e[j] = t->w[kb][j] - a[j]; }
    *len = unit3(e); if (*len < 1e-4f) return 0;
    for (int q = 0; q < t->nv; q++) if (q != ka && q != kb) {
        for (int j = 0; j < 3; j++) d[j] = t->w[q][j] - a[j];
        float u = dot3(d, e), v; for (int j = 0; j < 3; j++) d[j] -= u * e[j];
        v = unit3(d); if (v > best) { best = v; c = q; memcpy(in, d, sizeof d); }
    }
    if (c < 0 || best < 1e-3f) return 0;
    for (int j = 0; j < 3; j++) d[j] = t->w[c][j] - a[j];
    float uc = dot3(d, e);
    const Vtx *A = &p->in[ka], *B = &p->in[kb], *C = &p->in[c];
    float o[2] = {(float)A->s, (float)A->t}, b[2] = {(float)B->s, (float)B->t}, g[2] = {(float)C->s, (float)C->t};
    for (int j = 0; j < 2; j++) { uv[j][0] = o[j]; uv[j][1] = (b[j] - o[j]) / *len; uv[j][2] = (g[j] - o[j] - uc * uv[j][1]) / best; }
    return 1;
}
static int seam_turned(const Poly *p, const Vtx *a, const Vtx *b, const Poly *q, const Vtx *c, const Vtx *d) {   /* the two lie each on one side of the joint with the same part of their picture: one is the other's reflection */
    float k[2] = {0, 0}, l[2] = {0, 0};
    for (int i = 0; i < p->nin; i++) { k[0] += (float)p->in[i].s / p->nin; k[1] += (float)p->in[i].t / p->nin; }
    for (int i = 0; i < q->nin; i++) { l[0] += (float)q->in[i].s / q->nin; l[1] += (float)q->in[i].t / q->nin; }
    int s = abs(a->s - b->s) < abs(a->t - b->t);   /* (the joint runs along t: across it, s) */
    return ((s ? a->s + b->s : a->t + b->t) * 0.5f - k[!s]) * ((s ? c->s + d->s : c->t + d->t) * 0.5f - l[!s]) > 0;
}
/* How a picture goes from its side inwards, in the DS's own texels: the mean colour of each of its first rows, and how uneven they are */
static void seam_rows(const Poly *p, const GlFrame *f, const float uv[2][3], float len, float m[7][3], float dev[7][3]) {
    float g = sqrtf(uv[0][2] * uv[0][2] + uv[1][2] * uv[1][2]);
    for (int d = 0; d < 7; d++) {
        float a[3] = {0}, b[3] = {0};
        for (int i = 0; i < 32; i++) {
            float u = (i + 0.5f) / 32 * len, v = (d + 0.5f) * 16 / g; int al;
            u16 k = f->sample(p, (s32)floorf(uv[0][0] + u * uv[0][1] + v * uv[0][2]), (s32)floorf(uv[1][0] + u * uv[1][1] + v * uv[1][2]), &al);
            for (int c = 0; c < 3; c++) { float x = (k >> (5 * c) & 31) / 31.0f; a[c] += x; b[c] += x * x; }
        }
        for (int c = 0; c < 3; c++) { m[d][c] = a[c] / 32; float q = b[c] / 32 - m[d][c] * m[d][c]; dev[d][c] = q > 0 ? sqrtf(q) : 0; }
    }
}
/* Do the two go on alike? A step or a line that runs along the joint in one of them (a moulding, a row of mortar) is a
 * drawn border: what differs is weighed against how uneven the drawing is anyway. Worked out once for each pair. */
static int seam_alike(const Poly *p, const Poly *q, const GlFrame *f, const float a[2][3], const float b[2][3], float la, float lb) {
    enum { MEMO = 1 << 14 };
    static struct { u64 key; u8 yes; } memo[MEMO]; static int used;
    u64 h = gl3d_picture_hash(p, f) * 0x9E3779B97F4A7C15ull ^ gl3d_picture_hash(q, f); const float *z[4] = {a[0], a[1], b[0], b[1]}; const Poly *w[4] = {p, p, q, q};
    for (int i = 0; i < 4; i++) {
        int n = (8 << (w[i]->tex >> (i & 1 ? 23 : 20) & 7)) * 32; float l = i < 2 ? la : lb;
        int o = (int)floorf(z[i][0] / 16 + 0.5f) * 16 % n; if (o < 0) o += n;
        h = (h ^ (u64)(o >> 4) ^ (u64)(u32)(int)floorf(z[i][1] * l / 32 + 0.5f) << 20 ^ (u64)(z[i][2] > 1e-3f ? 1 : z[i][2] < -1e-3f ? 2 : 0) << 60) * 1099511628211ull; h ^= h >> 29;
    }
    if (!h) h = 1;
    u32 at = (u32)(h >> 7) & (MEMO - 1);
    while (memo[at].key && memo[at].key != h) at = (at + 1) & (MEMO - 1);
    if (memo[at].key) return memo[at].yes;
    float ma[7][3], mb[7][3], da[7][3], db[7][3], worst = 0; seam_rows(p, f, a, la, ma, da); seam_rows(q, f, b, lb, mb, db);
    for (int c = 0; c < 3; c++) {
        float s = 0, la2 = 0, lb2 = 0;
        for (int d = 0; d < 7; d++) {
            float k = (da[d][c] + db[d][c]) / 2; s += k / 7;
            if (d < 4) { float r = fabsf(ma[d][c] - mb[d][c]) / (k + 0.03f); if (r > worst) worst = r; }
            if (d < 2) { la2 += ma[d][c] / 2; lb2 += mb[d][c] / 2; } else if (d > 2) { la2 -= ma[d][c] / 4; lb2 -= mb[d][c] / 4; }
        }
        float r = fabsf(la2 - lb2) / (s + 0.03f); if (r > worst) worst = r;
    }
    if (++used > MEMO * 3 / 4) { memset(memo, 0, sizeof memo); used = 1; at = (u32)(h >> 7) & (MEMO - 1); }
    memo[at].key = h; memo[at].yes = worst < 0.62f;
    return memo[at].yes;
}
static int seam_find(const Poly *const *order, int n, const GlFrame *f) {
    static int env = -1; if (env < 0) { const char *e = getenv("PH_JUNTAS"); env = e ? atoi(e) : 1; }
    g_nseam = g_njvtx = 0;
    if (!env || g_compare_ds || g_game_ph || !g_scene_cam[f->slot].ok || n <= 0) return 0;
    if (n > g_seamofcap) {
        int c = n + 1024; free(g_seamof); free(g_seamcut); g_seamcut = malloc((size_t)c); free(g_tile); free(g_sidenext); g_seamofcap = 0;
        g_seamof = malloc((size_t)c * sizeof *g_seamof); g_tile = malloc((size_t)c * sizeof *g_tile); g_sidenext = malloc((size_t)c * 4 * sizeof *g_sidenext);
        if (!g_sidehash) g_sidehash = malloc(4096 * sizeof *g_sidehash);
        if (!g_seamof || !g_seamcut || !g_tile || !g_sidenext || !g_sidehash) return 0;
        g_seamofcap = c;
    }
    float m[12], eye[3]; gl3d_cam_world(&g_scene_cam[f->slot], m, eye);
    const float inv4096 = 1.0f / 4096.0f;
    float ms[12] = { m[0]*inv4096, m[1]*inv4096, m[2]*inv4096, m[3], m[4]*inv4096, m[5]*inv4096, m[6]*inv4096, m[7], m[8]*inv4096, m[9]*inv4096, m[10]*inv4096, m[11] };
    int nt = 0;
    for (int i = 0; i < n; i++) {
        const Poly *p = order[i]; g_seamof[i] = -1; g_seamcut[i] = 0;
        if (g_bendof[i] >= 0 || !seam_tile(p, f)) continue;
        Tile *t = &g_tile[nt]; t->i = i; t->nv = p->nin; float a[3], b[3];
        for (int k = 0; k < t->nv; k++) { const Vtx *v = &p->in[k]; for (int j = 0; j < 3; j++) t->w[k][j] = ms[j * 4] * v->x + ms[j * 4 + 1] * v->y + ms[j * 4 + 2] * v->w + ms[j * 4 + 3]; }
        for (int j = 0; j < 3; j++) { a[j] = t->w[1][j] - t->w[0][j]; b[j] = t->w[2][j] - t->w[0][j]; }
        cross3(a, b, t->n); if (unit3(t->n) < 1e-5f || fabsf(t->n[1]) < 0.5f) continue;   /* (the walls are carved: lines that would fray) */
        nt++;
    }
    if (!nt) return 0;
    memset(g_sidehash, -1, 4096 * sizeof *g_sidehash);
    for (int x = 0; x < nt; x++) for (int k = 0; k < g_tile[x].nv; k++) {   /* its sides, each against those before it */
        const Tile *T = &g_tile[x]; const Poly *p = order[T->i]; const Vtx *a = &p->in[k], *b = &p->in[(k + 1) % T->nv];
        u32 h = side_key(a, b) & 4095; int me = x * 4 + k;
        for (int o = g_sidehash[h]; o >= 0; o = g_sidenext[o]) {
            const Tile *O = &g_tile[o >> 2]; const Poly *q = order[O->i]; int ko = o & 3; const Vtx *c = &q->in[ko], *d = &q->in[(ko + 1) % O->nv];
            int back = vnear(a, d) && vnear(b, c); if (!back && !(vnear(a, c) && vnear(b, d))) continue;
            if (p->wbuffer != q->wbuffer || fabsf(dot3(T->n, O->n)) < 0.9f) continue;
            if (p->repl == q->repl && !((p->tex ^ q->tex) & 0x3FF0000u) && seam_same(p, a, back ? d : c) && seam_same(p, b, back ? c : d)) {
                if (seam_turned(p, a, b, q, c, d)) g_seamcut[T->i] = g_seamcut[O->i] = 1;
                continue;
            }
            if (p->repl == q->repl) continue;   /* (two parts of one sheet: made things, each with its borders) */   /* (one goes on in the other) */
            float A[2][3], e[2][3], in[2][3], len[2], uv[2][2][3];
            if (!seam_axes(T, p, k, 0, A[0], e[0], in[0], &len[0], uv[0]) || !seam_axes(O, q, ko, back, A[1], e[1], in[1], &len[1], uv[1]) || dot3(in[0], in[1]) > -0.8f) continue;
            if (!seam_alike(p, q, f, (const float (*)[3])uv[0], (const float (*)[3])uv[1], len[0], len[1])) continue;
            for (int s = 0; s < 2; s++) {   /* each of the two gets a strip of the other */
                const Poly *mine = s ? q : p, *his = s ? p : q; float tex = sqrtf(uv[s][0][2] * uv[s][0][2] + uv[s][1][2] * uv[s][1][2]) / 16.0f;   /* (texels a unit of the world) */
                if (tex < 1e-3f) continue;
                if (g_nseam >= g_seamcap) { int cap = g_seamcap * 2 + 512; Seam *r = realloc(g_seam, (size_t)cap * sizeof *r); if (!r) return 0; g_seam = r; g_seamcap = cap; }
                if ((g_njvtx + 10) * (VTXF + 3) > g_jcap) { int cap = g_jcap * 2 + 65536; float *r = realloc(g_jvtx, (size_t)cap * 4); if (!r) return 0; g_jvtx = r; g_jcap = cap; }
                float W = 8 << (mine->tex >> 20 & 7), H = 8 << (mine->tex >> 23 & 7), *o = g_jvtx + (size_t)g_njvtx * (VTXF + 3); int at = s ? O->i : T->i;
                Seam *g = &g_seam[g_nseam]; g->with = s ? T->i : O->i; g->first = g_njvtx; g->next = g_seamof[at]; g_seamof[at] = g_nseam++; g_seamcut[at] = 1;
                float QW = 8 << (his->tex >> 20 & 7), QH = 8 << (his->tex >> 23 & 7), k = -SEAM / tex / 16.0f;   /* (from a point to the joint, a whole strip's width) */
                g->to[0] = uv[s][0][2] * k / W; g->to[1] = uv[s][1][2] * k / H; g->to[2] = uv[!s][0][2] * k / QW; g->to[3] = uv[!s][1][2] * k / QH;
                for (int j = 0; j < mine->nv; j++) {
                    const Vtx *v = &mine->v[j]; float r[3];
                    for (int l = 0; l < 3; l++) r[l] = (m[l * 4] * v->x + m[l * 4 + 1] * v->y + m[l * 4 + 2] * v->w) / 4096.0f + m[l * 4 + 3] - A[s][l];
                    float along = dot3(r, e[s]), deep = dot3(r, in[s]); const float (*z)[3] = uv[!s];
                    *o++ = v->sx; *o++ = v->sy; *o++ = v->sz; *o++ = (float)v->w; *o++ = (float)v->r; *o++ = (float)v->g; *o++ = (float)v->b;
                    *o++ = z[0][0] + along * z[0][1] + deep * z[0][2]; *o++ = z[1][0] + along * z[1][1] + deep * z[1][2];
                    *o++ = (float)v->x / 4096.0f; *o++ = (float)v->y / 4096.0f; *o++ = (float)v->w / 4096.0f;
                    *o++ = (float)v->s / 16.0f / W; *o++ = (float)v->t / 16.0f / H; *o++ = 1.0f - deep * tex / SEAM;
                }
                g_njvtx += mine->nv;
            }
        }
        g_sidenext[me] = g_sidehash[h]; g_sidehash[h] = me;
    }
    { static int dbg = -1; if (dbg < 0) dbg = getenv("PH_JUNTALOG") != NULL; if (dbg && g_pictures % 60 == 0) fprintf(stderr, "[juntas] %d polygons, %d tiles, %d strips\n", n, nt, g_nseam); }
    if (!g_nseam) return 1;
    qBindVertexArray(g_jvao); qBindBuffer(GL_ARRAY_BUFFER, g_jvbo);
    qBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)g_njvtx * (VTXF + 3) * 4, g_jvtx, GL_STREAM_DRAW);
    return 1;
}
static void seam_draw(const Poly *const *order, int i, CTex *own, const GlFrame *f, int fmt) {   /* over polygon i, just drawn */
    const Poly *p = order[i]; if (!own->big) return;
    int bound = 0;
    for (int k = g_seamof[i]; k >= 0; k = g_seam[k].next) {
        const Poly *q = order[g_seam[k].with]; int up = g_uploads; CTex *t = texture(q, f); if (g_uploads != up) GS.tex = 0xFFFFFFFFu;
        if (!t || !t->big) continue;
        if (!bound) {
            int st0[4]; float ra0[2]; calc_strect_raya(p, own, 0, st0, ra0);
            bound = 1; qUniform4i(g_poly_uniforms.rect2, st0[0], st0[1], st0[2], st0[3]); qUniform2f(g_poly_uniforms.lado, (float)(8 << (p->tex >> 20 & 7)), (float)(8 << (p->tex >> 23 & 7)));
            qActiveTexture(GL_TEXTURE0 + 10); qBindTexture(GL_TEXTURE_2D, own->id); qBindSampler(10, g_samp[(p->tex >> 18 & 1) + 1][(p->tex >> 19 & 1) + 1]); qActiveTexture(GL_TEXTURE0);
            qBindVertexArray(g_jvao); s_smask(0); s_dmask(0); s_cmask(15, 0); s_dfunc(GL_LEQUAL); s_sfunc(GL_ALWAYS, 0, 0x7F);
            s_blend(1); s_beq(GL_FUNC_ADD); s_bfunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
        }
        picture(q, t, fmt); u1(K_FMT, g_poly_uniforms.fmt, q->tex >> 26 & 7);
        qUniform2f(g_poly_uniforms.junta, log2f(2.0f * t->w / (8 << (q->tex >> 20 & 7))), log2f(2.0f * own->w / (8 << (p->tex >> 20 & 7))));
        qUniform4fv(g_poly_uniforms.borde, 1, g_seam[k].to);
        u1(K_PASS, g_poly_uniforms.pass, D_SEAM); g_draws++;
        qDrawArrays(GL_TRIANGLE_FAN, g_seam[k].first, p->nv);
    }
    if (bound) { qBindVertexArray(g_vao); s_cmask(15, 15); s_blend(0); }
}
static u64 g_gl3d_iris_frame = ~0ull;
static float g_gl3d_iris_x0, g_gl3d_iris_x1;
static int g_gl3d_iris_shut;
int gl3d_iris_sides(float *x0, float *x1, int *near_shut) {
    if (g_gl3d_iris_frame != ~0ull && g_frames < g_gl3d_iris_frame) g_gl3d_iris_frame = ~0ull;   /* (a save state turned the clock back:
                                    * when it came to that frame again the sides closed to 4:3 for three frames) */
    if (g_gl3d_iris_frame == ~0ull || g_frames - g_gl3d_iris_frame > 2) return 0;
    if (x0) *x0 = g_gl3d_iris_x0;
    if (x1) *x1 = g_gl3d_iris_x1;
    if (near_shut) *near_shut = g_gl3d_iris_shut;
    return 1;
}

typedef struct {
    const Poly *const *order;
    const GlFrame *f;
    const float *lens;
    const u32 *vbase;
    int n, need_edge, iris_on;
    s32 iris_w;
    float iris_x0, iris_x1, iris_cx, iris_cy, iris_k;
} PackBatch;
static int poly_is_black_plane(const Poly *p, s32 *out_w) {
    if (((p->tex >> 26) & 7) || ((p->attr >> 16) & 31) != 31 || p->nv < 3 || p->nv > 10) return 0;
    s32 w0 = p->v[0].w;
    if (w0 <= 0 || w0 > 256) return 0;
    for (int k = 0; k < p->nv; k++) {
        if (p->v[k].r || p->v[k].g || p->v[k].b) return 0;
        if (abs(p->v[k].w - w0) > 2) return 0;
    }
    if (out_w) *out_w = w0;
    return 1;
}
static int poly_is_st_iris_hole(const Poly *p, s32 *out_w) {
    if (((p->tex >> 26) & 7) != 6 || ((p->tex >> 20) & 63) != (3 | (3 << 3))) return 0; /* fmt 6, 64x64 */
    if (((p->attr >> 16) & 31) != 31 || p->nv < 3 || p->nv > 10) return 0;
    s32 w0 = p->v[0].w;
    if (w0 <= 0 || w0 > 256) return 0;
    for (int k = 0; k < p->nv; k++) {
        if (p->v[k].r != 31 || p->v[k].g != 31 || p->v[k].b != 31) return 0;
        if (abs(p->v[k].w - w0) > 2) return 0;
    }
    if (out_w) *out_w = w0;
    return 1;
}
/* The game opens the hole only until it clears a 4:3 screen's corners (160 px from its middle), then stops
 * drawing it: in a wide picture its rim still showed and the corners popped in. The circle's middle is at texel
 * (64, 64) of the mirrored 128 x 128 picture; past half way it is enlarged about it, a little more the wider it
 * is, so that fully open it is just outside this picture's own corners. */
static void iris_open_scale(const Poly *p, float Wf, float *cx, float *cy, float *k) {
    const Vtx *a = &p->v[0], *b = a, *c = a;
    for (int i = 1; i < p->nv; i++) {
        if (abs(p->v[i].s - a->s) > abs(b->s - a->s)) b = &p->v[i];
        if (abs(p->v[i].t - a->t) > abs(c->t - a->t)) c = &p->v[i];
    }
    *cx = Wf * 0.5f; *cy = 96.0f; *k = 1.0f;
    if (b->s == a->s || c->t == a->t) return;
    float mx = (b->sx - a->sx) / (float)(b->s - a->s), my = (c->sy - a->sy) / (float)(c->t - a->t);   /* (px per 1/16 texel) */
    *cx = a->sx + (1024.0f - (float)a->s) * mx; *cy = a->sy + (1024.0f - (float)a->t) * my;
    float half = fabsf(mx) * 1024.0f, u = (half - 64.0f) / 96.0f;
    if (u <= 0.0f) return;
    if (u > 1.0f) u = 1.0f;
    float fx = *cx > Wf * 0.5f ? *cx : Wf - *cx, fy = *cy > 96.0f ? *cy : 192.0f - *cy;
    float full = sqrtf(fx * fx + fy * fy) * 1.04f / 160.0f;
    if (full > 1.0f) *k = 1.0f + (full - 1.0f) * u;
}
static void pack_worker(void *ctx, int k, int nw) {
    const PackBatch *B = ctx;
    int oi0 = B->n * k / nw, oi1 = B->n * (k + 1) / nw;
    const Poly *const *order = B->order;
    const GlFrame *f = B->f;
    const float *lens = B->lens;
    int need_edge = B->need_edge;
    float Wf = 256.0f + 2.0f * (float)f->ext;
    for (int oi = oi0; oi < oi1; oi++) {
        int i = g_draw_ord[oi];
        const Poly *p = order[i];
        const OPCache *oc = &g_opcache[i];
        u32 base = B->vbase[oi];
        float *q = g_vtx + (size_t)base * VTXF;
        float *eq = g_evtx + (size_t)base * 12;
        float st0 = (float)oc->st[0], st1 = (float)oc->st[1], st2 = (float)oc->st[2], st3 = (float)oc->st[3];
        float ra0 = oc->ra[0], ra1 = oc->ra[1];
        if (g_bendof[i] >= 0) {
            gl3d_round_put(i, p, lens, q, g_indices + g_first[i], base);
            int cnt = g_count[i] / RV * RP;
            for (int v = 0; v < cnt; v++) {
                eq[0] = eq[1] = eq[2] = eq[3] = 10.0f; eq[4] = eq[5] = -1.0f;
                eq[6] = st0; eq[7] = st1; eq[8] = st2; eq[9] = st3; eq[10] = ra0; eq[11] = ra1;
                eq += 12;
            }
            continue;
        }
        Vtx vl[10]; const Vtx *vs = p->v;
        int alpha = (p->attr >> 16) & 31;
        if (f->ext > 0 && p->nv == 4 && alpha != 31 && alpha != 0 && velo(p, f->ext, vl)) vs = vl;
        else if (B->iris_on) {
            s32 pw; int black = poly_is_black_plane(p, &pw);
            if ((black || poly_is_st_iris_hole(p, &pw)) && abs(pw - B->iris_w) <= 2) {
                memcpy(vl, p->v, (size_t)p->nv * sizeof(Vtx));
                for (int v = 0; v < p->nv; v++) {
                    if (black && vl[v].sx <= B->iris_x0 + 1.5f) vl[v].sx = 0.0f;
                    else if (black && vl[v].sx >= B->iris_x1 - 1.5f) vl[v].sx = Wf;
                    else vl[v].sx = B->iris_cx + (vl[v].sx - B->iris_cx) * B->iris_k;
                    vl[v].sy = B->iris_cy + (vl[v].sy - B->iris_cy) * B->iris_k;
                }
                vs = vl;
            }
        }
        int cnt = p->nv;
        u32 *idx = g_indices + g_first[i];
        for (int v = 0; v < cnt; v++) {
            q = pack_vertex(q, &vs[v]);
            idx[v] = base + v;
        }
        if (g_is_tri[i] && cnt == 4) {
            idx[3] = base; idx[4] = base + 2; idx[5] = base + 3;
        }
        if (need_edge && g_is_tri[i] && alpha == 31 && !(((p->attr >> 4) & 3) == 3 && ((p->attr >> 24) & 63) == 0)) {
            int nv = p->nv;
            float area = 0, e[12];
            for (int v = 0; v < nv; v++) { const Vtx *a = &vs[v], *b = &vs[(v + 1) % nv]; area += a->sx * b->sy - b->sx * a->sy; }
            float sg = area > 0 ? 1.0f : -1.0f;
            int ne = 0;
            for (int v = 0; v < nv; v++) {
                const Vtx *a = &vs[v], *b = &vs[(v + 1) % nv];
                float A = -(b->sy - a->sy), B_ = b->sx - a->sx, C = (b->sy - a->sy) * a->sx - (b->sx - a->sx) * a->sy;
                float m = fabsf(A) > fabsf(B_) ? fabsf(A) : fabsf(B_);
                if (m < 1e-6f) continue;
                float sc = sg / m;
                e[ne * 3] = A * sc; e[ne * 3 + 1] = B_ * sc; e[ne * 3 + 2] = C * sc; ne++;
            }
            for (int vi = 0; vi < cnt; vi++) {
                const Vtx *v = &vs[vi];
                for (int j = 0; j < 4; j++) eq[j] = j < ne ? (e[j * 3] * v->sx + e[j * 3 + 1] * v->sy + e[j * 3 + 2]) : 10.0f;
                eq[4] = v->sy - p->ymin; eq[5] = p->ymax - v->sy;
                eq[6] = st0; eq[7] = st1; eq[8] = st2; eq[9] = st3; eq[10] = ra0; eq[11] = ra1;
                eq += 12;
            }
        } else {
            for (int vi = 0; vi < cnt; vi++) {
                eq[0] = eq[1] = eq[2] = eq[3] = 10.0f; eq[4] = eq[5] = -1.0f;
                eq[6] = st0; eq[7] = st1; eq[8] = st2; eq[9] = st3; eq[10] = ra0; eq[11] = ra1;
                eq += 12;
            }
        }
    }
}
/* A room in the dark: the game covers it all in a black fog, and each light is one of the DS's shadow
 * volumes, which takes the fog away inside it. With the sun's shadows those volumes are left out, and the lights went with them. */
static int dark_room(const Poly *const *order, int n, const GlFrame *f) {
    if (!(f->disp3d & 0x80)) return 0;
    for (int i = 0; i < n; i++) { u32 a = order[i]->attr; if (((a >> 4) & 3) == 3 && ((a >> 24) & 63) && !(a & 0x8000)) return 1; }
    return 0;
}
static int gl3d_draw(const Poly *const *order, int n, const GlFrame *f) {
    static int env = -1; if (env < 0) { const char *e = getenv("PH_GL3D"); env = e ? atoi(e) : 1; }   /* PH_GL3D=0: software */
    { static int tfe = -1; if (tfe < 0) { const char *e = getenv("PH_TEXFILTER"); tfe = e ? atoi(e) : 0; if (e) g_tex_filter = tfe; } }   /* (tests: a texture filter without the menu) */
    { static int se = -1; if (se < 0) { const char *e = getenv("PH_SUN"); se = e ? atoi(e) : 0; if (e) g_sun_shadows = se; } }   /* (tests: sun shadows without the menu) */
    { static int he = -1; if (he < 0) { extern int g_hd2d; const char *e = getenv("PH_HD2D"); he = e ? atoi(e) : 0; if (e) g_hd2d = he; } }
    { static int tf = -1; if (tf < 0) { extern int g_text_font; const char *e = getenv("PH_TEXTFONT"); tf = e ? atoi(e) : 0; if (e) g_text_font = tf; } }   /* (tests: the text font without the menu) */
    { static int hs = -1; if (hs < 0) { extern int g_hd2d_style; const char *e = getenv("PH_HD2DSTYLE"); hs = e ? atoi(e) : 0; if (e) g_hd2d_style = hs; } }   /* (tests: the 2D filter without the menu) */
    if (!g_gl3d || !env || g_state == 0) return 0;
    SDL_GLContext before = SDL_GL_GetCurrentContext(); SDL_Window *bwin = SDL_GL_GetCurrentWindow();
    if (g_state < 0 && !init()) return 0;
    if (before != g_ctx && SDL_GL_MakeCurrent(g_win, g_ctx) != 0) { fail("couldn't switch to the OpenGL context"); return 0; }
    double t_start = host_seconds();
    int S = f->S, W = 256 + 2 * f->ext, PW = W * S, PH = 192 * S;
    u32 disp = f->disp3d;
    if (!targets(PW, PH, S)) goto out_fail;
    g_pictures++;
    g_up_hd_count = 0; g_up_hd_bytes = 0; g_up_budget_end = t_start + 0.004;
    prepare_hashes(order, n, f);
    hd_collect();
    story_pictures(order, n, f);
    tinted(order, n, f);
    GS.tex = 0xFFFFFFFFu;   /* (an upload above may have bound another texture) */

    /* the vertices */
    if (n > g_firstcap) {
        g_firstcap = 0;
        free(g_first); free(g_count); free(g_bendof); free(g_is_tri);
        free(g_ptex); free(g_opcache); free(g_draw_ord); free(g_op_buf); free(g_op_tmp); free(g_dec_buf); free(g_okey);
        free(g_tr_batch_len); free(g_tr_next); free(g_tr_box);
        size_t cap = (size_t)(n + 1024);
        size_t c = cap * sizeof(int);
        g_first = malloc(c); g_count = malloc(c); g_bendof = malloc(c); g_is_tri = malloc(cap);
        g_ptex = malloc(cap * sizeof *g_ptex);
        g_opcache = malloc(cap * sizeof *g_opcache);
        g_draw_ord = malloc(c); g_op_buf = malloc(c); g_op_tmp = malloc(c); g_dec_buf = malloc(c);
        g_okey = malloc(cap * sizeof *g_okey);
        g_tr_batch_len = malloc(c); g_tr_next = malloc(c);
        g_tr_box = malloc(cap * sizeof *g_tr_box);
        if (!g_first || !g_count || !g_bendof || !g_is_tri || !g_ptex || !g_opcache || !g_draw_ord || !g_op_buf || !g_op_tmp || !g_dec_buf || !g_okey || !g_tr_batch_len || !g_tr_next || !g_tr_box) goto out_fail;
        g_firstcap = (int)cap;
    }
    if (n > g_tr_batcap) {
        free(g_tr_bat); g_tr_batcap = n + 256;
        g_tr_bat = malloc((size_t)g_tr_batcap * sizeof *g_tr_bat);
        if (!g_tr_bat) { g_tr_batcap = 0; goto out_fail; }
    }
    { static int ge = -2; if (ge == -2) { const char *e = getenv("PH_GLOW"); ge = e ? atoi(e) : -1; if (ge >= 0) g_glow = ge; } }   /* (tests) */
    int glow = !g_compare_ds && g_glow > 0 && gl3d_glow_ready(order, n);
    gl3d_round(order, n, f);
    int seams = seam_find(order, n, f);
    /* Pre-resolve textures, bucket-sort depth_eq==0 opaque segments, and merge pairwise
     * screen-disjoint identical-state translucent polygons into multi-poly batches. */
    int n_ord = 0, nop = 0, ndec = 0, nsrun = 0, ntbat = 0;
    int seg_srun0 = 0;
    #define FLUSH_SEG_OP() do { \
        if (nop || ndec) { \
            if (nop > 1) stable_sort_op(g_op_buf, g_op_tmp, nop, g_okey); \
            for (int _k = 0; _k < nop; _k++) { g_tr_batch_len[n_ord] = 1; g_draw_ord[n_ord++] = g_op_buf[_k]; } \
            for (int _k = 0; _k < ndec; _k++) { g_tr_batch_len[n_ord] = 1; g_draw_ord[n_ord++] = g_dec_buf[_k]; } \
            for (int _k = seg_srun0; _k < nsrun; _k++) g_srun[_k].after_ord = n_ord; \
            nop = ndec = 0; seg_srun0 = nsrun; \
        } \
    } while (0)
    #define FLUSH_SEG_TR() do { \
        if (ntbat) { \
            for (int _b = 0; _b < ntbat; _b++) { \
                int _o0 = n_ord; \
                for (int _p = g_tr_bat[_b].head; _p >= 0; _p = g_tr_next[_p]) { \
                    g_tr_batch_len[n_ord] = 1; g_draw_ord[n_ord++] = _p; \
                } \
                g_tr_batch_len[_o0] = g_tr_bat[_b].count; \
            } \
            ntbat = 0; \
        } \
    } while (0)
    qActiveTexture(GL_TEXTURE0);
    for (int i = 0; i < n; i++) {
        const Poly *p = order[i];
        int alpha = (p->attr >> 16) & 31, mode = (p->attr >> 4) & 3, id = (p->attr >> 24) & 63;
        int fmt = (disp & 1) ? (p->tex >> 26) & 7 : 0;
        CTex *t = fmt ? texture(p, f) : NULL;
        g_ptex[i] = t;
        if (fmt && !t) fmt = 0;
        int wire = alpha == 0; if (wire) alpha = 31;
        int is_mask = mode == 3 && id == 0, is_shadow = mode == 3 && id != 0;
        int tfmt = t ? fmt : 0;
        int can_opaque = alpha == 31;
        int can_trans = alpha < 31 || (tfmt && mode != 1 && (tfmt == 1 || tfmt == 6) && !t->opaque);
        int is_tri = g_bendof[i] >= 0 || (!wire && (p->nv == 3 || p->nv == 4));
        int batchable = can_opaque && !can_trans && !is_mask && !is_shadow && !wire && is_tri;
        int perspective = persp(p);
        int mat = p->repl && perspective && p->repl->mat != MAT_INSIDE ? p->repl->mat : 0;
        int cut = seams && g_seamcut[i];
        OPCache *oc = &g_opcache[i];
        oc->persp = (u8)perspective; oc->mat = (u8)mat; oc->cut = (u8)cut; oc->glow_on = 0;
        oc->has_st = (u8)(t && ((g_tex_filter != TF_OFF && !g_compare_ds) || t->big));
        if (oc->has_st) calc_strect_raya(p, t, batchable && !cut && !(seams && g_seamof[i] >= 0), oc->st, oc->ra);
        else { oc->st[0] = 0; oc->st[1] = 0; oc->st[2] = -1; oc->st[3] = -1; oc->ra[0] = oc->ra[1] = 0; }
        if (batchable) {
            FLUSH_SEG_TR();
            int depth_eq = (p->attr >> 14) & 1;
            if (!depth_eq) {
                int nofog = (p->attr >> 15) & 1 ? 0 : 1;
                u64 sk = ((u64)(t ? t->id : 0) << 36)
                       | ((u64)(t ? ((p->tex >> 16) & 0x3FFu) : 0u) << 26)
                       | ((u64)(fmt & 7) << 23)
                       | ((u64)(mode & 3) << 21)
                       | ((u64)(id & 63) << 15)
                       | ((u64)(mat & 15) << 11)
                       | ((u64)(perspective & 1) << 10)
                       | ((u64)(p->wbuffer & 1) << 9)
                       | ((u64)(nofog & 1) << 8)
                       | ((u64)(cut & 1) << 7)
                       | ((u64)(t && t->big ? 1 : 0) << 6);
                g_okey[i] = sk;
                g_op_buf[nop++] = i;
            } else {
                g_dec_buf[ndec++] = i;
            }
            if (seams && t && g_seamof[i] >= 0) {
                if (nsrun >= g_sruncap) {
                    int cap = g_sruncap * 2 + 128;
                    SeamRun *r = realloc(g_srun, (size_t)cap * sizeof *r);
                    if (!r) goto out_fail;
                    g_srun = r; g_sruncap = cap;
                }
                g_srun[nsrun++] = (SeamRun){ 0, i };
            }
            continue;
        }
        int tr_batchable = can_trans && !is_mask && !is_shadow && !wire && is_tri && g_bendof[i] < 0 && !(seams && t && g_seamof[i] >= 0);
        if (tr_batchable && f->ext > 0 && p->nv == 4 && alpha != 31 && alpha != 0) {
            Vtx vl_tmp[4];
            if (velo(p, f->ext, vl_tmp)) tr_batchable = 0;
        }
        if (tr_batchable) {
            FLUSH_SEG_OP();
            float bx0 = p->v[0].sx, bx1 = bx0, by0 = p->v[0].sy, by1 = by0;
            for (int k = 1; k < p->nv; k++) {
                float sx = p->v[k].sx, sy = p->v[k].sy;
                if (sx < bx0) bx0 = sx;
                if (sx > bx1) bx1 = sx;
                if (sy < by0) by0 = sy;
                if (sy > by1) by1 = sy;
            }
            u8 gon = 0;
            if (glow) {
                float bw = bx1 - bx0, bh = p->ymax - p->ymin;
                int on = (bw <= 40 && bh <= 40 && bw * bh <= 1200 && !gl3d_wide(p));
                if (!fmt && alpha > 27 && mode == 0 && p->v[0].r == 31 && p->v[0].g == 31 && p->v[0].b == 31) on = 0;
                gon = (u8)on;
            }
            oc->glow_on = gon;
            TrBox box = { bx0 - 1.0f, by0 - 1.0f, bx1 + 1.0f, by1 + 1.0f };
            g_tr_box[i] = box;
            TrState ts;
            ts.can_opaque = (u8)can_opaque;
            ts.rim = (u8)(can_opaque && t && t->rim && !g_compare_ds);
            ts.persp = (u8)perspective; ts.mat = (u8)mat; ts.mode = (u8)mode; ts.alpha = (u8)alpha;
            ts.id = (u8)id; ts.wbuf = (u8)p->wbuffer; ts.depth_eq = (u8)((p->attr >> 14) & 1);
            ts.nofog = (u8)((p->attr >> 15) & 1 ? 0 : 1); ts.dwrite = (u8)((p->attr >> 11) & 1);
            ts.glow_on = gon; ts.fmt = (u8)fmt;
            if (t) {
                ts.tex = t->id; ts.big = t->big; ts.tex_meta = (p->tex >> 16) & 0x3FFu;
                ts.rw = t->big ? t->w : 0; ts.rh = t->big ? t->h : 0;
                ts.tint = t->big && p->repl && p->repl->base ? p->repl : NULL;
                ts.cut = (u8)cut;
            } else {
                ts.tex = 0; ts.big = 0; ts.tex_meta = 0; ts.rw = ts.rh = 0; ts.tint = NULL; ts.cut = 0;
            }
            int merged = 0;
            for (int b = ntbat - 1; b >= 0; b--) {
                TrBatch *tb = &g_tr_bat[b];
                int hit = 0;
                if (tr_box_overlap(&box, &tb->ubox)) {
                    for (int q = tb->head; q >= 0; q = g_tr_next[q]) {
                        if (tr_box_overlap(&box, &g_tr_box[q])) { hit = 1; break; }
                    }
                }
                if (hit) break;
                if (tr_state_eq(&tb->st, &ts)) {
                    g_tr_next[tb->tail] = i; g_tr_next[i] = -1; tb->tail = i; tb->count++;
                    if (box.x0 < tb->ubox.x0) tb->ubox.x0 = box.x0;
                    if (box.y0 < tb->ubox.y0) tb->ubox.y0 = box.y0;
                    if (box.x1 > tb->ubox.x1) tb->ubox.x1 = box.x1;
                    if (box.y1 > tb->ubox.y1) tb->ubox.y1 = box.y1;
                    merged = 1;
                    break;
                }
            }
            if (!merged) {
                TrBatch *tb = &g_tr_bat[ntbat++];
                tb->st = ts; tb->ubox = box; tb->head = tb->tail = i; tb->count = 1;
                g_tr_next[i] = -1;
            }
            continue;
        }
        /* Barrier: flush opaque segment and translucent batches, then emit barrier. */
        FLUSH_SEG_OP();
        FLUSH_SEG_TR();
        g_tr_batch_len[n_ord] = 1;
        g_draw_ord[n_ord++] = i;
    }
    FLUSH_SEG_OP();
    FLUSH_SEG_TR();
    #undef FLUSH_SEG_OP
    #undef FLUSH_SEG_TR
    u32 evict_snap = g_evict_gen;

    /* Preserve the draw order and provoking vertices. A curved patch needs only
     * RP vertex records for its RV indices, and a quad needs four for six. */
    static u32 *g_vbase; static int g_vbasecap;
    if (n > g_vbasecap) {
        u32 *vb = realloc(g_vbase, (size_t)(n + 1024) * sizeof *vb);
        if (!vb) goto out_fail;
        g_vbase = vb; g_vbasecap = n + 1024;
    }
    int nvtx = 0, nidx = 0;
    for (int oi = 0; oi < n; oi++) {
        int i = g_draw_ord[oi];
        int c = g_bendof[i] < 0 ? 0 : gl3d_round_count(i);
        g_first[i] = nidx;
        g_vbase[oi] = (u32)nvtx;
        if (c) { g_count[i] = c; g_is_tri[i] = 1; }
        else {
            int nv = order[i]->nv, wire = ((order[i]->attr >> 16) & 31) == 0;
            if (!wire && nv == 4) { g_count[i] = 6; g_is_tri[i] = 1; }
            else { g_count[i] = nv; g_is_tri[i] = (!wire && nv == 3) ? 1 : 0; }
        }
        nidx += g_count[i];
        nvtx += c ? c / RV * RP : order[i]->nv;
    }
    if (nidx > g_idxcap) {
        u32 *buf = realloc(g_indices, (size_t)(nidx + 4096) * sizeof *buf);
        if (!buf) goto out_fail;
        g_indices = buf; g_idxcap = nidx + 4096;
    }
    if (nvtx && !gl3d_reserve_vertices(nvtx)) goto out_fail;
    int need_edge = (disp & 0x30) != 0;
    if (nvtx * 12 > g_evtxcap) { free(g_evtx); g_evtxcap = nvtx * 12 + 12 * 1024; g_evtx = malloc((size_t)g_evtxcap * 4); if (!g_evtx) { g_evtxcap = 0; goto out_fail; } }
    {
        /* Detect Spirit Tracks' screen-space door-iris (a 64x64 fmt-6 circle-hole quad at w<=256
         * surrounded by 0..4 flat black border quads at the same w, or a full-height black screen
         * quad when shut) and widen its outer edges to the full widescreen canvas on the GPU. */
        int iris_on = 0; s32 iris_w = 0; float iris_x0 = 0, iris_x1 = 0, iris_cx = 0, iris_cy = 0, iris_k = 1.0f;
        if (!g_game_ph && !g_compare_ds && !g_stitched_3d && f->ext > 0) {
            float Wf = (float)W;
            s32 hw = 0; int has_hole = 0;
            float hx0 = 1e9f, hx1 = -1e9f, hy0 = 1e9f, hy1 = -1e9f;
            for (int i = 0; i < n; i++) {
                const Poly *p = order[i]; s32 pw;
                if (!poly_is_st_iris_hole(p, &pw)) continue;
                has_hole = 1; hw = pw;
                iris_open_scale(p, Wf, &iris_cx, &iris_cy, &iris_k);
                for (int k = 0; k < p->nv; k++) {
                    if (p->v[k].sx < hx0) hx0 = p->v[k].sx;
                    if (p->v[k].sx > hx1) hx1 = p->v[k].sx;
                    if (p->v[k].sy < hy0) hy0 = p->v[k].sy;
                    if (p->v[k].sy > hy1) hy1 = p->v[k].sy;
                }
                break;
            }
            if (has_hole) {
                float bx0 = hx0, bx1 = hx1;
                for (int i = 0; i < n; i++) {
                    const Poly *p = order[i]; s32 pw;
                    if (!poly_is_black_plane(p, &pw) || abs(pw - hw) > 2) continue;
                    for (int k = 0; k < p->nv; k++) {
                        if (p->v[k].sx < bx0) bx0 = p->v[k].sx;
                        if (p->v[k].sx > bx1) bx1 = p->v[k].sx;
                    }
                }
                if (bx0 < 0.0f) bx0 = 0.0f;
                if (bx1 > Wf) bx1 = Wf;
                iris_on = 1; iris_w = hw; iris_x0 = bx0; iris_x1 = bx1;
                g_gl3d_iris_frame = g_frames;
                g_gl3d_iris_x0 = iris_cx + (bx0 - iris_cx) * iris_k; g_gl3d_iris_x1 = iris_cx + (bx1 - iris_cx) * iris_k;
                g_gl3d_iris_shut = (hx1 - hx0) < 80.0f || (hy1 - hy0) < 80.0f;
            } else {
                /* Shut iris / solid 4:3 black screen-plane quad at w <= 256 */
                float bx0 = 1e9f, bx1 = -1e9f, by0 = 1e9f, by1 = -1e9f;
                s32 bw = 0; int nb = 0;
                for (int i = 0; i < n; i++) {
                    const Poly *p = order[i]; s32 pw;
                    if (!poly_is_black_plane(p, &pw)) continue;
                    if (!nb) bw = pw; else if (abs(pw - bw) > 2) continue;
                    nb++;
                    for (int k = 0; k < p->nv; k++) {
                        if (p->v[k].sx < bx0) bx0 = p->v[k].sx;
                        if (p->v[k].sx > bx1) bx1 = p->v[k].sx;
                        if (p->v[k].sy < by0) by0 = p->v[k].sy;
                        if (p->v[k].sy > by1) by1 = p->v[k].sy;
                    }
                }
                if (nb >= 1 && by0 < 2.0f && by1 > 190.0f &&
                    bx0 > 0.5f && bx0 < (float)f->ext + 8.0f &&
                    bx1 < Wf - 0.5f && bx1 > (float)f->ext + 248.0f &&
                    fabsf(bx0 - (Wf - bx1)) < 8.0f) {
                    iris_on = 1; iris_w = bw; iris_x0 = bx0; iris_x1 = bx1;
                    g_gl3d_iris_frame = g_frames;
                    g_gl3d_iris_x0 = bx0; g_gl3d_iris_x1 = bx1;
                    g_gl3d_iris_shut = 1;
                }
            }
        }
        PackBatch pb = { order, f, g_scene_cam[f->slot].p, g_vbase, n, need_edge, iris_on, iris_w, iris_x0, iris_x1, iris_cx, iris_cy, iris_k };
        if (n >= 128) pool_run_n(pack_worker, &pb, n >= 512 ? 8 : 4);
        else pack_worker(&pb, 0, 1);
    }
    qBindVertexArray(g_vao);
    qBindBuffer(GL_ARRAY_BUFFER, g_evbo);
    qBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)nvtx * 12 * 4, g_evtx, GL_STREAM_DRAW);
    g_evbo_cap = nvtx;
    qBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    int dark = !g_game_ph && !g_compare_ds && dark_room(order, n, f);
    int sun = !dark && !g_compare_ds && g_sun_shadows &&
              (!g_stitched_3d || (!g_game_ph && g_scene_cam[f->slot].ok)) && gl3d_sun(order, n, f, nvtx);
    /* A successful shadow pass already uploaded the shared vertices. */
    if (!sun) qBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)nvtx * VTXF * 4, g_vtx, GL_STREAM_DRAW);
    qBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_ibo);
    qBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)nidx * sizeof(u32), g_indices, GL_STREAM_DRAW);
    int glow_any = 0;
    int ptex_ok = g_evict_gen == evict_snap;

    /* clear */
    qBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
    qViewport(0, 0, PW, PH);
    qDisable(GL_SCISSOR_TEST); qDisable(GL_CULL_FACE); qDisable(GL_BLEND);
    qEnable(GL_MULTISAMPLE);
    qColorMask(1, 1, 1, 1); qDepthMask(1); qStencilMask(0xFF);
    u32 clr = reg32(f, 0x350);
    int cid = (clr >> 24) & 63, ca = (clr >> 16) & 31;
    u32 cdepth = reg16(f, 0x354) & 0x7FFF;
    cdepth = (cdepth * 0x200) + ((cdepth + 1) / 0x8000) * 0x1FF;
    {
        float c0[4] = {(clr & 31) / 31.0f, ((clr >> 5) & 31) / 31.0f, ((clr >> 10) & 31) / 31.0f, ca ? 1.0f : 0.0f};
        float c1[4] = {ca / 31.0f, (clr >> 15) & 1 ? 0.0f : 1.0f, cid / 63.0f, 0.0f};
        qClearBufferfv(GL_COLOR, 0, c0); qClearBufferfv(GL_COLOR, 1, c1);
        { static const float z4[4] = {0, 0, 0, 0}; qClearBufferfv(GL_COLOR, 2, z4); }
        g_gmask = -1; s_gmask(0);
        qClearBufferfi(GL_DEPTH_STENCIL, 0, (float)cdepth / 16777216.0f, 0);
    }

    /* the polygons, in the DS's order */
    qUseProgram(g_prog);
    qUniform2f(g_poly_uniforms.size, (float)W, 192.0f);
    qUniform1i(g_poly_uniforms.disp, (int)disp);
    qUniform1i(g_poly_uniforms.ms, g_ns);
    qUniform1i(g_poly_uniforms.aref, f->regs[0x340 - 0x300] & 31);
    qUniform1i(g_poly_uniforms.S, S);
    {
        static u8 last_toon[64]; static int toon_init;
        if (!toon_init || memcmp(last_toon, &f->regs[0x380 - 0x300], 64) != 0) {
            memcpy(last_toon, &f->regs[0x380 - 0x300], 64); toon_init = 1;
            GLint toon[32]; for (int i = 0; i < 32; i++) toon[i] = reg16(f, 0x380 + i * 2);
            qUniform1iv(g_poly_uniforms.toon, 32, toon);
        }
    }
    int lit = 0, wbuf = 0;
    float rim[2] = {0, 0};
    int fx = gl3d_world(order, n, f, sun, &lit, rim);
    qActiveTexture(GL_TEXTURE0);
    qEnable(GL_DEPTH_TEST); qEnable(GL_STENCIL_TEST);
    g_prev_mask = 0;
    gs_reset(); g_raya_ok = 0; g_strect_ok = 0; g_corta = 0; qUniform1i(g_poly_uniforms.corta, 0);
    qUniform1i(g_poly_uniforms.sun, 0);
    GS.glowon = 0.0f; qUniform1f(g_poly_uniforms.glowon, 0.0f);
    static int sun_all = -1; if (sun_all < 0) sun_all = getenv("PH_SUNALL") != NULL;
    typedef struct {
        int sun, mat, fx, mode, id, wbuf, depth_eq, nofog, fmt, rw, rh, cut;
        u32 tex_meta; GLuint tex; const TexRepl *tint; u8 big;
    } OBState;
    OBState bs = {0};
    int b_first = 0, b_count = 0;
    #define FLUSH_OPAQUE() do { \
        if (b_count > 0) { \
            g_draws++; \
            u1(K_PASS, g_poly_uniforms.pass, D_OPAQUE); \
            draw_indexed(GL_TRIANGLES, b_first, b_count); \
            if (glow_any) s_gmask(0); \
            b_count = 0; \
        } \
    } while (0)
    int srun_at = 0;
    for (int oi = 0; oi < n; oi++) {
        while (srun_at < nsrun && g_srun[srun_at].after_ord == oi) {
            FLUSH_OPAQUE();
            int si = g_srun[srun_at++].poly_i;
            CTex *stx = ptex_ok ? g_ptex[si] : draw_texture(order[si], f);
            if (stx) {
                const Poly *sp = order[si];
                int smat = sp->repl && sp->repl->mat != MAT_INSIDE ? sp->repl->mat : 0;
                u1(K_SUN, g_poly_uniforms.sun, sun ? (g_game_ph ? 1 : 2) : 0);
                u1(K_MAT, g_poly_uniforms.mat, smat);
                u1(K_FX, g_poly_uniforms.fx, smat != MAT_SKY ? fx : 0);
                u1(K_MODE, g_poly_uniforms.mode, (sp->attr >> 4) & 3);
                u1(K_ALPHA, g_poly_uniforms.alpha, 31);
                u1(K_WBUF, g_poly_uniforms.wbuf, sp->wbuffer);
                u1(K_ZBIAS, g_poly_uniforms.zbias, ((sp->attr >> 14) & 1) ? -0x200 : 0);
                u1(K_NOFOG, g_poly_uniforms.nofog, (sp->attr >> 15) & 1 ? 0 : 1);
                seam_draw(order, si, stx, f, (sp->tex >> 26) & 7);
            }
        }
        int i = g_draw_ord[oi];
        const Poly *p = order[i];
        int alpha = (p->attr >> 16) & 31, mode = (p->attr >> 4) & 3, id = (p->attr >> 24) & 63;
        int fmt = (disp & 1) ? (p->tex >> 26) & 7 : 0;
        int wire = alpha == 0; if (wire) alpha = 31;
        int is_mask = mode == 3 && id == 0, is_shadow = mode == 3 && id != 0;
        if (sun && mode == 3) continue;   /* (the DS's round shadows: the sun's take their place) */
        if (p->wbuffer) wbuf = 1;
        int depth_eq = (p->attr >> 14) & 1;
        int nofog = (p->attr >> 15) & 1 ? 0 : 1;
        int up_before = g_uploads;
        CTex *t = fmt ? (ptex_ok ? g_ptex[i] : draw_texture(p, f)) : NULL;
        if (b_count > 0 && g_uploads != up_before) {
            if (bs.fmt && bs.tex) { qBindTexture(GL_TEXTURE_2D, bs.tex); GS.tex = bs.tex; }
            FLUSH_OPAQUE();
        }
        if (fmt && !t) fmt = 0;
        int tfmt = t ? fmt : 0;
        int can_opaque = alpha == 31;
        int can_trans = alpha < 31 || (tfmt && mode != 1 && (tfmt == 1 || tfmt == 6) && !t->opaque);
        int batchable = can_opaque && !can_trans && !is_mask && !is_shadow && !wire && g_is_tri[i];
        if (batchable) {
            const OPCache *oc = &g_opcache[i];
            int p_persp = oc->persp, p_mat = oc->mat;
            int p_sun = sun && p_persp ? (g_game_ph ? 1 : 2) : 0;
            int p_fx = p_persp && p_mat != MAT_SKY ? fx : 0;
            OBState cs;
            cs.sun = p_sun; cs.mat = p_mat; cs.fx = p_fx; cs.mode = mode; cs.id = id;
            cs.wbuf = p->wbuffer; cs.depth_eq = depth_eq; cs.nofog = nofog; cs.fmt = fmt;
            if (t) {
                cs.tex = t->id; cs.big = t->big; cs.tex_meta = (p->tex >> 16) & 0x3FFu;
                cs.rw = t->big ? t->w : 0; cs.rh = t->big ? t->h : 0;
                cs.tint = t->big && p->repl && p->repl->base ? p->repl : NULL;
                cs.cut = oc->cut;
            } else {
                cs.tex = 0; cs.big = 0; cs.tex_meta = 0; cs.rw = cs.rh = 0; cs.tint = NULL; cs.cut = 0;
            }
            int same_state = b_count > 0 && g_first[i] == b_first + b_count
                && cs.sun == bs.sun && cs.mat == bs.mat && cs.fx == bs.fx && cs.mode == bs.mode && cs.id == bs.id
                && cs.wbuf == bs.wbuf && cs.depth_eq == bs.depth_eq && cs.nofog == bs.nofog && cs.fmt == bs.fmt
                && (!cs.fmt || (cs.tex == bs.tex && cs.big == bs.big && cs.tex_meta == bs.tex_meta
                    && cs.rw == bs.rw && cs.rh == bs.rh && cs.tint == bs.tint && cs.cut == bs.cut));
            if (same_state) {
                b_count += g_count[i];
            } else {
                FLUSH_OPAQUE();
                g_prev_mask = 0;
                u1(K_SUN, g_poly_uniforms.sun, p_sun);
                u1(K_MAT, g_poly_uniforms.mat, p_mat); u1(K_FX, g_poly_uniforms.fx, p_fx);
                u1(K_MODE, g_poly_uniforms.mode, mode); u1(K_ALPHA, g_poly_uniforms.alpha, 31); u1(K_ID, g_poly_uniforms.polyid, id);
                u1(K_WBUF, g_poly_uniforms.wbuf, p->wbuffer); u1(K_ZBIAS, g_poly_uniforms.zbias, depth_eq ? -0x200 : 0);
                u1(K_NOFOG, g_poly_uniforms.nofog, nofog);
                s_dfunc(depth_eq ? GL_LEQUAL : GL_LESS);
                u1(K_FMT, g_poly_uniforms.fmt, fmt);
                if (t) {
                    picture_vtx(p, t, fmt);
                    if (cs.cut != g_corta) { g_corta = cs.cut; qUniform1i(g_poly_uniforms.corta, cs.cut); }
                }
                if (need_edge) { u1(K_NEDGE, g_poly_uniforms.nedge, -1); }
                else { u1(K_NEDGE, g_poly_uniforms.nedge, 0); if (GS.yr_open != 1) { GS.yr_open = 1; qUniform2f(g_poly_uniforms.yr, -1e9f, 1e9f); } }
                s_blend(0); s_dmask(1); s_smask(0x7F);
                s_sfunc(GL_ALWAYS, id, 0x7F);
                s_sop(GL_KEEP, GL_KEEP, GL_REPLACE);
                if (glow_any) s_gmask(1);
                bs = cs; b_first = g_first[i]; b_count = g_count[i];
            }
            continue;
        }
        FLUSH_OPAQUE();
        int k_tr = (ptex_ok && g_tr_batch_len[oi] > 1) ? g_tr_batch_len[oi] : 1;
        int draw_first = g_first[i], draw_cnt = g_count[i];
        if (k_tr > 1) {
            for (int k = 1; k < k_tr; k++) draw_cnt += g_count[g_draw_ord[oi + k]];
        }
        int perspective = g_opcache[i].persp;
        int see = g_game_ph ? (alpha != 31 || fmt == 1 || fmt == 6) : can_trans;
        int sun_v = sun && perspective && (sun_all || !see) ? (g_game_ph ? 1 : 2) : 0;
        int mat = g_opcache[i].mat;
        int fx_v = perspective && mat != MAT_SKY ? fx : 0;
        u1(K_SUN, g_poly_uniforms.sun, sun_v);
        u1(K_MAT, g_poly_uniforms.mat, mat); u1(K_FX, g_poly_uniforms.fx, fx_v);
        GLenum prim = wire ? GL_LINE_LOOP : (g_is_tri[i] ? GL_TRIANGLES : GL_TRIANGLE_FAN);
        u1(K_MODE, g_poly_uniforms.mode, mode); u1(K_ALPHA, g_poly_uniforms.alpha, alpha); u1(K_ID, g_poly_uniforms.polyid, id);
        u1(K_WBUF, g_poly_uniforms.wbuf, p->wbuffer); u1(K_ZBIAS, g_poly_uniforms.zbias, depth_eq ? -0x200 : 0);
        u1(K_NOFOG, g_poly_uniforms.nofog, nofog);
        s_dfunc(depth_eq ? GL_LEQUAL : GL_LESS);
        u1(K_FMT, g_poly_uniforms.fmt, fmt);
        if (t) {
            picture_vtx(p, t, fmt);
            { int cut = g_opcache[i].cut; if (cut != g_corta) { g_corta = cut; qUniform1i(g_poly_uniforms.corta, cut); } }
        }
        /* the polygon's edges (edge marking), inside positive, in DS pixels â€” only read in D_OPAQUE (alpha == 31, not shadow mask) */
        if (need_edge && alpha == 31 && !is_mask) {
            if (g_is_tri[i]) {
                u1(K_NEDGE, g_poly_uniforms.nedge, -1);
            } else {
                float area = 0, e[30];
                for (int k = 0; k < p->nv; k++) { const Vtx *a = &p->v[k], *b = &p->v[(k + 1) % p->nv]; area += a->sx * b->sy - b->sx * a->sy; }
                int ne = 0;
                for (int k = 0; k < p->nv; k++) {
                    const Vtx *a = &p->v[k], *b = &p->v[(k + 1) % p->nv];
                    float A = -(b->sy - a->sy), B = b->sx - a->sx, C = (b->sy - a->sy) * a->sx - (b->sx - a->sx) * a->sy;
                    float m = fabsf(A) > fabsf(B) ? fabsf(A) : fabsf(B);
                    if (m < 1e-6f) continue;
                    float sg = area > 0 ? 1.0f : -1.0f;
                    e[ne * 3] = A * sg / m; e[ne * 3 + 1] = B * sg / m; e[ne * 3 + 2] = C * sg / m; ne++;
                }
                u1(K_NEDGE, g_poly_uniforms.nedge, ne);
                if (ne) qUniform3fv(g_poly_uniforms.edge, ne, e);
                GS.yr_open = 0; qUniform2f(g_poly_uniforms.yr, p->ymin, p->ymax);
            }
        } else { u1(K_NEDGE, g_poly_uniforms.nedge, 0); if (GS.yr_open != 1) { GS.yr_open = 1; qUniform2f(g_poly_uniforms.yr, -1e9f, 1e9f); } }

        if (is_mask) {   /* marks the stencil where it fails the depth test */
            if (!g_prev_mask) { s_smask(0x80); qClearStencil(0); qClear(GL_STENCIL_BUFFER_BIT); }
            g_prev_mask = 1;
            s_cmask(0, 0); s_dmask(0); s_smask(0x80);
            s_sfunc(GL_ALWAYS, 0x80, 0x80); s_sop(GL_KEEP, GL_REPLACE, GL_KEEP);
            draw(p, i, D_STENCIL, prim);
            s_cmask(15, 15);
            continue;
        }
        g_prev_mask = 0;
        if (is_shadow) {   /* not on its own caster: unmark the pixels with its ID */
            s_cmask(0, 0); s_dmask(0); s_smask(0x80); s_dfunc(GL_ALWAYS);
            s_sfunc(GL_EQUAL, id, 0x3F); s_sop(GL_KEEP, GL_KEEP, GL_ZERO);
            draw(p, i, D_STENCIL, prim);
            s_cmask(15, 15); s_dfunc(depth_eq ? GL_LEQUAL : GL_LESS);
        }
        if (can_opaque) {
            s_blend(0); s_dmask(1); s_smask(0x7F);
            if (is_shadow) s_sfunc(GL_EQUAL, 0x80 | id, 0x80); else s_sfunc(GL_ALWAYS, id, 0x7F);
            s_sop(GL_KEEP, GL_KEEP, GL_REPLACE);
            if (glow_any) s_gmask(1);   /* (a solid polygon in front puts out the glow behind it) */
            g_draws++; u1(K_PASS, g_poly_uniforms.pass, D_OPAQUE);
            draw_indexed(prim, draw_first, draw_cnt);
            if (glow_any) s_gmask(0);
            if (k_tr == 1 && seams && t && g_seamof[i] >= 0) seam_draw(order, i, t, f, fmt);
        }
        if (can_trans) {
            int ref = is_shadow ? 0xC0 | id : 0x40 | id;
            int rim = can_opaque && t && t->rim && !is_shadow && !g_compare_ds;
            if (is_shadow) s_sfunc(GL_EQUAL, ref, 0x80); else s_sfunc(GL_NOTEQUAL, ref, 0x7F);
            s_smask(0); s_dmask(0);
            int mark = (disp & 0x20) && !g_compare_ds;
            /* The meadow shader shifts the colour sample, including its
             * alpha. Keep the unshifted outline pass for that material. */
            int combined = mark && (disp & 8) && qBlendEquationSeparate && !(mat == MAT_GRASS && (fx_v & 1));
            if (combined) blend_and_mark();
            else s_cmask(15, 0);
            if (disp & 8) {
                /* over something: c*(a+1)/32 + under*(31-a)/32; over nothing: c (only possible if clear alpha ca == 0) */
                s_blend(1);
                if (!combined) s_beq(GL_FUNC_ADD);
                s_bfunc(GL_DST_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
                g_draws++; u1(K_PASS, g_poly_uniforms.pass, D_BLEND);
                draw_indexed(prim, draw_first, draw_cnt);
                if (ca == 0) {
                    if (combined) { s_cmask(15, 0); s_beq(GL_FUNC_ADD); }
                    s_bfunc(GL_ONE_MINUS_DST_ALPHA, GL_ONE, GL_ONE, GL_ONE);
                    g_draws++; u1(K_PASS, g_poly_uniforms.pass, D_FILL);
                    draw_indexed(prim, draw_first, draw_cnt);
                }
            } else {
                s_blend(0);
                g_draws++; u1(K_PASS, g_poly_uniforms.pass, D_REPLACE);
                draw_indexed(prim, draw_first, draw_cnt);
            }
            if (mark && !combined) {   /* the outlines are drawn at the end: note how much of one shows through this */
                s_cmask(0, 8); s_blend(1); s_beq(GL_MIN);
                g_draws++; u1(K_PASS, g_poly_uniforms.pass, D_MARK);
                draw_indexed(prim, draw_first, draw_cnt);
            }
            /* alpha = the larger, fog only if both fogged, then the depth and stencil */
            s_cmask(0, 11);   /* (alpha, fog flag, and the ID in the alpha channel) */
            s_blend(1); s_beq(GL_MAX);
            s_dmask((p->attr >> 11) & 1); s_smask(0x7F); s_sop(GL_KEEP, GL_KEEP, rim ? GL_KEEP : GL_REPLACE);
            if (glow) {   /* (its glow: the brighter of it and what glowed there, GL_MAX) */
                float on;
                if (k_tr > 1) on = g_opcache[i].glow_on ? 1.0f : 0.0f;
                else {
                    float bx0 = 1e9f, bx1 = -1e9f;
                    for (int k = 0; k < p->nv; k++) { if (p->v[k].sx < bx0) bx0 = p->v[k].sx; if (p->v[k].sx > bx1) bx1 = p->v[k].sx; }
                    float bw = bx1 - bx0, bh = p->ymax - p->ymin;
                    on = (bw <= 40 && bh <= 40 && bw * bh <= 1200 && !gl3d_wide(p)) ? 1.0f : 0.0f;
                    if (!fmt && alpha > 27 && mode == 0 && p->v[0].r == 31 && p->v[0].g == 31 && p->v[0].b == 31) on = 0;
                }
                if (on != GS.glowon) { GS.glowon = on; qUniform1f(g_poly_uniforms.glowon, on); }
                if (on > 0.0f) { glow_any = 1; s_gmask(1); }
            }
            g_draws++; u1(K_PASS, g_poly_uniforms.pass, D_ATTR);
            draw_indexed(prim, draw_first, draw_cnt);
            if (glow_any) s_gmask(0);
            s_beq(GL_FUNC_ADD); s_blend(0);
            s_cmask(15, 15);
        }
        if (k_tr > 1) oi += k_tr - 1;
    }
    FLUSH_OPAQUE();
    while (srun_at < nsrun) {
        int si = g_srun[srun_at++].poly_i;
        CTex *stx = ptex_ok ? g_ptex[si] : draw_texture(order[si], f);
        if (stx) {
            const Poly *sp = order[si];
            int smat = sp->repl && sp->repl->mat != MAT_INSIDE ? sp->repl->mat : 0;
            u1(K_SUN, g_poly_uniforms.sun, sun ? (g_game_ph ? 1 : 2) : 0);
            u1(K_MAT, g_poly_uniforms.mat, smat);
            u1(K_FX, g_poly_uniforms.fx, smat != MAT_SKY ? fx : 0);
            u1(K_MODE, g_poly_uniforms.mode, (sp->attr >> 4) & 3);
            u1(K_ALPHA, g_poly_uniforms.alpha, 31);
            u1(K_WBUF, g_poly_uniforms.wbuf, sp->wbuffer);
            u1(K_ZBIAS, g_poly_uniforms.zbias, ((sp->attr >> 14) & 1) ? -0x200 : 0);
            u1(K_NOFOG, g_poly_uniforms.nofog, (sp->attr >> 15) & 1 ? 0 : 1);
            seam_draw(order, si, stx, f, (sp->tex >> 26) & 7);
        }
    }
    #undef FLUSH_OPAQUE
    if (glow && !glow_any) glow = 0;

    samp_set(0, 0);
    /* edge marking, fog, anti-aliasing: the finished picture */
    qDisable(GL_DEPTH_TEST); qDisable(GL_STENCIL_TEST); qDisable(GL_BLEND);
    qColorMask(1, 1, 1, 1);
    int slot = f->slot == 2 ? 2 : f->slot & 1;
    GLuint ao = lit ? gl3d_ao(f, PW, PH, S, wbuf) : 0;
    { static int de = -2; if (de == -2) { const char *e = getenv("PH_DOF"); de = e ? atoi(e) : -1; } if (de >= 0) { g_dof = de != 0; if (de == 2) g_cine_now = 1; } }   /* (tests; 2: as if a cutscene) */
    int dof = g_dof && g_cine_now && gl3d_dof_ready();
    qBindFramebuffer(GL_FRAMEBUFFER, gl3d_post_target(g_ofbo[slot], glow, dof));
    qViewport(0, 0, PW, PH);
    qUseProgram(g_post);
    qActiveTexture(GL_TEXTURE0); qBindTexture(GL_TEXTURE_2D_MULTISAMPLE, g_t0);
    qActiveTexture(GL_TEXTURE1); qBindTexture(GL_TEXTURE_2D_MULTISAMPLE, g_t1);
    qActiveTexture(GL_TEXTURE2); qBindTexture(GL_TEXTURE_2D_MULTISAMPLE, g_tz);
    qActiveTexture(GL_TEXTURE0);
    qUniform1i(P.aoon, ao != 0);
    if (ao) {
        qActiveTexture(GL_TEXTURE3); qBindTexture(GL_TEXTURE_2D, ao); qActiveTexture(GL_TEXTURE0);
        qUniform1i(P.wb, wbuf); qUniform4f(P.lens, g_scene_cam[f->slot].p[0], g_scene_cam[f->slot].p[5], g_scene_cam[f->slot].p[10], g_scene_cam[f->slot].p[14]); qUniform2f(P.ldir, rim[0], rim[1]);
    }
    /* In pitch-black fog the soft outline disappears with the surface.
     * Keep the original edge resolve, which blends the neighbour after fog. */
    qUniform1i(P.ns, g_ns); qUniform1i(P.fino, !g_compare_ds && !dark); qUniform1i(P.S, S); qUniform1i(P.disp, (int)disp); qUniform1i(P.cid, cid);
    qUniform2i(P.dim, PW, PH);
    {
        static u8 last_ec[16]; static int ec_init;
        if (!ec_init || memcmp(last_ec, &f->regs[0x330 - 0x300], 16) != 0) {
            memcpy(last_ec, &f->regs[0x330 - 0x300], 16); ec_init = 1;
            float ec[24]; for (int i = 0; i < 8; i++) { u16 c = reg16(f, 0x330 + i * 2); ec[i * 3] = c & 31; ec[i * 3 + 1] = (c >> 5) & 31; ec[i * 3 + 2] = (c >> 10) & 31; }
            qUniform3fv(P.edgec, 8, ec);
        }
    }
    {
        static u8 last_fd[32]; static int fd_init;
        if (!fd_init || memcmp(last_fd, &f->regs[0x360 - 0x300], 32) != 0) {
            memcpy(last_fd, &f->regs[0x360 - 0x300], 32); fd_init = 1;
            GLint d[32]; for (int i = 0; i < 32; i++) d[i] = f->regs[0x360 - 0x300 + i] & 0x7F;
            qUniform1iv(P.fogd, 32, d);
        }
        static u32 last_fc; static int fc_init;
        u32 fc = reg32(f, 0x358);
        if (!fc_init || fc != last_fc) {
            last_fc = fc; fc_init = 1;
            float c[4] = {fc & 31, (fc >> 5) & 31, (fc >> 10) & 31, (fc >> 16) & 31};
            qUniform4fv(P.fogc, 1, c);
        }
        qUniform1i(P.fogshift, (disp >> 8) & 15); qUniform1i(P.fogofs, reg16(f, 0x35C) & 0x7FFF);
    }
    qDrawArrays(GL_TRIANGLES, 0, 3);
    gl3d_finish(g_ofbo[slot], glow, dof, PW, PH, S);

    /* back to the CPU: row y of the picture is row y of the DS's screen */
    g_opic[slot].w = PW; g_opic[slot].h = PH; g_opic[slot].S = S; g_opic[slot].ext = f->ext; g_opic[slot].frame = g_frames;
    double t_read = host_seconds();
    perf_add(PF_GL_DRAW, t_read - t_start); perf_count(n, g_draws);
    int did_read = 0;
    if (f->readback) {
        did_read = 1;
        if (!read_bound(f->out, f->out_alpha, f->stride, PW, PH)) goto out_fail;
    }
    {
        /* (asked now and then: the question makes the driver wait for the card) */
        static u32 checks;
        GLenum err = (++checks % 240 == 0) ? qGetError() : GL_NO_ERROR;
        if (err != GL_NO_ERROR) { char why[64]; snprintf(why, sizeof why, "OpenGL error %04x", err); fail(why); }
    }
    qBindFramebuffer(GL_FRAMEBUFFER, 0);
    g_show_dirty = 1;
    perf_add(PF_GL_READ, host_seconds() - t_read);
    {   static int on = -1, k; static long up, dr; if (on < 0) on = getenv("PH_HDPROF") != NULL;
        if (on) { up += g_uploads; dr += g_draws; if (++k == 50) { fprintf(stderr, "[gl3d] per frame: %ld draws, %.1f texture uploads, %d cached; filter %.1f ms for %d textures in 50 frames\n", dr / 50, up / 50.0, g_ncached, g_tf_ms, g_tf_n); k = 0; up = dr = 0; g_tf_ms = 0; g_tf_n = 0; } }
        g_uploads = g_draws = 0; }
    if (before && before != g_ctx) SDL_GL_MakeCurrent(bwin, before);
    return g_state == 1 ? (did_read ? 1 : 2) : 0;   /* 2: drawn, kept on the card only */
out_fail:
    g_show_dirty = 1;
    if (before && before != g_ctx) SDL_GL_MakeCurrent(bwin, before);
    return 0;
}
/* A picture wider than the ones in memory have room for (448 DS pixels): a half of a tall view (single.c, "stitched"),
 * 683 across. It never leaves the card, and the software renderer must never be asked for it (its buffers end at 448
 * too): when it can't be drawn here there is none, and the DS-sized one is shown as before. Two of them make a
 * picture, so each needs only half the window's rows. */
void gl3d_warmup(void) {
    static int done;
    if (done) return;
    done = 1;
    const char *e = getenv("PH_GL3D");
    if (!g_gl3d || (e && !atoi(e)) || !g_sctx || g_state == 0) return;
    if (g_state < 0 && !init()) return;
    if (SDL_GL_GetCurrentContext() != g_ctx && SDL_GL_MakeCurrent(g_win, g_ctx) != 0) return;
    /* Pre-compile the 3D shader pipeline states during startup so the first
     * real 3D frame does not stall waiting on driver shader codegen. */
    if (!targets(256, 192, 4)) return;
    static const float tri[3 * VTXF] = {
        0, 0, 1000, 4096,  31, 31, 31,  0, 0,   0, 0, 1,
        16, 0, 1000, 4096, 31, 31, 31, 16, 0,   1, 0, 1,
        0, 16, 1000, 4096, 31, 31, 31,  0, 16,  0, 1, 1,
    };
    static const float jtri[3 * (VTXF + 3)] = {
        0, 0, 1000, 4096,  31, 31, 31,  0, 0,   0, 0, 1,  0, 0, 1,
        16, 0, 1000, 4096, 31, 31, 31, 16, 0,   1, 0, 1,  1, 0, 1,
        0, 16, 1000, 4096, 31, 31, 31,  0, 16,  0, 1, 1,  0, 1, 1,
    };
    static const float etri[3 * 12] = {
        10, 10, 10, 10, -1, -1,  0, 0, -1, -1,  0, 0,
        10, 10, 10, 10, -1, -1,  0, 0, -1, -1,  0, 0,
        10, 10, 10, 10, -1, -1,  0, 0, -1, -1,  0, 0,
    };
    qBindVertexArray(g_vao); qBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    qBufferData(GL_ARRAY_BUFFER, sizeof tri, tri, GL_STREAM_DRAW);
    qBindBuffer(GL_ARRAY_BUFFER, g_evbo);
    qBufferData(GL_ARRAY_BUFFER, sizeof etri, etri, GL_STREAM_DRAW);
    g_evbo_cap = 3;
    qBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    qBindVertexArray(g_jvao); qBindBuffer(GL_ARRAY_BUFFER, g_jvbo);
    qBufferData(GL_ARRAY_BUFFER, sizeof jtri, jtri, GL_STREAM_DRAW);
    GLuint wtex = 0; static const u8 white[4] = {255, 255, 255, 255};
    qGenTextures(1, &wtex); qActiveTexture(GL_TEXTURE0); qBindTexture(GL_TEXTURE_2D, wtex);
    qPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    qTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, white);
    GLuint smap = 0, ao = 0;
    gl3d_fx_warmup(16, 16, &smap, &ao);
    for (int u = 6; u <= 10; u++) { qActiveTexture(GL_TEXTURE0 + (GLenum)u); qBindTexture(GL_TEXTURE_2D, wtex); }
    if (smap) { qActiveTexture(GL_TEXTURE5); qBindTexture(GL_TEXTURE_2D, smap); }
    qActiveTexture(GL_TEXTURE0); qBindTexture(GL_TEXTURE_2D, wtex);
    qBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
    qViewport(0, 0, 16, 16);
    qDisable(GL_SCISSOR_TEST); qDisable(GL_CULL_FACE); qDisable(GL_BLEND);
    qEnable(GL_MULTISAMPLE); qEnable(GL_DEPTH_TEST); qEnable(GL_STENCIL_TEST);
    qColorMask(1, 1, 1, 1); qDepthMask(1); qStencilMask(0xFF);
    static const float z4[4] = {0, 0, 0, 0};
    qClearBufferfv(GL_COLOR, 0, z4); qClearBufferfv(GL_COLOR, 1, z4); qClearBufferfv(GL_COLOR, 2, z4);
    qClearBufferfi(GL_DEPTH_STENCIL, 0, 1.0f, 0);
    qUseProgram(g_prog);
    gs_reset(); g_gmask = -1; s_gmask(0);
    qUniform2f(g_poly_uniforms.size, 16.0f, 16.0f);
    qUniform1i(g_poly_uniforms.disp, 0x3F);
    qUniform1i(g_poly_uniforms.ms, g_ns);
    qUniform1i(g_poly_uniforms.aref, 0);
    qUniform1i(g_poly_uniforms.S, 4);
    qUniform1i(g_poly_uniforms.mode, 0); qUniform1i(g_poly_uniforms.alpha, 31);
    qUniform1i(g_poly_uniforms.polyid, 1); qUniform1i(g_poly_uniforms.fmt, 5);
    qUniform1i(g_poly_uniforms.wrap, 3); qUniform1i(g_poly_uniforms.wbuf, 0);
    qUniform1i(g_poly_uniforms.zbias, 0); qUniform1i(g_poly_uniforms.nofog, 0);
    qUniform1i(g_poly_uniforms.nedge, 0); qUniform2f(g_poly_uniforms.yr, -1e9f, 1e9f);
    qUniform2i(g_poly_uniforms.tsize, 8, 8); qUniform2i(g_poly_uniforms.rsize, 8, 8);
    qUniform1i(g_poly_uniforms.smooth, 0); qUniform1i(g_poly_uniforms.hard, 1);
    qUniform1i(g_poly_uniforms.filt, 1); qUniform1i(g_poly_uniforms.tint, 0);
    qUniform4i(g_poly_uniforms.strect, 0, 0, -1, -1); qUniform2f(g_poly_uniforms.raya, 0, 0);
    qUniform1i(g_poly_uniforms.corta, 0); qUniform1i(g_poly_uniforms.mat, 1);
    qUniform1i(g_poly_uniforms.fx, 1); qUniform1i(g_poly_uniforms.out, 1);
    qUniform1i(g_poly_uniforms.sun, smap ? 2 : 0);
    qUniform1f(g_poly_uniforms.sdark, 0.64f); qUniform1f(g_poly_uniforms.stex, 1.0f / 2048.0f);
    qUniform1f(g_poly_uniforms.sbias, 0.00025f); qUniform1f(g_poly_uniforms.sreach, 0.0f);
    static const float id3[12] = {1,0,0,0, 0,1,0,0, 0,0,1,0};
    qUniform4fv(g_poly_uniforms.lm, 3, id3); qUniform4fv(g_poly_uniforms.wm, 3, id3);
    qUniform3fv(g_poly_uniforms.eye, 1, z4); qUniform3fv(g_poly_uniforms.sunw, 1, id3);
    qUniform1f(g_poly_uniforms.time, 0.0f);
    qUniform1f(g_poly_uniforms.glowon, 0.0f);
    qBindVertexArray(g_vao);
    /* Warm up both GL_TRIANGLE_FAN (flat) and GL_TRIANGLES (rounded) topologies
     * across all pass blend/color-mask/depth/stencil states before frame 0. */
    samp_set(0, 0);
    qUniform1i(g_poly_uniforms.filt, 0);
    qUniform1i(g_poly_uniforms.smooth, 1);
    qUniform2i(g_poly_uniforms.rsize, 0, 0);
    qUniform1i(g_poly_uniforms.sun, 0);
    qUniform1i(g_poly_uniforms.fx, 0);
    static const GLenum prims[2] = {GL_TRIANGLE_FAN, GL_TRIANGLES};
    for (int pi = 0; pi < 2; pi++) {
        GLenum prim = prims[pi];
        /* D_OPAQUE (GL_LESS and GL_LEQUAL decals, stencil ref 0 and non-zero) */
        s_blend(0); s_dmask(1); s_smask(0x7F); s_cmask(15, 15); s_dfunc(GL_LESS); s_sfunc(GL_ALWAYS, 0, 0x7F); s_sop(GL_KEEP, GL_KEEP, GL_REPLACE);
        qUniform1i(g_poly_uniforms.alpha, 31);
        qUniform1i(g_poly_uniforms.pass, D_OPAQUE); qDrawArrays(prim, 0, 3);
        s_sfunc(GL_ALWAYS, 1, 0x7F); qDrawArrays(prim, 0, 3);
        /* Once glow has been written, opaque draws also clear it. Exercise
         * the third render target up front, before entering a train scene. */
        s_gmask(1); qDrawArrays(prim, 0, 3); s_gmask(0);
        s_dfunc(GL_LEQUAL); qDrawArrays(prim, 0, 3);
        /* D_BLEND, D_FILL, D_REPLACE */
        qUniform1i(g_poly_uniforms.alpha, 16);
        s_smask(0); s_dmask(0); s_cmask(15, 0); s_dfunc(GL_LESS); s_sfunc(GL_NOTEQUAL, 0x40, 0x7F);
        s_blend(1); s_beq(GL_FUNC_ADD);
        s_bfunc(GL_DST_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
        qUniform1i(g_poly_uniforms.pass, D_BLEND); qDrawArrays(prim, 0, 3);
        if (qBlendEquationSeparate) {
            blend_and_mark(); qDrawArrays(prim, 0, 3);
            s_cmask(15, 0); s_beq(GL_FUNC_ADD);
        }
        s_bfunc(GL_ONE_MINUS_DST_ALPHA, GL_ONE, GL_ONE, GL_ONE);
        qUniform1i(g_poly_uniforms.pass, D_FILL); qDrawArrays(prim, 0, 3);
        s_blend(0);
        qUniform1i(g_poly_uniforms.pass, D_REPLACE); qDrawArrays(prim, 0, 3);
        /* D_MARK */
        s_cmask(0, 8); s_blend(1); s_beq(GL_MIN);
        qUniform1i(g_poly_uniforms.pass, D_MARK); qDrawArrays(prim, 0, 3);
        /* D_ATTR (depth write off and on, rim keep and replace, stencil ref 0x40 and 0x41) */
        s_cmask(0, 11); s_beq(GL_MAX); s_smask(0x7F); s_sop(GL_KEEP, GL_KEEP, GL_REPLACE);
        qUniform1i(g_poly_uniforms.pass, D_ATTR); qDrawArrays(prim, 0, 3);
        s_gmask(1); qUniform1f(g_poly_uniforms.glowon, 1.0f);
        qDrawArrays(prim, 0, 3);
        s_gmask(0); qUniform1f(g_poly_uniforms.glowon, 0.0f);
        qDrawArrays(prim, 0, 3);
        s_sfunc(GL_NOTEQUAL, 0x41, 0x7F); qDrawArrays(prim, 0, 3);
        s_dmask(1); qDrawArrays(prim, 0, 3);
        s_sop(GL_KEEP, GL_KEEP, GL_KEEP); qDrawArrays(prim, 0, 3);
        /* D_STENCIL */
        s_blend(0); s_beq(GL_FUNC_ADD); s_cmask(0, 0); s_dmask(0); s_smask(0x80);
        s_sfunc(GL_ALWAYS, 0x80, 0x80); s_sop(GL_KEEP, GL_REPLACE, GL_KEEP);
        qUniform1i(g_poly_uniforms.pass, D_STENCIL); qDrawArrays(prim, 0, 3);
    }
    /* D_SEAM (always GL_TRIANGLE_FAN on g_jvao) */
    samp_set(1, 0);
    qUniform1i(g_poly_uniforms.filt, 1);
    qUniform1i(g_poly_uniforms.sun, smap ? 2 : 0);
    qUniform1i(g_poly_uniforms.fx, 1);
    qBindVertexArray(g_jvao);
    s_smask(0); s_dmask(0); s_cmask(15, 0); s_dfunc(GL_LEQUAL); s_sfunc(GL_ALWAYS, 0, 0x7F);
    s_blend(1); s_beq(GL_FUNC_ADD); s_bfunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    qUniform1i(g_poly_uniforms.alpha, 31);
    qUniform1i(g_poly_uniforms.pass, D_SEAM); qDrawArrays(GL_TRIANGLE_FAN, 0, 3);
    qBindVertexArray(g_vao);
    samp_set(0, 0);
    /* Post pass */
    qDisable(GL_DEPTH_TEST); qDisable(GL_STENCIL_TEST); qDisable(GL_BLEND);
    qColorMask(1, 1, 1, 1);
    qBindFramebuffer(GL_FRAMEBUFFER, g_ofbo[0]);
    qViewport(0, 0, 16, 16);
    qUseProgram(g_post);
    qActiveTexture(GL_TEXTURE0); qBindTexture(GL_TEXTURE_2D_MULTISAMPLE, g_t0);
    qActiveTexture(GL_TEXTURE1); qBindTexture(GL_TEXTURE_2D_MULTISAMPLE, g_t1);
    qActiveTexture(GL_TEXTURE2); qBindTexture(GL_TEXTURE_2D_MULTISAMPLE, g_tz);
    qUniform1i(P.aoon, ao != 0);
    if (ao) { qActiveTexture(GL_TEXTURE3); qBindTexture(GL_TEXTURE_2D, ao); qUniform1i(P.wb, 0); qUniform4f(P.lens, 1, 1, -1, -1); qUniform2f(P.ldir, 1, 0); }
    qActiveTexture(GL_TEXTURE0);
    qUniform1i(P.ns, g_ns); qUniform1i(P.fino, 1); qUniform1i(P.S, 4); qUniform1i(P.disp, 0x3F); qUniform1i(P.cid, 0);
    qUniform2i(P.dim, 16, 16);
    qDrawArrays(GL_TRIANGLES, 0, 3);
    qBindFramebuffer(GL_FRAMEBUFFER, 0);
    qFinish();
    /* Keep wtex alive on units 6..10 so scenes with fx=0 don't flip those samplers
     * between a bound texture and 0 (which triggers driver shader recompilation). */
    memset(g_opic, 0, sizeof g_opic);
    g_show_dirty = 1;
    while (qGetError() != GL_NO_ERROR) {}
}

static int g_deferred[2];
void gl3d_clear_deferred(int slot) {
    if (slot < 0) g_deferred[0] = g_deferred[1] = 0;
    else g_deferred[slot & 1] = 0;
}
void gl3d_ensure_slot(int slot) {
    if (slot < 0 || slot >= 2 || !g_deferred[slot]) return;
    g_deferred[slot] = 0;
    if (!interp3d_draw_slot(slot)) g_opic[slot].S = 0;
}

int g_stack_rows, g_stitched_3d;
int gl3d_render_now(const Poly *const *order, int n, const GlFrame *f) {
    if (f->slot < 2) g_deferred[f->slot & 1] = 0;
    if (!g_stitched_3d && f->ext <= 96) return gl3d_draw(order, n, f);
    GlFrame w = *f;
    if (g_stitched_3d && g_stack_rows > 0) {
        int S = (g_stack_rows + 191) / 192 + 1;
        if (S < 2) S = 2;
        if (w.S > S) w.S = S;
    }
    w.readback = 0;
    if (!gl3d_draw(order, n, &w)) g_opic[f->slot == 2 ? 2 : f->slot & 1].S = 0;
    return 2;
}
int gl3d_render(const Poly *const *order, int n, const GlFrame *f) {
    /* Capture at submission. Deferred draws restore their own camera in interp3d_draw_slot. */
    if (f->slot < 2) gl3d_list_camera(&g_scene_cam[f->slot]);
    /* When 60+ fps interpolation is active, slot 2 is rendered and displayed on
     * every frame; eagerly drawing slot 0/1 to GPU wastes ~33% of all 3D work.
     * Defer slot 0/1 until an actual consumer (scene cut, pause, readback) asks
     * for it via gl3d_ensure_slot(), reusing the polygon list kept in interp3d. */
    extern int g_frame_rate, g_3d_union, g_3d_skip_parity, g_seam_cam, g_game_ph;
    if (f->slot < 2 && !f->readback && g_frame_rate && !g_compare_ds && glshow_active() &&
        g_state == 1 && !g_3d_union && (g_3d_skip_parity < 0 || (g_seam_cam && !g_game_ph)) && !g_stitched_3d && n > 0) {
        int slot = f->slot & 1;
        int S = f->S, W = 256 + 2 * f->ext;
        g_opic[slot] = (GlPicture){ W * S, 192 * S, S, f->ext, g_frames };
        g_deferred[slot] = 1;
        return 2;
    }
    return gl3d_render_now(order, n, f);
}
#endif
