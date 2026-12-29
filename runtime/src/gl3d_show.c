#include "gl3d_internal.h"
#ifdef PH_SDL
int g_show_dirty = 1;
/* ================================================================ the window
 * See gpu3d_poly.h (glshow_*). Pictures are textures with row 0 at the top; the
 * window is addressed in pixels from its top-left corner. */
static int g_show;                 /* the window is drawn here */
static char g_show_err[160];
static GLuint g_qprog, g_cprog, g_mprog, g_svao;
static struct { GLint dst, screen, src, mode, alpha, color; } Q;
static struct { GLint dst, screen, src, rect, rad, alpha, sh, rim, shc; } M;
static GLuint g_mtex; static int g_mtw, g_mth; static u32 g_mver = ~0u; static const u32 *g_mptr;
static struct { GLint full, lo, mk, bl, S, ov, ovon, wt, wton; } C;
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
    /* Integrate over the display pixel. The rotated pattern covers four
     * different phases of horizontal and vertical edges without history. */
    "  if (u_mode == 4) {\n"
    "    vec2 x = dFdx(v_uv), y = dFdy(v_uv);\n"
    "    vec2 a = (3.0*x+y)*0.125, b = (3.0*y-x)*0.125;\n"
    "    vec4 s = texture(u_tex,v_uv+a) + texture(u_tex,v_uv-a) + texture(u_tex,v_uv+b) + texture(u_tex,v_uv-b);\n"
    "    o = vec4(s.rgb*0.25, 1.0); return;\n"
    "  }\n"
    "  vec4 c = texture(u_tex, v_uv);\n"
    "  if (u_mode == 0) o = vec4(c.rgb, 1.0);\n"
    "  else if (u_mode == 1) o = vec4(c.rgb, c.a * u_alpha);\n"
    "  else o = c * u_alpha;\n"
    "}\n";
/* Framed rounded minimap / frieze (shadow + rim + texture) in one pass. */
static const char *k_mini_fs =
    "#version 330 core\n"
    "uniform sampler2D u_tex; uniform vec2 u_screen; uniform vec4 u_rect; uniform vec3 u_rad; uniform vec2 u_sh, u_alpha;\n"
    "uniform vec3 u_rim, u_shc;\n"
    "out vec4 o;\n"
    "float rrcov(vec2 fc, vec2 org, vec2 sz, float rad) {\n"
    "  vec2 lo = floor(org), hi = ceil(org + sz);\n"
    "  if (fc.x < lo.x || fc.y < lo.y || fc.x >= hi.x || fc.y >= hi.y) return 0.0;\n"
    "  if (rad <= 0.0) return 1.0;\n"
    "  vec2 p = fc - org;\n"
    "  vec2 q = max(vec2(0.0), max(vec2(rad) - p, p - (sz - vec2(rad))));\n"
    "  if (q.x > 0.0 && q.y > 0.0) return clamp(0.5 - (length(q) - rad), 0.0, 1.0);\n"
    "  return 1.0;\n"
    "}\n"
    "void main() {\n"
    "  vec2 fc = vec2(gl_FragCoord.x, u_screen.y - gl_FragCoord.y);\n"
    "  vec2 org = u_rect.xy, sz = u_rect.zw; float r = u_rad.x, b = u_rad.y, orad = u_rad.z;\n"
    "  if (r <= 0.0 && b <= 0.0) {\n"
    "    vec2 lo = floor(org), hi = ceil(org + sz);\n"
    "    if (fc.x < lo.x || fc.y < lo.y || fc.x >= hi.x || fc.y >= hi.y) discard;\n"
    "    vec2 uv = clamp((fc - org) / sz, vec2(0.0), vec2(1.0));\n"
    "    vec3 tc = texture(u_tex, uv).rgb;\n"
    "    o = vec4(tc * u_alpha.x, u_alpha.x); return;\n"
    "  }\n"
    "  float sa = rrcov(fc, org - vec2(b) + u_sh, sz + vec2(2.0 * b), orad) * u_alpha.y;\n"
    "  vec4 col = vec4(u_shc * sa, sa);\n"
    "  float ra = rrcov(fc, org - vec2(b), sz + vec2(2.0 * b), orad) * u_alpha.x;\n"
    "  col = vec4(u_rim * ra, ra) + col * (1.0 - ra);\n"
    "  float ma = rrcov(fc, org, sz, r) * u_alpha.x;\n"
    "  if (ma > 0.0) {\n"
    "    vec2 uv = clamp((fc - org) / sz, vec2(0.0), vec2(1.0));\n"
    "    vec3 tc = texture(u_tex, uv).rgb;\n"
    "    col = vec4(tc * ma, ma) + col * (1.0 - ma);\n"
    "  }\n"
    "  if (col.a <= 0.0) discard;\n"
    "  o = col;\n"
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
static struct { GLint size, fx, k, aa, ds, grid, st; } SF;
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
    g_show_dirty = 1;
    qBindFramebuffer(GL_FRAMEBUFFER, 0);
    qViewport(0, 0, g_ow, g_oh);
    qDisable(GL_BLEND); qDisable(GL_DEPTH_TEST); qDisable(GL_STENCIL_TEST); qDisable(GL_SCISSOR_TEST);
    qColorMask(1, 1, 1, 1);
    qBindVertexArray(g_svao);
    qUseProgram(g_pprog);
    qActiveTexture(GL_TEXTURE0);
    qBindTexture(GL_TEXTURE_2D, g_ptex);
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
    gl3d_attributes(1);
    SDL_GLContext c = SDL_GL_CreateContext(w);
    SDL_GL_ResetAttributes();
    if (!c) { snprintf(g_show_err, sizeof g_show_err, "no OpenGL 3.3 (%s)", SDL_GetError()); return 0; }
    SDL_GL_MakeCurrent(w, c);
    if (!gl3d_load_funcs()) { snprintf(g_show_err, sizeof g_show_err, "OpenGL is missing %s", g_missing); SDL_GL_DeleteContext(c); return 0; }
    g_qprog = gl3d_link(k_quad_vs, k_quad_fs);
    g_cprog = gl3d_link(k_post_vs, k_comp_fs);
    g_mprog = gl3d_link(k_quad_vs, k_mini_fs);
    if (!g_qprog || !g_cprog) { snprintf(g_show_err, sizeof g_show_err, "the window's shaders didn't compile"); SDL_GL_DeleteContext(c); return 0; }
    if (g_mprog) {
#define L(f) M.f = qGetUniformLocation(g_mprog, "u_" #f);
        L(dst) L(screen) L(src) L(rect) L(rad) L(alpha) L(sh) L(rim) L(shc)
#undef L
    }
    g_pprog = gl3d_link(k_post_vs, k_screen_fs);   /* (the screen filters: none without it) */
    if (g_pprog) {
#define L(f) SF.f = qGetUniformLocation(g_pprog, "u_" #f);
        L(size) L(fx) L(k) L(aa) L(ds) L(grid) L(st)
#undef L
    } else fprintf(stderr, "[show] the screen filters' shader didn't compile: no screen filters\n");
#define L(f) Q.f = qGetUniformLocation(g_qprog, "u_" #f);
    L(dst) L(screen) L(src) L(mode) L(alpha) L(color)
#undef L
#define L(f) C.f = qGetUniformLocation(g_cprog, "u_" #f);
    L(full) L(lo) L(mk) L(bl) L(S) L(ov) L(ovon) L(wt) L(wton)
#undef L
    qUseProgram(g_cprog);
    qUniform1i(C.full, 6); qUniform1i(C.lo, 1); qUniform1i(C.mk, 2);
    qUniform1i(C.bl, 3); qUniform1i(C.wt, 5); qUniform1i(C.ov, 4);
    qUseProgram(0);
    qGenVertexArrays(1, &g_svao);
    SDL_GL_SetSwapInterval(0);   /* (the frame loop paces itself) */
    g_swin = w; g_sctx = c; g_show = 1;
    fprintf(stderr, "[show] the window is drawn with OpenGL: %s, %s\n", (const char *)qGetString(GL_RENDERER), (const char *)qGetString(GL_VERSION));
    return 1;
}
/* the state every draw here relies on (the 3D renderer leaves its own behind) */
static void show_state(void) {
    if (!g_show_dirty) return;
    g_show_dirty = 0;
    qBindFramebuffer(GL_FRAMEBUFFER, g_pon ? g_pfbo : 0);
    qViewport(0, 0, g_ow, g_oh);
    qDisable(GL_DEPTH_TEST); qDisable(GL_STENCIL_TEST); qDisable(GL_SCISSOR_TEST); qDisable(GL_CULL_FACE); qDisable(GL_MULTISAMPLE);
    qColorMask(1, 1, 1, 0); qDepthMask(0);
    qBindVertexArray(g_svao);
    qUseProgram(g_qprog);
    qActiveTexture(GL_TEXTURE0);
    qUniform2f(Q.screen, (float)g_ow, (float)g_oh);
    qBlendEquation(GL_FUNC_ADD);
}
void glshow_begin(int ow, int oh) {
    g_ow = ow; g_oh = oh;
    post_target(); g_pdone = 0;
    g_show_dirty = 1;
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
    int camera = !g_game_ph && !g_compare_ds && tex == g_ctex && !blend && dw > 0 && dh > 0;
    int reduce = (smooth || camera) && tex == g_ctex && dw > 0 && dh > 0 && sw >= 1.8f * dw && sh >= 1.8f * dh;
    int resolve = camera && !reduce && sw >= 0.90f * dw && sh >= 0.90f * dh;
    if (resolve) smooth = 1;
    if (reduce) {
        /* A high-resolution camera in a small panel needs a footprint
         * wider than one bilinear sample, especially on moving foliage. */
        qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 4);
        qGenerateMipmap(GL_TEXTURE_2D);
    }
    qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, reduce ? GL_LINEAR_MIPMAP_LINEAR : smooth ? GL_LINEAR : GL_NEAREST);
    qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, smooth ? GL_LINEAR : GL_NEAREST);
    if (blend == 0) qDisable(GL_BLEND);
    else {
        qEnable(GL_BLEND);
        if (blend == 1) qBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        else qBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    }
    qUniform1i(Q.mode, resolve ? 4 : blend);
    qUniform1f(Q.alpha, (float)alpha / 255.0f);
    qUniform4f(Q.dst, dx, dy, dw, dh);
    qUniform4f(Q.src, sx / tw, sy / th, sw / tw, sh / th);
    qDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    if (reduce) qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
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
/* THE LAST PICTURE KEPT: a copy of what the window shows (without the pointer or the filters), for one screen to melt into
 * the next or stay behind it while it slides in (single.c's veil). In parts: x, y, w, h in window pixels, k how strong. */
static GLuint g_ktex, g_kfbo; static int g_ktw, g_kth, g_kok;
void glshow_keep(void) {
    if (!g_show) return;
    qActiveTexture(GL_TEXTURE0);
    if (!g_ktex || g_ktw != g_ow || g_kth != g_oh) {
        if (!g_ktex) { qGenTextures(1, &g_ktex); qGenFramebuffers(1, &g_kfbo); }
        qBindTexture(GL_TEXTURE_2D, g_ktex);
        qTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, g_ow, g_oh, 0, GL_BGRA, GL_UNSIGNED_BYTE, NULL);
        tex_params_post();
        qBindFramebuffer(GL_FRAMEBUFFER, g_kfbo);
        qFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_ktex, 0);
        g_kok = qCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        g_ktw = g_ow; g_kth = g_oh;
    }
    g_show_dirty = 1;
    if (g_kok) {
        qDisable(GL_SCISSOR_TEST);
        qColorMask(1, 1, 1, 1);
        qBindFramebuffer(GL_READ_FRAMEBUFFER, g_pon ? g_pfbo : 0);
        qBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_kfbo);
        qBlitFramebuffer(0, 0, g_ow, g_oh, 0, 0, g_ow, g_oh, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    }
    show_state();
}
void glshow_kept(float x, float y, float w, float h, float k) {
    if (!g_show || !g_kok || g_ktw != g_ow || g_kth != g_oh || w < 0.5f || h < 0.5f || k <= 0.002f) return;
    quad(g_ktex, g_ktw, g_kth, x, g_kth - y, w, -h, x, y, w, h, k < 0.998f ? 1 : 0, (int)(k * 255 + 0.5f), 1);
}
void glshow_present(void) { post_finish(); SDL_GL_SwapWindow(g_swin); }
int glshow_read(u32 *argb, int w, int h) {
    if (!g_show || w != g_ow || h != g_oh) return 0;
    post_finish();
    g_show_dirty = 1;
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
    if (!g_show || gl3d_available() != 1) return 0;
    if (g_frames - g_stkframe > 6) g_stk = 0;
    if (half >= 0) {
        gl3d_ensure_slot(slot);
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
        g_show_dirty = 1;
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
    static int debug = -1;
    if (debug < 0) debug = getenv("PH_GLDBG") != NULL;
    if (!g_show || gl3d_available() != 1) { if (debug) fprintf(stderr, "[show] hd: show %d state %d\n", g_show, gl3d_available()); return 0; }
    if (slot < 2) gl3d_ensure_slot(slot);
    int S = g_opic[slot].S;
    if (S < 2 || g_opic[slot].w != W * S || g_opic[slot].ext != ext) {
        if (debug) fprintf(stderr, "[show] hd slot %d: S %d w %d (want %d) ext %d (want %d) age %d\n", slot, S, g_opic[slot].w, W * S, g_opic[slot].ext, ext, (int)(g_frames - g_opic[slot].frame));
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
    {
        extern int g_hd2d, g_hd2d_style;
        static int g_ov_cmp = -1, g_ov_hd2d = -1, g_ov_st = -1; static u32 g_ov_loads = ~0u; static const u8 *g_ovbl;
        int re = g_low != W;
        int same_2d = !re && lo == g_ovlo && mk == g_ovmk && bl == g_ovbl && g_frames == g_ovframe &&
                      g_ov_cmp == g_compare_ds && g_ov_hd2d == g_hd2d && g_ov_st == g_hd2d_style && g_ov_loads == g_state_loads;
        if (!same_2d) {
            static u32 *prev_lo; static u8 *prev_mk, *prev_bl; static int prev_w;
            if (lo) {
                hd2d_overlay(lo, mk, W, S);
                int need_lo = re || !g_lotex || !g_ovlo;
                int need_mk = re || !g_mktex;
                int need_bl = re || !g_bltex;
                size_t nb = (size_t)W * 192 * 4;
                if (prev_w != W) {
                    free(prev_lo); free(prev_mk); free(prev_bl);
                    prev_lo = malloc(nb); prev_mk = malloc(nb); prev_bl = malloc(nb);
                    prev_w = prev_lo && prev_mk && prev_bl ? W : 0;
                    need_lo = need_mk = need_bl = 1;
                }
                /* The camera-only pass can leave a dummy or differently sized texture. */
                if (need_lo || !prev_lo || memcmp(prev_lo, lo, nb) != 0) {
                    small_tex(&g_lotex, 1, W, 192, re || !g_lotex || !g_ovlo, GL_BGRA, lo);
                    if (prev_lo) memcpy(prev_lo, lo, nb);
                } else { qActiveTexture(GL_TEXTURE1); qBindTexture(GL_TEXTURE_2D, g_lotex); }
                if (need_mk || !prev_mk || memcmp(prev_mk, mk, nb) != 0) {
                    small_tex(&g_mktex, 2, W, 192, re || !g_mktex, GL_RGBA, mk);
                    if (prev_mk) memcpy(prev_mk, mk, nb);
                } else { qActiveTexture(GL_TEXTURE2); qBindTexture(GL_TEXTURE_2D, g_mktex); }
                if (need_bl || !prev_bl || memcmp(prev_bl, bl, nb) != 0) {
                    small_tex(&g_bltex, 3, W, 192, re || !g_bltex, GL_RGBA, bl);
                    if (prev_bl) memcpy(prev_bl, bl, nb);
                } else { qActiveTexture(GL_TEXTURE3); qBindTexture(GL_TEXTURE_2D, g_bltex); }
            } else {
                prev_w = 0;
                g_wton = 0; glshow_hd_overlay(NULL, 0, 0, 0);
                if (!g_lotex) { static u32 z0[1]; small_tex(&g_lotex, 1, 1, 1, 1, GL_BGRA, z0); }
                else { qActiveTexture(GL_TEXTURE1); qBindTexture(GL_TEXTURE_2D, g_lotex); }
                if (re || g_ovlo != NULL || !g_mktex || !g_bltex) {
                    small_tex(&g_mktex, 2, W, 192, re || !g_mktex, GL_RGBA, mk);
                    small_tex(&g_bltex, 3, W, 192, re || !g_bltex, GL_RGBA, bl);
                } else {
                    qActiveTexture(GL_TEXTURE2); qBindTexture(GL_TEXTURE_2D, g_mktex);
                    qActiveTexture(GL_TEXTURE3); qBindTexture(GL_TEXTURE_2D, g_bltex);
                }
            }
            g_low = W; g_ovlo = lo; g_ovmk = mk; g_ovbl = bl; g_ovframe = g_frames;
            g_ov_cmp = g_compare_ds; g_ov_hd2d = g_hd2d; g_ov_st = g_hd2d_style; g_ov_loads = g_state_loads;
        } else {
            qActiveTexture(GL_TEXTURE1); qBindTexture(GL_TEXTURE_2D, g_lotex);
            qActiveTexture(GL_TEXTURE2); qBindTexture(GL_TEXTURE_2D, g_mktex);
            qActiveTexture(GL_TEXTURE3); qBindTexture(GL_TEXTURE_2D, g_bltex);
        }
    }
    qBindFramebuffer(GL_FRAMEBUFFER, g_cfbo);
    qViewport(0, 0, PW, PH);
    qDisable(GL_DEPTH_TEST); qDisable(GL_STENCIL_TEST); qDisable(GL_SCISSOR_TEST); qDisable(GL_CULL_FACE); qDisable(GL_BLEND);
    qColorMask(1, 1, 1, 1);
    qBindVertexArray(g_svao);
    qUseProgram(g_cprog);
    qActiveTexture(GL_TEXTURE0); qBindTexture(GL_TEXTURE_2D, g_otex[slot]);
    qActiveTexture(GL_TEXTURE6); qBindTexture(GL_TEXTURE_2D, g_ofull[slot]); qActiveTexture(GL_TEXTURE0);
    qUniform1i(C.S, S);
    if (g_ov) {   /* the 2D filter's picture (glshow_hd_overlay), sent again only when it changed */
        qActiveTexture(GL_TEXTURE4);
        if (!g_ovtex) qGenTextures(1, &g_ovtex);
        qBindTexture(GL_TEXTURE_2D, g_ovtex);
        qPixelStorei(GL_UNPACK_ALIGNMENT, 4); qPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        static const u32 *g_ovptr;
        if (g_ovtw != g_ovw || g_ovth != g_ovh) {
            qTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, g_ovw, g_ovh, 0, GL_BGRA, GL_UNSIGNED_BYTE, g_ov);
            qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
            g_ovtw = g_ovw; g_ovth = g_ovh; g_ovup = g_ovver; g_ovptr = g_ov;
        } else if (g_ovup != g_ovver || g_ovptr != g_ov) {
            extern int g_hd2d_dy0, g_hd2d_dy1;
            int y0 = g_hd2d_dy0, y1 = g_hd2d_dy1;
            if (g_ovptr == g_ov && g_ovup + 1 == g_ovver && y0 >= 0 && y1 > y0 && y1 <= g_ovh && (y1 - y0) < g_ovh)
                qTexSubImage2D(GL_TEXTURE_2D, 0, 0, y0, g_ovw, y1 - y0, GL_BGRA, GL_UNSIGNED_BYTE, g_ov + (size_t)y0 * g_ovw);
            else
                qTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, g_ovw, g_ovh, GL_BGRA, GL_UNSIGNED_BYTE, g_ov);
            g_ovup = g_ovver; g_ovptr = g_ov;
        }
        g_ov = NULL;   /* (sent: the pictures in between use the card's copy; the memory may go) */
    } else if (g_ovlive) { qActiveTexture(GL_TEXTURE4); qBindTexture(GL_TEXTURE_2D, g_ovtex); }
    if (g_wton && g_wtnew) { small_tex(&g_wttex, 5, W, 192, g_wtw != W, GL_RGBA, g_wt); g_wtw = W; g_wtnew = 0; }
    else if (g_wton) { qActiveTexture(GL_TEXTURE5); qBindTexture(GL_TEXTURE_2D, g_wttex); }
    qUniform1i(C.wton, g_wton);
    qUniform1i(C.ovon, g_ovlive);
    qDrawArrays(GL_TRIANGLES, 0, 3);
    qBindFramebuffer(GL_FRAMEBUFFER, 0);
    qActiveTexture(GL_TEXTURE0);
    g_show_dirty = 1;
    g_cframe = g_frames; g_cS = S;
    *w = PW; *h = PH; *scale = S;
    perf_add(PF_HDPIC, host_seconds() - t0);
    return 1;
}
void glshow_hd_draw(float dx, float dy, float dw, float dh, int smooth) {
    if (!g_ctex || !g_cw_) return;
    quad(g_ctex, g_cw_, g_ch_, 0, 0, (float)g_cw_, (float)g_ch_, dx, dy, dw, dh, 0, 255, smooth);
}
void glshow_mini_upload(const u32 *px, int w, int h, int stride, u32 ver, int dy0, int dy1) {
    if (!g_show || !px || w <= 0 || h <= 0) return;
    qActiveTexture(GL_TEXTURE0);
    if (!g_mtex) qGenTextures(1, &g_mtex);
    qBindTexture(GL_TEXTURE_2D, g_mtex);
    if (g_mtw != w || g_mth != h) {
        qPixelStorei(GL_UNPACK_ALIGNMENT, 4); qPixelStorei(GL_UNPACK_ROW_LENGTH, stride);
        qTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_BGRA, GL_UNSIGNED_BYTE, px);
        qPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        tex_params(1);
        g_mtw = w; g_mth = h; g_mver = ver; g_mptr = px;
    } else if (g_mver != ver || g_mptr != px) {
        qPixelStorei(GL_UNPACK_ALIGNMENT, 4); qPixelStorei(GL_UNPACK_ROW_LENGTH, stride);
        if (g_mptr == px && g_mver + 1 == ver && dy0 >= 0 && dy1 > dy0 && dy1 <= h && (dy1 - dy0) < h)
            qTexSubImage2D(GL_TEXTURE_2D, 0, 0, dy0, w, dy1 - dy0, GL_BGRA, GL_UNSIGNED_BYTE, px + (size_t)dy0 * stride);
        else
            qTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_BGRA, GL_UNSIGNED_BYTE, px);
        qPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        g_mver = ver; g_mptr = px;
    }
}
static u32 g_mrim = 0x2A2018u, g_mshc = 0x000000u; static int g_msha = -1; static float g_morad = -1.0f;
void glshow_mini_style(u32 rim_rgb, u32 sh_rgb, int sh_alpha, float outer_rad) {
    g_mrim = rim_rgb; g_mshc = sh_rgb; g_msha = sh_alpha; g_morad = outer_rad;
}
float g_mini_cut = 1.0f;   /* how much of it shows, from its top (the map on its way up or down) */
void glshow_mini_draw(float dx, float dy, float dw, float dh, float r, float b, float shx, float shy, int alpha, int smooth) {
    if (!g_show || !g_mprog || !g_mtex || !g_mtw || alpha <= 0) return;
    show_state();
    qUseProgram(g_mprog);
    qActiveTexture(GL_TEXTURE0);
    qBindTexture(GL_TEXTURE_2D, g_mtex);
    qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, smooth ? GL_LINEAR : GL_NEAREST);
    qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, smooth ? GL_LINEAR : GL_NEAREST);
    qEnable(GL_BLEND);
    qBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    float qx = floorf(dx - b - 1.0f), qy = floorf(dy - b - 1.0f);
    float qw = ceilf(dx + dw + b + shx + 2.0f) - qx, qh = ceilf(dy + dh + b + shy + 2.0f) - qy;
    float orad = g_morad >= 0.0f ? g_morad : r + b;
    float sha = g_msha >= 0 ? (float)g_msha / 256.0f : (float)(alpha / 3) / 256.0f;
    qUniform2f(M.screen, (float)g_ow, (float)g_oh);
    qUniform4f(M.dst, qx, qy, qw, qh);
    qUniform4f(M.src, 0.0f, 0.0f, 1.0f, 1.0f);
    qUniform4f(M.rect, dx, dy, dw, dh);
    float rad3[3] = {r, b, orad};
    float rim3[3] = {(float)((g_mrim >> 16) & 255) / 255.0f, (float)((g_mrim >> 8) & 255) / 255.0f, (float)(g_mrim & 255) / 255.0f};
    float shc3[3] = {(float)((g_mshc >> 16) & 255) / 255.0f, (float)((g_mshc >> 8) & 255) / 255.0f, (float)(g_mshc & 255) / 255.0f};
    qUniform3fv(M.rad, 1, rad3);
    qUniform2f(M.sh, shx, shy);
    qUniform2f(M.alpha, (float)alpha / 256.0f, sha);
    qUniform3fv(M.rim, 1, rim3);
    qUniform3fv(M.shc, 1, shc3);
    if (g_mini_cut < 1.0f) { qEnable(GL_SCISSOR_TEST); int ch = (int)(dh * g_mini_cut + 0.5f); qScissor(0, g_oh - (int)(dy + 0.5f) - ch, g_ow, ch); }
    qDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    if (g_mini_cut < 1.0f) qDisable(GL_SCISSOR_TEST);
    g_mrim = 0x2A2018u; g_mshc = 0x000000u; g_msha = -1; g_morad = -1.0f;
    qUseProgram(g_qprog);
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
    g_show_dirty = 1;
    *w = g_cw_; *h = g_ch_;
    return buf;
}
#endif
