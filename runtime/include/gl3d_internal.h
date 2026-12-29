/* Private interface between the renderer, effects and SDL presenter. */
#pragma once
#ifdef PH_SDL
#include <SDL2/SDL.h>          /* (before rt.h: windows.h and the recompiler's macros don't mix) */
#include <SDL2/SDL_opengl.h>
#endif
#include <math.h>
#include "rt.h"
#include "gpu3d_poly.h"
#include "perf.h"
#include "texfilter.h"
#ifdef PH_SDL
/* ---- the OpenGL functions (all looked up at run time: nothing to link) ---- */
#define GLFUNCS \
    X(const GLubyte *, GetString, (GLenum)) X(void, GetIntegerv, (GLenum, GLint *)) X(GLenum, GetError, (void)) \
    X(void, Viewport, (GLint, GLint, GLsizei, GLsizei)) X(void, Clear, (GLbitfield)) X(void, ClearStencil, (GLint)) \
    X(void, Enable, (GLenum)) X(void, Disable, (GLenum)) X(void, DepthFunc, (GLenum)) X(void, DepthMask, (GLboolean)) X(void, Scissor, (GLint, GLint, GLsizei, GLsizei)) \
    X(void, ColorMask, (GLboolean, GLboolean, GLboolean, GLboolean)) \
    X(void, ColorMaski, (GLuint, GLboolean, GLboolean, GLboolean, GLboolean)) \
    X(void, StencilFunc, (GLenum, GLint, GLuint)) X(void, StencilOp, (GLenum, GLenum, GLenum)) X(void, StencilMask, (GLuint)) \
    X(void, BlendFuncSeparate, (GLenum, GLenum, GLenum, GLenum)) X(void, BlendEquation, (GLenum)) \
    X(void, DrawElements, (GLenum, GLsizei, GLenum, const void *)) \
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
#define X(ret, name, args) extern ret (APIENTRY *q##name) args;
GLFUNCS
#undef X

/* Shared context, shader programs and output pictures. */
extern SDL_Window *g_swin;
extern SDL_GLContext g_sctx;
extern int g_show_dirty;
extern const char *g_missing, *k_post_vs;
extern GLuint g_vao, g_vbo, g_tz, g_t2, g_ofbo[3], g_otex[3], g_ofull[3];
extern int g_tw, g_th;
extern u64 g_pictures;
extern u32 g_state_loads;
unsigned char *stbi_load(const char *name, int *x, int *y, int *n, int want);
void stbi_image_free(void *p);
typedef struct { int w, h, S, ext; u64 frame; } GlPicture;
extern GlPicture g_opic[3];
int gl3d_load_funcs(void);
void gl3d_attributes(int double_buffer);
GLuint gl3d_link(const char *vs, const char *fs);
void gl3d_full_target(GLuint tex, int w, int h);
void gl3d_vertices(GLuint *vao, GLuint *vbo, int seam);

enum { VTXF = 12 };   /* floats a vertex: screen x y depth w, colour, s t, clip x y w */
#define RN 4                             /* pieces along a side */
#define RP ((RN + 1) * (RN + 2) / 2)     /* unique points on a triangular grid */
#define RV (RN * RN * 3)                 /* corners drawn */
static inline u16 reg16(const GlFrame *f, u32 a) { u16 v; memcpy(&v, &f->regs[a - 0x300], 2); return v; }
static inline void cross3(const float *a, const float *b, float *o) { o[0] = a[1] * b[2] - a[2] * b[1]; o[1] = a[2] * b[0] - a[0] * b[2]; o[2] = a[0] * b[1] - a[1] * b[0]; }
static inline float unit3(float *a) { float l = sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]); if (l > 0) for (int i = 0; i < 3; i++) a[i] /= l; return l; }
static inline u32 side_key(const Vtx *a, const Vtx *b) { u32 h = (u32)(a->x + b->x) * 73856093u ^ (u32)(a->y + b->y) * 19349663u ^ (u32)(a->w + b->w) * 83492791u; return h ^ h >> 13; }
static inline int vnear(const Vtx *a, const Vtx *b) { return abs(a->x - b->x) < 12 && abs(a->y - b->y) < 12 && abs(a->w - b->w) < 12; }
static inline int persp(const Poly *p) { for (int k = 0; k < p->nv; k++) if (p->v[k].w != 4096) return 1; return 0; }

static inline float *pack_vertex(float *q, const Vtx *v) {
    const float inv = 1.0f / 4096.0f;
    *q++ = v->sx; *q++ = v->sy; *q++ = v->sz; *q++ = (float)v->w;
    *q++ = (float)v->r; *q++ = (float)v->g; *q++ = (float)v->b; *q++ = (float)v->s; *q++ = (float)v->t;
    *q++ = (float)v->x * inv; *q++ = (float)v->y * inv; *q++ = (float)v->w * inv;
    return q;
}

/* Model subdivision and the shadow caster draw pipeline. */
extern int *g_bendof, *g_first, *g_count;
extern u32 *g_indices;   /* g_first and g_count are measured in indices */
void gl3d_round(const Poly *const *order, int n, const GlFrame *f);
int gl3d_round_count(int i);
float *gl3d_round_put(int i, const Poly *p, const float *lens, float *q, u32 *idx, u32 base);
void gl3d_shadow_begin(const float *lm);
void gl3d_shadow_draw(const Poly *p, const GlFrame *f, int i, int fmt, int own, int first, int count);
GLuint gl3d_shadow_tex(const Poly *p, const GlFrame *f, int *rw, int *rh);
GLuint gl3d_shadow_tex_at(int i, int n, const Poly *p, const GlFrame *f, int *rw, int *rh);
void gl3d_shadow_batch(int mode, int fmt, GLuint tex, int tw, int th, int rw, int rh, int wrap, int first, int count);
int gl3d_sea(const Poly *sea, const GlFrame *f);
void gl3d_clear_deferred(int slot);
void gl3d_ensure_slot(int slot);
int gl3d_render_now(const Poly *const *order, int n, const GlFrame *f);
int interp3d_draw_slot(int slot);

typedef struct {
    GLint propia, junta, lado, borde, rect2, corta, size, pass, mode, alpha, polyid, fmt, wrap, disp,
           aref, wbuf, zbias, nofog, S, nedge, tsize, rsize, toon, edge, yr, smooth, hard, strect, raya, lm, sun,
           smap, sdark, stex, sbias, sreach, glowlo, glowon, filt, mat, mar, sealevel, maru, marv, marc, fx, out,
           time, wm, eye, sunw, agua, brotes, suelo, ms, tint, tm;
} PolyUniforms;
extern PolyUniforms g_poly_uniforms;

/* Effects in drawing order. */
extern int g_sun_shadows, g_sun_game, g_glow, g_dof, g_cine_now, g_stitched_3d;
float *gl3d_reserve_vertices(int count);
int gl3d_sun(const Poly *const *order, int n, const GlFrame *f, int nvtx);
void gl3d_cam_world(const SceneCam *k, float m[12], float eye[3]);
void gl3d_list_camera(SceneCam *cam);
int gl3d_world(const Poly *const *order, int n, const GlFrame *f, int sun, int *lighting, float rim[2]);
int gl3d_glow_ready(const Poly *const *order, int n);
int gl3d_wide(const Poly *p);
GLuint gl3d_ao(const GlFrame *f, int PW, int PH, int S, int wb);
GLuint gl3d_post_target(GLuint dst, int glow, int dof);
int gl3d_dof_ready(void);
void gl3d_finish(GLuint dst, int glow, int dof, int PW, int PH, int S);
void gl3d_warmup(void);
void gl3d_fx_warmup(int pw, int ph, GLuint *smap_out, GLuint *ao_out);
#endif
