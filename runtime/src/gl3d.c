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
#ifdef PH_SDL
#include <SDL2/SDL.h>          /* (before rt.h: windows.h and the recompiler's macros don't mix) */
#include <SDL2/SDL_opengl.h>
#endif
#include <math.h>
#include "rt.h"
#include "gpu3d_poly.h"
#include "perf.h"
#include "texfilter.h"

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
int g_sun_shadows; float g_sun_clip[3], g_sun_reach; int g_sun_game; int g_glow; SceneCam g_scene_cam[3];
int g_new_light = 1, g_living = 1;
int gl3d_fetch(int slot, u16 *out, u8 *out_alpha, int stride, int *w, int *S, int *ext) { (void)slot; (void)out; (void)out_alpha; (void)stride; (void)w; (void)S; (void)ext; return 0; }
int gl3d_fetch_ds(int slot, int x, int y, int w, int h, u32 *out, size_t cap, int *S_out) { (void)slot; (void)x; (void)y; (void)w; (void)h; (void)out; (void)cap; (void)S_out; return 0; }
u64 g_hd_cpu_used;
#else
u64 g_hd_cpu_used;

/* ---- the OpenGL functions (all looked up at run time: nothing to link) ---- */
#define GLFUNCS \
    X(const GLubyte *, GetString, (GLenum)) X(void, GetIntegerv, (GLenum, GLint *)) X(GLenum, GetError, (void)) \
    X(void, Viewport, (GLint, GLint, GLsizei, GLsizei)) X(void, Clear, (GLbitfield)) X(void, ClearStencil, (GLint)) \
    X(void, Enable, (GLenum)) X(void, Disable, (GLenum)) X(void, DepthFunc, (GLenum)) X(void, DepthMask, (GLboolean)) \
    X(void, ColorMask, (GLboolean, GLboolean, GLboolean, GLboolean)) \
    X(void, ColorMaski, (GLuint, GLboolean, GLboolean, GLboolean, GLboolean)) \
    X(void, StencilFunc, (GLenum, GLint, GLuint)) X(void, StencilOp, (GLenum, GLenum, GLenum)) X(void, StencilMask, (GLuint)) \
    X(void, BlendFuncSeparate, (GLenum, GLenum, GLenum, GLenum)) X(void, BlendEquation, (GLenum)) \
    X(void, DrawArrays, (GLenum, GLint, GLsizei)) X(void, PixelStorei, (GLenum, GLint)) \
    X(void, ReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *)) X(void, Finish, (void)) \
    X(void, GenTextures, (GLsizei, GLuint *)) X(void, DeleteTextures, (GLsizei, const GLuint *)) \
    X(void, BindTexture, (GLenum, GLuint)) X(void, ActiveTexture, (GLenum)) X(void, TexParameteri, (GLenum, GLenum, GLint)) \
    X(void, TexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)) \
    X(void, TexImage2DMultisample, (GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLboolean)) \
    X(void, GenFramebuffers, (GLsizei, GLuint *)) X(void, DeleteFramebuffers, (GLsizei, const GLuint *)) \
    X(void, BindFramebuffer, (GLenum, GLuint)) X(void, FramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint)) \
    X(GLenum, CheckFramebufferStatus, (GLenum)) X(void, BlitFramebuffer, (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum)) X(void, DrawBuffers, (GLsizei, const GLenum *)) \
    X(void, ClearBufferfv, (GLenum, GLint, const GLfloat *)) X(void, ClearBufferfi, (GLenum, GLint, GLfloat, GLint)) \
    X(GLuint, CreateShader, (GLenum)) X(void, ShaderSource, (GLuint, GLsizei, const GLchar *const *, const GLint *)) \
    X(void, CompileShader, (GLuint)) X(void, GetShaderiv, (GLuint, GLenum, GLint *)) \
    X(void, GetShaderInfoLog, (GLuint, GLsizei, GLsizei *, GLchar *)) X(GLuint, CreateProgram, (void)) \
    X(void, AttachShader, (GLuint, GLuint)) X(void, LinkProgram, (GLuint)) X(void, GetProgramiv, (GLuint, GLenum, GLint *)) \
    X(void, GetProgramInfoLog, (GLuint, GLsizei, GLsizei *, GLchar *)) X(void, UseProgram, (GLuint)) \
    X(void, DeleteShader, (GLuint)) X(GLint, GetUniformLocation, (GLuint, const GLchar *)) \
    X(void, Uniform1i, (GLint, GLint)) X(void, Uniform2i, (GLint, GLint, GLint)) X(void, Uniform2f, (GLint, GLfloat, GLfloat)) \
    X(void, Uniform4i, (GLint, GLint, GLint, GLint, GLint)) X(void, Uniform1iv, (GLint, GLsizei, const GLint *)) \
    X(void, Uniform3fv, (GLint, GLsizei, const GLfloat *)) X(void, Uniform4fv, (GLint, GLsizei, const GLfloat *)) \
    X(void, GenVertexArrays, (GLsizei, GLuint *)) X(void, BindVertexArray, (GLuint)) \
    X(void, GenBuffers, (GLsizei, GLuint *)) X(void, BindBuffer, (GLenum, GLuint)) \
    X(void, BufferData, (GLenum, GLsizeiptr, const void *, GLenum)) \
    X(void, VertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void *)) \
    X(void, EnableVertexAttribArray, (GLuint)) \
    X(void, TexSubImage2D, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *)) \
    X(void, ClearColor, (GLfloat, GLfloat, GLfloat, GLfloat)) X(void, Uniform1f, (GLint, GLfloat)) \
    X(void, Uniform4f, (GLint, GLfloat, GLfloat, GLfloat, GLfloat)) X(void, ReadBuffer, (GLenum)) \
    X(void, GenSamplers, (GLsizei, GLuint *)) X(void, BindSampler, (GLuint, GLuint)) X(void, SamplerParameteri, (GLuint, GLenum, GLint)) \
    X(void, SamplerParameterf, (GLuint, GLenum, GLfloat)) X(void, GenerateMipmap, (GLenum)) X(void, GetFloatv, (GLenum, GLfloat *)) \
    X(void, PolygonOffset, (GLfloat, GLfloat))
#define X(ret, name, args) static ret (APIENTRY *q##name) args;
GLFUNCS
#undef X

static SDL_Window *g_win;
static SDL_GLContext g_ctx;
static SDL_Window *g_swin;         /* the game window and its context, when the window is drawn */
static SDL_GLContext g_sctx;       /* with OpenGL too (glshow_start): the 3D is then drawn there */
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
static const char *k_poly_vs =
    "#version 330 core\n"
    "layout(location=0) in vec4 a_pos;\n"     /* screen x, y (DS pixels), depth, w */
    "layout(location=1) in vec3 a_col;\n"
    "layout(location=2) in vec2 a_st;\n"
    "layout(location=4) in vec3 a_own; out vec3 v_own;\n"   /* a seam (D_SEAM): the polygon's own place in its picture, how near its side */
    "layout(location=3) in vec3 a_pp;\n"     /* the vertex before the divide (clip x, y, w): the sun's shadows are worked out there */
    "uniform vec2 u_size;\n"
    "uniform int u_light; uniform vec4 u_lm[3];\n"   /* the sun's view (the shadow map's pass) */
    "out vec3 v_col; out vec2 v_st; noperspective out float v_z; out vec3 v_pp;\n"
    "void main() {\n"
    "  float w = max(a_pos.w, 1.0);\n"
    "  v_col = a_col; v_st = a_st; v_z = a_pos.z; v_pp = a_pp; v_own = a_own;\n"
    "  if (u_light != 0) { vec4 p = vec4(a_pp, 1.0); gl_Position = vec4(dot(u_lm[0], p), dot(u_lm[1], p), dot(u_lm[2], p), 1.0); return; }\n"
    "  gl_Position = vec4((a_pos.x / u_size.x * 2.0 - 1.0) * w, (a_pos.y / u_size.y * 2.0 - 1.0) * w, 0.0, w);\n"
    "}\n";

static const char *k_poly_fs =
    "#version 330 core\n"
    "#extension GL_ARB_sample_shading : enable\n"   /* (gl_SampleMask: a cut-out's edge covers part of a pixel) */
    "in vec3 v_col; in vec2 v_st; noperspective in float v_z; in vec3 v_pp;\n"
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
    "  if (u_pass == 4 || u_pass == 6) return a >= 0.5 ? 1.0 : 0.0;\n"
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
    "uniform int u_light, u_sun; uniform vec4 u_lm[3]; uniform sampler2DShadow u_smap; uniform float u_sdark, u_stex, u_sbias, u_sreach;\n"
    "float sunlit() {\n"   /* how much of the sun reaches this point: 5 x 5 looks around it in the shadow map (soft edges) */
    "  if (u_sreach > 0.0 && v_pp.z > u_sreach) return 1.0;\n"
    "  vec4 p = vec4(v_pp, 1.0);\n"
    "  vec3 l = vec3(dot(u_lm[0], p), dot(u_lm[1], p), dot(u_lm[2], p)) * 0.5 + 0.5;\n"
    "  if (any(lessThan(l, vec3(0.0))) || any(greaterThan(l, vec3(1.0)))) return 1.0;\n"
    "  float s = 0.0;\n"
    "  for (int j = -2; j <= 2; j++) for (int i = -2; i <= 2; i++) s += texture(u_smap, vec3(l.xy + vec2(i, j) * u_stex, l.z - u_sbias));\n"
    "  float fade = u_sun == 2 ? smoothstep(0.75 * u_sreach, u_sreach, v_pp.z) : 0.0;\n"
    "  return mix(s / 25.0, 1.0, fade);\n"
    "}\n"
    "int wrap(int c, int n, bool rep, bool mir) {\n"
    "  if (!rep) return clamp(c, 0, n - 1);\n"
    "  int m = mir ? 2 * n : n;\n"
    "  c = c - m * int(floor(float(c) / float(m)));\n"
    "  if (mir && c >= n) c = 2 * n - 1 - c;\n"
    "  return c;\n"
    "}\n"
    "uniform int u_mat, u_fx, u_out; uniform float u_time; uniform vec4 u_wm[3]; uniform vec3 u_eye, u_sunw; uniform sampler2D u_agua, u_brotes, u_suelo, u_mar; uniform vec3 u_maru, u_marv; uniform vec4 u_marc;\n"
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
    "  if (nieve && f > 0.0 && h > 0.965) { vec2 p = abs(fract(r) - 0.5); float g = pow(max(sin(h * 900.0 + dot(V, vec3(31.0, 17.0, 23.0))), 0.0), 10.0) * smoothstep(0.30, 0.0, length(p)); col = mix(col, vec3(1.0), g * f * k * 0.9); }\n"
    "  return min(col, vec3(1.0));\n"
    "}\n"
    /* the sea under the rails keeps the game's own picture (its cells are some seven units wide there, a dozen times the net used on foot): only the swell, the glints and the sky's reflection are added */
    "vec3 mar_tren(vec3 c, vec3 w, float dist, vec2 gx, vec2 gy) {\n"
    "  float k = esc() / 3.4, t = u_time; w *= k; gx *= k; gy *= k; dist *= k; vec2 f = w.xz * 1.06, fx = gx * 1.06, fy = gy * 1.06; float cerca = 1.0 - smoothstep(6.0, 30.0, dist), linea = u_out == 2 ? smoothstep(0.30, 0.65, c.r) : smoothstep(0.55, 0.72, c.r);\n"
    "  vec2 n = textureGrad(u_agua, f * 0.6 + vec2(0.021, 0.013) * t, fx * 0.6, fy * 0.6).ba + textureGrad(u_agua, f.yx * 1.3 - vec2(0.031, 0.017) * t, fx * 1.3, fy * 1.3).ba - 1.0;\n"
    "  float gran = vn(w.xz * 0.21 + t * 0.05) * 0.6 + vn(w.xz * 0.57 - t * 0.08) * 0.4;\n"
    "  c *= mix(0.93 + 0.13 * gran, 1.0, linea); c += vec3(0.035, 0.085, 0.050) * (n.x + n.y) * cerca * (1.0 - 0.6 * linea);\n"
    "  c = mix(c, vec3(0.45, 0.78, 1.0), textureGrad(u_agua, f * 0.42 + n * 0.05 + vec2(0.010, -0.007) * t, fx * 0.42, fy * 0.42).r * 0.12 * cerca * (1.0 - linea));\n"
    "  vec3 V = normalize(u_eye * k - w), N = normalize(vec3(n.x * 0.55, 1.0, n.y * 0.55));\n"
    "  c = mix(c, vec3(0.42, 0.74, 0.99), pow(1.0 - clamp(dot(V, N), 0.0, 1.0), 5.0) * 0.26);\n"
    "  vec2 q = w.xz * 4.4; float ch = rnd(ivec2(floor(q))); vec2 qf = abs(fract(q) - 0.5);\n"
    "  float titila = pow(max(sin(t * (1.6 + ch * 2.0) + ch * 50.0), 0.0), 12.0) * step(u_out == 2 ? 0.93 : 0.985, ch) * (u_out == 2 ? 1.0 : 0.6);\n"
    "  c += vec3(1.0, 0.98, 0.88) * (smoothstep(0.987, 0.999, max(dot(normalize(V + u_sunw), N), 0.0)) * 0.28 + titila * smoothstep(0.5, 0.0, qf.x + qf.y) * max(smoothstep(0.075, 0.0, qf.x), smoothstep(0.075, 0.0, qf.y)) * 0.8 * cerca);\n"
    "  return min(u_out == 2 ? c : c * mix(vec3(0.74, 0.895, 1.03), vec3(0.965, 0.985, 1.025), linea * 0.7), vec3(1.0));\n"
    "}\n"
    "vec3 mar(vec3 tinte, vec3 w, float dist, vec2 uv, vec2 dx, vec2 dy) {\n"
    "  float t = u_time; dist *= esc();\n"
    "  vec2 h1 = textureGrad(u_agua, uv + vec2(0.021, 0.013) * t, dx, dy).ba, h2 = textureGrad(u_agua, uv.yx * 2.0 - vec2(0.031, 0.017) * t, dx * 2.0, dy * 2.0).ba;\n"
    "  vec2 n = h1 + h2 - 1.0;\n"
    "  vec4 r1 = textureGrad(u_agua, uv + n * 0.055, dx, dy);\n"
    "  vec4 r2 = textureGrad(u_agua, uv.yx * vec2(1.0, -1.0) + vec2(0.37, 0.11) + n * 0.075 + vec2(0.010, -0.007) * t, dx, dy);\n"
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
    "  vec2 q = w.xz * esc() * mix(2.6, 1.1, lejos); float ch = rnd(ivec2(floor(q))); vec2 qf = abs(fract(q) - 0.5);\n"
    "  float titila = pow(max(sin(t * (1.6 + ch * 2.0) + ch * 50.0), 0.0), 12.0) * step(0.86, ch);\n"
    "  float cruz = smoothstep(0.5, 0.0, qf.x + qf.y) * max(smoothstep(0.075, 0.0, qf.x), smoothstep(0.075, 0.0, qf.y));\n"
    "  c += vec3(1.0, 0.98, 0.88) * (smoothstep(0.987, 0.999, s) * 0.45 + titila * cruz * 0.9 * (1.0 - smoothstep(45.0, 90.0, dist)));\n"
    "  return min(c, vec3(1.0)) * tinte;\n"
    "}\n"
    "void main() {\n"   /* colours are kept whole (0..1), not cut to the DS's 32 steps: an HD picture's shades and the light's gradients stay smooth */
    "  int vr = clamp(int(v_col.r + 0.5), 0, 31), ca = u_alpha; float fa = float(u_alpha);\n"
    "  vec3 col = clamp(v_col / 31.0, 0.0, 1.0);\n"
    "  if (u_mode == 2) {\n"
    "    int t = u_toon[vr];\n"
    "    if ((u_disp & 2) != 0) col = col.rrr;\n"
    "    else col = vec3(float(t & 31), float((t >> 5) & 31), float((t >> 10) & 31)) / 31.0;\n"
    "  }\n"
    "  if (u_fmt != 0) {\n"
    "    vec4 tx;\n"   /* the texel, 0..31 each */
    "    ivec2 R = u_rsize.x > 0 ? u_rsize : u_tsize;\n"   /* (an enlarged picture is sampled at its own size) */
    "    bool rx = (u_wrap & 1) != 0, ry = (u_wrap & 2) != 0, mx = (u_wrap & 4) != 0, my = (u_wrap & 8) != 0;\n"
    "    if (u_filt != 0) {\n"
    "      vec2 ts = vec2(u_tsize), uv = (v_st + u_raya) / 16.0 / ts, dx = dFdx(uv), dy = dFdy(uv), dentro = uv; bool entera = false;\n"
    "      if (u_strect.z >= u_strect.x) {\n"   /* (a texture holding several parts: no colour from the parts beside this polygon's) */
    "        vec2 sz = vec2(R), reg = vec2(u_strect.zw - u_strect.xy) / 16.0 / ts * sz;\n"   /* (nor from them through the smaller versions: none whose texels are over a quarter of the part) */
    "        float k = min(1.0, max(min(reg.x, reg.y) * 0.25, 1.0) / max(max(length(dx * sz), length(dy * sz)), 1e-6));\n"
    "        bvec2 whole = bvec2(rx && fract(float(u_strect.x) / 16.0 / ts.x) == 0.0 && fract(float(u_strect.z) / 16.0 / ts.x) == 0.0, ry && fract(float(u_strect.y) / 16.0 / ts.y) == 0.0 && fract(float(u_strect.w) / 16.0 / ts.y) == 0.0);\n"   /* (a whole tile that repeats runs on into the next one) */
    "        if (!all(whole)) { dx *= k; dy *= k; }\n"
    "        vec2 m = vec2(0.5 * clamp(min(length(dx * sz), length(dy * sz)), 1.0, 8.0)) / sz;\n"
    "        if (u_corta != 0) m = 0.5 * clamp(max(abs(dx * sz), abs(dy * sz)), 1.0, 32.0) / sz;\n"
    "        vec2 a = vec2(u_strect.xy) / 16.0 / ts, b = vec2(u_strect.zw) / 16.0 / ts, lo = a + m, hi = b - m;\n"
    "        vec2 c = mix(clamp(uv, lo, max(lo, hi)), (a + b) * 0.5, lessThan(hi, lo));\n"
    "        entera = any(whole); dentro = c; if (u_corta == 0) uv = mix(c, uv, whole); else uv = c;\n"
    "      }\n"
    "      tx = textureGrad(u_tex, uv, dx, dy);\n"
    "      if (u_mat == 1 && (u_fx & 1) != 0 && rx && ry) {\n"   /* (a meadow's tile: patches of it moved aside, so its repeating isn't seen) */
    "        vec2 w = world().xz * esc(); float q = smoothstep(0.38, 0.62, vn(w * 0.83 + 3.0) * 0.75 + vn(w * 2.7) * 0.25);\n"
    "        tx = mix(tx, textureGrad(u_tex, uv + vec2(0.37, 0.61), dx, dy), q);\n"
    "      }\n"
    "      if (u_hard != 0 && entera && tx.a < 0.996) tx.a = textureGrad(u_tex, dentro, dx, dy).a;\n"   /* (a cut-out: nothing of its opposite side shows as a line along its border) */
    "      if (u_hard != 0) tx.a = recorte(tx.a);\n"
    "      if (u_pass == 8) {\n"
    "        vec2 ox = dFdx(v_own.xy), oy = dFdy(v_own.xy), os = vec2(textureSize(u_propia, 0)), op = v_own.xy;\n"
    "        if (u_rect2.z >= u_rect2.x) { vec2 mg = 0.5 * clamp(max(abs(ox * os), abs(oy * os)), 1.0, 32.0) / os, ot = 16.0 * u_lado, oa = vec2(u_rect2.xy) / ot + mg, ob = vec2(u_rect2.zw) / ot - mg; op = clamp(op, oa, max(oa, ob)); }\n"
    "        vec4 own = textureGrad(u_propia, op, ox, oy);\n"
    "        vec2 qm = uv, om = v_own.xy;\n"   /* (are the two alike here? looked at a DS texel from the border: nothing of the opposite side) */
    "        if (u_strect.z >= u_strect.x) qm = clamp(uv, (vec2(u_strect.xy) / 16.0 + 1.0) / ts, (vec2(u_strect.zw) / 16.0 - 1.0) / ts);\n"
    "        if (u_rect2.z >= u_rect2.x) om = clamp(om, (vec2(u_rect2.xy) / 16.0 + 1.0) / u_lado, (vec2(u_rect2.zw) / 16.0 - 1.0) / u_lado);\n"
    "        vec2 qe = v_st / 16.0 / ts + (1.0 - v_own.z) * u_borde.zw, oe = v_own.xy + (1.0 - v_own.z) * u_borde.xy;\n"   /* (what each has at the joint itself, straight across from here: lines that already meet are left alone) */
    "        if (u_strect.z >= u_strect.x) qe = clamp(qe, (vec2(u_strect.xy) / 16.0 + 0.5) / ts, (vec2(u_strect.zw) / 16.0 - 0.5) / ts);\n"
    "        if (u_rect2.z >= u_rect2.x) oe = clamp(oe, (vec2(u_rect2.xy) / 16.0 + 0.5) / u_lado, (vec2(u_rect2.zw) / 16.0 - 0.5) / u_lado);\n"
    "        float roto = distance(textureLod(u_tex, qe, u_junta.x - 1.5).rgb, textureLod(u_propia, oe, u_junta.y - 1.5).rgb);\n"
    "        float d = distance(textureLod(u_tex, qm, u_junta.x).rgb, textureLod(u_propia, om, u_junta.y).rgb);\n"
    "        g_junta = smoothstep(0.0, 1.0, clamp(v_own.z, 0.0, 1.0)) * (1.0 - smoothstep(0.10, 0.20, d)) * smoothstep(0.02, 0.09, roto) * clamp(0.5 + 3.0 * dot(tx.rgb - own.rgb, vec3(0.3, 0.5, 0.2)), 0.0, 1.0);\n"
    "        if (own.a < 0.99 || tx.a < 0.99) g_junta = 0.0;\n"
    "      }\n"
    "    } else if (u_smooth != 0) {\n"   /* texture filter: the four nearest texels blended; see-through ones lend no colour */
    "      vec2 q = (v_st + u_raya) / 16.0 * vec2(R) / vec2(u_tsize) - 0.5;\n"
    "      if (u_strect.z >= u_strect.x) {\n"   /* (no blending in texels the polygon doesn't use: a texture holding several parts) */
    "        vec2 k = vec2(R) / vec2(u_tsize) / 16.0, lo = vec2(u_strect.xy) * k, hi = vec2(u_strect.zw) * k;\n"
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
    "      } else { x = int(v_st.x) >> 4; y = int(v_st.y) >> 4; }\n"
    "      tx = vec4(texelFetch(u_tex, ivec2(wrap(x, R.x, rx, mx), wrap(y, R.y, ry, my)), 0));\n"
    "    }\n"
    "    if (u_tint != 0) { vec4 q = vec4(tx.rgb, 1.0); tx.rgb = clamp(vec3(dot(u_tm[0], q), dot(u_tm[1], q), dot(u_tm[2], q)), 0.0, 1.0); }\n"
    "    if (u_mode == 1) col = mix(col, tx.rgb, tx.a);\n"
    "    else {\n"
    "      col *= tx.rgb; fa = tx.a * float(u_alpha);\n"
    "      ca = ((int(tx.a * 31.0 + 0.5) + 1) * (u_alpha + 1) - 1) >> 5;\n"
    "      if (u_filt == 0) fa = float(ca);\n"
    "    }\n"
    "  }\n"
    "  if (u_mode == 2 && (u_disp & 2) != 0) {\n"
    "    int t = u_toon[vr];\n"
    "    col = min(col + vec3(float(t & 31), float((t >> 5) & 31), float((t >> 10) & 31)) / 31.0, 1.0);\n"
    "  }\n"
    "  if (u_pass == 6) {\n"
    "    float slope = u_light == 2 ? min(0.006, 2.5 * fwidth(gl_FragCoord.z)) : 0.0;\n"
    "    if (ca < 16) discard; gl_FragDepth = gl_FragCoord.z + slope; return;\n"
    "  }\n"
    "  vec3 wp = vec3(0.0), wn = vec3(0.0, 1.0, 0.0); float wd = 0.0;\n"
    "  if (u_fx != 0) {\n"
    "    wp = world(); vec3 gx = dFdx(wp), gy = dFdy(wp); wn = normalize(cross(gx, gy) + vec3(0.0, 1e-9, 0.0)); wd = distance(wp, u_eye);\n"
    "    if (dot(wn, u_eye - wp) < 0.0) wn = -wn;\n"
    "    if ((u_fx & 1) != 0) {\n"
    "      if (u_mat == 4 || u_mat == 3 || u_mat == 10) { vec2 w = wp.xz * esc(); float o = vn(w * 0.5); col *= mix(vec3(1.0), mix(vec3(0.945, 0.945, 0.96), vec3(1.0, 0.995, 0.985), vn(w * 0.23 + 4.0)) * (0.985 + 0.03 * sin((w.y * 1.0 + w.x * 0.35 + o * 3.0) * 5.0) * smoothstep(0.35, 0.7, vn(w * 0.4 + 8.0))), u_mat == 4 ? 1.0 : smoothstep(0.10, 0.25, col.r - col.b) * smoothstep(0.02, 0.08, col.r - col.g)); }\n"
    "      if ((u_fx & 4) != 0 && (u_mat == 4 || u_mat == 8 || u_mat >= 10)) col = relieve(col, wp, wn, wd, gx.xz, gy.xz, u_mat == 8 || u_mat == 11, (u_mat == 10 ? 1.0 - smoothstep(-0.01, 0.07, col.g - col.r) : u_mat == 11 ? smoothstep(0.50, 0.72, min(col.r, min(col.g, col.b))) : 1.0) * (u_out == 2 ? 1.0 : 0.55));\n"
    "      if (u_mat == 1 || u_mat == 3 || u_mat == 10) col = pradera(col, wp, wn, wd, gx.xz, gy.xz);\n"
    "      else if (u_mat == 2 || u_mat == 7) {\n"
    "        if (u_mat == 7 && u_marc.a > 0.0) { mat2 m = mat2(u_maru.x, u_marv.x, u_maru.y, u_marv.y);\n"   /* (the surf: the net of the sea it borders goes on under its foam, same picture, same place) */
    "          vec3 r = textureGrad(u_mar, m * wp.xz + vec2(u_maru.z, u_marv.z), m * gx.xz, m * gy.xz).rgb * u_marc.rgb;\n"
    "          col = mix(col, r, u_marc.a * (1.0 + 0.4 * smoothstep(0.30, 0.70, r.r)) * (1.0 - smoothstep(0.45, 0.80, col.r))); }\n"
    "        else if (u_mat == 2 && u_out != 2 && u_alpha < 31) fa *= 1.0 + 0.4 * smoothstep(0.30, 0.70, col.r);\n"   /* (the net drawn over the villages' sea: its lines a little clearer than its cells) */
    "        vec3 espuma = col; vec2 wuv = v_st / 16.0 / vec2(u_tsize); if (abs(wn.y) > 0.6) wuv = wp.xz * esc() / 3.2;\n"   /* (level water: one sheet, whatever pieces it is made of) */
    "        col = abs(wn.y) > 0.6 ? mar_tren(espuma, wp, wd, gx.xz, gy.xz) : mar(clamp(v_col / 31.0, 0.0, 1.0), wp, wd, wuv, abs(wn.y) > 0.6 ? gx.xz * esc() / 3.2 : dFdx(wuv), abs(wn.y) > 0.6 ? gy.xz * esc() / 3.2 : dFdy(wuv));\n"
    "        if (u_mat == 7) col = mix(col, espuma, smoothstep(0.42, 0.72, espuma.r)); }\n"   /* (the surf: its blue is this same water) */
    "    }\n"
    "  }\n"
    "  if (u_pass != 4) {\n"
    "    if (ca == 0) discard;\n"
    "    if ((u_disp & 4) != 0 && ca <= u_aref) discard;\n"
    "    if (u_pass == 0 || u_pass == 8 ? ca < 31 : ca == 31) discard;\n"
    "  }\n"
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
    "  if (u_sun == 2 && (u_pass == 0 || u_pass == 8)) {\n"
    "    float luz = u_mat == 9 ? 1.0 : sunlit();\n"   /* (9: the glow of a doorway, light itself: only its solid middle would take the shadow, with a ragged edge) */
    "    if ((u_fx & 2) != 0 && u_mat != 6 && u_mat != 9) {\n"
    "      if (u_out > 0) { float nb = vn(wp.xz * 0.045 + vec2(0.035, 0.018) * u_time) * 0.62 + vn(wp.xz * 0.12 + vec2(0.06, 0.02) * u_time + 9.0) * 0.38;\n"
    "        luz = min(luz, 1.0 - 0.48 * smoothstep(0.56, 0.76, nb) * (1.0 - smoothstep(90.0, 160.0, wd))); }\n"
    "      float ns = dot(wn, u_sunw), pared = u_mat == 5 ? 0.0 : 1.0 - smoothstep(0.35, 0.7, abs(wn.y));\n"
    "      if (u_mat == 1 || u_mat == 3 || u_mat == 4 || u_mat == 10) luz = mix(1.0, luz, smoothstep(0.05, 0.35, ns));\n"   /* (a bank turned away from the sun: its own shadow's edge is ragged, and the game's picture is already darker there) */
    "      float cara = u_mat == 5 || u_mat == 2 || u_mat == 7 ? 1.0 : mix(0.84, 1.0, smoothstep(-0.35, 0.55, ns));\n"
    "      c *= mix(mix(u_mat == 5 ? vec3(0.78, 0.73, 0.76) : vec3(0.60, 0.69, 0.82), vec3(0.83, 0.82, 0.81), pared), vec3(1.045, 1.015, 0.965) * cara, luz);\n"
    "    } else {\n"
    "      vec3 shade = mix(vec3(u_sdark), vec3(1.0), vec3(0.0, 0.10, 0.28));\n"
    "      c *= mix(shade, vec3(1.0), luz);\n"
    "    }\n"
    "  } else if (u_sun == 1 && u_pass != 3 && u_pass != 4 && u_pass != 7) c *= mix(u_sdark, 1.0, sunlit());\n"
    "  float edge = 0.0;\n"
    "  vec2 p = gl_FragCoord.xy / float(u_S);\n"
    "  if (p.y < u_yr.x + 1.0 || p.y >= u_yr.y - 1.0) edge = 1.0;\n"
    "  for (int k = 0; k < u_nedge; k++) if (dot(u_edge[k], vec3(p, 1.0)) < 1.0) edge = 1.0;\n"
    "  o2 = vec4(0.0);\n"
    "  if (u_pass == 3) {\n"   /* (glow: how bright the light is, past a threshold, times how much of it shows) */
    "    float lum = max(max(c.r, c.g), c.b) * 0.6 + dot(c, vec3(0.3, 0.5, 0.2)) * 0.4;\n"
    "    o2 = vec4(c * smoothstep(u_glowlo, 1.0, lum) * pow(float(ca) / 31.0, 2.0) * u_glowon, 1.0);\n"
    "  }\n"
    "  if (u_pass == 0) { o0 = vec4(c, 1.0); o1 = vec4(1.0, u_mat == 5 ? 0.2 + 0.6 * float(u_nofog) : float(u_nofog), float(u_polyid) / 63.0, edge); }\n"
    "  else if (u_pass == 8) { o0 = vec4(c, g_junta); o1 = vec4(0.0); }\n"
    "  else if (u_pass == 1) { float k = (fa + 1.0) / 32.0; o0 = vec4(c * k, k); o1 = vec4(0.0); }\n"
    "  else if (u_pass == 3) { o0 = vec4(0.0); o1 = vec4(float(ca) / 31.0, float(u_nofog), 0.0, float(u_polyid) / 255.0); }\n"   /* (alpha: a translucent polygon's ID, under 0.5; an opaque pixel's edge flag is 1 and stays: the larger is kept) */
    "  else if (u_pass == 7) { o0 = vec4(0.0); o1 = vec4(0.0, 0.0, 0.0, 1.0 - 0.45 * float(ca) / 31.0); }\n"   /* (GL_MIN over an opaque pixel's edge flag, 1: stays over 0.5; an ID, under 0.5, is left as it was) */
    "  else { o0 = vec4(c, 1.0); o1 = vec4(0.0); }\n"
    "}\n";

static const char *k_post_vs =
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
    "float prof(ivec2 p, int i) { float z = texelFetch(u_z, clamp(p, ivec2(0), u_dim - 1), i).r * 16777216.0; return u_wb != 0 ? z / 4096.0 : u_lens.w / min((z / 512.0 - 16383.0) / 16384.0 + u_lens.z, -1e-5); }\n"
    "layout(location=0) out vec4 o; layout(location=1) out vec4 o_full;\n"   /* (o: RGB555 for what reads the picture in memory; o_full: every shade, for the window) */
    "vec4 fog(vec4 ca, float z) {\n"   /* ca: rgb, alpha 0..31 */
    "  int dz = int(z * 16777216.0) >> 9, rel = dz - u_fogofs, step = max(0x400 >> u_fogshift, 1), d;\n"
    "  if (rel < 0) d = u_fogd[0];\n"
    "  else { int i = rel / step; d = i >= 31 ? u_fogd[31] : u_fogd[i] + (u_fogd[i + 1] - u_fogd[i]) * (rel % step) / step; }\n"
    "  if (d >= 127) d = 128;\n"
    "  float f = float(d);\n"
    "  if ((u_disp & 0x40) == 0) ca.rgb = (u_fogc.rgb * f + ca.rgb * (128.0 - f)) / 128.0;\n"
    "  ca.a = floor((u_fogc.a * f + ca.a * (128.0 - f)) / 128.0);\n"
    "  return ca;\n"
    "}\n"
    "void main() {\n"
    "  ivec2 p = ivec2(gl_FragCoord.xy);\n"
    "  int ns = (u_disp & 0x10) != 0 || u_fino != 0 ? u_ns : 1;\n"
    "  vec3 acc = vec3(0.0); float wn = 0.0, asum = 0.0;\n"
    "  vec3 ao = vec3(1.0);\n"
    "  if (u_aoon != 0) ao = mix(vec3(0.40, 0.42, 0.56), vec3(1.0), texture(u_ao, gl_FragCoord.xy / vec2(u_dim)).r);\n"
    "  for (int i = 0; i < ns; i++) {\n"
    "    vec4 c0 = texelFetch(u_c0, p, i), c1 = texelFetch(u_c1, p, i);\n"
    "    float z = texelFetch(u_z, p, i).r;\n"
    "    vec4 c = vec4(c0.rgb * 31.0 * ao, floor(c1.r * 31.0 + 0.5));\n"
    "    if (u_aoon != 0 && abs(abs(c1.g - 0.5) - 0.3) < 0.08 && c1.a > 0.0) {\n"
    "      float w = prof(p, i), q = prof(p + ivec2(round(u_ldir * clamp(float(u_S) * 9.0 / w, 1.0, float(u_S) * 1.3))), i);\n"
    "      if (q > w + 0.45) c.rgb = min(c.rgb * 1.16 + vec3(5.6, 5.2, 3.9), vec3(31.0));\n"
    "    }\n"
    "    bool e = false; vec4 nc = vec4(0.0);\n"
    "    if (u_fino != 0 && (u_disp & 0x20) != 0 && c1.a > 0.5) {\n"   /* the remaster's outline: round, and each sample reaches a little farther, so that it fades at its inner side */
    "      int id = int(c1.b * 63.0 + 0.5); float r = float(u_S) * mix(0.35, 0.85, (float(i) + 0.5) / float(ns)); bool m = false;\n"
    "      for (int k = 0; k < 8 && !m; k++) {\n"
    "        float g = (float(k) + 0.5 * float(i & 1)) * 0.7853982; ivec2 q = p + ivec2(round(vec2(cos(g), sin(g)) * r)), l = p + ivec2(round(vec2(cos(g), sin(g)) * (r + max(0.45 * float(u_S), 2.0))));\n"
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
    "  vec4 k1 = texelFetch(u_c1, p, 0);\n"   /* (alpha: whose pixel this is, for cut-outs: the translucent polygon's ID over it, else the opaque one's) */
    "  int tid = k1.a < 0.5 ? int(k1.a * 255.0 + 0.5) : 0;\n"
    "  o = vec4(float(v & 255), float(v >> 8), float(a), float(tid != 0 ? tid : int(k1.b * 63.0 + 0.5))) / 255.0;\n"
    "}\n";

static GLuint g_prog, g_post, g_vao, g_vbo, g_jvao, g_jvbo;
enum { VTXF = 12 };   /* floats a vertex: screen x y depth w, colour, s t, clip x y w */
static struct { GLint propia, junta, lado, borde, rect2, corta, size, pass, mode, alpha, polyid, fmt, wrap, disp, aref, wbuf, zbias, nofog, S, nedge, tsize, rsize, toon, edge, yr, tex, smooth, hard, strect, raya, light, lm, sun, smap, sdark, stex, sbias, sreach, glowlo, glowon, filt, mat, mar, maru, marv, marc, fx, out, time, wm, eye, sunw, agua, brotes, suelo, ms, tint, tm; } U;
static struct { GLint c0, c1, z, ns, S, disp, cid, fogshift, fogofs, dim, edgec, fogd, fogc, ao, aoon, wb, lens, ldir, fino; } P;

static GLuint compile(GLenum kind, const char *src) {
    GLuint s = qCreateShader(kind);
    qShaderSource(s, 1, &src, NULL);
    qCompileShader(s);
    GLint ok = 0; qGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { char log[2048]; qGetShaderInfoLog(s, sizeof log, NULL, log); fprintf(stderr, "[gl3d] shader: %s\n", log); return 0; }
    return s;
}
static GLuint link(const char *vs, const char *fs) {
    GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) return 0;
    GLuint p = qCreateProgram();
    qAttachShader(p, v); qAttachShader(p, f); qLinkProgram(p);
    qDeleteShader(v); qDeleteShader(f);
    GLint ok = 0; qGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { char log[2048]; qGetProgramInfoLog(p, sizeof log, NULL, log); fprintf(stderr, "[gl3d] link: %s\n", log); return 0; }
    return p;
}

static const char *g_missing;
static int load_funcs(void) {
    if (g_funcs_ok) return 1;
#define X(ret, name, args) q##name = (ret (APIENTRY *) args)SDL_GL_GetProcAddress("gl" #name); if (!q##name) { g_missing = "gl" #name; return 0; }
    GLFUNCS
#undef X
    g_funcs_ok = 1;
    return 1;
}
static void samplers_make(void);
static int init(void) {
    if (!SDL_WasInit(SDL_INIT_VIDEO) && SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) { fail("no video"); return 0; }
    if (g_sctx) {   /* the game window's context */
        g_win = g_swin; g_ctx = g_sctx;
        SDL_GL_MakeCurrent(g_win, g_ctx);
        goto have_context;
    }
    SDL_GL_ResetAttributes();
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 0);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);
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
    if (!load_funcs()) { char why[96]; snprintf(why, sizeof why, "OpenGL is missing %s", g_missing); fail(why); return 0; }
    g_prog = link(k_poly_vs, k_poly_fs);
    g_post = link(k_post_vs, k_post_fs);
    if (!g_prog || !g_post) { fail("the shaders didn't compile"); return 0; }
#define L(f) U.f = qGetUniformLocation(g_prog, "u_" #f);
    L(size) L(pass) L(mode) L(alpha) L(polyid) L(fmt) L(wrap) L(disp) L(aref) L(wbuf) L(zbias) L(nofog) L(S) L(nedge)
    L(tsize) L(rsize) L(toon) L(edge) L(yr) L(tex) L(smooth) L(hard) L(strect) L(raya) L(light) L(lm) L(sun) L(smap) L(sdark) L(stex) L(sbias) L(sreach) L(glowlo) L(glowon) L(filt)
    L(mat) L(mar) L(maru) L(marv) L(marc) L(fx) L(out) L(time) L(wm) L(eye) L(sunw) L(agua) L(brotes) L(suelo) L(ms) L(tint) L(tm) L(propia) L(junta) L(lado) L(borde) L(rect2) L(corta)
#undef L
#define L(f) P.f = qGetUniformLocation(g_post, "u_" #f);
    L(c0) L(c1) L(z) L(ns) L(S) L(disp) L(cid) L(fogshift) L(fogofs) L(dim) L(edgec) L(fogd) L(fogc) L(ao) L(aoon) L(wb) L(lens) L(ldir) L(fino)
#undef L
    samplers_make();
    qGenVertexArrays(1, &g_vao); qBindVertexArray(g_vao);
    qGenBuffers(1, &g_vbo); qBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    qVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, VTXF * 4, (void *)0);
    qVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, VTXF * 4, (void *)(4 * 4));
    qVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, VTXF * 4, (void *)(7 * 4));
    qVertexAttribPointer(3, 3, GL_FLOAT, GL_FALSE, VTXF * 4, (void *)(9 * 4));
    qEnableVertexAttribArray(0); qEnableVertexAttribArray(1); qEnableVertexAttribArray(2); qEnableVertexAttribArray(3);
    qGenVertexArrays(1, &g_jvao); qBindVertexArray(g_jvao);   /* (the seams: the same and a_own) */
    qGenBuffers(1, &g_jvbo); qBindBuffer(GL_ARRAY_BUFFER, g_jvbo);
    for (int i = 0, at = 0; i < 5; i++) { static const int w[5] = {4, 3, 2, 3, 3}; qVertexAttribPointer((GLuint)i, w[i], GL_FLOAT, GL_FALSE, (VTXF + 3) * 4, (void *)(size_t)(at * 4)); qEnableVertexAttribArray((GLuint)i); at += w[i]; }
    snprintf(g_info, sizeof g_info, "%s", (const char *)qGetString(GL_RENDERER));
    fprintf(stderr, "[gl3d] %s, OpenGL %s\n", g_info, (const char *)qGetString(GL_VERSION));
    g_state = 1;
    return 1;
}

/* ---------------------------------------------------------------- targets */
static GLuint g_fbo, g_t0, g_t1, g_tz, g_t2, g_ofbo[3], g_otex[3], g_ofull[3];   /* (g_t2: light that glows) */   /* output pictures: front, back, and an in-between one (frame interpolation) */
static int g_tw, g_th, g_ns;
static struct { int w, h, S, ext; u64 frame; } g_opic[3];   /* what each output picture holds */
/* the full-colour picture beside a packed one (attachment 1 of the bound framebuffer) */
static void full_target(GLuint tex, int w, int h) {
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
        full_target(g_ofull[i], w, h);
        if (qCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { fail("the graphics card won't draw into the output picture"); return 0; }
    }
    g_tw = w; g_th = h; g_ns = ns;
    return 1;
}

/* ---------------------------------------------------------------- textures
 * Each texture is decoded once (the DS's own decoder, gpu3d.c) and kept on the card,
 * found again by what it looks like (its hash), so a texture that changes in VRAM is
 * decoded again and one that moves isn't. */
enum { NCACHE = 4096, NMEMO = 1024 };
typedef struct { u64 hash; GLuint id; int w, h; u64 used; size_t bytes; u8 big, rim; } CTex;   /* big: enlarged (a pack's picture or a filter): sampled by its own size; rim: see soft_rim */
static CTex g_cache[NCACHE];
static int g_ncached;
static struct { u32 key, pltt; u64 frame; const TexRepl *repl; CTex *t; } g_memo[NMEMO];
static u64 g_pictures;                               /* pictures drawn (never goes back, as g_frames does with a loaded state) */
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
static void tex_send(CTex *c, const u8 *d, int w, int h, int last_mip) {
    int big = last_mip > 0;
    qPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, big ? GL_LINEAR_MIPMAP_LINEAR : GL_NEAREST);
    qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, big ? GL_LINEAR : GL_NEAREST);
    qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, last_mip);
    qTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, d);
    if (big) qGenerateMipmap(GL_TEXTURE_2D);
    g_tex_bytes -= c->bytes; c->bytes = (size_t)w * h * 4 * (big ? 4 : 3) / 3; g_tex_bytes += c->bytes;
    c->w = w; c->h = h; c->big = (u8)big;
}
/* how the card reads an enlarged picture, for each way the DS repeats a texture (across, down: clamp, repeat, mirror) */
static GLuint g_samp[3][3], g_samp_now;
static void samplers_make(void) {
    static const GLint w[3] = {GL_CLAMP_TO_EDGE, GL_REPEAT, GL_MIRRORED_REPEAT};
    while (qGetError() != GL_NO_ERROR) {}
    GLfloat an = 0; qGetFloatv(0x84FF /* GL_MAX_TEXTURE_MAX_ANISOTROPY */, &an);
    if (qGetError() != GL_NO_ERROR || an < 1) an = 1;
    if (an > 8) an = 8;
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
            tex_send(c, out, ow, oh, 5); g_uploads++;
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
    if (dbg) fprintf(stderr, "[tint] %016llx %dx%d error %.2f spread %.2f of 255\n", (unsigned long long)f->hash(p), w, h, sqrt(err / n / 3) * 255, sqrt(var / n / 3) * 255);
    if (same) return err / n / 3 < 0.05;
    if (n < w * h / 4) return err < var * 0.16 && err / n / 3 < 0.0047;   /* (lights on nothing: they burn out to white, which isn't linear) */
    return err < var * 0.10 && err / n / 3 < 0.0025;   /* (a tenth of what the colours vary, and under 13 of 255) */
}
static void tinted(const Poly *const *order, int n, const GlFrame *f) {
    const u64 *list, *shape; int nl = texpack_tints(&list, &shape);
    if (!nl || f->slot > 1 || g_compare_ds || !g_tex_packs || !(f->disp3d & 1)) return;
    const TexRepl *base[64]; for (int i = 0; i < nl; i++) base[i] = NULL;
    static struct { u32 tex, pltt; const TexRepl *r; } memo[32]; int nm = 0;
    for (int i = 0; i < n; i++) {
        Poly *p = (Poly *)order[i];
        if (p->repl || !((p->tex >> 26) & 7)) continue;
        u32 key = p->tex & 0x3FF0FFFFu; int k = 0;
        while (k < nm && (memo[k].tex != key || memo[k].pltt != p->pltt)) k++;
        if (k == nm) {
            const TexRepl *r = NULL; u64 h = f->hash(p);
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
                            t->r.rgba = b->rgba; t->r.w = b->w; t->r.h = b->h; t->r.serial = b->serial; t->r.terrain = b->terrain; t->r.mat = b->mat; t->r.base = b;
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
            u64 h = f->hash(p), z = 0; int k = 0;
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
static CTex *texture(const Poly *p, const GlFrame *f) {
    u32 key = p->tex & 0x3FF0FFFFu, k = ((key * 2654435761u) ^ (p->pltt * 40503u)) & (NMEMO - 1);
    u32 mkey = p->tex & 0x3FFFFFFFu;   /* (the memo also tells the repeat modes apart: the HD filter's edges differ) */
    if (g_memo[k].frame == g_frames + 1 && g_memo[k].key == mkey && g_memo[k].pltt == p->pltt && g_memo[k].repl == p->repl) return g_memo[k].t;
    int on = g_compare_ds ? TF_OFF : g_tex_filter, tf = p->repl ? 0 : texfilter_scale(on) > 1 ? on : 0;   /* (a pack's picture is used as it is) */
    if (p->repl && p->repl->base && !p->repl->base->rgba) { Poly q = *p; q.repl = NULL; return texture(&q, f); }
    u64 h0 = p->repl && p->repl->base ? 0 : f->hash(p);   /* (one picture for all its shades) */
    if (tf && changing(key, p->pltt, h0)) tf = 0;   /* (one that keeps changing isn't enlarged: smooth sampling instead) */
    int wrap = ((p->tex >> 16) & 1 ? TEXHD_WRAP_X : 0) | ((p->tex >> 17) & 1 ? TEXHD_WRAP_Y : 0)
             | ((p->tex >> 18) & 1 ? TEXHD_MIRROR_X : 0) | ((p->tex >> 19) & 1 ? TEXHD_MIRROR_Y : 0);   /* (how it repeats: the HD filter's edges) */
    if (tf != TF_HD4 && tf != TF_HD6) wrap = 0;
    u64 h = h0 ^ (p->repl ? 0x9E3779B97F4A7C15ull * (2 * (u64)p->repl->serial + 1) : 0) ^ ((u64)tf * 0xC2B2AE3D27D4EB4Full) ^ ((u64)wrap * 0x165667B19E3779F9ull);
    static u64 last;   /* (at most once a picture) */
    if ((g_ncached > NCACHE * 3 / 4 || g_tex_bytes > TEX_BUDGET) && g_pictures != last) {
        last = g_pictures;
        cache_evict(120);
        if (g_ncached > NCACHE * 3 / 4 || g_tex_bytes > TEX_BUDGET) cache_evict(4);
    }
    CTex *c = cache_find(h);
    if (!c) return NULL;
    if (!c->id && p->repl && !p->repl->rgba) {   /* (its picture was dropped since: the DS's own) */
        Poly q = *p; q.repl = NULL; return texture(&q, f);
    }
    if (!c->id) {
        int w = 8 << ((p->tex >> 20) & 7), hh = 8 << ((p->tex >> 23) & 7);
        if (p->repl) { w = p->repl->w; hh = p->repl->h; }
        size_t need = (size_t)w * hh * 4;
        if (need > g_decsz) { free(g_dec); g_dec = malloc(need); g_decsz = g_dec ? need : 0; if (!g_dec) return NULL; }
        u8 *d = g_dec;
        if (p->repl) d = (u8 *)(p->repl->base ? p->repl->base->rgba : p->repl->rgba);   /* (sent as it is: every shade) */
        else {
            Poly tmp = *p; tmp.tex &= ~(0xFu << 16);   /* (no repeat: every texel as it is) */
            for (int y = 0; y < hh; y++)
                for (int x = 0; x < w; x++) {
                    int a; u16 cc = f->sample(&tmp, x << 4, y << 4, &a);
                    u8 *o = &d[(y * w + x) * 4];
                    o[0] = cc & 31; o[1] = (cc >> 5) & 31; o[2] = (cc >> 10) & 31; o[3] = (u8)a;
                }
        }
        c->big = p->repl != NULL; c->rim = (u8)soft_rim(p, f);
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
        if (!p->repl) { widen(d, (size_t)w * hh); if (c->big) tex_bleed(d, w, hh); }
        qGenTextures(1, &c->id);
        qBindTexture(GL_TEXTURE_2D, c->id);
        c->bytes = 0;
        /* Stop near 1/8 of the original DS dimensions, even for a 16x meadow
         * or 8x rail. The existing per-polygon atlas limits still apply. */
        int last_mip = c->big ? 5 : 0;
        if (p->repl && p->repl->terrain) {
            int ds_w = 8 << ((p->tex >> 20) & 7), ds_h = 8 << ((p->tex >> 23) & 7);
            for (int k = 8; w >= ds_w*k && hh >= ds_h*k; k *= 2) last_mip++;
        }
        tex_send(c, d, w, hh, last_mip);
        c->hash = h;
        g_ncached++; g_uploads++;
    }
    c->used = g_pictures;
    g_memo[k].key = mkey; g_memo[k].pltt = p->pltt; g_memo[k].frame = g_frames + 1; g_memo[k].repl = p->repl; g_memo[k].t = c;
    return c;
}

/* ---------------------------------------------------------------- drawing */
static float *g_vtx;
static int g_vtxcap;
static int g_prev_mask;

static inline u16 reg16(const GlFrame *f, u32 a) { u16 v; memcpy(&v, &f->regs[a - 0x300], 2); return v; }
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
static inline void s_bfunc(GLenum a, GLenum b, GLenum c, GLenum d) {
    if (GS.bfunc[0] != (int)a || GS.bfunc[1] != (int)b || GS.bfunc[2] != (int)c || GS.bfunc[3] != (int)d) {
        GS.bfunc[0] = (int)a; GS.bfunc[1] = (int)b; GS.bfunc[2] = (int)c; GS.bfunc[3] = (int)d; qBlendFuncSeparate(a, b, c, d);
    }
}

/* the state for one draw of a polygon */
enum { D_OPAQUE, D_BLEND, D_FILL, D_ATTR, D_STENCIL, D_REPLACE, D_MARK = 7, D_SEAM };
/* ---- round models (textures/fx/modelos.bin, made by remaster/modelos.py) ----
 * The characters are made of few polygons and their outline shows it. For the ones in that file each polygon is drawn
 * as 16 small triangles on a curve through the same corners. The file says how far each point of the curve lies from
 * the flat triangle, in the triangle's own axes: it holds in any pose. The polygon is found by its texture coordinates
 * and its shape (and, for the models that list them, its texture). One of four corners is two triangles. Along a side two
 * polygons share, both use the mean of their two curves, so nothing opens at a joint. Their light, which the DS works out
 * at the corners, follows a curve too: the edge of a cartoon shade was cut straight at every polygon. */
#define RN 4                             /* pieces along a side */
#define RP ((RN + 1) * (RN + 2) / 2)     /* points */
#define RV (RN * RN * 3)                 /* corners drawn */
#define RMAX 1024                        /* models in modelos.bin */
typedef struct { s16 uv[6]; u16 v[3], model; float side[3], d[RP][3]; u16 flat, mat; float rest[3][3]; } Round;   /* v: which corners of the model; rest: where, standing still */
typedef struct { Vtx v; u32 at; u8 bad; } Corner;    /* where each of a model's corners is in this picture */
typedef struct { u64 tex; u32 model, swells; } RoundTex;   /* a texture a model wears, in order; model + WHEEL: it is that of its wheels; swells: the game blows it up */
#define WHEEL 0x10000u
static Corner *g_corner[RMAX]; static u32 g_cornerat;
static int g_rfirst[RMAX + 1]; static u8 g_rworn[RMAX], g_rswells[RMAX]; static RoundTex *g_rtex; static int g_nrtex;   /* each model's triangles; whether its textures are known */
static Round *g_round; static int g_nround; static int *g_rhash; static int g_rmask;   /* g_rhash: the first with those texture coordinates */
typedef struct { float l[3], g; u16 v[3], model; } Form;   /* its sides over their sum, the sum, its corners: next to each other, thousands are looked through for a picture */
static Form *g_rform;
static int *g_rnext, *g_rskip;       /* the next one with the same coordinates, in order, and the next of another model; -1: none. (Thousands share theirs: a plain colour is one point of a picture) */
static u8 g_rtri[RV]; static u8 g_rw[RP][3], g_rcorner[3]; static float g_rcub[RP][10];   /* the small triangles; the points' weights; the three corners */
static int *g_first, *g_count, g_firstcap;   /* each polygon's corners in the buffer */
int g_round_models = 1;
static u32 round_key(const s16 *uv, int k) {   /* from corner k on */
    u32 h = 2166136261u;
    for (int i = 0; i < 6; i++) h = (h ^ (u16)uv[(2 * k + i) % 6]) * 16777619u;
    return h ^ h >> 15;
}
static void round_load(void) {
    static int done; if (done) return; done = 1;
    { const char *e = getenv("PH_MODELOS"); if (e) g_round_models = atoi(e); }
    char path[1300]; snprintf(path, sizeof path, "%sfx/modelos.bin", texpack_dir());
    FILE *f = fopen(path, "rb"); if (!f) return;
    char m[4]; u32 n = 0, nt = 0;
    if (fread(m, 1, 4, f) == 4 && !memcmp(m, "MOD4", 4) && fread(&n, 4, 1, f) == 1 && n && n < 400000 && (g_round = malloc(n * sizeof(Round)))
        && fread(g_round, sizeof(Round), n, f) == n && fread(&nt, 4, 1, f) == 1 && nt < 100000 && (g_rtex = malloc((nt + 1) * sizeof(RoundTex)))
        && fread(g_rtex, sizeof(RoundTex), nt, f) == nt) { g_nround = (int)n; g_nrtex = (int)nt; }
    fclose(f);
    for (int i = 0; i < g_nround; i++) if (g_round[i].model >= RMAX || (i && g_round[i].model < g_round[i - 1].model)) { g_nround = 0; return; }
    for (int i = 0, k = 0; k <= RMAX; k++) { while (i < g_nround && g_round[i].model < k) i++; g_rfirst[k] = i; }
    for (int i = 0; i < g_nrtex; i++) if (g_rtex[i].model < RMAX) { g_rworn[g_rtex[i].model] = 1; g_rswells[g_rtex[i].model] = g_rtex[i].swells != 0; }
    if (!g_nround) return;
    for (g_rmask = 1024; g_rmask < g_nround * 4; g_rmask *= 2) {}
    g_rhash = malloc((size_t)g_rmask * sizeof(int)); g_rnext = malloc((size_t)g_nround * 2 * sizeof(int)); if (!g_rhash || !g_rnext) { g_nround = 0; return; }
    g_rskip = g_rnext + g_nround; if (!(g_rform = malloc((size_t)g_nround * sizeof *g_rform))) { g_nround = 0; return; }
    for (int i = 0; i < g_nround; i++) { const float *l = g_round[i].side; float g = l[0] + l[1] + l[2]; for (int k = 0; k < 3; k++) { g_rform[i].l[k] = l[k] / g; g_rform[i].v[k] = g_round[i].v[k] & 1023; } g_rform[i].g = g; g_rform[i].model = g_round[i].model; }
    for (int i = 0; i < g_rmask; i++) g_rhash[i] = -1;
    g_rmask--;
    for (int i = g_nround - 1; i >= 0; i--) {   /* (backwards: each goes before the ones already there) */
        u32 h = round_key(g_round[i].uv, 0); while (g_rhash[h & g_rmask] >= 0 && memcmp(g_round[g_rhash[h & g_rmask]].uv, g_round[i].uv, sizeof g_round[i].uv)) h++;
        int j = g_rnext[i] = g_rhash[h & g_rmask]; g_rskip[i] = j >= 0 && g_round[j].model == g_round[i].model ? g_rskip[j] : j; g_rhash[h & g_rmask] = i;
    }
    int at[RN + 1][RN + 1], k = 0, c = 0;
    for (int i = 0; i <= RN; i++) for (int j = 0; j <= RN - i; j++) { g_rw[k][0] = (u8)i; g_rw[k][1] = (u8)j; g_rw[k][2] = (u8)(RN - i - j); at[i][j] = k++; }
    for (k = 0; k < RP; k++) {   /* (of a cubic: the corners, two points along each side, the middle) */
        float a = g_rw[k][0] / (float)RN, b = g_rw[k][1] / (float)RN, d = g_rw[k][2] / (float)RN;
        const float q[10] = { a * a * a, b * b * b, d * d * d, 3 * a * a * b, 3 * a * b * b, 3 * b * b * d, 3 * b * d * d, 3 * d * d * a, 3 * d * a * a, 6 * a * b * d };
        memcpy(g_rcub[k], q, sizeof q);
    }
    for (int i = 0; i < RN; i++) for (int j = 0; j < RN - i; j++) {
        g_rtri[c++] = (u8)at[i][j]; g_rtri[c++] = (u8)at[i + 1][j]; g_rtri[c++] = (u8)at[i][j + 1];
        if (i == 0 && j == 0) { g_rcorner[0] = (u8)at[RN][0]; g_rcorner[1] = (u8)at[0][RN]; g_rcorner[2] = (u8)at[0][0]; }
        if (i + j < RN - 1) { g_rtri[c++] = (u8)at[i + 1][j]; g_rtri[c++] = (u8)at[i + 1][j + 1]; g_rtri[c++] = (u8)at[i][j + 1]; }
    }
}
/* one polygon's curve, for a picture being drawn. The DS leaves out the polygons turned away from the camera, but once
 * curved a strip of them can show past the outline and at a bent joint: those whose corners are all known from the
 * polygons drawn are added beside one of their neighbours (host), and of them only what faces the camera is drawn. */
typedef struct { int host, next; const Round *m; Vtx v[3]; float d[RP][3], rgb[10][3]; u8 back, line, met; } Bend;   /* d: in the view; rgb: its light, a cubic; line: the sides along which it goes straight; met: the ones it shares with another */
static const Round g_rnone = { .side = {1, 1, 1}, .model = 0xFFFF, .flat = 1 };   /* (half of a polygon of four corners whose other half is a curve) */
static Bend *g_bend; static int g_nbend, g_bendcap;
static int *g_bendof;                                /* per polygon: its first Bend, or -1 */
typedef struct { s32 a[4], b[4]; int bend, side; } Side;
static Side *g_side; static int g_sidecap;
static void cross3(const float *a, const float *b, float *o) { o[0] = a[1] * b[2] - a[2] * b[1]; o[1] = a[2] * b[0] - a[0] * b[2]; o[2] = a[0] * b[1] - a[1] * b[0]; }
static float unit3(float *a) { float l = sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]); if (l > 0) for (int i = 0; i < 3; i++) a[i] /= l; return l; }
static int round_side(int side, int k) { /* the k-th point along side 0 (corner 0 to 1), 1 (1 to 2), 2 (2 to 0) */
    int w[3]; w[side] = RN - k; w[(side + 1) % 3] = k; w[(side + 2) % 3] = 0;
    for (int i = 0; i < RP; i++) if (g_rw[i][0] == w[0] && g_rw[i][1] == w[1]) return i;
    return 0;
}
static u32 side_key(const Vtx *a, const Vtx *b) { u32 h = (u32)(a->x + b->x) * 73856093u ^ (u32)(a->y + b->y) * 19349663u ^ (u32)(a->w + b->w) * 83492791u; return h ^ h >> 13; }
static int vnear(const Vtx *a, const Vtx *b) { return abs(a->x - b->x) < 12 && abs(a->y - b->y) < 12 && abs(a->w - b->w) < 12; }
static float round_shape(const Vtx *v, const float *L, float o[3][3], float *len) {   /* its corners in the view, its sides; the sum of them */
    for (int k = 0; k < 3; k++) { o[k][0] = v[k].x / 4096.0f / L[0]; o[k][1] = v[k].y / 4096.0f / L[5]; o[k][2] = -v[k].w / 4096.0f; }
    for (int k = 0; k < 3; k++) { const float *a = o[k], *b = o[(k + 1) % 3]; len[k] = sqrtf((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2])); }
    return len[0] + len[1] + len[2];
}
static Bend *round_add(int host, const Round *m, const Vtx *v, const float *L, int back) {
    if (g_nbend == g_bendcap) { int c = g_bendcap ? g_bendcap * 2 : 1024; Bend *b = realloc(g_bend, (size_t)c * sizeof *b); if (!b) return NULL; g_bend = b; g_bendcap = c; }
    float o[3][3], len[3], size = round_shape(v, L, o, len) / (m->side[0] + m->side[1] + m->side[2]);
    Bend *b = &g_bend[g_nbend]; b->host = host; b->next = g_bendof[host]; g_bendof[host] = g_nbend++; b->m = m; b->back = (u8)back; b->line = b->met = 0;
    memcpy(b->v, v, sizeof b->v);
    float x[3], y[3], z[3], e[3]; for (int k = 0; k < 3; k++) { x[k] = o[1][k] - o[0][k]; e[k] = o[2][k] - o[0][k]; }
    cross3(x, e, z); unit3(x); unit3(z); cross3(z, x, y);
    for (int j = 0; j < RP; j++) for (int k = 0; k < 3; k++) b->d[j][k] = (m->d[j][0] * x[k] + m->d[j][1] * y[k] + m->d[j][2] * z[k]) * size;
    return b;
}
static void round_corners(const Round *m, const Vtx *v) {
    if (!g_corner[m->model] && !(g_corner[m->model] = calloc(1024, sizeof(Corner)))) return;
    for (int k = 0; k < 3; k++) {
        Corner *c = &g_corner[m->model][m->v[k] & 1023];
        if (c->at != g_cornerat) { c->at = g_cornerat; c->bad = 0; c->v = v[k]; }
        else if (!vnear(&c->v, &v[k])) c->bad = 1;   /* (two of them in the picture) */
    }
}
static int round_agrees(const Form *m, const Vtx *v, int r) {   /* corners already placed (v's from r on): -1 one is elsewhere, else how many coincide */
    int n = 0; const Corner *at = g_corner[m->model];
    if (!at) return 0;
    for (int k = 0; k < 3; k++) { const Corner *c = &at[m->v[k]]; if (c->at != g_cornerat || c->bad) continue; if (!vnear(&c->v, &v[(r + k) % 3])) return -1; n++; }
    return n;
}
/* the triangles of the picture that could be one of a model's */
typedef struct { int host, may, nmay; Vtx v[3]; s16 uv[6]; u8 done, half, nfit; u16 fit[6]; } Piece;   /* half: 1, 2 of a polygon of four corners; fit: the models it could be of */
static Piece *g_piece; static int g_npiece, g_piececap;
typedef struct { int round, turn; float err, size; } May;   /* a triangle of a model a piece could be, from its corner `turn` on (may, nmay: the piece's) */
static May *g_may; static int g_maycap;
static int round_first(const s16 *uv, int r) {   /* the first with these texture coordinates from corner r on, or -1 */
    for (u32 h = round_key(uv, r); g_rhash[h & g_rmask] >= 0; h++) {
        const Round *m = &g_round[g_rhash[h & g_rmask]]; int same = 1;
        for (int k = 0; k < 6 && same; k++) same = m->uv[k] == uv[(2 * r + k) % 6];
        if (same) return g_rhash[h & g_rmask];
    }
    return -1;
}
static int round_known(const s16 *uv) { return round_first(uv, 0) >= 0 || round_first(uv, 1) >= 0 || round_first(uv, 2) >= 0; }
static u64 round_tex(const Poly *p, const GlFrame *f) {
    static struct { u32 key, pltt; u64 h, at; } memo[64];
    u32 key = p->tex & 0x3FF0FFFFu, k = ((key * 2654435761u) ^ (p->pltt * 40503u)) >> 26;
    if (memo[k].at != g_pictures + 1 || memo[k].key != key || memo[k].pltt != p->pltt) { memo[k].at = g_pictures + 1; memo[k].key = key; memo[k].pltt = p->pltt; memo[k].h = f->hash(p); }
    return memo[k].h;
}
static const RoundTex *round_worn(u64 h, u32 model) {   /* the first at or after (h, model) with that texture */
    int a = 0, b = g_nrtex;
    while (a < b) { int c = (a + b) / 2; if (g_rtex[c].tex < h || (g_rtex[c].tex == h && g_rtex[c].model < model)) a = c + 1; else b = c; }
    return a < g_nrtex && g_rtex[a].tex == h ? &g_rtex[a] : NULL;
}
static void round_pieces(const Poly *const *order, int n, const GlFrame *f) {
    g_npiece = 0;
    for (int i = 0; i < n; i++) {
        const Poly *p = order[i];
        if (p->nin != p->nv || (p->nv != 3 && p->nv != 4) || !(p->tex >> 26 & 7) || ((p->attr >> 4) & 3) == 3) continue;
        if (g_npiece + 2 > g_piececap) { int c = g_piececap ? g_piececap * 2 : 2048; Piece *q = realloc(g_piece, (size_t)c * sizeof *q); if (!q) return; g_piece = q; g_piececap = c; }
        int any = 0;
        for (int t = 0; t < p->nv - 2; t++) {
            Piece *q = &g_piece[g_npiece + t]; q->host = i; q->done = 0; q->half = (u8)(p->nv == 4 ? t + 1 : 0);
            q->v[0] = p->v[0]; q->v[1] = p->v[t + 1]; q->v[2] = p->v[t + 2];   /* (v, not in: in a picture made in between, in is the newer one's) */
            for (int k = 0; k < 3; k++) { q->uv[2 * k] = (s16)q->v[k].s; q->uv[2 * k + 1] = (s16)q->v[k].t; }
            any |= round_known(q->uv);
        }
        if (any || (p->nv == 4 && round_worn(round_tex(p, f), WHEEL))) g_npiece += p->nv - 2;
    }
}
static int round_wears(const Round *m, const Poly *p, const GlFrame *f) {   /* is this polygon's texture one of the model's? */
    if (!g_rworn[m->model]) return 1;
    const RoundTex *t = round_worn(round_tex(p, f), m->model); return t && t->model == m->model;
}
/* The light along each curve: at every corner, how it changes along the surface (from all the triangles that meet there with
 * the same light); from that, a cubic over each triangle. */
typedef struct { s32 k[6]; float a[6], b[3][3], g[3][3]; int used; } Shade;
static Shade *g_shade; static int g_shadecap;
static Shade *shade_at(const Vtx *v) {
    const s32 k[6] = { v->x, v->y, v->w, v->r, v->g, v->b }; u32 h = 0;
    for (int i = 0; i < 6; i++) h = (h ^ (u32)k[i]) * 16777619u;
    for (h ^= h >> 15;; h++) {
        Shade *s = &g_shade[h & (u32)(g_shadecap - 1)];
        if (!s->used) { memset(s, 0, sizeof *s); memcpy(s->k, k, sizeof k); s->used = 1; return s; }
        if (!memcmp(s->k, k, sizeof k)) return s;
    }
}
static void round_light(const float *L) {
    int cap = 1024; while (cap < g_nbend * 6) cap *= 2;
    if (cap > g_shadecap) { free(g_shade); g_shade = malloc((size_t)cap * sizeof *g_shade); g_shadecap = g_shade ? cap : 0; }
    int on = g_shade != NULL;
    if (on) for (int i = 0; i < g_shadecap; i++) g_shade[i].used = 0;
    for (int turn = on ? 0 : 1; turn < 2; turn++) {
        for (int i = 0; i < g_nbend; i++) {
            Bend *b = &g_bend[i]; float o[3][3], len[3], col[3][3]; round_shape(b->v, L, o, len);
            for (int k = 0; k < 3; k++) { col[k][0] = (float)b->v[k].r; col[k][1] = (float)b->v[k].g; col[k][2] = (float)b->v[k].b; }
            int flat = 1; for (int c = 0; c < 3; c++) if (col[0][c] != col[1][c] || col[0][c] != col[2][c]) flat = 0;
            for (int k = 0; k < 3; k++) {
                Shade *s = on ? shade_at(&b->v[k]) : NULL;
                for (int e = 1; e < 3; e++) {
                    int j = (k + e) % 3; float d[3] = { o[j][0] - o[k][0], o[j][1] - o[k][1], o[j][2] - o[k][2] };
                    if (!turn) {
                        float l = unit3(d); if (l <= 0) continue;
                        s->a[0] += d[0] * d[0]; s->a[1] += d[0] * d[1]; s->a[2] += d[0] * d[2]; s->a[3] += d[1] * d[1]; s->a[4] += d[1] * d[2]; s->a[5] += d[2] * d[2];
                        for (int c = 0; c < 3; c++) for (int x = 0; x < 3; x++) s->b[c][x] += d[x] * (col[j][c] - col[k][c]) / l;
                        continue;
                    }
                    int side = e == 1 ? k : j, at = e == 1 ? 3 + 2 * k : 4 + 2 * j;   /* (side j goes from j to j + 1) */
                    for (int c = 0; c < 3; c++) {
                        float q = 0; if (s && !flat && !(b->line >> side & 1)) q = (s->g[c][0] * d[0] + s->g[c][1] * d[1] + s->g[c][2] * d[2] - (col[j][c] - col[k][c])) / 3.0f;
                        b->rgb[at][c] = (2 * col[k][c] + col[j][c]) / 3.0f + (q > 4 ? 4 : q < -4 ? -4 : q);
                    }
                }
            }
            if (turn) for (int c = 0; c < 3; c++) {
                float m = 0, v = (col[0][c] + col[1][c] + col[2][c]) / 3.0f; for (int k = 3; k < 9; k++) m += b->rgb[k][c] / 6.0f;
                b->rgb[9][c] = m + (m - v) * 0.5f; for (int k = 0; k < 3; k++) b->rgb[k][c] = col[k][c];
            }
        }
        if (!turn) for (int i = 0; i < g_shadecap; i++) {
            Shade *s = &g_shade[i]; if (!s->used) continue;
            float r = 0.03f * (s->a[0] + s->a[3] + s->a[5]) + 1e-9f, a = s->a[0] + r, b = s->a[1], c = s->a[2], d = s->a[3] + r, e = s->a[4], g = s->a[5] + r;
            float A = d * g - e * e, B = c * e - b * g, C = b * e - c * d, D = a * g - c * c, E = b * c - a * e, G = a * d - b * b, det = a * A + b * B + c * C;
            if (det <= 0) continue;
            for (int k = 0; k < 3; k++) { const float *y = s->b[k]; s->g[k][0] = (A * y[0] + B * y[1] + C * y[2]) / det; s->g[k][1] = (B * y[0] + D * y[1] + E * y[2]) / det; s->g[k][2] = (C * y[0] + E * y[1] + G * y[2]) / det; }
        }
    }
}
static void round_find(const Poly *const *order, int n, const GlFrame *f) {
    round_load(); g_nbend = 0;
    for (int i = 0; i < n; i++) g_bendof[i] = -1;
    const SceneCam *cam = &g_scene_cam[f->slot];
    if (!g_nround || !g_round_models || g_compare_ds || g_game_ph || !cam->ok) return;
    static u8 edge[3][RN + 1], *seen; static int ready;
    if (!ready) {
        ready = 1; for (int s = 0; s < 3; s++) for (int k = 0; k <= RN; k++) edge[s][k] = (u8)round_side(s, k);
        seen = malloc((size_t)g_nround); if (!seen) { g_nround = 0; return; }
    }
    memset(seen, 0, (size_t)g_nround); g_cornerat++;
    const float *L = cam->p;
    static float msize[RMAX]; float sum[RMAX] = {0}; int nsum[RMAX] = {0};   /* each model's size in this scene */
    int votes[RMAX] = {0}, uniq[RMAX] = {0}; u8 active[RMAX] = {0};
    /* which of the models are in this picture (told apart when two share polygons, such as Link's two outfits) */
    round_pieces(order, n, f);
    for (int i = 0; i < g_npiece; i++) {
        Piece *p = &g_piece[i]; const s16 *uv = p->uv; p->nfit = 0;
        u8 hit[RMAX / 8] = {0}; int nhit = 0, lastm = -1;
        for (int r = 0; r < 3; r++)
            for (int j = round_first(uv, r), to, md = -1; j >= 0; j = to) {
                const Round *m = &g_round[j]; to = g_rskip[j];
                if (hit[m->model >> 3] & (1u << (m->model & 7))) continue;
                if (md != m->model) { if (!round_wears(m, order[p->host], f)) continue; md = m->model; }
                to = g_rnext[j];
                Vtx v[3] = { p->v[r], p->v[(r + 1) % 3], p->v[(r + 2) % 3] };
                float o[3][3], len[3], q = round_shape(v, L, o, len), g = m->side[0] + m->side[1] + m->side[2], err = 0;
                if (q <= 0) continue;
                for (int k = 0; k < 3; k++) err += fabsf(len[k] / q - m->side[k] / g);
                if (err < 0.1f) { hit[m->model >> 3] |= (u8)(1u << (m->model & 7)); votes[m->model]++; nhit++; lastm = m->model; if (p->nfit < 6) p->fit[p->nfit++] = m->model; }
            }
        if (nhit == 1) uniq[lastm]++;
    }
    int any_active = 0;
    for (int m = 0; m < RMAX; m++) if ((votes[m] >= 4 && uniq[m] >= 2) || (votes[m] >= 8 && uniq[m] >= 1)) { active[m] = 1; any_active = 1; }
    /* two models that are the same but for a few corners have no polygon of their own, and neither would be taken: of those
     * that fit what is left, the one that explains most of it, and so on */
    for (int more = 0; more < 12; more++) {
        int left[RMAX] = {0}, best = -1;
        for (int i = 0; i < g_npiece; i++) {
            const Piece *p = &g_piece[i]; int known = 0;
            for (int k = 0; k < p->nfit; k++) known |= active[p->fit[k]];
            if (!known) for (int k = 0; k < p->nfit; k++) left[p->fit[k]]++;
        }
        for (int m = 0; m < RMAX; m++) if (left[m] >= 6 && (best < 0 || left[m] > left[best])) best = m;
        if (best < 0) break;
        active[best] = 1; any_active = 1;
    }
    if (!any_active) return;
    /* first the polygons only one triangle of an active model can be; from them, neighbour by neighbour, the ones two could be (the
     * left leg and the right), told apart by the corners already placed; last (turn 2) what is left, without placing it */
    int nmay = 0;
    for (int turn = 0, placed = 1; turn < 3; turn += turn != 1 || !placed) {
    placed = 0;
    for (int i = 0; i < g_npiece; i++) {
        Piece *p = &g_piece[i]; const s16 *uv = p->uv; if (p->done) continue;
        if (!turn) {   /* (which ones by its shape: the same in every turn) */
            p->may = nmay;
            for (int r = 0; r < 3; r++) {
                int j = round_first(uv, r); if (j < 0) continue;
                Vtx v[3] = { p->v[r], p->v[(r + 1) % 3], p->v[(r + 2) % 3] };
                float o[3][3], len[3], q = round_shape(v, L, o, len); if (q <= 0) continue;
                for (int k = 0; k < 3; k++) len[k] /= q;
                for (int to, md = -1; j >= 0; j = to) {
                    int model = md >= 0 && j < g_rfirst[md + 1] ? md : g_rform[j].model; to = g_rskip[j];
                    if (!active[model]) continue;
                    if (md != model) { if (!round_wears(&g_round[j], order[p->host], f)) continue; md = model; }
                    to = g_rnext[j];
                    const float *l = g_rform[j].l; float err = 0, g = g_rform[j].g, sz = msize[model], big = g_rswells[model] ? 12.0f : 2.2f;
                    for (int k = 0; k < 3; k++) err += fabsf(len[k] - l[k]);
                    /* a joint stretches its triangles as it bends; a polygon of something else with the same texture
                     * coordinates would have another shape and another size */
                    if (err > (g_rswells[model] ? 1.2f : 0.9f) || (err > 0.1f && sz > 0 && (q / g < sz * 0.3f || q / g > sz * big))) continue;
                    if (nmay == g_maycap) { int c = g_maycap ? g_maycap * 2 : 8192; May *a = realloc(g_may, (size_t)c * sizeof *a); if (!a) return; g_may = a; g_maycap = c; }
                    g_may[nmay++] = (May){ j, r, err, q / g };
                }
            }
            p->nmay = nmay - p->may;
        }
        const Round *best = NULL; float berr = 1e9f, bsize = 1; int nfit = p->nmay, a1 = -2, a2 = -2, br = 0; const Round *fit[4];
        if (!nfit || (turn == 0 && nfit > 1)) continue;
        for (int k = 0; k < nfit; k++) {
            const May *y = &g_may[p->may + k];
            int a = round_agrees(&g_rform[y->round], p->v, y->turn); float err = y->err;
            if (k < 4) fit[k] = &g_round[y->round];
            if (a > a1) { a2 = a1; a1 = a; } else if (a > a2) a2 = a;
            err += (a < 0 ? 2.0f : -0.5f * a);
            if (err < berr) { berr = err; best = &g_round[y->round]; bsize = y->size; br = y->turn; }
        }
        Vtx bv[3] = { p->v[br], p->v[(br + 1) % 3], p->v[(br + 2) % 3] };
        if (!best || (turn == 0 && nfit > 1) || (turn == 1 && (a1 < 1 || a1 == a2))) continue;
        if (berr < 0.02f && berr >= 0) { sum[best->model] += bsize; nsum[best->model]++; }
        if (!round_add(p->host, best, bv, L, 0)) return;
        p->done = 1;
        if (turn == 2) for (int k = 0; k < nfit && k < 4; k++) seen[fit[k] - g_round] = 1;
        else if (berr < 1) { seen[best - g_round] = 1; round_corners(best, bv); placed = 1; }
    }
    }
    for (int m = 0; m < RMAX; m++) if (nsum[m]) msize[m] = sum[m] / nsum[m];
    /* a wheel turns by moving its picture, so its texture coordinates are never those of the file: it is known by its picture
     * and its shape */
    for (int i = 0; i < g_npiece; i++) {
        Piece *p = &g_piece[i]; if (p->done || !p->half) continue;
        u64 h = round_tex(order[p->host], f); const Round *best = NULL; float berr = 0.08f; Vtx bv[3];
        for (const RoundTex *t = round_worn(h, WHEEL); t && t < g_rtex + g_nrtex && t->tex == h; t++) {
            u32 md = t->model - WHEEL; if (md >= RMAX || !active[md]) continue;
            for (int j = g_rfirst[md]; j < g_rfirst[md + 1]; j++) for (int r = 0; r < 3 && (g_round[j].flat & 2); r++) {
                const Round *m = &g_round[j]; Vtx v[3] = { p->v[r], p->v[(r + 1) % 3], p->v[(r + 2) % 3] };
                float o[3][3], len[3], q = round_shape(v, L, o, len), g = m->side[0] + m->side[1] + m->side[2], err = 0, sz = msize[md];
                if (q <= 0 || (sz > 0 && (q / g < sz * 0.8f || q / g > sz * 1.25f))) continue;
                for (int k = 0; k < 3; k++) err += fabsf(len[k] / q - m->side[k] / g);
                if (err < berr) { berr = err; best = m; memcpy(bv, v, sizeof v); }
            }
        }
        if (best) { if (!round_add(p->host, best, bv, L, 0)) return; p->done = 1; }
    }
    if (!g_nbend) return;
    for (int i = 0; i < g_npiece; i++) if (!g_piece[i].done && g_bendof[g_piece[i].host] >= 0 && !round_add(g_piece[i].host, &g_rnone, g_piece[i].v, L, 0)) return;
    /* the ones the DS left out */
    int shown = g_nbend;
    for (int md = 0; md < RMAX; md++) if (active[md] && g_corner[md]) for (int i = g_rfirst[md]; i < g_rfirst[md + 1]; i++) {
        const Round *m = &g_round[i]; if (seen[i] || m->flat) continue;
        Vtx v[3]; int lost = -1, many = 0;
        for (int k = 0; k < 3; k++) { const Corner *c = &g_corner[m->model][m->v[k] & 1023]; if (c->at != g_cornerat || c->bad) { lost = k; many++; continue; } v[k] = c->v; v[k].s = m->uv[2 * k]; v[k].t = m->uv[2 * k + 1]; }
        if (many > 1) continue;
        const Bend *by = NULL;
        for (int j = 0; j < shown && !by; j++) {
            const Round *o = g_bend[j].m; if (o->model != m->model || o->mat != m->mat) continue;
            int c = 0, near_ok = 1;
            for (int a = 0; a < 3; a++) for (int b = 0; b < 3; b++) if (o->v[a] == m->v[b]) {
                c++;
                if (b != lost && !vnear(&g_bend[j].v[a], &v[b])) near_ok = 0;
            }
            if (c >= 2 && near_ok) by = &g_bend[j];
        }
        if (!by) continue;
        if (lost >= 0) {   /* a corner none of the polygons drawn has: where it would be if this one and its neighbour didn't bend */
            float o[3][3], len[3], size_ = round_shape(by->v, L, o, len) / (by->m->side[0] + by->m->side[1] + by->m->side[2]), A[3][3], B[3][3], e[3], q[3] = {0};
            for (int k = 0; k < 3; k++) { A[0][k] = o[1][k] - o[0][k]; e[k] = o[2][k] - o[0][k]; } cross3(A[0], e, A[2]); unit3(A[0]); unit3(A[2]); cross3(A[2], A[0], A[1]);
            const float (*t)[3] = by->m->rest;
            for (int k = 0; k < 3; k++) { B[0][k] = t[1][k] - t[0][k]; e[k] = t[2][k] - t[0][k]; } cross3(B[0], e, B[2]); unit3(B[0]); unit3(B[2]); cross3(B[2], B[0], B[1]);
            for (int a = 0; a < 3; a++) { float w = 0; for (int k = 0; k < 3; k++) w += (m->rest[lost][k] - t[0][k]) * B[a][k]; for (int k = 0; k < 3; k++) q[k] += w * A[a][k] * size_; }
            Vtx *c = &v[lost]; *c = by->v[0];
            c->x += (s32)(q[0] * L[0] * 4096); c->y += (s32)(q[1] * L[5] * 4096); c->z += (s32)(q[2] * L[10] * 4096); c->w -= (s32)(q[2] * 4096);
            c->s = m->uv[2 * lost]; c->t = m->uv[2 * lost + 1];
            if (c->w < 1) continue;
        }
        {
            float bo[3][3], blen[3], bq = round_shape(v, L, bo, blen), bg = m->side[0] + m->side[1] + m->side[2], berr = 0;
            float bsz = msize[m->model];
            if (bq <= 0 || (bsz > 0 && (bq / bg < bsz * 0.4f || bq / bg > bsz * (g_rswells[m->model] ? 10.0f : 1.8f)))) continue;
            for (int k = 0; k < 3; k++) berr += fabsf(blen[k] / bq - m->side[k] / bg);
            if (berr > 0.7f) continue;
        }
        if (!round_add(by->host, m, v, L, 1)) return;
    }
    /* the sides two of them share */
    int cap = 1024; while (cap < g_nbend * 8) cap *= 2;
    if (cap > g_sidecap) { free(g_side); g_side = malloc((size_t)cap * sizeof(Side)); g_sidecap = g_side ? cap : 0; if (!g_side) { g_nbend = 0; for (int i = 0; i < n; i++) g_bendof[i] = -1; return; } }
    cap = g_sidecap;
    for (int i = 0; i < cap; i++) g_side[i].bend = -1;
    for (int i = 0; i < g_nbend; i++) {
        Bend *b = &g_bend[i];
        for (int s = 0; s < 3; s++) {
            const Vtx *A = &b->v[s], *B = &b->v[(s + 1) % 3];
            Side *other = NULL;   /* (one of another piece: two sheets one over the other, Malladus's seal, have the same sides) */
            for (u32 h = side_key(A, B);; h++) {
                Side *e = &g_side[h & (cap - 1)];
                if (e->bend < 0) {
                    if (!other) { *e = (Side){{A->x, A->y, A->z, A->w}, {B->x, B->y, B->z, B->w}, i, s}; break; }
                    e = other;
                } else
                if (e->a[0] != B->x || e->a[1] != B->y || e->a[3] != B->w || e->b[0] != A->x || e->b[1] != A->y || e->b[3] != A->w) continue;
                Bend *o = &g_bend[e->bend];
                if (e != other && (o->m->model != b->m->model || o->m->mat != b->m->mat)) { if (!other && !(o->met >> e->side & 1)) other = e; continue; }
                float half = b->m == &g_rnone || o->m == &g_rnone ? 0.0f : 0.5f;
                for (int k = 1; k < RN; k++) {
                    float *u = b->d[edge[s][k]], *w = o->d[edge[e->side][RN - k]];
                    for (int c = 0; c < 3; c++) u[c] = w[c] = (u[c] + w[c]) * half;
                }
                b->met |= (u8)(1u << s); o->met |= (u8)(1u << e->side);
                break;
            }
        }
    }
    /* beside a polygon that stays flat, the side stays straight */
    for (int i = 0; i < n; i++) {
        if (g_bendof[i] >= 0) continue;
        const Poly *p = order[i];
        for (int s = 0; s < p->nv; s++) {
            const Vtx *A = &p->v[s], *B = &p->v[(s + 1) % p->nv];
            for (u32 h = side_key(A, B); g_side[h & (cap - 1)].bend >= 0; h++) {
                Side *e = &g_side[h & (cap - 1)];
                if (e->a[0] != B->x || e->a[1] != B->y || e->a[3] != B->w || e->b[0] != A->x || e->b[1] != A->y || e->b[3] != A->w) continue;
                for (int k = 1; k < RN; k++) memset(g_bend[e->bend].d[edge[e->side][k]], 0, 12);
                g_bend[e->bend].line |= (u8)(1u << e->side);
            }
        }
    }
    round_light(L);
}
/* The lights of a dark room and the round shadows are closed shapes with few sides (the DS's shadow volumes), and their outline
 * showed it. The sides that turn (a wall) are curved along with the rim they share with the flat ends, so the shape stays closed;
 * the ends stay flat. Each edge is bent once, from the walls' normals at its two corners. */
typedef struct { const Vtx *v; float n[3]; } VolCorner;
typedef struct { int a, b, face[4], nf; } VolEdge;
#define VOL 512
#define VOLN 10   /* (cut by the edges of the screen a side has more corners) */
static int persp(const Poly *p);
static int vol_corner(VolCorner *c, int *n, const Vtx *v) {
    for (int i = 0; i < *n; i++) if (c[i].v->x == v->x && c[i].v->y == v->y && c[i].v->w == v->w) return i;
    if (*n == VOL) return -1;
    c[*n].v = v; c[*n].n[0] = c[*n].n[1] = c[*n].n[2] = 0; return (*n)++;
}
static int vol_edge(VolEdge *e, int *n, int a, int b, int face) {   /* face -1: only look */
    if (a > b) { int t = a; a = b; b = t; }
    int i = 0; while (i < *n && (e[i].a != a || e[i].b != b)) i++;
    if (face < 0) return i < *n ? i : -1;
    if (i == *n) { if (*n == VOL * 2) return -1; e[i].a = a; e[i].b = b; e[i].nf = 0; (*n)++; }
    if (e[i].nf < 4) e[i].face[e[i].nf++] = face;
    return i;
}
static void vol_at(const Vtx *v, const float *L, float *o) { o[0] = v->x / 4096.0f / L[0]; o[1] = v->y / 4096.0f / L[5]; o[2] = -v->w / 4096.0f; }
static void round_volumes(const Poly *const *order, int n, const GlFrame *f) {
    static VolCorner c[VOL]; static VolEdge e[VOL * 2]; static int host[VOL], at[VOL][VOLN]; static float fn[VOL][3]; static u8 wall[VOL];
    const SceneCam *cam = &g_scene_cam[f->slot]; const float *L = cam->p; int nc = 0, ne = 0, nf = 0;
    if (!g_round_models || g_compare_ds || g_game_ph || !cam->ok) return;
    for (int i = 0; i < n; i++) {
        const Poly *p = order[i]; if (((p->attr >> 4) & 3) != 3 || p->nv < 3 || p->nv > VOLN || !persp(p) || g_bendof[i] >= 0) continue;
        if (nf == VOL) return;
        float *m = fn[nf], o[VOLN][3]; m[0] = m[1] = m[2] = 0;
        for (int k = 0; k < p->nv; k++) { if ((at[nf][k] = vol_corner(c, &nc, &p->v[k])) < 0) return; vol_at(&p->v[k], L, o[k]); }
        for (int k = 0; k < p->nv; k++) { const float *a = o[k], *b = o[(k + 1) % p->nv]; for (int x = 0; x < 3; x++) m[x] += (a[(x + 1) % 3] - b[(x + 1) % 3]) * (a[(x + 2) % 3] + b[(x + 2) % 3]); }
        if (unit3(m) < 1e-6f) continue;
        for (int k = 0; k < p->nv; k++) { int a = at[nf][k], b = at[nf][(k + 1) % p->nv]; if (a != b && vol_edge(e, &ne, a, b, nf) < 0) return; }
        host[nf] = i; wall[nf++] = 0;
    }
    for (int i = 0; i < ne; i++) for (int j = 0; j < e[i].nf; j++) for (int k = 0; k < j; k++) {   /* a wall: it turns a little into the next one */
        const float *a = fn[e[i].face[j]], *b = fn[e[i].face[k]]; float d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
        if (d > 0.5f && d < 0.998f) wall[e[i].face[j]] = wall[e[i].face[k]] = 1;
    }
    for (int i = 0; i < nf; i++) if (wall[i]) for (int k = 0; k < order[host[i]]->nv; k++) for (int x = 0; x < 3; x++) c[at[i][k]].n[x] += fn[i][x];
    for (int i = 0; i < nc; i++) unit3(c[i].n);
    for (int i = 0; i < nf; i++) for (int t = 0; t < order[host[i]]->nv - 2; t++) {
        const Poly *p = order[host[i]]; int id[3] = { at[i][0], at[i][t + 1], at[i][t + 2] };
        if (id[0] == id[1] || id[1] == id[2] || id[0] == id[2]) continue;
        const Vtx v[3] = { p->v[0], p->v[t + 1], p->v[t + 2] }; float o[3][3], q[10][3] = {{0}};
        Bend *b = round_add(host[i], &g_rnone, v, L, 0); if (!b) return;
        for (int k = 0; k < 3; k++) vol_at(&v[k], L, o[k]);
        for (int k = 0; k < 3; k++) {   /* (as in g_rcub: 3 + 2k and 4 + 2k are the points along the side from k to k + 1) */
            int j = (k + 1) % 3, g = vol_edge(e, &ne, id[k], id[j], -1), bent = 0;
            if (g < 0) bent = wall[i];   /* (the diagonal of a wall) */
            else for (int z = 0; z < e[g].nf; z++) bent |= wall[e[g].face[z]] && e[g].nf > 1;
            if (!bent) continue;
            const float *nk = c[id[k]].n, *nj = c[id[j]].n; float dk = 0, dj = 0;
            for (int x = 0; x < 3; x++) { dk += (o[j][x] - o[k][x]) * nk[x]; dj += (o[k][x] - o[j][x]) * nj[x]; }
            for (int x = 0; x < 3; x++) { q[3 + 2 * k][x] = -dk * nk[x] / 3.0f; q[4 + 2 * k][x] = -dj * nj[x] / 3.0f; }
        }
        for (int x = 0; x < 3; x++) { for (int k = 3; k < 9; k++) q[9][x] += q[k][x] / 4.0f; }
        for (int j = 0; j < RP; j++) for (int x = 0; x < 3; x++) { b->d[j][x] = 0; for (int k = 3; k < 10; k++) b->d[j][x] += g_rcub[j][k] * q[k][x]; }
        for (int k = 0; k < 10; k++) { b->rgb[k][0] = (float)v[0].r; b->rgb[k][1] = (float)v[0].g; b->rgb[k][2] = (float)v[0].b; }
    }
}
/* a cartoon shade's light may dip below its corners', but not past the darkest of the game's 32 shades: the ones before it may be
 * of any colour (Zelda's ghost has a bright green there, which showed as a patch on her hair) */
static float g_shade_low;
static void shade_low(const GlFrame *f) {
    int best = 0, dark = 999;
    for (int i = 0; i < 32; i++) { int t = reg16(f, 0x380 + i * 2), l = (t & 31) + (t >> 5 & 31) + (t >> 10 & 31); if (l < dark) { dark = l; best = i; } }
    g_shade_low = best ? best + 0.25f : 0;
}
static float *round_put(const Bend *b, const Poly *p, const float *L, float *q) {
    const Vtx *v = b->v;
    float pt[RP][12];
    float low[3] = {0};
    if ((p->attr >> 4 & 3) == 2) for (int c = 0; c < 3; c++) { low[c] = g_shade_low; for (int k = 0; k < 3; k++) if (b->rgb[k][c] < low[c]) low[c] = b->rgb[k][c]; }
    for (int j = 0; j < RP; j++) {
        float w0 = g_rw[j][0] / (float)RN, w1 = g_rw[j][1] / (float)RN, w2 = g_rw[j][2] / (float)RN;
        #define MIX3(f) (v[0].f * w0 + v[1].f * w1 + v[2].f * w2)
        const float *d = b->d[j];
        float x = MIX3(x) + d[0] * L[0] * 4096.0f, y = MIX3(y) + d[1] * L[5] * 4096.0f, z = MIX3(z) + d[2] * L[10] * 4096.0f, w = MIX3(w) - d[2] * 4096.0f;
        if (w < 1) w = 1;
        float *o = pt[j];
        o[0] = (x + w) * p->vw / (2.0f * w) + p->vx0; o[1] = (-y + w) * p->vh / (2.0f * w) + p->vy0;
        if (p->wbuffer) o[2] = w; else { float c = (z * 16384.0f / w + 16383.0f) * 512.0f; o[2] = c < 0 ? 0 : c > 16777215.0f ? 16777215.0f : c; }
        o[3] = w;
        for (int c = 0; c < 3; c++) { float t = 0; for (int k = 0; k < 10; k++) t += g_rcub[j][k] * b->rgb[k][c]; o[4 + c] = t < low[c] ? low[c] : t > 31 ? 31 : t; }
        o[7] = MIX3(s); o[8] = MIX3(t);
        o[9] = x / 4096.0f; o[10] = y / 4096.0f; o[11] = w / 4096.0f;
        #undef MIX3
    }
    /* a straight side with a polygon drawn whole beyond it (the train's beam, cut by the edge of the picture): the points along it
     * don't fall exactly on that one's side, and dots of what is behind showed. They go a hair past it. */
    int fmt = p->tex >> 26 & 7, clear = fmt == 1 || fmt == 6 || (p->attr >> 16 & 31) != 31;   /* (only see-through ones: a solid outline stays put) */
    for (int s = 0; clear && s < 3; s++) if (!(b->met >> s & 1)) {
        const float *A = pt[g_rcorner[s]], *B = pt[g_rcorner[(s + 1) % 3]], *C = pt[g_rcorner[(s + 2) % 3]];
        float nx = B[1] - A[1], ny = A[0] - B[0], l = sqrtf(nx * nx + ny * ny); if (l < 1) continue;
        if (nx * (C[0] - A[0]) + ny * (C[1] - A[1]) > 0) l = -l;
        for (int k = 1; k < RN; k++) {
            int j = round_side(s, k); const float *d = b->d[j]; if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > 1e-10f) continue;
            float far_ = k == RN / 2 ? 0.1f : 0.2f; pt[j][0] += nx / l * far_; pt[j][1] += ny / l * far_;   /* (in pixels of the DS) */
        }
    }
    /* (of one turned away, the pieces that face the camera: counter-clockwise on the screen, whose y goes down) */
    #define TURN(A, B, C) (((B)[0] - (A)[0]) * ((C)[1] - (A)[1]) - ((C)[0] - (A)[0]) * ((B)[1] - (A)[1]))
    int none = b->back && TURN(pt[g_rcorner[0]], pt[g_rcorner[1]], pt[g_rcorner[2]]) < 0;   /* (it does face it: the game hides it) */
    for (int i = 0; i < RV; i += 3) {
        const float *A = pt[g_rtri[i]], *B = pt[g_rtri[i + 1]], *C = pt[g_rtri[i + 2]];
        if (none || (b->back && TURN(A, B, C) >= 0)) B = C = A;
        memcpy(q, A, sizeof pt[0]); memcpy(q + 12, B, sizeof pt[0]); memcpy(q + 24, C, sizeof pt[0]); q += 36;
    }
    #undef TURN
    return q;
}

static void draw(const Poly *p, int i, int pass, GLenum prim) {   /* i: its place in the order */
    g_draws++; (void)p;
    u1(K_PASS, U.pass, pass);
    qDrawArrays(g_count[i] >= RV && prim == GL_TRIANGLE_FAN ? GL_TRIANGLES : prim, g_first[i], g_count[i]);
}

/* ---- the sun's shadows (Settings > Display > Sun shadows; off by default) ----
 * The DS has no such thing: its characters stand on round "shadow polygons" (mode 3). Here a
 * sun at a fixed place above and to the left of the view casts every solid polygon's shadow on
 * the others, as in the remasters people make: the polygons are drawn once more from the sun
 * (orthographic, depth only: a shadow map), then each pixel of the picture looks up whether
 * the sun reaches it (5 x 5 looks, for soft edges) and is darkened where it doesn't. The DS's
 * round shadows are then left out.
 * Where: the polygons' clip coordinates (x, y, w before the divide). The game's camera and
 * lens map the world into them by a linear map, which keeps straight lines straight and
 * parallel ones parallel, so a sun's parallel rays there are parallel rays in the world too:
 * the shadows come out right without knowing the game's matrices. Polygons drawn with a flat
 * (orthographic) lens, w = 1 everywhere (2D-like parts), neither cast nor receive. */
int g_sun_shadows;
/* A game layer may steer the sun each frame (PH: assist.c sun_frame): g_sun_clip, the way the light goes in clip
 * space (x, y, w), worked out from a fixed direction in the world through the game's camera, so shadows stay put
 * when the camera turns; and g_sun_reach, how far from the camera (clip w) shadows are cast and received, so the
 * sky and the far sea are left alone (fitted to everything, the sun's view at sea took in the sky: dark wedges
 * across it, and a coarse map). g_sun_game 0: the fixed default below. */
float g_sun_clip[3], g_sun_reach; int g_sun_game;
/* (a game layer that keeps gl3d.c's own sun may still give a reach: Spirit Tracks on the train, where the sun's view
 * fitted to the whole realm out to the horizon put a coarse map's stray shading on the far cliffs and the sky, playtest
 * 2026-12-21: "lighting while on the train is very buggy, weird shaded geometry is visible in the sky") */
float g_sun_reach_own;
/* A game layer may also say where a fixed point of the world is in clip space this frame (Spirit Tracks: assist_st.c); the
 * map's texel grid is then laid from it, so it moves with the world as the camera follows the player (else it stays put
 * on the screen while the world slides through it, and shadows' edges crawl) */
int (*g_sun_anchor)(float clip[3]);
/* and a game layer may give the sun's way in clip space this frame, from a way kept in the world (Spirit Tracks:
 * assist_st.c), so shadows stay put when the camera turns; else the fixed way below, across the picture */
int (*g_sun_dir)(float clip[3]);
enum { SMAP = 2048 };
SceneCam g_scene_cam[3];
int g_new_light = 1, g_living = 1;   /* settings: New lighting; Living water and meadows */
static GLuint g_sfbo, g_stex;
static float g_lm[12];
/* A see-through sheet right in front of the camera (the blizzard's veil) made to cover the DS's screen: on a wider one its sides
 * showed. The same sheet, its picture (which repeats) carried on to both sides. */
static int velo(const Poly *p, int ext, Vtx *o) {
    if (p->nv != 4 || ((p->attr >> 16) & 31) == 31 || ((p->attr >> 16) & 31) == 0) return 0;
    int fmt = (p->tex >> 26) & 7; if (fmt && !(p->tex >> 16 & 1)) return 0;   /* (its picture must repeat sideways) */
    float W = 256.0f + 2 * ext, x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
    for (int k = 0; k < 4; k++) {
        const Vtx *v = &p->v[k]; if (v->w != p->v[0].w || v->w > 1024) return 0;
        if (v->sx < x0) x0 = v->sx; if (v->sx > x1) x1 = v->sx; if (v->sy < y0) y0 = v->sy; if (v->sy > y1) y1 = v->sy;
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
static int persp(const Poly *p) { for (int k = 0; k < p->nv; k++) if (p->v[k].w != 4096) return 1; return 0; }

/* Polygons wholly outside the view, kept as sun-shadow casters (gpu3d.c hands each one here as it drops it). The DS
 * drops them, so a house just off the picture cast no shadow, and parts of it came and went as the camera moved: its
 * shadow on the ground in view changed shape near the picture's edges (playtest 2026-12-19, walking in Castle Town).
 * Kept per polygon list (the game builds one while the other is drawn), only while sun shadows are on, and drawn into
 * the shadow map only; the picture, the DS's counts and everything else never see them. */
#define OFFMAX 6144
static Poly *g_off[2]; static int g_noff[2], g_off_use = -1;
/* (and the sun's way and the world's origin for each list, taken from the game's camera when the list is finished (the
 * swap), not when it is drawn: by then the game may have moved its camera on for the next picture, and a shadow map
 * placed by the next picture's camera but filled with this picture's polygons slid by the camera's step, back and forth
 * as Link walked: the shadows' edges jumped) */
static float g_list_dir[2][3], g_list_anchor[2][3]; static int g_list_has[2];
void gl3d_offview_begin(int list) {
    list &= 1; g_noff[list] = 0;
    int prev = list ^ 1; g_list_has[prev] = 0;   /* (the list just finished: its camera now) */
    if (g_sun_shadows && !getenv("PH_SUNLATE")) {
        if (g_sun_dir && g_sun_dir(g_list_dir[prev])) g_list_has[prev] |= 1;
        if (g_sun_anchor && g_sun_anchor(g_list_anchor[prev])) g_list_has[prev] |= 2;
    }
}
void gl3d_offview_use(int list) { g_off_use = list & 1; }
void gl3d_offview(const Vtx *in, int n, u32 attr, u32 tex, u32 pltt, int list) {
    list &= 1;
    if (!g_sun_shadows || n < 3 || n > 4 || g_noff[list] >= OFFMAX) return;
    int alpha = (attr >> 16) & 31, mode = (attr >> 4) & 3;
    if (alpha != 31 || mode == 3) return;   /* (only what would cast: solid, not the DS's own shadows) */
    int flat = 1; for (int k = 0; k < n; k++) if (in[k].w != 4096) flat = 0;
    if (flat) return;
    /* (only what lies beside the view, in front of the camera and before the far plane, within three times the view's
     * width: never what is behind the camera (a room's wall behind it would shade the whole room) nor far away) */
    for (int k = 0; k < n; k++) {
        s32 w = in[k].w;
        if (w <= 0 || in[k].z < -w || in[k].z > w) return;
        if (in[k].x > 3 * w || in[k].x < -3 * w || in[k].y > 3 * w || in[k].y < -3 * w) return;
    }
    if (!g_off[list] && !(g_off[list] = calloc(OFFMAX, sizeof(Poly)))) return;
    Poly *p = &g_off[list][g_noff[list]++];
    p->nv = 0; p->nin = (u8)n; memcpy(p->in, in, sizeof(Vtx) * (size_t)n);
    p->attr = attr; p->tex = tex; p->pltt = pltt; p->repl = NULL; p->clipped = 1; p->translucent = 0;
}
#ifndef GL_TEXTURE_COMPARE_MODE
#define GL_TEXTURE_COMPARE_MODE 0x884C
#define GL_TEXTURE_COMPARE_FUNC 0x884D
#define GL_COMPARE_REF_TO_TEXTURE 0x884E
#endif
static CTex *texture(const Poly *p, const GlFrame *f);
/* The see-through net over the sea beside a beach: the widest level piece of it in the picture, how its picture lies
 * on the world (u and v from x, z) and its colour, so that the surf carries it on under its foam. */
static const Poly *sea_find(const Poly *const *order, int n, const float m[12], float uv[2][3], float col[4]) {
    const Poly *best = NULL; float top = 1.0f; int surf = 0;
    for (int i = 0; i < n && !surf; i++) surf = order[i]->repl && order[i]->repl->mat == 7;
    for (int i = 0; i < n && surf; i++) {
        const Poly *p = order[i];
        if (!p->repl || p->repl->mat != 2 || ((p->attr >> 16) & 31) == 31 || !persp(p)) continue;
        const Vtx *v = p->nin >= 3 ? p->in : p->v; float w[3][3];
        for (int k = 0; k < 3; k++) for (int j = 0; j < 3; j++) w[k][j] = (m[j * 4] * v[k].x + m[j * 4 + 1] * v[k].y + m[j * 4 + 2] * v[k].w) / 4096.0f + m[j * 4 + 3];
        float ax = w[1][0] - w[0][0], az = w[1][2] - w[0][2], bx = w[2][0] - w[0][0], bz = w[2][2] - w[0][2], d = ax * bz - az * bx;
        if (fabsf(d) <= top || fabsf(w[1][1] - w[0][1]) + fabsf(w[2][1] - w[0][1]) > 0.05f) continue;
        top = fabsf(d); best = p;
        for (int c = 0; c < 2; c++) {
            float z = 16.0f * (float)(8 << ((p->tex >> (c ? 23 : 20)) & 7)), t[3];
            for (int k = 0; k < 3; k++) t[k] = (float)(c ? v[k].t : v[k].s) / z;
            uv[c][0] = ((t[1] - t[0]) * bz - (t[2] - t[0]) * az) / d; uv[c][1] = ((t[2] - t[0]) * ax - (t[1] - t[0]) * bx) / d;
            uv[c][2] = t[0] - uv[c][0] * w[0][0] - uv[c][1] * w[0][2];
        }
        col[0] = v[0].r / 31.0f; col[1] = v[0].g / 31.0f; col[2] = v[0].b / 31.0f; col[3] = ((p->attr >> 16) & 31) / 31.0f;
    }
    return best;
}
/* A room in the dark: the game covers it all in a black fog, and each light is one of the DS's shadow
 * volumes, which takes the fog away inside it. With the sun's shadows those volumes are left out, and the lights went with them. */
static int dark_room(const Poly *const *order, int n, const GlFrame *f) {
    if (!(f->disp3d & 0x80)) return 0;
    for (int i = 0; i < n; i++) { u32 a = order[i]->attr; if (((a >> 4) & 3) == 3 && ((a >> 24) & 63) && !(a & 0x8000)) return 1; }
    return 0;
}
static int sun_pass(const Poly *const *order, int n, const GlFrame *f) {
    static float L[3] = { 0.85f, -0.65f, 0.45f }; static int got;   /* the way the light goes (PH_SUNDIR=x,y,z for tests) */
    if (!got) { got = 1; const char *e = getenv("PH_SUNDIR"); if (e) sscanf(e, "%f,%f,%f", &L[0], &L[1], &L[2]); }
    float Lw[3]; int lu = g_off_use;
    const float *Ls = g_sun_game ? g_sun_clip : lu >= 0 && (g_list_has[lu] & 1) ? g_list_dir[lu] : g_sun_dir && g_sun_dir(Lw) ? Lw : L;
    float reach = g_sun_game && g_sun_reach > 0 ? g_sun_reach * 1.3f : !g_sun_game && g_sun_reach_own > 0 ? g_sun_reach_own * 1.3f : 0;
    float ln = sqrtf(Ls[0] * Ls[0] + Ls[1] * Ls[1] + Ls[2] * Ls[2]); if (ln < 1e-6f) return 0;
    float d[3] = { Ls[0] / ln, Ls[1] / ln, Ls[2] / ln };
    float up0[3] = { 0, 1, 0 }; if (fabsf(d[1]) > 0.95f) { up0[0] = 1; up0[1] = 0; }
    float r[3] = { d[1] * up0[2] - d[2] * up0[1], d[2] * up0[0] - d[0] * up0[2], d[0] * up0[1] - d[1] * up0[0] };
    float rn = sqrtf(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]); r[0] /= rn; r[1] /= rn; r[2] /= rn;
    float u[3] = { r[1] * d[2] - r[2] * d[1], r[2] * d[0] - r[0] * d[2], r[0] * d[1] - r[1] * d[0] };
    float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
    int any = 0;
    for (int i = 0; i < n; i++) {
        const Poly *p = order[i];
        if (!persp(p)) continue;
        for (int k = 0; k < p->nv; k++) {
            float P[3] = { p->v[k].x / 4096.0f, p->v[k].y / 4096.0f, p->v[k].w / 4096.0f };
            if (reach > 0 && P[2] > reach) continue;   /* (beyond the shadows' reach) */
            float a[3] = { P[0] * r[0] + P[1] * r[1] + P[2] * r[2], P[0] * u[0] + P[1] * u[1] + P[2] * u[2], P[0] * d[0] + P[1] * d[1] + P[2] * d[2] };
            for (int j = 0; j < 3; j++) { if (a[j] < lo[j]) lo[j] = a[j]; if (a[j] > hi[j]) hi[j] = a[j]; }
            any = 1;
        }
    }
    if (!any) return 0;
    /* Casters are drawn whole, as they were before the DS clipped them to the view (Poly.in): a thing half out of the
     * picture (the train's front, a pillar at the edge) still casts all of its shadow, which stays the same while the
     * camera moves. Clipped, its shadow changed shape with every step of the camera and vanished with the thing
     * (playtest: "jittery and flickering", the left side of the train's shadow in the Tower). Where the map lies across
     * the sun's view stays fitted to what is seen (a shadow falls along the sun's way, so the casters that matter are
     * over it); its depth takes in the whole casters over it. */
    int whole = !getenv("PH_SUNCLIPPED");
    if (whole)
        for (int i = 0; i < n; i++) {
            const Poly *p = order[i];
            if (p->nin < 3 || !p->clipped || !persp(p)) continue;
            for (int k = 0; k < p->nin; k++) {
                float P[3] = { p->in[k].x / 4096.0f, p->in[k].y / 4096.0f, p->in[k].w / 4096.0f };
                float a[3] = { P[0] * r[0] + P[1] * r[1] + P[2] * r[2], P[0] * u[0] + P[1] * u[1] + P[2] * u[2], P[0] * d[0] + P[1] * d[1] + P[2] * d[2] };
                if (a[0] < lo[0] || a[0] > hi[0] || a[1] < lo[1] || a[1] > hi[1]) continue;
                if (a[2] < lo[2]) lo[2] = a[2]; if (a[2] > hi[2]) hi[2] = a[2];
            }
        }
    int noff = g_off_use >= 0 && g_off[g_off_use] && !getenv("PH_SUNNOOFF") ? g_noff[g_off_use] : 0;
    const Poly *off = noff ? g_off[g_off_use] : NULL;
    for (int i = 0; i < noff; i++)   /* (the casters outside the view: the same for the depth) */
        for (int k = 0; k < off[i].nin; k++) {
            float P[3] = { off[i].in[k].x / 4096.0f, off[i].in[k].y / 4096.0f, off[i].in[k].w / 4096.0f };
            float a[3] = { P[0] * r[0] + P[1] * r[1] + P[2] * r[2], P[0] * u[0] + P[1] * u[1] + P[2] * u[2], P[0] * d[0] + P[1] * d[1] + P[2] * d[2] };
            if (a[0] < lo[0] || a[0] > hi[0] || a[1] < lo[1] || a[1] > hi[1]) continue;
            if (a[2] < lo[2]) lo[2] = a[2]; if (a[2] > hi[2]) hi[2] = a[2];
        }
    const float *ax[3] = { r, u, d };
    /* The map's square across the sun's view, kept steady (playtest, Spirit Tracks' Tower by the train: "the shadows are
     * very jittery and flickering"). Fitted afresh to the polygons each frame, the map's size and place followed every
     * polygon that came or went and every step of the camera, so each shadow's edge was cut from a different grid of
     * map texels every frame: edges crawled and stepped. Now one size for both directions, changed only when what is
     * drawn no longer fits or has shrunk well inside it (steps of 15%), and the square's middle moved in whole texels,
     * so a still scene keeps its grid and a moving one slides by whole texels. */
    /* (2026-12-19, playtest in Castle Town: "the shadows jumping near the edges of the screen" while walking. Each change
     * of size moves every shadow edge by part of a texel, and walking among the town's houses brought things in and out
     * of the picture's edges, so the size stepped up and down every few seconds. Now it grows at once when what is drawn
     * needs it, and shrinks only after 4 seconds of needing less than half: once a place has been walked about a little
     * the size stays) */
    static float s_half[2]; static int s_small[2]; float exd[2];
    float A[3], an[3] = {0, 0, 0}, texel[2];
    for (int j = 0; j < 2; j++) {
        float ex = (hi[j] - lo[j]) * 0.5f * 1.02f + 1e-3f; exd[j] = ex;
        s_small[j] = s_half[j] > 0 && ex < s_half[j] * 0.5f ? s_small[j] + 1 : 0;
        if (s_half[j] <= 0 || ex > s_half[j] || s_small[j] > 240) {   /* (the next of the steps 1.15^n at or above it; no new maths
                                                                            * imports: they would move the save states' memory, twin-notes 111) */
            s_small[j] = 0;
            float q = 1.0f;
            while (q < ex) q *= 1.15f;
            while (q / 1.15f >= ex) q /= 1.15f;
            s_half[j] = q;
        }
        texel[j] = 2.0f * s_half[j] / SMAP;
    }
    if (lu >= 0 && (g_list_has[lu] & 2) && !getenv("PH_SUNNOANCHOR")) { for (int j = 0; j < 2; j++) an[j] = g_list_anchor[lu][0] * ax[j][0] + g_list_anchor[lu][1] * ax[j][1] + g_list_anchor[lu][2] * ax[j][2]; }
    else if (g_sun_anchor && !getenv("PH_SUNNOANCHOR") && g_sun_anchor(A))
        for (int j = 0; j < 2; j++) an[j] = A[0] * ax[j][0] + A[1] * ax[j][1] + A[2] * ax[j][2];
    for (int j = 0; j < 3; j++) {
        float c = (lo[j] + hi[j]) * 0.5f, h = (hi[j] - lo[j]) * 0.5f * 1.02f + 1e-3f;
        if (j < 2 && !getenv("PH_SUNFREE")) { h = s_half[j]; c = an[j] + (float)lrintf((c - an[j]) / texel[j]) * texel[j]; }
        if (j == 2 && !getenv("PH_SUNFREE")) {   /* (the depth range held the same way: every change of it moved where each surface's
                                                  * depth fell between the map's steps, and the self-shadowing pattern swam) */
            static float s_dh, s_dc; static int s_dsmall;
            s_dsmall = s_dh > 0 && h < s_dh * 0.5f ? s_dsmall + 1 : 0;
            if (s_dh <= 0 || h > s_dh || s_dsmall > 240) {
                s_dsmall = 0;
                float q = 1.0f; while (q < h * 1.1f) q *= 1.15f; while (q / 1.15f >= h * 1.1f) q /= 1.15f;
                s_dh = q; s_dc = c;
            }
            if (c - h < s_dc - s_dh || c + h > s_dc + s_dh) { s_dc = c; }   /* (what is drawn left the range: centred again) */
            h = s_dh; c = s_dc;
        }
        g_lm[j * 4] = ax[j][0] / h; g_lm[j * 4 + 1] = ax[j][1] / h; g_lm[j * 4 + 2] = ax[j][2] / h; g_lm[j * 4 + 3] = -c / h;
    }
    { static int dbg = -1; if (dbg < 0) { const char *e = getenv("PH_SUNDBG"); dbg = e ? atoi(e) : 0; }
      if (dbg > 1) { float A2[3] = {0, 0, 0}; if (g_sun_anchor) g_sun_anchor(A2);
          fprintf(stderr, "[sunfit] f%llu need %.3f %.3f half %.3f %.3f list %d anchor %.3f %.3f %.3f now %.3f %.3f %.3f\n", (unsigned long long)g_frames, exd[0], exd[1], s_half[0], s_half[1], lu,
                  lu >= 0 ? g_list_anchor[lu][0] : 0, lu >= 0 ? g_list_anchor[lu][1] : 0, lu >= 0 ? g_list_anchor[lu][2] : 0, A2[0], A2[1], A2[2]); } }
    if (!g_sfbo) {
        qGenTextures(1, &g_stex); qBindTexture(GL_TEXTURE_2D, g_stex);
        qTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, SMAP, SMAP, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL);
        qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE); qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
        qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        qGenFramebuffers(1, &g_sfbo); qBindFramebuffer(GL_FRAMEBUFFER, g_sfbo);
        qFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, g_stex, 0);
        GLenum none = GL_NONE; qDrawBuffers(1, &none);
        if (qCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { fprintf(stderr, "[gl3d] no shadow map on this card\n"); g_sun_shadows = 0; return 0; }
    }
    qBindFramebuffer(GL_FRAMEBUFFER, g_sfbo);
    qViewport(0, 0, SMAP, SMAP);
    qDisable(GL_SCISSOR_TEST); qDisable(GL_CULL_FACE); qDisable(GL_BLEND); qDisable(GL_STENCIL_TEST); qDisable(GL_MULTISAMPLE);
    qEnable(GL_DEPTH_TEST); qDepthFunc(GL_LESS); qDepthMask(1);
    qClear(GL_DEPTH_BUFFER_BIT);
    /* (depths pushed back by the polygon's slope: surfaces facing away from the sun no longer shadow themselves in a dotted,
     * crawling pattern) */
    if (qPolygonOffset) { qEnable(0x8037 /* GL_POLYGON_OFFSET_FILL */); qPolygonOffset(2.0f, 4.0f); }
    qUseProgram(g_prog);
    gs_reset();
    qUniform1i(U.light, g_game_ph ? 1 : 2); qUniform1i(U.sun, 0); qUniform4fv(U.lm, 3, g_lm);
    qUniform1i(U.tex, 0); qUniform4i(U.strect, 1, 0, 0, 0); qUniform2f(U.raya, 0, 0); qUniform2f(U.yr, -1e9f, 1e9f);
    qActiveTexture(GL_TEXTURE0);
    u32 disp = f->disp3d;
    /* the casters' corners (whole where the DS clipped them) in a buffer of their own */
    static GLuint svao, svbo; static float *sv; static int svcap;
    if (!svao) {
        qGenVertexArrays(1, &svao); qBindVertexArray(svao);
        qGenBuffers(1, &svbo); qBindBuffer(GL_ARRAY_BUFFER, svbo);
        qVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, VTXF * 4, (void *)0);
        qVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, VTXF * 4, (void *)(4 * 4));
        qVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, VTXF * 4, (void *)(7 * 4));
        qVertexAttribPointer(3, 3, GL_FLOAT, GL_FALSE, VTXF * 4, (void *)(9 * 4));
        qEnableVertexAttribArray(0); qEnableVertexAttribArray(1); qEnableVertexAttribArray(2); qEnableVertexAttribArray(3);
    }
    int ns = 0;
    for (int i = 0; i < n; i++) ns += order[i]->nv > 4 ? order[i]->nv : 4;
    ns += noff * 4;
    if (ns * VTXF > svcap) { free(sv); svcap = ns * VTXF + VTXF * 1024; sv = malloc((size_t)svcap * 4); if (!sv) { svcap = 0; qBindVertexArray(g_vao); qBindBuffer(GL_ARRAY_BUFFER, g_vbo); return 0; } }
    static int *sfirst, *scount; static int scap;
    if (n + noff > scap) { free(sfirst); free(scount); scap = n + noff + 1024; sfirst = malloc(sizeof(int) * (size_t)scap); scount = malloc(sizeof(int) * (size_t)scap); if (!sfirst || !scount) { scap = 0; return 0; } }
    {
        float *q = sv; int at = 0;
        for (int i = 0; i < n + noff; i++) {
            const Poly *p = i < n ? order[i] : &off[i - n];
            int use_in = whole && p->clipped && p->nin >= 3;
            const Vtx *vv = use_in ? p->in : p->v; int nv = use_in ? p->nin : p->nv;
            sfirst[i] = at; scount[i] = nv;
            for (int k = 0; k < nv; k++) {
                const Vtx *v = &vv[k];
                *q++ = v->sx; *q++ = v->sy; *q++ = v->sz; *q++ = (float)v->w;
                *q++ = (float)v->r; *q++ = (float)v->g; *q++ = (float)v->b; *q++ = (float)v->s; *q++ = (float)v->t;
                *q++ = (float)v->x / 4096.0f; *q++ = (float)v->y / 4096.0f; *q++ = (float)v->w / 4096.0f;
            }
            at += nv;
        }
        qBindVertexArray(svao); qBindBuffer(GL_ARRAY_BUFFER, svbo);
        qBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)at * VTXF * 4, sv, GL_STREAM_DRAW);
    }
    int vao = 1;
    for (int i = 0; i < n + noff; i++) {
        const Poly *p = i < n ? order[i] : &off[i - n];
        int alpha = (p->attr >> 16) & 31, mode = (p->attr >> 4) & 3;
        if (alpha != 31 || mode == 3 || (i < n && !persp(p))) continue;   /* (solid ones cast: not see-through, not the DS's shadows) */
        if (i >= n && !g_scene_cam[f->slot].outdoors) continue;   /* (under a roof what lies outside the view is mostly its walls: the same) */
        if (p->repl && p->repl->mat == MAT_INSIDE && !g_scene_cam[f->slot].outdoors) continue;   /* (a cave's or a temple's own walls: under a roof the sun drew straight wedges of shade across its floors; people and things still cast) */
        if (reach > 0) { int far_ = 0; const Vtx *rv = i < n ? p->v : p->in; int rn = i < n ? p->nv : p->nin;
                         for (int k = 0; k < rn; k++) if (rv[k].w / 4096.0f > reach) far_ = 1; if (far_) continue; }
        int fmt = (disp & 1) ? (p->tex >> 26) & 7 : 0;
        /* (nor glows: a texture with see-through steps (A3I5, A5I3) is light or haze, as for taking shadows below. Its
         * half-clear parts cast, so a fairy's glow put a round dark patch on the floor and on the wall behind it (PH,
         * Ciela getting her memories back after Crayk, playtest 2026-12-22: "clouds having weird looking shadows") */
        { static int all = -1; if (all < 0) all = getenv("PH_SUNALL") != NULL;
          if (!all && (fmt == 1 || fmt == 6)) continue; }
        CTex *t = NULL;
        if (fmt) { int up = g_uploads; t = texture(p, f); if (g_uploads != up) GS.tex = 0xFFFFFFFFu; }
        if (fmt && !t) fmt = 0;
        u1(K_MODE, U.mode, mode); u1(K_ALPHA, U.alpha, alpha); u1(K_FMT, U.fmt, fmt); u1(K_NEDGE, U.nedge, 0);
        if (t) {
            if (GS.tex != t->id) { GS.tex = t->id; qBindTexture(GL_TEXTURE_2D, t->id); }
            u2(K_TSIZE, U.tsize, 8 << ((p->tex >> 20) & 7), 8 << ((p->tex >> 23) & 7));
            u2(K_RSIZE, U.rsize, t->big ? t->w : 0, t->big ? t->h : 0);
            u1(K_WRAP, U.wrap, (int)((p->tex >> 16) & 15));
            u1(K_SMOOTH, U.smooth, 0); u1(K_FILT, U.filt, 0);
            u1(K_HARD, U.hard, 1);
        }
        /* (the rounded shapes and what the DS didn't clip from the picture's own corners; the clipped and those outside the view, whole, from theirs) */
        int own = i >= n || (whole && p->clipped && p->nin >= 3 && g_bendof[i] < 0);
        if (own != vao) { vao = own; qBindVertexArray(own ? svao : g_vao); }
        if (own) { g_draws++; u1(K_PASS, U.pass, 6); qDrawArrays(GL_TRIANGLE_FAN, sfirst[i], scount[i]); } else draw(p, i, 6, GL_TRIANGLE_FAN);
    }
    qBindVertexArray(g_vao); qBindBuffer(GL_ARRAY_BUFFER, g_vbo);   /* (the picture's own corners again) */
    qUniform1i(U.light, 0);
    if (qPolygonOffset) qDisable(0x8037);
    qEnable(GL_MULTISAMPLE);
    { static int dbg = -1; if (dbg < 0) { const char *e = getenv("PH_SUNDBG"); dbg = e ? (atoi(e) > 1 ? 2 : 1) : 0; }
      if (dbg && (dbg > 1 || g_frames % 60 == 0)) {
          int na = 0, nm = 0, no = 0, nc = 0;
          for (int i = 0; i < n; i++) { const Poly *p = order[i]; int alpha = (p->attr >> 16) & 31, mode = (p->attr >> 4) & 3;
              if (alpha != 31) na++; else if (mode == 3) nm++; else if (!persp(p)) no++; else nc++;
              if (dbg && p->v[0].sx > 110 && p->v[0].sx < 150 && p->v[0].sy > 60 && p->v[0].sy < 110)
                  fprintf(stderr, "[sun] poly %d at %.0f,%.0f alpha %d mode %d w %d %d attr %08x\n", i, p->v[0].sx, p->v[0].sy, alpha, mode, p->v[0].w, p->v[1].w, p->attr); }
          fprintf(stderr, "[sun] %d polys: %d see-through, %d DS shadows, %d flat lens, %d cast\n", n, na, nm, no, nc); } }
    return 1;
}

static const char *k_ao_fs =
    "#version 330 core\n"
    "uniform sampler2DMS u_z; uniform float u_esc; uniform vec4 u_lens; uniform vec2 u_org; uniform int u_wb; uniform ivec2 u_dim;\n"
    "out vec4 o;\n"
    "float prof(ivec2 p) { float z = texelFetch(u_z, clamp(p, ivec2(0), u_dim - 1), 0).r * 16777216.0;\n"
    "  return u_wb != 0 ? z / 4096.0 : u_lens.w / min((z / 512.0 - 16383.0) / 16384.0 + u_lens.z, -1e-5); }\n"
    "vec3 pos(ivec2 p) { float w = prof(p); return vec3((vec2(p) + 0.5 - u_org) / u_org.y * w / u_lens.xy, w); }\n"
    "void main() {\n"
    "  ivec2 p = ivec2(gl_FragCoord.xy) * 2; vec3 P = pos(p);\n"
    "  if (P.z > 55.0 || P.z <= 0.0) { o = vec4(1.0, 60.0, 0.0, 1.0); return; }\n"
    "  vec3 a = pos(p + ivec2(2, 0)) - P, b = P - pos(p - ivec2(2, 0)), c = pos(p + ivec2(0, 2)) - P, d = P - pos(p - ivec2(0, 2));\n"
    "  vec3 N = normalize(cross(abs(a.z) < abs(b.z) ? a : b, abs(c.z) < abs(d.z) ? c : d)); if (N.z > 0.0) N = -N;\n"
    "  float R = 0.62 / u_esc, r = clamp(R * u_lens.y * u_org.y / P.z, 6.0, 110.0), s = 0.0;\n"
    "  float g = fract(52.9829189 * fract(dot(vec2(ivec2(gl_FragCoord.xy) & 3), vec2(0.28, 0.137)) + 0.31)) * 6.2832 + float((int(gl_FragCoord.x) & 3) * 4 + (int(gl_FragCoord.y) & 3)) * 0.3927;\n"
    "  for (int i = 0; i < 14; i++) {\n"
    "    float k = (float(i) + 0.5) / 14.0, t = g + float(i) * 2.39996; vec3 v = pos(p + ivec2(vec2(cos(t), sin(t)) * k * r)) - P;\n"
    "    float vv = dot(v, v); s += max(0.0, dot(v, N) - 0.00216 * P.z - 0.02 / u_esc) / (vv + 0.03 / (u_esc * u_esc)) * max(0.0, 1.0 - vv / (R * R));\n"
    "  }\n"
    "  float ao = clamp(1.0 - s * 2.0 * R / 14.0 * 1.15, 0.0, 1.0);\n"
    "  o = vec4(mix(ao, 1.0, smoothstep(30.0, 55.0, P.z)), P.z, 0.0, 1.0);\n"
    "}\n";
static const char *k_aob_fs =
    "#version 330 core\n"
    "uniform sampler2D u_src; out vec4 o;\n"
    "void main() {\n"
    "  ivec2 p = ivec2(gl_FragCoord.xy), m = textureSize(u_src, 0) - 1; float z = texelFetch(u_src, p, 0).g, s = 0.0, ws = 0.0;\n"
    "  for (int j = -2; j < 2; j++) for (int i = -2; i < 2; i++) { vec2 t = texelFetch(u_src, clamp(p + ivec2(i, j), ivec2(0), m), 0).rg; float w = abs(t.g - z) < 0.05 * z ? 1.0 : 0.02; s += t.r * w; ws += w; }\n"
    "  o = vec4(s / ws, z, 0.0, 1.0);\n"
    "}\n";
static GLuint g_aoprog, g_aobprog, g_aofbo[2], g_aotex[2]; static int g_aow, g_aoh, g_aook = -1;
static struct { GLint z, lens, org, wb, dim, src, esc; } AO;
/* soft shade where things meet (a wall and the ground, feet, the train on its rails): half size, from the picture's depths */
static int ao_pass(const GlFrame *f, int PW, int PH, int S, int wb) {
    if (!g_aook) return 0;
    if (g_aook < 0) {
        g_aoprog = link(k_post_vs, k_ao_fs); g_aobprog = link(k_post_vs, k_aob_fs); g_aook = g_aoprog && g_aobprog;
        if (!g_aook) return 0;
        #define L(n) AO.n = qGetUniformLocation(g_aoprog, "u_" #n);
        L(z) L(lens) L(org) L(wb) L(dim) L(esc)
        #undef L
        AO.src = qGetUniformLocation(g_aobprog, "u_src");
    }
    int w = (PW + 1) / 2, h = (PH + 1) / 2;
    if (w != g_aow || h != g_aoh) {
        if (g_aofbo[0]) { qDeleteFramebuffers(2, g_aofbo); qDeleteTextures(2, g_aotex); }
        qGenFramebuffers(2, g_aofbo); qGenTextures(2, g_aotex);
        for (int i = 0; i < 2; i++) {
            qBindTexture(GL_TEXTURE_2D, g_aotex[i]);
            qTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, w, h, 0, GL_RGBA, GL_FLOAT, NULL);
            qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
            qBindFramebuffer(GL_FRAMEBUFFER, g_aofbo[i]);
            qFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_aotex[i], 0);
            GLenum b0 = GL_COLOR_ATTACHMENT0; qDrawBuffers(1, &b0);
            if (qCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { g_aook = 0; return 0; }
        }
        g_aow = w; g_aoh = h;
    }
    const float *p = g_scene_cam[f->slot].p;
    qBindVertexArray(g_vao); qViewport(0, 0, w, h);
    qBindFramebuffer(GL_FRAMEBUFFER, g_aofbo[0]); qUseProgram(g_aoprog);
    qActiveTexture(GL_TEXTURE0); qBindTexture(GL_TEXTURE_2D_MULTISAMPLE, g_tz);
    qUniform1i(AO.z, 0); qUniform1f(AO.esc, g_scene_cam[f->slot].outdoors == 2 ? 3.4f : 1.0f); qUniform4f(AO.lens, p[0] * 128.0f / 96.0f, p[5], p[10], p[14]); qUniform2f(AO.org, (float)PW * 0.5f, 96.0f * S); qUniform1i(AO.wb, wb); qUniform2i(AO.dim, PW, PH);
    qDrawArrays(GL_TRIANGLES, 0, 3);
    qBindFramebuffer(GL_FRAMEBUFFER, g_aofbo[1]); qUseProgram(g_aobprog);
    qBindTexture(GL_TEXTURE_2D, g_aotex[0]); qUniform1i(AO.src, 0);
    qDrawArrays(GL_TRIANGLES, 0, 3);
    return 1;
}
/* the effects' own pictures (textures/fx): agua.png, the water's net of light and its waves; brotes.png, 4 x 2 tufts and flowers */
unsigned char *stbi_load(const char *name, int *x, int *y, int *n, int want); void stbi_image_free(void *p);
static GLuint g_fxtex[3]; static int g_fxok = -1;   /* suelo.png (optional): the relief of sand (r, g: its slope) and of snow (b, a) */
static int fx_ready(void) {
    if (g_fxok >= 0) return g_fxok;
    g_fxok = 1;
    static const char *const name[3] = {"agua", "brotes", "suelo"};
    for (int i = 0; i < 3; i++) {
        char p[1300]; snprintf(p, sizeof p, "%sfx/%s.png", texpack_dir(), name[i]);
        int w, h, n; u8 *px = stbi_load(p, &w, &h, &n, 4);
        if (!px && i == 2) break;
        if (!px) { fprintf(stderr, "[gl3d] no %s: no living water or meadows\n", p); g_fxok = 0; return 0; }
        if (i == 1) tex_bleed(px, w, h);
        qGenTextures(1, &g_fxtex[i]); qActiveTexture(GL_TEXTURE0); qBindTexture(GL_TEXTURE_2D, g_fxtex[i]);
        qPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        qTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
        qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR); qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT); qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
        qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, i == 1 ? 5 : 8);
        if (i != 1) qTexParameteri(GL_TEXTURE_2D, 0x84FE /* anisotropy */, 8);
        qGenerateMipmap(GL_TEXTURE_2D); stbi_image_free(px);
        while (qGetError() != GL_NO_ERROR) {}
    }
    return 1;
}
/* clip (x, y, w) back to the world: rows of u_wm; the eye is where clip is 0 */
static void cam_world(const SceneCam *k, float m[12], float eye[3]) {
    const float *c = k->c, *p = k->p;
    for (int i = 0; i < 3; i++) {
        const float *r = c + i * 3;
        m[i * 4] = r[0] / p[0]; m[i * 4 + 1] = r[1] / p[5]; m[i * 4 + 2] = -r[2];
        eye[i] = m[i * 4 + 3] = -(c[9] * r[0] + c[10] * r[1] + c[11] * r[2]);
    }
}
/* ---------------------------------------------------------------- glow
 * An enhancement (Settings > Display > Glow: Off / Soft / Strong; the graphics card only), after the remaster videos:
 * bright light softly lights up what is around it. The light that glows is the bright colour of see-through polygons
 * (the game draws its lights that way: fairies, sparkles, orbs, flames, magic, beams), kept in a third colour buffer as
 * the polygons are drawn (the attribute pass, GL_MAX; a solid polygon drawn in front puts it out). After the picture is
 * finished it is shrunk to a quarter, blurred twice each way (a wide and a narrow bell), and added back onto the
 * picture's colours, which are then packed again as the rest of the port reads them (RGB555 in red / green). */
int g_glow;   /* setting: 0 off, 1 soft, 2 strong */
static GLuint g_gfull, g_gfbo[3], g_gtex[3], g_gprog_b, g_gprog_blur, g_gprog_apply;
static int g_gw, g_gh, g_gok = -1;
static struct { GLint src, S; } GB;
static struct { GLint src, dir, sz; } GL_;
static struct { GLint pic, full, glow, k, gsz; } GA;
static const char *k_glow_b_fs =
    "#version 330 core\n"
    "uniform sampler2DMS u_src; uniform int u_S;\n"
    "out vec4 o;\n"
    "void main() {\n"   /* a quarter-size picture of the light: the mean of a 4 x 4 block's samples */
    "  ivec2 p = ivec2(gl_FragCoord.xy) * 4; vec3 a = vec3(0.0);\n"
    "  for (int j = 0; j < 4; j += 1) for (int i = 0; i < 4; i += 1) a += texelFetch(u_src, p + ivec2(i, j), 0).rgb;\n"
    "  o = vec4(a / 16.0, 1.0);\n"
    "}\n";
static const char *k_glow_blur_fs =
    "#version 330 core\n"
    "uniform sampler2D u_src; uniform vec2 u_dir, u_sz;\n"
    "out vec4 o;\n"
    "void main() {\n"   /* a bell 15 taps wide, sigma 4 (in quarter-size pixels) */
    "  vec2 uv = gl_FragCoord.xy / u_sz; vec3 a = vec3(0.0); float ws = 0.0;\n"
    "  for (int k = -7; k <= 7; k++) { float w = exp(-float(k * k) / 32.0); a += texture(u_src, uv + u_dir * float(k) / u_sz).rgb * w; ws += w; }\n"
    "  o = vec4(a / ws, 1.0);\n"
    "}\n";
static const char *k_glow_apply_fs =
    "#version 330 core\n"
    "uniform sampler2D u_pic, u_full, u_glow; uniform float u_k; uniform vec2 u_gsz;\n"
    "layout(location=0) out vec4 o; layout(location=1) out vec4 o_full;\n"
    "void main() {\n"
    "  ivec2 p = ivec2(gl_FragCoord.xy);\n"
    "  vec4 t = texelFetch(u_pic, p, 0);\n"
    "  ivec4 b = ivec4(t * 255.0 + 0.5);\n"
    "  int v = b.r | (b.g << 8);\n"
    "  vec3 c = texelFetch(u_full, p, 0).rgb;\n"
    "  if ((v & 0x8000) == 0) { o = t; o_full = vec4(c, 1.0); return; }\n"   /* (no 3D here: left as it is) */
    "  vec3 g = texture(u_glow, (vec2(p) + 0.5) / u_gsz).rgb * u_k;\n"
    "  c = 1.0 - (1.0 - c) * (1.0 - min(g, vec3(1.0)));\n"   /* (screen blend: bright areas don't burn out to white) */
    "  o_full = vec4(c, 1.0);\n"
    "  ivec3 q = clamp(ivec3(c * 31.0 + 0.5), 0, 31);\n"
    "  int w = q.r | (q.g << 5) | (q.b << 10) | 0x8000;\n"
    "  o = vec4(float(w & 255) / 255.0, float(w >> 8) / 255.0, t.b, t.a);\n"
    "}\n";
/* What fills a good part of the picture isn't a small light, however many small pieces it is made of (the sand of Skeldritch's
 * arena: its glow washed out the boulders and the catapults on it). The see-through polygons' areas on the screen, added up by texture */
static struct { u32 tex, pal; float area; } g_wide[256];
static int wide_at(const Poly *p) {
    u32 h = (p->tex * 2654435761u ^ p->pltt * 40503u) >> 24;
    for (int k = 0; k < 256; k++, h = (h + 1) & 255) if (!g_wide[h].area || (g_wide[h].tex == p->tex && g_wide[h].pal == p->pltt)) return (int)h;
    return -1;
}
static void wide_find(const Poly *const *order, int n) {
    memset(g_wide, 0, sizeof g_wide);
    for (int i = 0; i < n; i++) {
        const Poly *p = order[i]; int fmt = (p->tex >> 26) & 7, alpha = (p->attr >> 16) & 31;
        if (fmt != 1 && fmt != 6 && (alpha == 31 || !alpha)) continue;
        float a = 0; for (int k = 0; k < p->nv; k++) { const Vtx *v = &p->v[k], *w = &p->v[(k + 1) % p->nv]; a += v->sx * w->sy - w->sx * v->sy; }
        int h = wide_at(p); if (h >= 0) { g_wide[h].tex = p->tex; g_wide[h].pal = p->pltt; g_wide[h].area += fabsf(a) * 0.5f + 1e-3f; }
    }
}
static int wide(const Poly *p) { int h = wide_at(p); return h >= 0 && g_wide[h].area > 10000; }
static int glow_ready(void) {
    if (g_gok == 0) return 0;
    if (g_gok < 0) {
        g_gprog_b = link(k_post_vs, k_glow_b_fs); g_gprog_blur = link(k_post_vs, k_glow_blur_fs); g_gprog_apply = link(k_post_vs, k_glow_apply_fs);
        if (!g_gprog_b || !g_gprog_blur || !g_gprog_apply) { fprintf(stderr, "[gl3d] the glow's shaders didn't compile: no glow\n"); g_gok = 0; return 0; }
        GB.src = qGetUniformLocation(g_gprog_b, "u_src"); GB.S = qGetUniformLocation(g_gprog_b, "u_S");
        GL_.src = qGetUniformLocation(g_gprog_blur, "u_src"); GL_.dir = qGetUniformLocation(g_gprog_blur, "u_dir"); GL_.sz = qGetUniformLocation(g_gprog_blur, "u_sz");
        GA.pic = qGetUniformLocation(g_gprog_apply, "u_pic"); GA.full = qGetUniformLocation(g_gprog_apply, "u_full"); GA.glow = qGetUniformLocation(g_gprog_apply, "u_glow");
        GA.k = qGetUniformLocation(g_gprog_apply, "u_k"); GA.gsz = qGetUniformLocation(g_gprog_apply, "u_gsz");
        g_gok = 1;
    }
    if (g_gw != g_tw || g_gh != g_th) {   /* the picture between (full size) and two quarter-size ones */
        if (g_gfbo[0]) { qDeleteFramebuffers(3, g_gfbo); qDeleteTextures(3, g_gtex); qDeleteTextures(1, &g_gfull); }
        qGenFramebuffers(3, g_gfbo); qGenTextures(3, g_gtex);
        for (int i = 0; i < 3; i++) {
            int w = i ? (g_tw + 3) / 4 : g_tw, h = i ? (g_th + 3) / 4 : g_th;
            qBindTexture(GL_TEXTURE_2D, g_gtex[i]);
            qTexImage2D(GL_TEXTURE_2D, 0, i ? GL_RGBA16F : GL_RGBA8, w, h, 0, GL_RGBA, i ? GL_FLOAT : GL_UNSIGNED_BYTE, NULL);
            qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, i ? GL_LINEAR : GL_NEAREST);
            qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, i ? GL_LINEAR : GL_NEAREST);
            qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
            qBindFramebuffer(GL_FRAMEBUFFER, g_gfbo[i]);
            qFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_gtex[i], 0);
            GLenum b0 = GL_COLOR_ATTACHMENT0; qDrawBuffers(1, &b0);
            if (!i) { qGenTextures(1, &g_gfull); full_target(g_gfull, w, h); }
            if (qCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { fprintf(stderr, "[gl3d] no glow buffers on this card: no glow\n"); g_gok = 0; return 0; }
        }
        g_gw = g_tw; g_gh = g_th;
    }
    return 1;
}
/* ---------------------------------------------------------------- focus in cutscenes
 * An enhancement (Settings > Display > Cutscene focus, Off by default; the graphics card only): in the game's own
 * letterboxed scenes (single.c says when: g_cine_now) what is far nearer or farther than the point the scene looks at
 * is softly blurred, as a film camera's focus does; play itself is never blurred. The focus is the depth at the middle
 * of the nearest thing over the middle of the picture (who the scene looks at); the blur grows with the distance
 * in depth from it. Done after the picture is finished (and after the glow): the picture is shrunk to a quarter and
 * blurred (the glow's own blur), then mixed back by each pixel's distance from the focus, and packed again as the
 * rest of the port reads it. Phantom Tracks has the same idea (cinema bars and depth of field); our widescreen
 * cutscenes already have the game's bars across the width (2.37:1), so only the focus is added. */
int g_dof, g_cine_now;
static GLuint g_dfbo, g_dtex, g_dprog_down, g_dprog_apply;
static int g_dw, g_dh, g_dok = -1;
static struct { GLint pic; } DD;
static struct { GLint pic, blur, z, focus, k, gsz; } DA;
static const char *k_dof_down_fs =
    "#version 330 core\n"
    "uniform sampler2D u_pic;\n"
    "out vec4 o;\n"
    "vec3 dec(vec4 t) { ivec4 b = ivec4(t * 255.0 + 0.5); int v = b.r | (b.g << 8); return vec3(v & 31, (v >> 5) & 31, (v >> 10) & 31) / 31.0; }\n"
    "void main() {\n"   /* a quarter-size picture: the mean of a 4 x 4 block */
    "  ivec2 p = ivec2(gl_FragCoord.xy) * 4; vec3 a = vec3(0.0);\n"
    "  for (int j = 0; j < 4; j++) for (int i = 0; i < 4; i++) a += dec(texelFetch(u_pic, p + ivec2(i, j), 0));\n"
    "  o = vec4(a / 16.0, 1.0);\n"
    "}\n";
static const char *k_dof_apply_fs =
    "#version 330 core\n"
    "uniform sampler2D u_pic, u_blur; uniform sampler2DMS u_z; uniform ivec2 u_focus; uniform float u_k; uniform vec2 u_gsz;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  ivec2 p = ivec2(gl_FragCoord.xy);\n"
    "  vec4 t = texelFetch(u_pic, p, 0);\n"
    "  ivec4 b = ivec4(t * 255.0 + 0.5);\n"
    "  int v = b.r | (b.g << 8);\n"
    "  if ((v & 0x8000) == 0) { o = t; return; }\n"
    "  vec3 c = vec3(v & 31, (v >> 5) & 31, (v >> 10) & 31) / 31.0;\n"
    "  float z = texelFetch(u_z, p, 0).r, fz = 1.0;\n"
    /* the focus: the nearest thing on a 5 x 5 grid over the middle of the picture (the sky and what the scene's
     * clear depth leaves are skipped): whoever the scene is looking at is usually the nearest thing there */
    "  for (int j = 0; j < 5; j++) for (int i = 0; i < 5; i++) {\n"
    "    ivec2 q = ivec2(u_gsz * vec2(0.25 + 0.125 * float(i), 0.20 + 0.14 * float(j)));\n"
    "    float d = texelFetch(u_z, q, 0).r; if (d < 0.999 && d < fz) fz = d;\n"
    "  }\n"
    "  if (fz >= 1.0) fz = texelFetch(u_z, u_focus, 0).r;\n"
    "  float coc = clamp((abs(z - fz) - 0.002) * u_k, 0.0, 1.0);\n"
    "  vec3 bl = texture(u_blur, (vec2(p) + 0.5) / u_gsz).rgb;\n"
    "  c = mix(c, bl, coc);\n"
    "  ivec3 q = clamp(ivec3(c * 31.0 + 0.5), 0, 31);\n"
    "  int w = q.r | (q.g << 5) | (q.b << 10) | 0x8000;\n"
    "  o = vec4(float(w & 255) / 255.0, float(w >> 8) / 255.0, t.b, t.a);\n"
    "}\n";
static int glow_ready(void);
static int dof_ready(void) {
    if (g_dok == 0 || !glow_ready()) return 0;   /* (the glow's quarter-size buffers and blur are shared) */
    if (g_dok < 0) {
        g_dprog_down = link(k_post_vs, k_dof_down_fs); g_dprog_apply = link(k_post_vs, k_dof_apply_fs);
        if (!g_dprog_down || !g_dprog_apply) { fprintf(stderr, "[gl3d] the focus's shaders didn't compile: no cutscene focus\n"); g_dok = 0; return 0; }
        DD.pic = qGetUniformLocation(g_dprog_down, "u_pic");
        DA.pic = qGetUniformLocation(g_dprog_apply, "u_pic"); DA.blur = qGetUniformLocation(g_dprog_apply, "u_blur");
        DA.z = qGetUniformLocation(g_dprog_apply, "u_z"); DA.focus = qGetUniformLocation(g_dprog_apply, "u_focus");
        DA.k = qGetUniformLocation(g_dprog_apply, "u_k"); DA.gsz = qGetUniformLocation(g_dprog_apply, "u_gsz");
        g_dok = 1;
    }
    if (g_dw != g_tw || g_dh != g_th) {   /* the finished picture, kept for the mix */
        if (g_dfbo) { qDeleteFramebuffers(1, &g_dfbo); qDeleteTextures(1, &g_dtex); }
        qGenFramebuffers(1, &g_dfbo); qGenTextures(1, &g_dtex);
        qBindTexture(GL_TEXTURE_2D, g_dtex);
        qTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, g_tw, g_th, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        qBindFramebuffer(GL_FRAMEBUFFER, g_dfbo);
        qFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_dtex, 0);
        GLenum b0 = GL_COLOR_ATTACHMENT0; qDrawBuffers(1, &b0);
        if (qCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { fprintf(stderr, "[gl3d] no focus buffer on this card: no cutscene focus\n"); g_dok = 0; return 0; }
        g_dw = g_tw; g_dh = g_th;
    }
    return 1;
}
static void dof_pass(GLuint dst, int PW, int PH, int S) {
    int qw = (PW + 3) / 4, qh = (PH + 3) / 4;
    qBindVertexArray(g_vao);
    qBindFramebuffer(GL_FRAMEBUFFER, g_gfbo[1]); qViewport(0, 0, qw, qh);   /* a quarter the size */
    qUseProgram(g_dprog_down);
    qActiveTexture(GL_TEXTURE0); qBindTexture(GL_TEXTURE_2D, g_dtex); qUniform1i(DD.pic, 0);
    qDrawArrays(GL_TRIANGLES, 0, 3);
    qUseProgram(g_gprog_blur);   /* blurred, across then down (the glow's bell, a little narrower) */
    qUniform1i(GL_.src, 0); qUniform2f(GL_.sz, (float)qw, (float)qh);
    float k = (float)S / 4.0f; if (k < 0.5f) k = 0.5f;
    qBindFramebuffer(GL_FRAMEBUFFER, g_gfbo[2]); qBindTexture(GL_TEXTURE_2D, g_gtex[1]); qUniform2f(GL_.dir, k, 0.0f); qDrawArrays(GL_TRIANGLES, 0, 3);
    qBindFramebuffer(GL_FRAMEBUFFER, g_gfbo[1]); qBindTexture(GL_TEXTURE_2D, g_gtex[2]); qUniform2f(GL_.dir, 0.0f, k); qDrawArrays(GL_TRIANGLES, 0, 3);
    qBindFramebuffer(GL_FRAMEBUFFER, dst); qViewport(0, 0, PW, PH);   /* mixed by the distance from the focus */
    qUseProgram(g_dprog_apply);
    qActiveTexture(GL_TEXTURE0); qBindTexture(GL_TEXTURE_2D, g_dtex);
    qActiveTexture(GL_TEXTURE1); qBindTexture(GL_TEXTURE_2D, g_gtex[1]);
    qActiveTexture(GL_TEXTURE2); qBindTexture(GL_TEXTURE_2D_MULTISAMPLE, g_tz);
    qActiveTexture(GL_TEXTURE0);
    static float kk = -1; if (kk < 0) { const char *e = getenv("PH_DOFK"); kk = e ? (float)atof(e) : 40.0f; }
    qUniform1i(DA.pic, 0); qUniform1i(DA.blur, 1); qUniform1i(DA.z, 2);
    qUniform2i(DA.focus, PW / 2, PH * 45 / 100);   /* (GL rows start at the bottom: 55% down the picture) */
    qUniform1f(DA.k, kk); qUniform2f(DA.gsz, (float)qw * 4.0f, (float)qh * 4.0f);
    qDrawArrays(GL_TRIANGLES, 0, 3);
}
static void glow_pass(GLuint dst, int PW, int PH, int S) {
    int qw = (PW + 3) / 4, qh = (PH + 3) / 4;
    qBindVertexArray(g_vao);
    /* the light, a quarter the size */
    qBindFramebuffer(GL_FRAMEBUFFER, g_gfbo[1]); qViewport(0, 0, qw, qh);
    qUseProgram(g_gprog_b);
    qActiveTexture(GL_TEXTURE0); qBindTexture(GL_TEXTURE_2D_MULTISAMPLE, g_t2);
    qUniform1i(GB.src, 0); qUniform1i(GB.S, S);
    qDrawArrays(GL_TRIANGLES, 0, 3);
    /* blurred: across, then down (the bell's width grows with the 3D's scale, so it covers the same part of the picture) */
    qUseProgram(g_gprog_blur);
    qUniform1i(GL_.src, 0); qUniform2f(GL_.sz, (float)qw, (float)qh);
    float st = (float)S / 3.0f; if (st < 0.5f) st = 0.5f;
    for (int pass = 0; pass < 2; pass++) {
        float k = pass ? st * 0.45f : st;   /* (a wide bell, then a narrow one over it: a soft core and a long tail) */
        qBindFramebuffer(GL_FRAMEBUFFER, g_gfbo[2]); qBindTexture(GL_TEXTURE_2D, g_gtex[1]);
        qUniform2f(GL_.dir, k, 0.0f); qDrawArrays(GL_TRIANGLES, 0, 3);
        qBindFramebuffer(GL_FRAMEBUFFER, g_gfbo[1]); qBindTexture(GL_TEXTURE_2D, g_gtex[2]);
        qUniform2f(GL_.dir, 0.0f, k); qDrawArrays(GL_TRIANGLES, 0, 3);
    }
    /* added onto the picture */
    qBindFramebuffer(GL_FRAMEBUFFER, dst); qViewport(0, 0, PW, PH);
    qUseProgram(g_gprog_apply);
    qActiveTexture(GL_TEXTURE0); qBindTexture(GL_TEXTURE_2D, g_gtex[0]);
    qActiveTexture(GL_TEXTURE1); qBindTexture(GL_TEXTURE_2D, g_gtex[1]);
    qActiveTexture(GL_TEXTURE2); qBindTexture(GL_TEXTURE_2D, g_gfull);
    qActiveTexture(GL_TEXTURE0);
    static float ks = -1, kg = -1;
    if (ks < 0) { const char *e = getenv("PH_GLOWK"); ks = e ? (float)atof(e) : 1.0f; kg = ks * 1.8f; }
    qUniform1i(GA.pic, 0); qUniform1i(GA.glow, 1); qUniform1i(GA.full, 2); qUniform1f(GA.k, g_glow >= 2 ? kg : ks); qUniform2f(GA.gsz, (float)qw * 4.0f, (float)qh * 4.0f);
    qDrawArrays(GL_TRIANGLES, 0, 3);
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
static int g_raya_ok, g_strect[4], g_corta;
static void picture(const Poly *p, CTex *t, int fmt) {   /* the picture the next polygon is drawn with */
    if (GS.tex != t->id) { GS.tex = t->id; qBindTexture(GL_TEXTURE_2D, t->id); }
    u2(K_TSIZE, U.tsize, 8 << ((p->tex >> 20) & 7), 8 << ((p->tex >> 23) & 7));
    u2(K_RSIZE, U.rsize, t->big ? t->w : 0, t->big ? t->h : 0);
    u1(K_WRAP, U.wrap, (int)((p->tex >> 16) & 15));
    u1(K_SMOOTH, U.smooth, g_tex_filter != TF_OFF && !g_compare_ds);
    u1(K_HARD, U.hard, fmt != 1 && fmt != 6);
    u1(K_FILT, U.filt, t->big); samp_set(t->big, p->tex);
    {   const TexRepl *r = t->big && p->repl && p->repl->base ? p->repl : NULL; static const TexRepl *last;
        if (r && (last != r || GS.u[K_TINT][0] != 1)) { last = r; qUniform4fv(U.tm, 3, r->tint); }
        u1(K_TINT, U.tint, r != NULL); }
    if ((g_tex_filter != TF_OFF && !g_compare_ds) || t->big) {   /* the texels this polygon covers, if within one tile */
        int s0 = p->v[0].s, s1 = s0, t0 = p->v[0].t, t1 = t0;
        for (int k = 1; k < p->nv; k++) { int a = p->v[k].s, b = p->v[k].t; if (a < s0) s0 = a; if (a > s1) s1 = a; if (b < t0) t0 = b; if (b > t1) t1 = b; }
        int TW = (8 << ((p->tex >> 20) & 7)) * 16, TH = (8 << ((p->tex >> 23) & 7)) * 16;
        #define FDIV(a, b) ((a) >= 0 ? (a) / (b) : -((-(a) + (b) - 1) / (b)))
        int one = FDIV(s0, TW) == FDIV(s1 - 1, TW) && FDIV(t0, TH) == FDIV(t1 - 1, TH) && s1 > s0 && t1 > t0;
        /* (a sky repeats sideways, not upwards: its top row took the colour of its bottom one, a thin line round the top of the sky) */
        int row = !one && t->big && p->repl && p->repl->mat == MAT_SKY && (p->tex >> 16 & 1) && t1 > t0 && FDIV(t0, TH) == FDIV(t1 - 1, TH);
        #undef FDIV
        if (row) { s0 = 0; s1 = TW; }
        if (one || row) { g_strect[0] = s0; g_strect[1] = t0; g_strect[2] = s1; g_strect[3] = t1; qUniform4i(U.strect, s0, t0, s1, t1); }   /* (as the polygon's coordinates: wrapped after clamping) */
        else { g_strect[2] = -1; g_strect[0] = 0; qUniform4i(U.strect, 0, 0, -1, -1); }
        /* one line of texels stretched over all of it (the top of the sky at the end, on the picture's border): that line
         * alone, as the DS draws it; it was mixed with the one beside it, there the picture's opposite side */
        static float rx = 0, ry = 0; float nx = !row && s0 == s1 ? (float)((s0 & ~15) + 8 - s0) : 0, ny = t0 == t1 ? (float)((t0 & ~15) + 8 - t0) : 0;
        if (!g_raya_ok || nx != rx || ny != ry) { rx = nx; ry = ny; g_raya_ok = 1; qUniform2f(U.raya, rx, ry); }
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
static Tile *g_tile; static int g_tilecap, *g_sidehash, *g_sidenext, g_sidecap;
static float *g_jvtx; static int g_jcap, g_njvtx;
static float dot3(const float *a, const float *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static int seam_tile(const Poly *p, const GlFrame *f) {   /* a solid polygon with a picture that repeats both ways */
    int fmt = p->tex >> 26 & 7;
    return (p->attr >> 16 & 31) == 31 && !(p->attr >> 4 & 3) && !(p->attr >> 14 & 1) && fmt && fmt != 1 && fmt != 6 && (f->disp3d & 1) && (p->tex >> 16 & 3) == 3
        && p->repl && p->repl->terrain && !p->repl->base && p->repl->rgba && (p->nin == 3 || p->nin == 4)
        && (p->repl->mat == MAT_NONE || p->repl->mat == MAT_INSIDE) && persp(p);
}
static int seam_fold(int c, int n, int mir) { int m = mir ? 2 * n : n; c %= m; if (c < 0) c += m; if (mir && c > n) c = 2 * n - c; return c; }
static int seam_same(const Poly *a, const Vtx *u, const Poly *b, const Vtx *v) {   /* the same place of the same picture */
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
    u64 h = f->hash(p) * 0x9E3779B97F4A7C15ull ^ f->hash(q); const float *z[4] = {a[0], a[1], b[0], b[1]}; const Poly *w[4] = {p, p, q, q};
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
    float m[12], eye[3]; cam_world(&g_scene_cam[f->slot], m, eye);
    int nt = 0; memset(g_sidehash, -1, 4096 * sizeof *g_sidehash);
    for (int i = 0; i < n; i++) {
        const Poly *p = order[i]; g_seamof[i] = -1; g_seamcut[i] = 0;
        if (g_bendof[i] >= 0 || !seam_tile(p, f)) continue;
        Tile *t = &g_tile[nt]; t->i = i; t->nv = p->nin; float a[3], b[3];
        for (int k = 0; k < t->nv; k++) { const Vtx *v = &p->in[k]; for (int j = 0; j < 3; j++) t->w[k][j] = (m[j * 4] * v->x + m[j * 4 + 1] * v->y + m[j * 4 + 2] * v->w) / 4096.0f + m[j * 4 + 3]; }
        for (int j = 0; j < 3; j++) { a[j] = t->w[1][j] - t->w[0][j]; b[j] = t->w[2][j] - t->w[0][j]; }
        cross3(a, b, t->n); if (unit3(t->n) < 1e-5f || fabsf(t->n[1]) < 0.5f) continue;   /* (the walls are carved: lines that would fray) */
        nt++;
    }
    for (int x = 0; x < nt; x++) for (int k = 0; k < g_tile[x].nv; k++) {   /* its sides, each against those before it */
        const Tile *T = &g_tile[x]; const Poly *p = order[T->i]; const Vtx *a = &p->in[k], *b = &p->in[(k + 1) % T->nv];
        u32 h = side_key(a, b) & 4095; int me = x * 4 + k;
        for (int o = g_sidehash[h]; o >= 0; o = g_sidenext[o]) {
            const Tile *O = &g_tile[o >> 2]; const Poly *q = order[O->i]; int ko = o & 3; const Vtx *c = &q->in[ko], *d = &q->in[(ko + 1) % O->nv];
            int back = vnear(a, d) && vnear(b, c); if (!back && !(vnear(a, c) && vnear(b, d))) continue;
            if (p->wbuffer != q->wbuffer || fabsf(dot3(T->n, O->n)) < 0.9f) continue;
            if (p->repl == q->repl && !((p->tex ^ q->tex) & 0x3FF0000u) && seam_same(p, a, q, back ? d : c) && seam_same(p, b, q, back ? c : d)) {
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
            bound = 1; qUniform4i(U.rect2, g_strect[0], g_strect[1], g_strect[2], g_strect[3]); qUniform2f(U.lado, (float)(8 << (p->tex >> 20 & 7)), (float)(8 << (p->tex >> 23 & 7)));
            qActiveTexture(GL_TEXTURE0 + 10); qBindTexture(GL_TEXTURE_2D, own->id); qBindSampler(10, g_samp[(p->tex >> 18 & 1) + 1][(p->tex >> 19 & 1) + 1]); qActiveTexture(GL_TEXTURE0);
            qBindVertexArray(g_jvao); s_smask(0); s_dmask(0); s_cmask(15, 0); s_dfunc(GL_LEQUAL); s_sfunc(GL_ALWAYS, 0, 0x7F);
            s_blend(1); s_beq(GL_FUNC_ADD); s_bfunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
        }
        picture(q, t, fmt); u1(K_FMT, U.fmt, q->tex >> 26 & 7);
        qUniform2f(U.junta, log2f(2.0f * t->w / (8 << (q->tex >> 20 & 7))), log2f(2.0f * own->w / (8 << (p->tex >> 20 & 7))));
        qUniform4fv(U.borde, 1, g_seam[k].to);
        u1(K_PASS, U.pass, D_SEAM); g_draws++;
        qDrawArrays(GL_TRIANGLE_FAN, g_seam[k].first, p->nv);
    }
    if (bound) { qBindVertexArray(g_vao); s_cmask(15, 15); s_blend(0); }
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
    if (f->slot < 2) { if (g_game_ph || !scene_cam_read(&g_scene_cam[f->slot])) g_scene_cam[f->slot].ok = 0; }
    g_pictures++;
    hd_collect();
    story_pictures(order, n, f);
    tinted(order, n, f);
    GS.tex = 0xFFFFFFFFu;   /* (an upload above may have bound another texture) */

    /* the vertices */
    if (n > g_firstcap) {
        g_firstcap = 0; free(g_first); free(g_count); free(g_bendof); size_t c = (size_t)(n + 1024) * sizeof(int);
        g_first = malloc(c); g_count = malloc(c); g_bendof = malloc(c); if (!g_first || !g_count || !g_bendof) goto out_fail;
        g_firstcap = n + 1024;
    }
    round_find(order, n, f);
    round_volumes(order, n, f);
    int nvtx = 0;
    for (int i = 0; i < n; i++) {
        int c = 0; for (int b = g_bendof[i]; b >= 0; b = g_bend[b].next) c += RV;
        g_first[i] = nvtx; nvtx += g_count[i] = c ? c : order[i]->nv;
    }
    if (nvtx * VTXF > g_vtxcap) { free(g_vtx); g_vtxcap = nvtx * VTXF + VTXF * 1024; g_vtx = malloc((size_t)g_vtxcap * 4); if (!g_vtx) { g_vtxcap = 0; goto out_fail; } }
    float *q = g_vtx;
    shade_low(f);
    for (int i = 0; i < n; i++) {
        if (g_bendof[i] >= 0) { for (int b = g_bendof[i]; b >= 0; b = g_bend[b].next) q = round_put(&g_bend[b], order[i], g_scene_cam[f->slot].p, q); continue; }
        Vtx vl[4]; const Vtx *vs = order[i]->v;
        if (f->ext > 0 && velo(order[i], f->ext, vl)) vs = vl;
        for (int k = 0; k < order[i]->nv; k++) {
            const Vtx *v = &vs[k];
            *q++ = v->sx; *q++ = v->sy; *q++ = v->sz; *q++ = (float)v->w;
            *q++ = (float)v->r; *q++ = (float)v->g; *q++ = (float)v->b; *q++ = (float)v->s; *q++ = (float)v->t;
            *q++ = (float)v->x / 4096.0f; *q++ = (float)v->y / 4096.0f; *q++ = (float)v->w / 4096.0f;
        }
    }
    { static int dbg = -1; if (dbg < 0) dbg = getenv("PH_MODLOG") != NULL; if (dbg && g_pictures % 60 == 0) { int k = 0; for (int i = 0; i < g_nbend; i++) k += g_bend[i].back; fprintf(stderr, "[modelos] %d of %d polygons rounded, %d added\n", g_nbend - k, n, k); } }
    int seams = seam_find(order, n, f);
    qBindVertexArray(g_vao);
    qBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    qBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)nvtx * VTXF * 4, g_vtx, GL_STREAM_DRAW);
    int sun = !g_compare_ds && f->ext <= 96 && g_sun_shadows && (g_game_ph || (g_sun_game && !dark_room(order, n, f))) && sun_pass(order, n, f);
    { static int ge = -2; if (ge == -2) { const char *e = getenv("PH_GLOW"); ge = e ? atoi(e) : -1; if (ge >= 0) g_glow = ge; } }   /* (tests) */
    int glow = !g_compare_ds && g_glow > 0 && glow_ready();

    if (glow) wide_find(order, n);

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
    qUniform2f(U.size, (float)W, 192.0f);
    qUniform1i(U.disp, (int)disp);
    qUniform1i(U.ms, g_ns);
    qUniform1i(U.aref, f->regs[0x340 - 0x300] & 31);
    qUniform1i(U.S, S);
    qUniform1i(U.tex, 0);
    { GLint toon[32]; for (int i = 0; i < 32; i++) toon[i] = reg16(f, 0x380 + i * 2); qUniform1iv(U.toon, 32, toon); }
    qUniform1i(U.light, 0);
    qUniform1f(U.glowlo, 0.42f);
    /* the effects worked out in the world (water, meadows, light): only with the game's camera known */
    int fx = 0, lit = 0, wbuf = 0; float rim[2] = {0, 0};
    if (!g_compare_ds && !g_game_ph && g_scene_cam[f->slot].ok) {
        lit = g_new_light != 0 && f->ext <= 96;   /* (a half of a tall view: each would be lit by itself, with a step where they meet) */
        fx = (g_living && fx_ready() ? 1 : 0) | (lit && sun ? 2 : 0); if ((fx & 1) && g_fxtex[2]) fx |= 4;
        float m[12], eye[3], L[3] = {-0.66f, 1.0f, 0.38f}, l = sqrtf(L[0] * L[0] + L[1] * L[1] + L[2] * L[2]);
        for (int i = 0; i < 3; i++) L[i] /= l;
        cam_world(&g_scene_cam[f->slot], m, eye);
        qUseProgram(g_prog);
        qUniform4fv(U.wm, 3, m); qUniform3fv(U.eye, 1, eye); qUniform3fv(U.sunw, 1, L); qUniform1f(U.time, (float)fmod(g_scene_cam[f->slot].t, 4096.0)); qUniform1i(U.out, g_scene_cam[f->slot].outdoors);
        const float *c = g_scene_cam[f->slot].c; float vx = L[0] * c[0] + L[1] * c[3] + L[2] * c[6], vy = L[0] * c[1] + L[1] * c[4] + L[2] * c[7], vl = sqrtf(vx * vx + vy * vy);
        if (vl > 0.05f) { rim[0] = vx / vl; rim[1] = -vy / vl; }
        {   float uv[2][3] = {{0}}, mc[4] = {0}; const Poly *sea = fx & 1 ? sea_find(order, n, m, uv, mc) : NULL; CTex *st = NULL;
            if (sea) { qActiveTexture(GL_TEXTURE0); st = texture(sea, f); }
            if (st && st->big) { qActiveTexture(GL_TEXTURE0 + 9); qBindTexture(GL_TEXTURE_2D, st->id); qBindSampler(9, g_samp[(sea->tex >> 18 & 1) + 1][(sea->tex >> 19 & 1) + 1]); }
            else mc[3] = 0;
            qUniform3fv(U.maru, 1, uv[0]); qUniform3fv(U.marv, 1, uv[1]); qUniform4fv(U.marc, 1, mc); }
        if (fx & 1) { qActiveTexture(GL_TEXTURE6); qBindTexture(GL_TEXTURE_2D, g_fxtex[0]); qActiveTexture(GL_TEXTURE7); qBindTexture(GL_TEXTURE_2D, g_fxtex[1]); qActiveTexture(GL_TEXTURE0 + 8); qBindTexture(GL_TEXTURE_2D, g_fxtex[2]); }
    }
    qUniform1i(U.propia, 10); qUniform1i(U.mar, 9); qUniform1i(U.suelo, 8); qUniform1i(U.agua, 6); qUniform1i(U.brotes, 7); qUniform1i(U.fx, 0);
    if (sun) {   /* the shadow map, and how dark a shadow is */
        static float dark = -1, bias = -1;
        if (dark < 0) { const char *e = getenv("PH_SUNDARK"); dark = e ? (float)atof(e) : g_game_ph ? 0.55f : 0.64f; e = getenv("PH_SUNBIAS"); bias = e ? (float)atof(e) : g_game_ph ? 0.002f : 0.00025f; }
        qActiveTexture(GL_TEXTURE5); qBindTexture(GL_TEXTURE_2D, g_stex);
        qUniform1i(U.smap, 5); qUniform4fv(U.lm, 3, g_lm); qUniform1f(U.sdark, dark); qUniform1f(U.stex, 1.0f / SMAP); qUniform1f(U.sbias, bias);
        qUniform1f(U.sreach, g_sun_game ? g_sun_reach : g_sun_reach_own);
    }
    qActiveTexture(GL_TEXTURE0);
    qEnable(GL_DEPTH_TEST); qEnable(GL_STENCIL_TEST);
    g_prev_mask = 0;
    gs_reset(); g_raya_ok = 0; g_corta = 0; qUniform1i(U.corta, 0);
    qUniform1i(U.sun, 0);
    for (int i = 0; i < n; i++) {
        const Poly *p = order[i];
        int alpha = (p->attr >> 16) & 31, mode = (p->attr >> 4) & 3, id = (p->attr >> 24) & 63;
        int fmt = (disp & 1) ? (p->tex >> 26) & 7 : 0;
        int wire = alpha == 0; if (wire) alpha = 31;
        int is_mask = mode == 3 && id == 0, is_shadow = mode == 3 && id != 0;
        if (sun && mode == 3) continue;   /* (the DS's round shadows: the sun's take their place) */
        /* (light and see-through things take no shadow: a glow, a beam or a haze is light itself, and what is behind a
         * see-through surface has had its own shadow already, so it was darkened twice. Playtest, the Tower: the glowing
         * light below the rim had the shadows of a pole and the rim across it. PH_SUNALL gives the old way) */
        { static int all = -1; if (all < 0) all = getenv("PH_SUNALL") != NULL;
          int see = alpha != 31 || fmt == 1 || fmt == 6;
          u1(K_SUN, U.sun, sun && persp(p) && (all || !see) ? (g_game_ph ? 1 : 2) : 0); }
        int mat = p->repl && persp(p) && p->repl->mat != MAT_INSIDE ? p->repl->mat : 0;
        u1(K_MAT, U.mat, mat); u1(K_FX, U.fx, persp(p) && mat != MAT_SKY ? fx : 0);
        if (p->wbuffer) wbuf = 1;
        int depth_eq = (p->attr >> 14) & 1;
        GLenum prim = wire ? GL_LINE_LOOP : GL_TRIANGLE_FAN;
        u1(K_MODE, U.mode, mode); u1(K_ALPHA, U.alpha, alpha); u1(K_ID, U.polyid, id);
        u1(K_WBUF, U.wbuf, p->wbuffer); u1(K_ZBIAS, U.zbias, depth_eq ? -0x200 : 0);
        u1(K_NOFOG, U.nofog, (p->attr >> 15) & 1 ? 0 : 1);
        s_dfunc(depth_eq ? GL_LEQUAL : GL_LESS);
        /* texture */
        CTex *t = NULL;
        if (fmt) { int up = g_uploads; t = texture(p, f); if (g_uploads != up) GS.tex = 0xFFFFFFFFu; }   /* (an upload binds) */
        if (fmt && !t) fmt = 0;
        u1(K_FMT, U.fmt, fmt);
        if (t) {
            picture(p, t, fmt);
            { int cut = seams && g_seamcut[i]; if (cut != g_corta) { g_corta = cut; qUniform1i(U.corta, cut); } }
        }
        /* the polygon's edges (edge marking), inside positive, in DS pixels */
        if ((disp & 0x30) && g_count[i] >= RV) {   /* (a rounded polygon isn't inside its straight sides: marked whole, the outline is where the picture behind it differs) */
            u1(K_NEDGE, U.nedge, 0); GS.yr_open = 0; qUniform2f(U.yr, 1e9f, -1e9f);
        } else if (disp & 0x30) {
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
            u1(K_NEDGE, U.nedge, ne);
            if (ne) qUniform3fv(U.edge, ne, e);
            GS.yr_open = 0; qUniform2f(U.yr, p->ymin, p->ymax);
        } else { u1(K_NEDGE, U.nedge, 0); if (!GS.yr_open) { GS.yr_open = 1; qUniform2f(U.yr, -1e9f, 1e9f); } }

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
        int tfmt = t ? fmt : 0;
        int can_opaque = alpha == 31;
        int can_trans = alpha < 31 || (tfmt && mode != 1 && (tfmt == 1 || tfmt == 6));
        if (can_opaque) {
            s_blend(0); s_dmask(1); s_smask(0x7F);
            if (is_shadow) s_sfunc(GL_EQUAL, 0x80 | id, 0x80); else s_sfunc(GL_ALWAYS, id, 0x7F);
            s_sop(GL_KEEP, GL_KEEP, GL_REPLACE);
            if (glow) s_gmask(1);   /* (a solid polygon in front puts out the glow behind it) */
            draw(p, i, D_OPAQUE, prim);
            if (glow) s_gmask(0);
            if (seams && t && g_seamof[i] >= 0) seam_draw(order, i, t, f, fmt);
        }
        if (can_trans) {
            int ref = is_shadow ? 0xC0 | id : 0x40 | id;
            int rim = can_opaque && t && t->rim && !is_shadow && !g_compare_ds;
            if (is_shadow) s_sfunc(GL_EQUAL, ref, 0x80); else s_sfunc(GL_NOTEQUAL, ref, 0x7F);
            s_smask(0); s_dmask(0);
            s_cmask(15, 0);
            if (disp & 8) {
                /* over something: c*(a+1)/32 + under*(31-a)/32; over nothing: c */
                s_blend(1); s_beq(GL_FUNC_ADD);
                s_bfunc(GL_DST_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
                draw(p, i, D_BLEND, prim);
                s_bfunc(GL_ONE_MINUS_DST_ALPHA, GL_ONE, GL_ONE, GL_ONE);
                draw(p, i, D_FILL, prim);
            } else {
                s_blend(0);
                draw(p, i, D_REPLACE, prim);
            }
            if ((disp & 0x20) && !g_compare_ds) {   /* the outlines are drawn at the end: note how much of one shows through this */
                s_cmask(0, 8); s_blend(1); s_beq(GL_MIN);
                draw(p, i, D_MARK, prim);
            }
            /* alpha = the larger, fog only if both fogged, then the depth and stencil */
            s_cmask(0, 11);   /* (alpha, fog flag, and the ID in the alpha channel) */
            s_blend(1); s_beq(GL_MAX);
            s_dmask((p->attr >> 11) & 1); s_smask(0x7F); s_sop(GL_KEEP, GL_KEEP, rim ? GL_KEEP : GL_REPLACE);
            if (glow) {   /* (its glow: the brighter of it and what glowed there, GL_MAX). Only small lights glow: a sky,
                           * a sea, a beam of light filling a doorway are see-through and bright too, and would wash the
                           * picture out: a polygon whose box on the screen is over 40 x 40 DS pixels (or 1,200 of area)
                           * gives none */
                float bx0 = 1e9f, bx1 = -1e9f;
                for (int k = 0; k < p->nv; k++) { if (p->v[k].sx < bx0) bx0 = p->v[k].sx; if (p->v[k].sx > bx1) bx1 = p->v[k].sx; }
                float bw = bx1 - bx0, bh = p->ymax - p->ymin;
                float on = (bw <= 40 && bh <= 40 && bw * bh <= 1200 && !wide(p)) ? 1.0f : 0.0f;
                if (!fmt && alpha > 27 && mode == 0 && p->v[0].r == 31 && p->v[0].g == 31 && p->v[0].b == 31) on = 0;   /* (Link's white silhouette in the dark isn't a light: its glow washed out his eyes) */
                if (on != GS.glowon) { GS.glowon = on; qUniform1f(U.glowon, on); }
                s_gmask(1);
            }
            draw(p, i, D_ATTR, prim);
            if (glow) s_gmask(0);
            s_beq(GL_FUNC_ADD); s_blend(0);
            s_cmask(15, 15);
        }
    }

    samp_set(0, 0);
    /* edge marking, fog, anti-aliasing: the finished picture */
    qDisable(GL_DEPTH_TEST); qDisable(GL_STENCIL_TEST); qDisable(GL_BLEND);
    qColorMask(1, 1, 1, 1);
    int slot = f->slot == 2 ? 2 : f->slot & 1;
    int ao = lit && ao_pass(f, PW, PH, S, wbuf);
    { static int de = -2; if (de == -2) { const char *e = getenv("PH_DOF"); de = e ? atoi(e) : -1; } if (de >= 0) { g_dof = de != 0; if (de == 2) g_cine_now = 1; } }   /* (tests; 2: as if a cutscene) */
    int dof = g_dof && g_cine_now && dof_ready();
    GLuint out1 = dof ? g_dfbo : g_ofbo[slot];   /* (with the focus: the finished picture goes to its buffer first, see dof_pass) */
    qBindFramebuffer(GL_FRAMEBUFFER, glow ? g_gfbo[0] : out1);   /* (with the glow: a picture between, see glow_pass) */
    qViewport(0, 0, PW, PH);
    qUseProgram(g_post);
    qActiveTexture(GL_TEXTURE0); qBindTexture(GL_TEXTURE_2D_MULTISAMPLE, g_t0);
    qActiveTexture(GL_TEXTURE1); qBindTexture(GL_TEXTURE_2D_MULTISAMPLE, g_t1);
    qActiveTexture(GL_TEXTURE2); qBindTexture(GL_TEXTURE_2D_MULTISAMPLE, g_tz);
    qActiveTexture(GL_TEXTURE0);
    qUniform1i(P.c0, 0); qUniform1i(P.c1, 1); qUniform1i(P.z, 2);
    qUniform1i(P.ao, 3); qUniform1i(P.aoon, ao);
    if (ao) {
        qActiveTexture(GL_TEXTURE3); qBindTexture(GL_TEXTURE_2D, g_aotex[1]); qActiveTexture(GL_TEXTURE0);
        qUniform1i(P.wb, wbuf); qUniform4f(P.lens, g_scene_cam[f->slot].p[0], g_scene_cam[f->slot].p[5], g_scene_cam[f->slot].p[10], g_scene_cam[f->slot].p[14]); qUniform2f(P.ldir, rim[0], rim[1]);
    }
    qUniform1i(P.ns, g_ns); qUniform1i(P.fino, !g_compare_ds); qUniform1i(P.S, S); qUniform1i(P.disp, (int)disp); qUniform1i(P.cid, cid);
    qUniform2i(P.dim, PW, PH);
    { float ec[24]; for (int i = 0; i < 8; i++) { u16 c = reg16(f, 0x330 + i * 2); ec[i * 3] = c & 31; ec[i * 3 + 1] = (c >> 5) & 31; ec[i * 3 + 2] = (c >> 10) & 31; }
      qUniform3fv(P.edgec, 8, ec); }
    { GLint d[32]; for (int i = 0; i < 32; i++) d[i] = f->regs[0x360 - 0x300 + i] & 0x7F; qUniform1iv(P.fogd, 32, d);
      u32 fc = reg32(f, 0x358); float c[4] = {fc & 31, (fc >> 5) & 31, (fc >> 10) & 31, (fc >> 16) & 31}; qUniform4fv(P.fogc, 1, c);
      qUniform1i(P.fogshift, (disp >> 8) & 15); qUniform1i(P.fogofs, reg16(f, 0x35C) & 0x7FFF); }
    qDrawArrays(GL_TRIANGLES, 0, 3);
    if (glow) glow_pass(out1, PW, PH, S);
    if (dof) dof_pass(g_ofbo[slot], PW, PH, S);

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
        GLenum err = (checks++ < 30 || checks % 120 == 0) ? qGetError() : GL_NO_ERROR;
        if (err != GL_NO_ERROR) { char why[64]; snprintf(why, sizeof why, "OpenGL error %04x", err); fail(why); }
    }
    qBindFramebuffer(GL_FRAMEBUFFER, 0);
    perf_add(PF_GL_READ, host_seconds() - t_read);
    {   static int on = -1, k; static long up, dr; if (on < 0) on = getenv("PH_HDPROF") != NULL;
        if (on) { up += g_uploads; dr += g_draws; if (++k == 50) { fprintf(stderr, "[gl3d] per frame: %ld draws, %.1f texture uploads, %d cached; filter %.1f ms for %d textures in 50 frames\n", dr / 50, up / 50.0, g_ncached, g_tf_ms, g_tf_n); k = 0; up = dr = 0; g_tf_ms = 0; g_tf_n = 0; } }
        g_uploads = g_draws = 0; }
    if (before && before != g_ctx) SDL_GL_MakeCurrent(bwin, before);
    return g_state == 1 ? (did_read ? 1 : 2) : 0;   /* 2: drawn, kept on the card only */
out_fail:
    if (before && before != g_ctx) SDL_GL_MakeCurrent(bwin, before);
    return 0;
}
/* A picture wider than the ones in memory have room for (448 DS pixels): a half of a tall view (single.c, "stitched"),
 * 683 across. It never leaves the card, and the software renderer must never be asked for it (its buffers end at 448
 * too): when it can't be drawn here there is none, and the DS-sized one is shown as before. Two of them make a
 * picture, so each needs only half the window's rows. */
int g_stack_rows;
int gl3d_render(const Poly *const *order, int n, const GlFrame *f) {
    if (f->ext <= 96) return gl3d_draw(order, n, f);
    GlFrame w = *f; int S = (g_stack_rows + 191) / 192 + 1;
    if (S < 2) S = 2;
    if (w.S > S) w.S = S;
    w.readback = 0;
    if (!gl3d_draw(order, n, &w)) g_opic[f->slot == 2 ? 2 : f->slot & 1].S = 0;
    return 2;
}
/* ================================================================ the window
 * See gpu3d_poly.h (glshow_*). Pictures are textures with row 0 at the top; the
 * window is addressed in pixels from its top-left corner. */
static int g_show;                 /* the window is drawn here */
static char g_show_err[160];
static GLuint g_qprog, g_cprog, g_svao;
static struct { GLint dst, screen, src, mode, alpha, color, tex; } Q;
static struct { GLint hd, full, lo, mk, bl, S, ov, ovon, wt, wton; } C;
static GLuint g_wttex; static u32 *g_wt; static int g_wton, g_wtnew, g_wtw;   /* how much of the 2D is laid over the 3D, where part of it is see-through (ui2d.c) */
enum { NSLOT = 8 };
static struct { GLuint id; int w, h; } g_st[NSLOT];
static int g_ow, g_oh;
static GLuint g_ctex, g_cfbo, g_lotex, g_mktex, g_bltex, g_ovtex;
static const u32 *g_ov, *g_ovlo; static const u8 *g_ovmk; static u64 g_ovframe = ~0ull; static int g_ovw, g_ovh, g_ovtw, g_ovth, g_ovlive; static u32 g_ovver = ~0u, g_ovup = ~0u;   /* g_ov: to send; g_ovlive: the card's copy is this 2D's */
static int g_cw_, g_ch_, g_low, g_cS; static u64 g_cframe = ~0ull;

static const char *k_quad_vs =
    "#version 330 core\n"
    "uniform vec4 u_dst, u_src; uniform vec2 u_screen;\n"
    "out vec2 v_uv;\n"
    "void main() {\n"
    "  vec2 c = vec2(gl_VertexID & 1, gl_VertexID >> 1);\n"
    "  vec2 p = u_dst.xy + c * u_dst.zw;\n"
    "  v_uv = u_src.xy + c * u_src.zw;\n"
    "  gl_Position = vec4(p.x / u_screen.x * 2.0 - 1.0, 1.0 - p.y / u_screen.y * 2.0, 0.0, 1.0);\n"
    "}\n";
static const char *k_quad_fs =
    "#version 330 core\n"
    "uniform sampler2D u_tex; uniform int u_mode; uniform float u_alpha; uniform vec4 u_color;\n"
    "in vec2 v_uv; out vec4 o;\n"
    "void main() {\n"
    "  if (u_mode == 3) { o = u_color; return; }\n"
    "  vec4 c = texture(u_tex, v_uv);\n"
    "  if (u_mode == 0) o = vec4(c.rgb, 1.0);\n"
    "  else if (u_mode == 1) o = vec4(c.rgb, c.a * u_alpha);\n"
    "  else o = c * u_alpha;\n"
    "}\n";
/* gpu2d.c hd_band, per pixel of the high-resolution picture: the 2D picture where
 * the 3D layer isn't on top, else the 3D colour, blended and brightened as the 2D
 * engine would (5-bit arithmetic, the same steps) */
static const char *k_comp_fs =
    "#version 330 core\n"
    "uniform sampler2D u_hd, u_full, u_lo, u_mk, u_bl, u_ov, u_wt; uniform int u_S, u_ovon, u_wton;\n"
    "out vec4 o;\n"
    "vec3 bright(vec3 c, int ev, bool up) { float k = float(min(ev, 16)) / 16.0; return up ? c + (31.0 - c) * k : c - c * k; }\n"
    "void main() {\n"
    "  ivec2 p = ivec2(gl_FragCoord.xy), q = p / u_S;\n"
    "  ivec4 mk = ivec4(texelFetch(u_mk, q, 0) * 255.0 + 0.5);\n"
    "  if (mk.r == 0 && u_ovon != 0) {\n"   /* the 2D filter: its picture over the 3D under this 2D (else the 2D as it was) */
    "    ivec4 t = ivec4(texelFetch(u_hd, p, 0) * 255.0 + 0.5); int h = t.r | (t.g << 8);\n"
    "    vec3 base = (h & 0x8000) != 0 ? texelFetch(u_full, p, 0).rgb : texelFetch(u_lo, q, 0).rgb;\n"
    "    vec4 v = texture(u_ov, (vec2(p) + 0.5) / vec2(textureSize(u_lo, 0) * u_S));\n"
    "    if (u_wton != 0) v.a *= texelFetch(u_wt, q, 0).r;\n"
    "    o = vec4(mix(base, v.rgb, v.a), 1.0); return;\n"
    "  }\n"
    "  if (mk.r == 0) { o = vec4(texelFetch(u_lo, q, 0).rgb, 1.0); return; }\n"
    "  ivec4 bl = ivec4(texelFetch(u_bl, q, 0) * 255.0 + 0.5);\n"
    "  int below = bl.r | (bl.g << 8);\n"
    "  vec3 b3 = vec3(float(below & 31), float((below >> 5) & 31), float((below >> 10) & 31));\n"
    "  ivec4 t = ivec4(texelFetch(u_hd, p, 0) * 255.0 + 0.5);\n"
    "  int h = t.r | (t.g << 8), a = t.b, k = mk.r;\n"
    "  vec3 c = texelFetch(u_full, p, 0).rgb * 31.0;\n"
    "  if ((h & 0x8000) == 0) c = b3;\n"
    "  else if (k == 2 || (k == 1 && a < 31 && a > 0)) { if (a < 31) c = (c * float(a + 1) + b3 * float(31 - a)) / 32.0; }\n"
    "  else if (k == 3) c = min((c * float(mk.b) + b3 * float(mk.a)) / 16.0, 31.0);\n"
    "  if (mk.g != 0) c = bright(c, mk.g & 31, (mk.g & 0x20) != 0);\n"
    "  if (bl.a == 1) c = bright(c, bl.b, true);\n"
    "  else if (bl.a == 2) c = bright(c, bl.b, false);\n"
    "  o = vec4(c / 31.0, 1.0);\n"
    "  if (u_ovon != 0) { vec4 v = texture(u_ov, (vec2(p) + 0.5) / vec2(textureSize(u_lo, 0) * u_S)); if (u_wton != 0) v.a *= texelFetch(u_wt, q, 0).r; o.rgb = mix(o.rgb, v.rgb, v.a); }\n"   /* (the smooth outline of the 2D beside reaches in) */
    "}\n";

/* ---------------------------------------------------------------- screen filters (Settings > Display)
 * The window is drawn into a picture of its own size, then onto the window through one pass: edge smoothing (an
 * FXAA-style blend along edges at the window's pixels; the DS's own pixel steps are the 2D and texture filters'
 * work), DS screen colours, and a screen look over the DS pixel grid (scanlines, an LCD grid or a CRT's lines, mask,
 * glow and darker corners). Written for the port. All off by default; the graphics card's
 * window only (Compatible shows none). The grid comes from the frontend (glshow_post_grid): where the game's picture
 * starts and how many window pixels a DS pixel is, so the lines follow the DS's 192 rows however the picture is sized. */
int g_screen_fx, g_screen_fx_k = 75, g_ds_colors, g_edge_aa;   /* look 0 off / 1 scanlines / 2 LCD grid / 3 CRT; strength %; 0/1; 0/1 */
static GLuint g_pprog, g_ptex, g_pfbo; static int g_ptw, g_pth, g_pon, g_pdone;
static struct { GLint src, size, fx, k, aa, ds, grid, st; } SF;
static float g_grid[3] = {0, 0, 4};
void glshow_post_grid(float ox, float oy, float pitch) { g_grid[0] = ox; g_grid[1] = oy; g_grid[2] = pitch > 0.5f ? pitch : 4; }
static const char *k_screen_fs =
    "#version 330 core\n"
    "uniform sampler2D u_src; uniform vec2 u_size; uniform int u_fx, u_aa, u_ds; uniform float u_k, u_st; uniform vec3 u_grid;\n"
    "out vec4 o;\n"
    "vec3 at(vec2 p) { return texture(u_src, p / u_size).rgb; }\n"
    "float lum(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }\n"
    /* edge smoothing: where the contrast round a pixel is high, blend along the edge's direction (the direction from the
     * diagonal neighbours' lightness, the blend kept inside the neighbourhood's range so text and thin lines hold) */
    "vec3 smoothed(vec2 p) {\n"
    "  vec3 c = at(p); float l = lum(c), t = u_st;\n"
    "  float n = lum(at(p + vec2(0, t))), s = lum(at(p - vec2(0, t))), e = lum(at(p + vec2(t, 0))), w = lum(at(p - vec2(t, 0)));\n"
    "  float lo = min(l, min(min(n, s), min(e, w))), hi = max(l, max(max(n, s), max(e, w)));\n"
    "  if (hi - lo < max(0.05, hi * 0.125)) return c;\n"
    "  float nw = lum(at(p + vec2(-t, t))), ne = lum(at(p + vec2(t, t))), sw = lum(at(p + vec2(-t, -t))), se = lum(at(p + vec2(t, -t)));\n"
    "  vec2 d = vec2((sw + se) - (nw + ne), (nw + sw) - (ne + se));\n"
    "  float r = 1.0 / (min(abs(d.x), abs(d.y)) + max((nw + ne + sw + se) * 0.03, 0.008));\n"
    "  d = clamp(d * r, vec2(-6.0), vec2(6.0)) * t;\n"
    "  vec3 a = 0.5 * (at(p - d / 6.0) + at(p + d / 6.0));\n"
    "  vec3 b = 0.5 * a + 0.25 * (at(p - d * 0.5) + at(p + d * 0.5));\n"
    "  float lb = lum(b);\n"
    "  return (lb < lo || lb > hi) ? a : b;\n"
    "}\n"
    /* the DS's screen: its colours in light (gamma 2.2) mixed a little into each other and the range narrowed (a
     * backlit TN screen of 2004-08: duller reds and greens, greyer blacks, whites not quite white), shown again at a
     * flatter gamma. An approximation by eye, not a measured profile. */
    "vec3 ds(vec3 c) {\n"
    "  vec3 l = pow(c, vec3(2.2));\n"
    "  l = mat3(0.86, 0.04, 0.02,  0.10, 0.86, 0.08,  0.04, 0.10, 0.90) * l;\n"
    "  vec3 o = pow(clamp(l, 0.0, 1.0), vec3(1.0 / 2.15));\n"
    "  o = mix(vec3(dot(o, vec3(0.299, 0.587, 0.114))), o, 0.88);\n"   /* a little less saturated */
    "  return 0.025 + 0.95 * o;\n"
    "}\n"
    "void main() {\n"
    "  vec2 p = gl_FragCoord.xy;\n"
    "  vec3 c = u_aa != 0 ? smoothed(p) : at(p);\n"
    "  if (u_ds != 0) c = ds(c);\n"
    "  if (u_fx != 0) {\n"
    "    float pitch = u_grid.z, k = u_k * clamp((pitch - 1.5) / 1.5, 0.0, 1.0);\n"   /* (fades out where a DS pixel is under 3 window pixels) */
    "    vec2 g = (vec2(p.x, u_size.y - p.y) - u_grid.xy) / pitch;\n"   /* DS pixels from the picture's top-left */
    "    vec2 f = fract(g);\n"
    "    if (u_fx == 2) {\n"   /* LCD grid: thin dark lines between the DS's pixels, both ways */
    "      vec2 e = min(f, 1.0 - f) * pitch;\n"
    "      float lw = max(0.7, pitch * 0.11), m = smoothstep(0.0, lw, min(e.x, e.y));\n"
    "      c *= mix(1.0, 0.45 + 0.55 * m, k) * (1.0 + 0.10 * k);\n"
    "    } else {\n"   /* scanlines: each DS row bright in the middle, dark at its edges */
    "      float s = max(sin(3.14159265 * f.y), 0.0);\n"
    "      float kl = k * (u_fx == 3 ? 0.85 : 0.9), line = mix(1.0, 0.18 + 0.82 * sqrt(s), kl), mean = 1.0 - kl * 0.1035;\n"
    "      vec3 lit = c;\n"
    "      if (u_fx == 3) {\n"   /* CRT: a little glow of the neighbouring light, an aperture-grille mask, darker corners */
    "        vec3 glow = (at(p + vec2(2, 0)) + at(p - vec2(2, 0)) + at(p + vec2(0, 2)) + at(p - vec2(0, 2))) * 0.25;\n"
    "        lit = c + max(glow - 0.35, 0.0) * 0.35 * k;\n"
    "        int i = int(mod(p.x, 3.0));\n"
    "        vec3 mask = i == 0 ? vec3(1.0, 0.72, 0.72) : i == 1 ? vec3(0.72, 1.0, 0.72) : vec3(0.72, 0.72, 1.0);\n"
    "        lit *= mix(vec3(1.0), mask, 0.55 * k) / (1.0 - 0.55 * k * 0.1867);\n"
    "        vec2 q = p / u_size - 0.5;\n"
    "        lit *= 1.0 - 0.35 * k * pow(clamp(length(q * vec2(1.0, 1.25)) * 1.25, 0.0, 1.0), 3.0);\n"
    "      }\n"
    "      c = lit * line / mean;\n"
    "    }\n"
    "  }\n"
    "  o = vec4(clamp(c, 0.0, 1.0), 1.0);\n"
    "}\n";
static void tex_params_post(void);
static int post_wanted(void) { return g_pprog && (g_screen_fx || g_ds_colors || g_edge_aa); }
/* the window's own picture, while a filter is on (size kept with the window) */
static void post_target(void) {
    { static int te = 0; if (!te) { te = 1; const char *e = getenv("PH_SCREENFX");   /* (tests: look,colours,smoothing,strength) */
        if (e) { int v[4] = {0, 0, 0, 75}; sscanf(e, "%d,%d,%d,%d", &v[0], &v[1], &v[2], &v[3]); g_screen_fx = v[0] & 3; g_ds_colors = v[1]; g_edge_aa = v[2]; g_screen_fx_k = v[3] < 25 ? 25 : v[3] > 100 ? 100 : v[3]; } } }
    if (!post_wanted()) { g_pon = 0; return; }
    static int fail_w = -1, fail_h = -1;
    if (g_ow == fail_w && g_oh == fail_h) { g_pon = 0; return; }   /* (that size failed: the plain window, no retry each frame) */
    if (!g_ptex || g_ptw != g_ow || g_pth != g_oh) {
        if (!g_ptex) { qGenTextures(1, &g_ptex); qGenFramebuffers(1, &g_pfbo); }
        qActiveTexture(GL_TEXTURE0);
        qBindTexture(GL_TEXTURE_2D, g_ptex);
        qTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, g_ow, g_oh, 0, GL_BGRA, GL_UNSIGNED_BYTE, NULL);
        tex_params_post();
        qBindFramebuffer(GL_FRAMEBUFFER, g_pfbo);
        qFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_ptex, 0);
        if (qCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            qBindFramebuffer(GL_FRAMEBUFFER, 0); g_pon = 0; g_ptw = 0;
            if (g_ow > 0 && g_oh > 0) fprintf(stderr, "[show] no screen filters at %dx%d (the card took no picture that size)\n", g_ow, g_oh);
            fail_w = g_ow; fail_h = g_oh; return;
        }
        g_ptw = g_ow; g_pth = g_oh;
    }
    g_pon = 1;
}
/* the picture through the filters onto the window (once a frame: before it is read or shown) */
static void post_finish(void) {
    if (!g_pon || g_pdone) return;
    g_pdone = 1;
    qBindFramebuffer(GL_FRAMEBUFFER, 0);
    qViewport(0, 0, g_ow, g_oh);
    qDisable(GL_BLEND); qDisable(GL_DEPTH_TEST); qDisable(GL_STENCIL_TEST); qDisable(GL_SCISSOR_TEST);
    qColorMask(1, 1, 1, 1);
    qBindVertexArray(g_svao);
    qUseProgram(g_pprog);
    qActiveTexture(GL_TEXTURE0);
    qBindTexture(GL_TEXTURE_2D, g_ptex);
    qUniform1i(SF.src, 0);
    qUniform2f(SF.size, (float)g_ow, (float)g_oh);
    qUniform1i(SF.fx, g_screen_fx & 3);
    qUniform1f(SF.k, (float)(g_screen_fx_k < 10 ? 10 : g_screen_fx_k > 100 ? 100 : g_screen_fx_k) / 100.0f);
    qUniform1i(SF.aa, g_edge_aa != 0);
    qUniform1f(SF.st, 1.0f);   /* (the step in window pixels: wider steps speckle text and don't round the DS's own pixel steps) */
    qUniform1i(SF.ds, g_ds_colors != 0);
    qUniform3fv(SF.grid, 1, g_grid);
    qDrawArrays(GL_TRIANGLES, 0, 3);
    qColorMask(1, 1, 1, 0);
}

int glshow_active(void) { return g_show; }
const char *glshow_error(void) { return g_show_err; }
int glshow_start(void *sdl_window) {
    SDL_Window *w = sdl_window;
    static int env = -2; if (env == -2) { const char *e = getenv("PH_GLSHOW"); env = e ? atoi(e) : -1; }
    if (env == 0) { snprintf(g_show_err, sizeof g_show_err, "switched off (PH_GLSHOW=0)"); return 0; }
    SDL_GL_ResetAttributes();
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);
    SDL_GLContext c = SDL_GL_CreateContext(w);
    SDL_GL_ResetAttributes();
    if (!c) { snprintf(g_show_err, sizeof g_show_err, "no OpenGL 3.3 (%s)", SDL_GetError()); return 0; }
    SDL_GL_MakeCurrent(w, c);
    if (!load_funcs()) { snprintf(g_show_err, sizeof g_show_err, "OpenGL is missing %s", g_missing); SDL_GL_DeleteContext(c); return 0; }
    g_qprog = link(k_quad_vs, k_quad_fs);
    g_cprog = link(k_post_vs, k_comp_fs);
    if (!g_qprog || !g_cprog) { snprintf(g_show_err, sizeof g_show_err, "the window's shaders didn't compile"); SDL_GL_DeleteContext(c); return 0; }
    g_pprog = link(k_post_vs, k_screen_fs);   /* (the screen filters: none without it) */
    if (g_pprog) {
#define L(f) SF.f = qGetUniformLocation(g_pprog, "u_" #f);
        L(src) L(size) L(fx) L(k) L(aa) L(ds) L(grid) L(st)
#undef L
    } else fprintf(stderr, "[show] the screen filters' shader didn't compile: no screen filters\n");
#define L(f) Q.f = qGetUniformLocation(g_qprog, "u_" #f);
    L(dst) L(screen) L(src) L(mode) L(alpha) L(color) L(tex)
#undef L
#define L(f) C.f = qGetUniformLocation(g_cprog, "u_" #f);
    L(hd) L(full) L(lo) L(mk) L(bl) L(S) L(ov) L(ovon) L(wt) L(wton)
#undef L
    qGenVertexArrays(1, &g_svao);
    SDL_GL_SetSwapInterval(0);   /* (the frame loop paces itself) */
    g_swin = w; g_sctx = c; g_show = 1;
    fprintf(stderr, "[show] the window is drawn with OpenGL: %s, %s\n", (const char *)qGetString(GL_RENDERER), (const char *)qGetString(GL_VERSION));
    return 1;
}
/* the state every draw here relies on (the 3D renderer leaves its own behind) */
static void show_state(void) {
    qBindFramebuffer(GL_FRAMEBUFFER, g_pon ? g_pfbo : 0);
    qViewport(0, 0, g_ow, g_oh);
    qDisable(GL_DEPTH_TEST); qDisable(GL_STENCIL_TEST); qDisable(GL_SCISSOR_TEST); qDisable(GL_CULL_FACE); qDisable(GL_MULTISAMPLE);
    qColorMask(1, 1, 1, 0); qDepthMask(0);
    qBindVertexArray(g_svao);
    qUseProgram(g_qprog);
    qActiveTexture(GL_TEXTURE0);
    qUniform1i(Q.tex, 0);
    qUniform2f(Q.screen, (float)g_ow, (float)g_oh);
    qBlendEquation(GL_FUNC_ADD);
}
void glshow_begin(int ow, int oh) {
    g_ow = ow; g_oh = oh;
    post_target(); g_pdone = 0;
    show_state();
    qDisable(GL_BLEND);
    qColorMask(1, 1, 1, 1);
    qClearColor(0, 0, 0, 1);
    qClear(GL_COLOR_BUFFER_BIT);
    qColorMask(1, 1, 1, 0);   /* (the window stays opaque whatever the pictures' alpha: some desktops show through it) */
}
static void tex_params_post(void) {
    qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
}
static void tex_params(int smooth) {
    qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, smooth ? GL_LINEAR : GL_NEAREST);
    qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, smooth ? GL_LINEAR : GL_NEAREST);
    qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
}
int glshow_texture(int slot, int w, int h) {
    if (slot < 0 || slot >= NSLOT) return 0;
    if (g_st[slot].id && g_st[slot].w == w && g_st[slot].h == h) return 0;
    if (!g_st[slot].id) qGenTextures(1, &g_st[slot].id);
    qActiveTexture(GL_TEXTURE0);
    qBindTexture(GL_TEXTURE_2D, g_st[slot].id);
    qTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_BGRA, GL_UNSIGNED_BYTE, NULL);
    tex_params(1);
    g_st[slot].w = w; g_st[slot].h = h;
    return 1;
}
void glshow_upload(int slot, int x, int y, int w, int h, const u32 *argb, int stride) {
    if (slot < 0 || slot >= NSLOT || !g_st[slot].id || w <= 0 || h <= 0) return;
    qActiveTexture(GL_TEXTURE0);
    qBindTexture(GL_TEXTURE_2D, g_st[slot].id);
    qPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    qPixelStorei(GL_UNPACK_ROW_LENGTH, stride);
    qTexSubImage2D(GL_TEXTURE_2D, 0, x, y, w, h, GL_BGRA, GL_UNSIGNED_BYTE, argb);
    qPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
}
static void quad(GLuint tex, int tw, int th, float sx, float sy, float sw, float sh, float dx, float dy, float dw, float dh, int blend, int alpha, int smooth) {
    show_state();
    qBindTexture(GL_TEXTURE_2D, tex);
    qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, smooth ? GL_LINEAR : GL_NEAREST);
    qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, smooth ? GL_LINEAR : GL_NEAREST);
    if (blend == 0) qDisable(GL_BLEND);
    else {
        qEnable(GL_BLEND);
        if (blend == 1) qBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        else qBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    }
    qUniform1i(Q.mode, blend);
    qUniform1f(Q.alpha, (float)alpha / 255.0f);
    qUniform4f(Q.dst, dx, dy, dw, dh);
    qUniform4f(Q.src, sx / tw, sy / th, sw / tw, sh / th);
    qDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}
void glshow_draw(int slot, float sx, float sy, float sw, float sh, float dx, float dy, float dw, float dh, int blend, int alpha, int smooth) {
    if (slot < 0 || slot >= NSLOT || !g_st[slot].id) return;
    quad(g_st[slot].id, g_st[slot].w, g_st[slot].h, sx, sy, sw, sh, dx, dy, dw, dh, blend, alpha, smooth);
}
void glshow_fill(float x, float y, float w, float h, u32 argb) {
    show_state();
    float a = (float)(argb >> 24) / 255.0f;
    if (a >= 0.999f) qDisable(GL_BLEND);
    else { qEnable(GL_BLEND); qBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA); }
    qUniform1i(Q.mode, 3);
    qUniform4f(Q.color, (float)((argb >> 16) & 255) / 255.0f, (float)((argb >> 8) & 255) / 255.0f, (float)(argb & 255) / 255.0f, a);
    qUniform4f(Q.dst, x, y, w, h);
    qDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}
void glshow_present(void) { post_finish(); SDL_GL_SwapWindow(g_swin); }
int glshow_read(u32 *argb, int w, int h) {
    if (!g_show || w != g_ow || h != g_oh) return 0;
    post_finish();
    qBindFramebuffer(GL_FRAMEBUFFER, 0);
    qReadBuffer(GL_BACK);
    qPixelStorei(GL_PACK_ALIGNMENT, 4);
    qReadPixels(0, 0, w, h, GL_BGRA, GL_UNSIGNED_BYTE, argb);
    for (int y = 0; y < h / 2; y++)   /* (the window's rows run bottom-up) */
        for (int x = 0; x < w; x++) { u32 t = argb[y * w + x]; argb[y * w + x] = argb[(h - 1 - y) * w + x]; argb[(h - 1 - y) * w + x] = t; }
    for (int i = 0; i < w * h; i++) argb[i] |= 0xFF000000u;
    return 1;
}

/* a DS-size helper texture for the composition (RGBA8, nearest) */
static void small_tex(GLuint *id, int unit, int w, int h, int realloc, GLenum fmt, const void *px) {
    qActiveTexture(GL_TEXTURE0 + (GLenum)unit);
    if (!*id) { qGenTextures(1, id); realloc = 1; }
    qBindTexture(GL_TEXTURE_2D, *id);
    qPixelStorei(GL_UNPACK_ALIGNMENT, 4); qPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    if (realloc) { qTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, fmt, GL_UNSIGNED_BYTE, px); tex_params(0); }
    else qTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, fmt, GL_UNSIGNED_BYTE, px);
}
/* The 2D filter (Settings > Display > 2D filter, single.c): the 2D where the 3D isn't on top (the
 * notes' kind 0) enlarged by the HD filter to this picture's scale and laid over it, edges blended
 * into the 3D under them. Worked out here from the composition's own inputs, so the 2D engine's
 * code (gpu2d.c, part of the save states' fixed core) is unchanged. NULL when off, or with "all
 * but the HUD" while playing (then this picture holds the field HUD). */
const u32 *single_hd2d(const u32 *src, int w, int h, int k, int hud, int *k_out, u32 *version);
int gs_mode(void);
int ui2d_see_through(u32 *src, const u32 *lo, int W, u32 *wt);   /* ui2d.c */
static void glshow_hd_overlay(const u32 *ov, int w, int h, u32 version);
static void hd2d_overlay(const u32 *lo, const u8 *mk, int W, int S) {
    extern int g_hd2d; int tf_active(void);
    static u32 *src; static int cap;
    const u32 *ov = NULL; int k = 0; u32 ver = 0; g_wton = 0;
    if (((g_hd2d && !g_compare_ds) || tf_active()) && S >= 2) {
        if (W * 192 > cap) { free(src); free(g_wt); src = malloc((size_t)W * 192 * 4); g_wt = malloc((size_t)W * 192 * 4); cap = src && g_wt ? W * 192 : 0; }
        if (src) {
            for (int i = 0; i < W * 192; i++) src[i] = mk[i * 4] ? 0 : (lo[i] | 0xFF000000u);
            int see = g_hd2d && !g_compare_ds && !(g_hd2d == 2 && gs_mode() == 2) ? ui2d_see_through(src, lo, W, g_wt) : 0;
            extern u32 *g_tf_wt; extern int g_tf_wtw; g_tf_wt = see ? g_wt : NULL; g_tf_wtw = W;
            ov = single_hd2d(src, W, 192, S, gs_mode() == 2, &k, &ver); g_tf_wt = NULL;
            g_wton = g_wtnew = see && ov;
        }
    }
    glshow_hd_overlay(ov, ov ? W * k : 0, ov ? 192 * k : 0, ver);
}
static void glshow_hd_overlay(const u32 *ov, int w, int h, u32 version) { g_ov = ov; g_ovlive = ov != NULL; if (ov) { g_ovw = w; g_ovh = h; g_ovver = version; } }
/* THE TALL VIEW (single.c, "stitched"): the two screens' pictures, drawn in turn, one over the other in the composition's
 * own texture. `half` (0 top) is copied from output picture `slot`; 1 when both are there. */
static int g_stk, g_stkw, g_stkh; static u64 g_stkframe;   /* which halves, their size, when */
int glshow_hd_stack(int half, int slot, int ds_w, int *w, int *h) {
    slot &= 1;
    if (!g_show || g_state != 1) return 0;
    if (g_frames - g_stkframe > 6) g_stk = 0;
    if (half >= 0) {
        int S = g_opic[slot].S, PW = g_opic[slot].w, PH = g_opic[slot].h;
        if (S < 2 || PW != ds_w * S) { g_stk = 0; return 0; }
        if (!g_ctex) { qGenTextures(1, &g_ctex); qGenFramebuffers(1, &g_cfbo); }
        if (g_cw_ != PW || g_ch_ != PH * 2) {
            qActiveTexture(GL_TEXTURE0); qBindTexture(GL_TEXTURE_2D, g_ctex);
            qTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, PW, PH * 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL); tex_params(1);
            qBindFramebuffer(GL_FRAMEBUFFER, g_cfbo); qFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_ctex, 0);
            g_stk = 0; g_cw_ = 0;
            if (qCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { qBindFramebuffer(GL_FRAMEBUFFER, 0); return 0; }
            g_cw_ = PW; g_ch_ = PH * 2;
        }
        if (g_stkw != PW || g_stkh != PH) { g_stk = 0; g_stkw = PW; g_stkh = PH; }
        qDisable(GL_SCISSOR_TEST); qColorMask(1, 1, 1, 1);
        qBindFramebuffer(GL_READ_FRAMEBUFFER, g_ofbo[slot]); qReadBuffer(GL_COLOR_ATTACHMENT1);
        qBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_cfbo);
        qBlitFramebuffer(0, 0, PW, PH, 0, half ? PH : 0, PW, half ? PH * 2 : PH, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        qReadBuffer(GL_COLOR_ATTACHMENT0);
        qBindFramebuffer(GL_FRAMEBUFFER, 0);
        g_stk |= half ? 2 : 1; g_stkframe = g_frames;
    }
    if (g_stk != 3) return 0;
    *w = g_stkw; *h = g_stkh * 2;
    return 1;
}
int glshow_hd_compose(int slot, const u32 *lo, int W, int ext, const u8 *mk, const u8 *bl, int *w, int *h, int *scale) {
    slot = slot == 2 ? 2 : slot & 1;
    if (g_stk && g_frames - g_stkframe <= 1) return 0;   /* (the frontend's pictures in between would draw over the tall view) */
    g_stk = 0;
    if (!g_show || g_state != 1) { if (getenv("PH_GLDBG")) fprintf(stderr, "[show] hd: show %d state %d\n", g_show, g_state); return 0; }
    int S = g_opic[slot].S;
    if (S < 2 || g_opic[slot].w != W * S || g_opic[slot].ext != ext) {
        if (getenv("PH_GLDBG")) fprintf(stderr, "[show] hd slot %d: S %d w %d (want %d) ext %d (want %d) age %d\n", slot, S, g_opic[slot].w, W * S, g_opic[slot].ext, ext, (int)(g_frames - g_opic[slot].frame));
        return 0;
    }
    double t0 = host_seconds();
    int PW = W * S, PH = 192 * S;
    if (!g_ctex || g_cw_ != PW || g_ch_ != PH) {
        if (!g_ctex) { qGenTextures(1, &g_ctex); qGenFramebuffers(1, &g_cfbo); }
        qActiveTexture(GL_TEXTURE0);
        qBindTexture(GL_TEXTURE_2D, g_ctex);
        qTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, PW, PH, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        tex_params(1);
        qBindFramebuffer(GL_FRAMEBUFFER, g_cfbo);
        qFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_ctex, 0);
        if (qCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { g_cw_ = 0; return 0; }
        g_cw_ = PW; g_ch_ = PH;
    }
    if (lo != g_ovlo || mk != g_ovmk || g_frames != g_ovframe) { hd2d_overlay(lo, mk, W, S); g_ovlo = lo; g_ovmk = mk; g_ovframe = g_frames; }   /* (once per composition: the pictures in between reuse it) */
    int re = g_low != W;
    small_tex(&g_lotex, 1, W, 192, re, GL_BGRA, lo);
    small_tex(&g_mktex, 2, W, 192, re, GL_RGBA, mk);
    small_tex(&g_bltex, 3, W, 192, re, GL_RGBA, bl);
    g_low = W;
    qBindFramebuffer(GL_FRAMEBUFFER, g_cfbo);
    qViewport(0, 0, PW, PH);
    qDisable(GL_DEPTH_TEST); qDisable(GL_STENCIL_TEST); qDisable(GL_SCISSOR_TEST); qDisable(GL_CULL_FACE); qDisable(GL_BLEND);
    qColorMask(1, 1, 1, 1);
    qBindVertexArray(g_svao);
    qUseProgram(g_cprog);
    qActiveTexture(GL_TEXTURE0); qBindTexture(GL_TEXTURE_2D, g_otex[slot]);
    qActiveTexture(GL_TEXTURE6); qBindTexture(GL_TEXTURE_2D, g_ofull[slot]); qActiveTexture(GL_TEXTURE0);
    qUniform1i(C.hd, 0); qUniform1i(C.full, 6); qUniform1i(C.lo, 1); qUniform1i(C.mk, 2); qUniform1i(C.bl, 3); qUniform1i(C.S, S);
    if (g_ov) {   /* the 2D filter's picture (glshow_hd_overlay), sent again only when it changed */
        qActiveTexture(GL_TEXTURE4);
        if (!g_ovtex) qGenTextures(1, &g_ovtex);
        qBindTexture(GL_TEXTURE_2D, g_ovtex);
        qPixelStorei(GL_UNPACK_ALIGNMENT, 4); qPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        if (g_ovtw != g_ovw || g_ovth != g_ovh) {
            qTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, g_ovw, g_ovh, 0, GL_BGRA, GL_UNSIGNED_BYTE, g_ov);
            qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
            g_ovtw = g_ovw; g_ovth = g_ovh; g_ovup = g_ovver;
        } else if (g_ovup != g_ovver) { qTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, g_ovw, g_ovh, GL_BGRA, GL_UNSIGNED_BYTE, g_ov); g_ovup = g_ovver; }
        g_ov = NULL;   /* (sent: the pictures in between use the card's copy; the memory may go) */
    } else if (g_ovlive) { qActiveTexture(GL_TEXTURE4); qBindTexture(GL_TEXTURE_2D, g_ovtex); }
    if (g_wton && g_wtnew) { small_tex(&g_wttex, 5, W, 192, g_wtw != W, GL_RGBA, g_wt); g_wtw = W; g_wtnew = 0; }
    else if (g_wton) { qActiveTexture(GL_TEXTURE5); qBindTexture(GL_TEXTURE_2D, g_wttex); }
    qUniform1i(C.wt, 5); qUniform1i(C.wton, g_wton);
    qUniform1i(C.ov, 4); qUniform1i(C.ovon, g_ovlive);
    qDrawArrays(GL_TRIANGLES, 0, 3);
    qBindFramebuffer(GL_FRAMEBUFFER, 0);
    qActiveTexture(GL_TEXTURE0);
    g_cframe = g_frames; g_cS = S;
    *w = PW; *h = PH; *scale = S;
    perf_add(PF_HDPIC, host_seconds() - t0);
    return 1;
}
void glshow_hd_draw(float dx, float dy, float dw, float dh, int smooth) {
    if (!g_ctex || !g_cw_) return;
    quad(g_ctex, g_cw_, g_ch_, 0, 0, (float)g_cw_, (float)g_ch_, dx, dy, dw, dh, 0, 255, smooth);
}
const u32 *glshow_hd_pixels(int *w, int *h) {
    static u32 *buf; static size_t cap;
    if (!g_show || !g_ctex || !g_cw_) return NULL;
    size_t n = (size_t)g_cw_ * g_ch_;
    if (n > cap) { free(buf); buf = malloc(n * 4); cap = buf ? n : 0; if (!buf) return NULL; }
    qBindFramebuffer(GL_FRAMEBUFFER, g_cfbo);
    qReadBuffer(GL_COLOR_ATTACHMENT0);
    qPixelStorei(GL_PACK_ALIGNMENT, 4);
    qReadPixels(0, 0, g_cw_, g_ch_, GL_BGRA, GL_UNSIGNED_BYTE, buf);
    qBindFramebuffer(GL_FRAMEBUFFER, 0);
    *w = g_cw_; *h = g_ch_;
    return buf;
}
#endif
