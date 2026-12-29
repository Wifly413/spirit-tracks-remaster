/* Geometry refinement, lighting and full-screen effects. */
#include "gl3d_internal.h"
#ifdef PH_SDL
/* ---- round models (textures/fx/modelos.bin, made by remaster/modelos.py) ----
 * The characters are made of few polygons and their outline shows it. For the ones in that file each polygon is drawn
 * as 16 small triangles on a curve through the same corners. The file says how far each point of the curve lies from
 * the flat triangle, in the triangle's own axes: it holds in any pose. The polygon is found by its texture coordinates
 * and its shape (and, for the models that list them, its texture). One of four corners is two triangles. Along a side two
 * polygons share, both use the mean of their two curves, so nothing opens at a joint. Their light, which the DS works out
 * at the corners, follows a curve too: the edge of a cartoon shade was cut straight at every polygon. */
#define RMAX 1024                        /* models in modelos.bin */
#define RBM  ((RMAX + 63) / 64)
typedef struct { s16 uv[6]; u16 v[3], model; float side[3], d[RP][3]; u16 flat, mat; float rest[3][3]; } Round;   /* v: which corners of the model; rest: where, standing still */
typedef struct { Vtx v; u32 at; u8 bad; } Corner;    /* where each of a model's corners is in this picture */
typedef struct { u64 tex; u32 model, swells; } RoundTex;   /* a texture a model wears, in order; model + WHEEL: it is that of its wheels; swells: the game blows it up */
#define WHEEL 0x10000u
static Corner *g_corner[RMAX]; static u32 g_cornerat;
static int g_rfirst[RMAX + 1], g_rmax_model; static u8 g_rworn[RMAX], g_rswells[RMAX]; static RoundTex *g_rtex; static int g_nrtex;   /* each model's triangles; whether its textures are known */
static Round *g_round; static int g_nround;
typedef struct { s16 uv[6]; int idx; } RHashEntry;
static RHashEntry *g_rhash; static int g_rmask;   /* g_rhash: compact UV + first index (avoids 22 MB g_round misses) */
static u64 g_rbloom[8192];                        /* 64 KiB 2-hash Bloom filter for UV existence */
enum { TMASK_N = 1024 };
typedef struct { u64 tex; u64 mask[RBM]; u8 used, has_wheel; } TexMask;
static TexMask g_tmask[TMASK_N];
static u64 g_unworn_mask[RBM];
typedef struct { float l[3], g; u16 v[3], model; u8 flat; } Form;   /* its sides over their sum, the sum, its corners: next to each other, thousands are looked through for a picture */
static Form *g_rform;
typedef struct { int idx; float l[3], g; } WheelTri;
static WheelTri *g_rwheel; static int g_rwfirst[RMAX + 1];
static int *g_rnext, *g_rskip;       /* the next one with the same coordinates, in order, and the next of another model; -1: none. (Thousands share theirs: a plain colour is one point of a picture) */
static u8 g_rtri[RV]; static u8 g_rw[RP][3], g_rcorner[3], g_redge[3][RN + 1]; static float g_rcub[RP][10];   /* the small triangles; the points' weights; the three corners */
int g_round_models = 1;
static inline u32 round_key(const s16 *uv, int k) {   /* from corner k on */
    u32 h = 2166136261u;
    if (k == 0) {
        h = (h ^ (u16)uv[0]) * 16777619u; h = (h ^ (u16)uv[1]) * 16777619u;
        h = (h ^ (u16)uv[2]) * 16777619u; h = (h ^ (u16)uv[3]) * 16777619u;
        h = (h ^ (u16)uv[4]) * 16777619u; h = (h ^ (u16)uv[5]) * 16777619u;
    } else if (k == 1) {
        h = (h ^ (u16)uv[2]) * 16777619u; h = (h ^ (u16)uv[3]) * 16777619u;
        h = (h ^ (u16)uv[4]) * 16777619u; h = (h ^ (u16)uv[5]) * 16777619u;
        h = (h ^ (u16)uv[0]) * 16777619u; h = (h ^ (u16)uv[1]) * 16777619u;
    } else {
        h = (h ^ (u16)uv[4]) * 16777619u; h = (h ^ (u16)uv[5]) * 16777619u;
        h = (h ^ (u16)uv[0]) * 16777619u; h = (h ^ (u16)uv[1]) * 16777619u;
        h = (h ^ (u16)uv[2]) * 16777619u; h = (h ^ (u16)uv[3]) * 16777619u;
    }
    return h ^ h >> 15;
}
static void round_load(void) {
    static int done; if (done) return; done = 1;
    { const char *e = getenv("PH_MODELOS"); if (e) g_round_models = atoi(e); }
    char path[1300]; snprintf(path, sizeof path, "%sfx/modelos.bin", texpack_dir());
    FILE *f = fopen(path, "rb"); if (!f) return;
    char m[4]; u32 n = 0, nt = 0;
    int ok = fread(m, 1, 4, f) == 4 && !memcmp(m, "MOD4", 4) && fread(&n, 4, 1, f) == 1 && n && n < 400000
          && (g_round = malloc(n * sizeof(Round))) && fread(g_round, sizeof(Round), n, f) == n
          && fread(&nt, 4, 1, f) == 1 && nt < 100000
          && (g_rtex = malloc((nt + 1) * sizeof(RoundTex))) && fread(g_rtex, sizeof(RoundTex), nt, f) == nt;
    fclose(f);
    if (!ok) goto fail;
    g_nround = (int)n; g_nrtex = (int)nt;
    for (int i = 0; i < g_nround; i++) if (g_round[i].model >= RMAX || (i && g_round[i].model < g_round[i - 1].model)) goto fail;
    for (g_rmask = 1024; g_rmask < g_nround * 4; g_rmask *= 2) {}
    g_rhash = malloc((size_t)g_rmask * sizeof *g_rhash);
    g_rnext = malloc((size_t)g_nround * 2 * sizeof(int));
    g_rform = malloc((size_t)g_nround * sizeof *g_rform);
    if (!g_rhash || !g_rnext || !g_rform) goto fail;
    g_rskip = g_rnext + g_nround;
    g_rmax_model = g_nround > 0 ? (int)g_round[g_nround - 1].model + 1 : 0;
    if (g_rmax_model > RMAX) g_rmax_model = RMAX;
    for (int i = 0, k = 0; k <= RMAX; k++) { while (i < g_nround && g_round[i].model < k) i++; g_rfirst[k] = i; }
    for (int i = 0; i < g_nrtex; i++) if (g_rtex[i].model < RMAX) { g_rworn[g_rtex[i].model] = 1; g_rswells[g_rtex[i].model] = g_rtex[i].swells != 0; }
    memset(g_unworn_mask, 0, sizeof g_unworn_mask);
    for (int m = 0; m < g_rmax_model; m++) if (!g_rworn[m]) g_unworn_mask[m >> 6] |= 1ull << (m & 63);
    memset(g_tmask, 0, sizeof g_tmask);
    for (int i = 0; i < g_nrtex; i++) {
        u64 tx = g_rtex[i].tex;
        u32 slot = (u32)((tx * 0x9E3779B97F4A7C15ull) >> 54) & (TMASK_N - 1);
        for (int p = 0; p < TMASK_N; p++, slot = (slot + 1) & (TMASK_N - 1)) {
            if (!g_tmask[slot].used) {
                g_tmask[slot].used = 1; g_tmask[slot].tex = tx; g_tmask[slot].has_wheel = 0;
                memcpy(g_tmask[slot].mask, g_unworn_mask, sizeof g_unworn_mask);
                break;
            }
            if (g_tmask[slot].tex == tx) break;
        }
        if (g_tmask[slot].used && g_tmask[slot].tex == tx) {
            if (g_rtex[i].model < RMAX) g_tmask[slot].mask[g_rtex[i].model >> 6] |= 1ull << (g_rtex[i].model & 63);
            else if (g_rtex[i].model >= WHEEL) g_tmask[slot].has_wheel = 1;
        }
    }
    for (int i = 0; i < g_nround; i++) {
        const float *l = g_round[i].side; float g = l[0] + l[1] + l[2]; float inv = g > 1e-6f ? 1.0f / g : 0.0f;
        for (int k = 0; k < 3; k++) { g_rform[i].l[k] = l[k] * inv; g_rform[i].v[k] = g_round[i].v[k] & 1023; }
        g_rform[i].g = g; g_rform[i].model = g_round[i].model; g_rform[i].flat = (u8)(g_round[i].flat != 0);
    }
    /* Pre-index wheel triangles (flat & 2) compactly per model so train frames skip non-wheel faces. */
    {
        int nw = 0;
        for (int i = 0; i < g_nround; i++) if (g_round[i].flat & 2) nw++;
        g_rwheel = nw ? malloc((size_t)nw * sizeof *g_rwheel) : NULL;
        int wi = 0;
        for (int m = 0; m < RMAX; m++) {
            g_rwfirst[m] = wi;
            if (!g_rwheel) continue;
            for (int i = g_rfirst[m]; i < g_rfirst[m + 1]; i++) if (g_round[i].flat & 2) {
                g_rwheel[wi].idx = i;
                g_rwheel[wi].l[0] = g_rform[i].l[0]; g_rwheel[wi].l[1] = g_rform[i].l[1]; g_rwheel[wi].l[2] = g_rform[i].l[2];
                g_rwheel[wi].g = g_rform[i].g;
                wi++;
            }
        }
        g_rwfirst[RMAX] = wi;
    }
    for (int i = 0; i < g_rmask; i++) g_rhash[i].idx = -1;
    memset(g_rbloom, 0, sizeof g_rbloom);
    g_rmask--;
    for (int i = g_nround - 1; i >= 0; i--) {   /* (backwards: each goes before the ones already there) */
        u32 h0 = round_key(g_round[i].uv, 0), h = h0;
        u32 b1 = h0 & 0x7FFFFu, b2 = ((h0 >> 13) ^ (h0 * 0x9E3779B1u >> 13)) & 0x7FFFFu;
        g_rbloom[b1 >> 6] |= 1ull << (b1 & 63);
        g_rbloom[b2 >> 6] |= 1ull << (b2 & 63);
        while (g_rhash[h & g_rmask].idx >= 0 && memcmp(g_rhash[h & g_rmask].uv, g_round[i].uv, sizeof g_round[i].uv)) h++;
        RHashEntry *e = &g_rhash[h & g_rmask];
        int j = g_rnext[i] = e->idx;
        g_rskip[i] = j >= 0 && g_round[j].model == g_round[i].model ? g_rskip[j] : j;
        memcpy(e->uv, g_round[i].uv, sizeof e->uv);
        e->idx = i;
    }
    int at[RN + 1][RN + 1], k = 0, c = 0;
    for (int i = 0; i <= RN; i++) for (int j = 0; j <= RN - i; j++) { g_rw[k][0] = (u8)i; g_rw[k][1] = (u8)j; g_rw[k][2] = (u8)(RN - i - j); at[i][j] = k++; }
    for (k = 0; k < RP; k++) {   /* (of a cubic: the corners, two points along each side, the middle) */
        float a = g_rw[k][0] / (float)RN, b = g_rw[k][1] / (float)RN, d = g_rw[k][2] / (float)RN;
        const float q[10] = { a * a * a, b * b * b, d * d * d, 3 * a * a * b, 3 * a * b * b, 3 * b * b * d, 3 * b * d * d, 3 * d * d * a, 3 * d * a * a, 6 * a * b * d };
        memcpy(g_rcub[k], q, sizeof q);
    }
    g_rcorner[0] = (u8)at[RN][0]; g_rcorner[1] = (u8)at[0][RN]; g_rcorner[2] = (u8)at[0][0];
    for (int i = 0; i <= RN; i++) { g_redge[0][i] = (u8)at[RN - i][i]; g_redge[1][i] = (u8)at[0][RN - i]; g_redge[2][i] = (u8)at[i][0]; }
    for (int i = 0; i < RN; i++) for (int j = 0; j < RN - i; j++) {
        g_rtri[c++] = (u8)at[i][j]; g_rtri[c++] = (u8)at[i + 1][j]; g_rtri[c++] = (u8)at[i][j + 1];
        if (i + j < RN - 1) { g_rtri[c++] = (u8)at[i + 1][j]; g_rtri[c++] = (u8)at[i + 1][j + 1]; g_rtri[c++] = (u8)at[i][j + 1]; }
    }
    return;
fail:
    free(g_round); g_round = NULL; free(g_rtex); g_rtex = NULL;
    free(g_rhash); g_rhash = NULL; free(g_rnext); g_rnext = NULL; g_rskip = NULL;
    free(g_rform); g_rform = NULL; g_nround = g_nrtex = 0;
}
/* one polygon's curve, for a picture being drawn. The DS leaves out the polygons turned away from the camera, but once
 * curved a strip of them can show past the outline and at a bent joint: those whose corners are all known from the
 * polygons drawn are added beside one of their neighbours (host), and of them only what faces the camera is drawn. */
typedef struct { int host, next; const Round *m; Vtx v[3]; float d[RP][3], rgb[10][3]; u8 back, line, met, flatcol; } Bend;   /* d: in the view; rgb: its light, a cubic; line: the sides along which it goes straight; met: the ones it shares with another */
static const Round g_rnone = { .side = {1, 1, 1}, .model = 0xFFFF, .flat = 1 };   /* (half of a polygon of four corners whose other half is a curve) */
static Bend *g_bend; static int g_nbend, g_bendcap;
int *g_bendof;                                /* per polygon: its first Bend, or -1 */
typedef struct { s32 a[3], b[3]; int bend, side; u32 gen; } Side;
static Side *g_side; static int g_sidecap; static u32 g_side_gen;
static int round_side(int side, int k) { /* the k-th point along side 0 (corner 0 to 1), 1 (1 to 2), 2 (2 to 0) */
    int w[3]; w[side] = RN - k; w[(side + 1) % 3] = k; w[(side + 2) % 3] = 0;
    for (int i = 0; i < RP; i++) if (g_rw[i][0] == w[0] && g_rw[i][1] == w[1]) return i;
    return 0;
}
static inline float round_shape_inv(const Vtx *v, float inv0, float inv5, float o[3][3], float *len) {
    const float inv4 = 1.0f / 4096.0f;
    for (int k = 0; k < 3; k++) { o[k][0] = v[k].x * inv0; o[k][1] = v[k].y * inv5; o[k][2] = -v[k].w * inv4; }
    for (int k = 0; k < 3; k++) {
        const float *a = o[k], *b = o[(k + 1) % 3];
        float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
        len[k] = sqrtf(dx * dx + dy * dy + dz * dz);
    }
    return len[0] + len[1] + len[2];
}
static float round_shape(const Vtx *v, const float *L, float o[3][3], float *len) {   /* its corners in the view, its sides; the sum of them */
    return round_shape_inv(v, 1.0f / (4096.0f * L[0]), 1.0f / (4096.0f * L[5]), o, len);
}
static Bend *round_add(int host, const Round *m, const Vtx *v, const float *L, int back) {
    if (g_nbend == g_bendcap) { int c = g_bendcap ? g_bendcap * 2 : 1024; Bend *b = realloc(g_bend, (size_t)c * sizeof *b); if (!b) return NULL; g_bend = b; g_bendcap = c; }
    float o[3][3], len[3], size = round_shape(v, L, o, len) / (m->side[0] + m->side[1] + m->side[2]);
    Bend *b = &g_bend[g_nbend]; b->host = host; b->next = g_bendof[host]; g_bendof[host] = g_nbend++; b->m = m; b->back = (u8)back; b->line = b->met = b->flatcol = 0;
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
typedef struct { int host, may, nmay, first[3]; Vtx v[3]; s16 uv[6]; float len[3], q; const u64 *wmask; u8 done, half, nfit, wheel; u16 fit[6]; } Piece;   /* half: 1, 2 of a polygon of four corners; fit: the models it could be of */
static Piece *g_piece; static int g_npiece, g_piececap;
typedef struct { int round, turn; float err, size; } May;   /* a triangle of a model a piece could be, from its corner `turn` on (may, nmay: the piece's) */
static May *g_may; static int g_maycap;
static inline int round_first(const s16 *uv, int r) {   /* the first with these texture coordinates from corner r on, or -1 */
    u32 h0 = round_key(uv, r);
    u32 b1 = h0 & 0x7FFFFu, b2 = ((h0 >> 13) ^ (h0 * 0x9E3779B1u >> 13)) & 0x7FFFFu;
    if (!((g_rbloom[b1 >> 6] >> (b1 & 63)) & 1ull) || !((g_rbloom[b2 >> 6] >> (b2 & 63)) & 1ull)) return -1;
    s16 u0, u1, u2, u3, u4, u5;
    if (r == 0) { u0 = uv[0]; u1 = uv[1]; u2 = uv[2]; u3 = uv[3]; u4 = uv[4]; u5 = uv[5]; }
    else if (r == 1) { u0 = uv[2]; u1 = uv[3]; u2 = uv[4]; u3 = uv[5]; u4 = uv[0]; u5 = uv[1]; }
    else { u0 = uv[4]; u1 = uv[5]; u2 = uv[0]; u3 = uv[1]; u4 = uv[2]; u5 = uv[3]; }
    for (u32 h = h0; ; h++) {
        const RHashEntry *e = &g_rhash[h & g_rmask];
        if (e->idx < 0) return -1;
        if (e->uv[0] == u0 && e->uv[1] == u1 && e->uv[2] == u2 && e->uv[3] == u3 && e->uv[4] == u4 && e->uv[5] == u5) return e->idx;
    }
}
/* gl3d.c, per-picture cache shared with the texture and seam passes. */
extern u64 gl3d_picture_hash(const Poly *p, const GlFrame *f);
static inline const u64 *tex_mask_of(u64 h, int *wheel_out) {
    u32 slot = (u32)((h * 0x9E3779B97F4A7C15ull) >> 54) & (TMASK_N - 1);
    for (int p = 0; p < TMASK_N; p++, slot = (slot + 1) & (TMASK_N - 1)) {
        const TexMask *e = &g_tmask[slot];
        if (!e->used) break;
        if (e->tex == h) { *wheel_out = e->has_wheel; return e->mask; }
    }
    *wheel_out = 0;
    return g_unworn_mask;
}
static const RoundTex *round_worn(u64 h, u32 model) {   /* the first at or after (h, model) with that texture */
    int a = 0, b = g_nrtex;
    while (a < b) { int c = (a + b) / 2; if (g_rtex[c].tex < h || (g_rtex[c].tex == h && g_rtex[c].model < model)) a = c + 1; else b = c; }
    return a < g_nrtex && g_rtex[a].tex == h ? &g_rtex[a] : NULL;
}
/* A polygon the picture's edge cuts is rounded whole, from its own corners, and the card cuts it. Cut first, its shape was
 * no triangle of the model: it went flat as it touched the edge, and the tent it belonged to and the shadow on it changed
 * shape in one picture (2026-12-29, Forest Sanctuary village). Not what passes behind the eye or the far plane, nor in a
 * viewport smaller than the screen, which only the cut keeps in. */
static int round_whole(const Poly *p) {
    if (!p->clipped || (p->nin != 3 && p->nin != 4) || p->vw < 256 || p->vh < 192) return 0;
    for (int k = 0; k < p->nin; k++) {
        const Vtx *v = &p->in[k]; s64 w = v->w;
        if (w < 256 || v->z < -w || v->z > w || llabs((s64)v->x) > 16 * w || llabs((s64)v->y) > 16 * w) return 0;
    }
    return 1;
}
static void round_pieces(const Poly *const *order, int n, const GlFrame *f) {
    g_npiece = 0;
    for (int i = 0; i < n; i++) {
        const Poly *p = order[i];
        if (!(p->tex >> 26 & 7) || ((p->attr >> 4) & 3) == 3) continue;
        const Vtx *pv = p->v; int nv = p->nv;
        if (round_whole(p)) { pv = p->in; nv = p->nin; }
        else if (p->nin != nv || (nv != 3 && nv != 4)) continue;
        if (g_npiece + 2 > g_piececap) { int c = g_piececap ? g_piececap * 2 : 2048; Piece *q = realloc(g_piece, (size_t)c * sizeof *q); if (!q) return; g_piece = q; g_piececap = c; }
        int any = 0;
        for (int t = 0; t < nv - 2; t++) {
            Piece *q = &g_piece[g_npiece + t]; q->host = i; q->done = 0; q->half = (u8)(nv == 4 ? t + 1 : 0);
            q->v[0] = pv[0]; q->v[1] = pv[t + 1]; q->v[2] = pv[t + 2];
            for (int k = 0; k < 3; k++) { q->uv[2 * k] = (s16)q->v[k].s; q->uv[2 * k + 1] = (s16)q->v[k].t; }
            q->first[0] = round_first(q->uv, 0);
            q->first[1] = round_first(q->uv, 1);
            q->first[2] = round_first(q->uv, 2);
            any |= (q->first[0] >= 0 || q->first[1] >= 0 || q->first[2] >= 0);
        }
        if (any || nv == 4) {
            int wh = 0;
            const u64 *wm = tex_mask_of(gl3d_picture_hash(p, f), &wh);
            if (any || (nv == 4 && wh)) {
                for (int t = 0; t < nv - 2; t++) { g_piece[g_npiece + t].wmask = wm; g_piece[g_npiece + t].wheel = (u8)wh; }
                g_npiece += nv - 2;
            }
        }
    }
}
static int round_wears(const Round *m, const Poly *p, const GlFrame *f) {   /* is this polygon's texture one of the model's? */
    if (!g_rworn[m->model]) return 1;
    const RoundTex *t = round_worn(gl3d_picture_hash(p, f), m->model); return t && t->model == m->model;
}
/* The light along each curve: at every corner, how it changes along the surface (from all the triangles that meet there with
 * the same light); from that, a cubic over each triangle. */
typedef struct { s32 k[6]; float a[6], b[3][3], g[3][3]; int used; } Shade;
static Shade *g_shade;
static int *g_shade_slot, g_shadecap, g_nshade;
static Shade *shade_at(const Vtx *v) {
    const s32 k[6] = { v->x, v->y, v->w, v->r, v->g, v->b }; u32 h = 0;
    for (int i = 0; i < 6; i++) h = (h ^ (u32)k[i]) * 16777619u;
    for (h ^= h >> 15;; h++) {
        int *slot = &g_shade_slot[h & (u32)(g_shadecap - 1)];
        if (!*slot) {
            Shade *s = &g_shade[g_nshade++];
            *slot = g_nshade;
            memset(s, 0, sizeof *s); memcpy(s->k, k, sizeof k);
            return s;
        }
        Shade *s = &g_shade[*slot - 1];
        if (!memcmp(s->k, k, sizeof k)) return s;
    }
}
static void round_light(const float *L) {
    int cap = 1024; while (cap < g_nbend * 6) cap *= 2;
    /* At most three new corners per bend. Keep the occupied entries dense so
     * only the small index table needs clearing each frame. */
    if (cap > g_shadecap) {
        free(g_shade); free(g_shade_slot);
        g_shade = malloc((size_t)(cap / 2) * sizeof *g_shade);
        g_shade_slot = malloc((size_t)cap * sizeof *g_shade_slot);
        g_shadecap = g_shade && g_shade_slot ? cap : 0;
    }
    static float (*lo)[3][3]; static int locap;
    static Shade *(*bsh)[3]; static int bshcap;
    if (g_nbend > locap) { free(lo); lo = malloc((size_t)(g_nbend + 256) * sizeof *lo); locap = lo ? g_nbend + 256 : 0; }
    if (g_nbend > bshcap) { free(bsh); bsh = malloc((size_t)(g_nbend + 256) * sizeof *bsh); bshcap = bsh ? g_nbend + 256 : 0; }
    int on = g_shadecap != 0;
    g_nshade = 0;
    if (on) memset(g_shade_slot, 0, (size_t)g_shadecap * sizeof *g_shade_slot);
    float inv0 = 1.0f / (4096.0f * L[0]), inv5 = 1.0f / (4096.0f * L[5]);
    const float inv4 = 1.0f / 4096.0f;
    for (int turn = on ? 0 : 1; turn < 2; turn++) {
        for (int i = 0; i < g_nbend; i++) {
            Bend *b = &g_bend[i]; float o_tmp[3][3], (*op)[3] = lo ? lo[i] : o_tmp, col[3][3];
            if (!turn || !lo || !on) {
                for (int k = 0; k < 3; k++) { op[k][0] = b->v[k].x * inv0; op[k][1] = b->v[k].y * inv5; op[k][2] = -b->v[k].w * inv4; }
            }
            for (int k = 0; k < 3; k++) { col[k][0] = (float)b->v[k].r; col[k][1] = (float)b->v[k].g; col[k][2] = (float)b->v[k].b; }
            int flat = 1; for (int c = 0; c < 3; c++) if (col[0][c] != col[1][c] || col[0][c] != col[2][c]) flat = 0;
            /* A flat patch still contributes to its neighbours' least-squares
             * matrix. Its colour differences are zero and it only reads the
             * three corner colours in round_put. */
            if (turn && flat) {
                b->flatcol = 1;
                memcpy(b->rgb, col, sizeof col);
                continue;
            }
            for (int k = 0; k < 3; k++) {
                Shade *s = !on ? NULL : (!turn ? (bsh ? (bsh[i][k] = shade_at(&b->v[k])) : shade_at(&b->v[k])) : (bsh ? bsh[i][k] : shade_at(&b->v[k])));
                if (!turn && !flat) s->used = 1;
                for (int e = 1; e < 3; e++) {
                    int j = (k + e) % 3; float d[3] = { op[j][0] - op[k][0], op[j][1] - op[k][1], op[j][2] - op[k][2] };
                    if (!turn) {
                        float l = unit3(d); if (l <= 0) continue;
                        s->a[0] += d[0] * d[0]; s->a[1] += d[0] * d[1]; s->a[2] += d[0] * d[2]; s->a[3] += d[1] * d[1]; s->a[4] += d[1] * d[2]; s->a[5] += d[2] * d[2];
                        if (!flat) for (int c = 0; c < 3; c++) for (int x = 0; x < 3; x++) s->b[c][x] += d[x] * (col[j][c] - col[k][c]) / l;
                        continue;
                    }
                    int side = e == 1 ? k : j, at = e == 1 ? 3 + 2 * k : 4 + 2 * j;   /* (side j goes from j to j + 1) */
                    for (int c = 0; c < 3; c++) {
                        float q = 0; if (s && !(b->line >> side & 1)) q = (s->g[c][0] * d[0] + s->g[c][1] * d[1] + s->g[c][2] * d[2] - (col[j][c] - col[k][c])) / 3.0f;
                        b->rgb[at][c] = (2 * col[k][c] + col[j][c]) / 3.0f + (q > 4 ? 4 : q < -4 ? -4 : q);
                    }
                }
            }
            if (turn) {
                b->flatcol = 0;
                for (int c = 0; c < 3; c++) {
                    float m = 0, v = (col[0][c] + col[1][c] + col[2][c]) / 3.0f; for (int k = 3; k < 9; k++) m += b->rgb[k][c] / 6.0f;
                    b->rgb[9][c] = m + (m - v) * 0.5f; for (int k = 0; k < 3; k++) b->rgb[k][c] = col[k][c];
                }
            }
        }
        if (!turn) for (int i = 0; i < g_nshade; i++) {
            Shade *s = &g_shade[i]; if (!s->used) continue;
            float r = 0.03f * (s->a[0] + s->a[3] + s->a[5]) + 1e-9f, a = s->a[0] + r, b = s->a[1], c = s->a[2], d = s->a[3] + r, e = s->a[4], g = s->a[5] + r;
            float A = d * g - e * e, B = c * e - b * g, C = b * e - c * d, D = a * g - c * c, E = b * c - a * e, G = a * d - b * b, det = a * A + b * B + c * C;
            if (det <= 0) continue;
            for (int k = 0; k < 3; k++) { const float *y = s->b[k]; s->g[k][0] = (A * y[0] + B * y[1] + C * y[2]) / det; s->g[k][1] = (B * y[0] + D * y[1] + E * y[2]) / det; s->g[k][2] = (C * y[0] + E * y[1] + G * y[2]) / det; }
        }
    }
}
enum { CORNER_BUCKETS = 4096 };
static inline unsigned corner_bucket(const Round *m, int k) {
    return (m->model * 2654435761u + m->v[k]) & (CORNER_BUCKETS - 1);
}
static int shares_side(const Bend *b, const Round *m, const Vtx *v, int lost) {
    const Round *o = b->m;
    if (o->model != m->model || o->mat != m->mat) return 0;
    int count = 0;
    for (int a = 0; a < 3; a++) for (int k = 0; k < 3; k++) if (o->v[a] == m->v[k]) {
        if (k != lost && !vnear(&b->v[a], &v[k])) return 0;
        count++;
    }
    return count >= 2;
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
    g_cornerat++;
    const float *L = cam->p;
    float inv0 = 1.0f / (4096.0f * L[0]), inv5 = 1.0f / (4096.0f * L[5]);
    int nmod = g_rmax_model;
    static float msize[RMAX]; float sum[RMAX] = {0}; int nsum[RMAX] = {0};   /* each model's size in this scene */
    int votes[RMAX] = {0}, uniq[RMAX] = {0}; u8 active[RMAX] = {0};
    /* which of the models are in this picture (told apart when two share polygons, such as Link's two outfits) */
    round_pieces(order, n, f);
    for (int i = 0; i < g_npiece; i++) {
        Piece *p = &g_piece[i]; p->nfit = 0;
        float o[3][3], len[3]; p->q = round_shape_inv(p->v, inv0, inv5, o, len);
        if (p->q <= 0) { p->len[0] = p->len[1] = p->len[2] = 0; continue; }
        float invq = 1.0f / p->q;
        p->len[0] = len[0] * invq; p->len[1] = len[1] * invq; p->len[2] = len[2] * invq;
        const u64 *wm = p->wmask;
        u64 hit[RBM] = {0}; int nhit = 0, lastm = -1;
        for (int r = 0; r < 3; r++) {
            float l0 = p->len[r], l1 = p->len[(r + 1) % 3], l2 = p->len[(r + 2) % 3];
            for (int j = p->first[r], to, md = -1; j >= 0; j = to) {
                const Form *fm = &g_rform[j]; int model = fm->model; to = g_rskip[j];
                if ((hit[model >> 6] >> (model & 63)) & 1ull) continue;
                if (md != model) { if (!((wm[model >> 6] >> (model & 63)) & 1ull)) continue; md = model; }
                to = g_rnext[j];
                float err = fabsf(l0 - fm->l[0]) + fabsf(l1 - fm->l[1]) + fabsf(l2 - fm->l[2]);
                if (err < 0.1f) { hit[model >> 6] |= 1ull << (model & 63); votes[model]++; nhit++; lastm = model; if (p->nfit < 6) p->fit[p->nfit++] = (u16)model; }
            }
        }
        if (nhit == 1) uniq[lastm]++;
    }
    int any_active = 0;
    for (int m = 0; m < nmod; m++) if ((votes[m] >= 4 && uniq[m] >= 2) || (votes[m] >= 8 && uniq[m] >= 1)) { active[m] = 1; any_active = 1; }
    /* two models that are the same but for a few corners have no polygon of their own, and neither would be taken: of those
     * that fit what is left, the one that explains most of it, and so on */
    for (int more = 0; more < 12; more++) {
        int left[RMAX] = {0}, best = -1;
        for (int i = 0; i < g_npiece; i++) {
            const Piece *p = &g_piece[i]; int known = 0;
            for (int k = 0; k < p->nfit; k++) known |= active[p->fit[k]];
            if (!known) for (int k = 0; k < p->nfit; k++) left[p->fit[k]]++;
        }
        for (int m = 0; m < nmod; m++) if (left[m] >= 6 && (best < 0 || left[m] > left[best])) best = m;
        if (best < 0) break;
        active[best] = 1; any_active = 1;
    }
    if (!any_active) return;
    for (int m = 0; m < nmod; m++) if (active[m]) memset(seen + g_rfirst[m], 0, (size_t)(g_rfirst[m + 1] - g_rfirst[m]));
    /* first the polygons only one triangle of an active model can be; from them, neighbour by neighbour, the ones two could be (the
     * left leg and the right), told apart by the corners already placed; last (turn 2) what is left, without placing it */
    int nmay = 0;
    for (int turn = 0, placed = 1; turn < 3; turn += turn != 1 || !placed) {
    placed = 0;
    for (int i = 0; i < g_npiece; i++) {
        Piece *p = &g_piece[i]; if (p->done) continue;
        if (!turn) {   /* (which ones by its shape: the same in every turn) */
            p->may = nmay;
            float q = p->q;
            const u64 *wm = p->wmask;
            if (q > 0) for (int r = 0; r < 3; r++) {
                int j = p->first[r]; if (j < 0) continue;
                float l0 = p->len[r], l1 = p->len[(r + 1) % 3], l2 = p->len[(r + 2) % 3];
                for (int to, md = -1; j >= 0; j = to) {
                    int model = md >= 0 && j < g_rfirst[md + 1] ? md : g_rform[j].model; to = g_rskip[j];
                    if (!active[model]) continue;
                    if (md != model) { if (!((wm[model >> 6] >> (model & 63)) & 1ull)) continue; md = model; }
                    to = g_rnext[j];
                    const float *l = g_rform[j].l; float g = g_rform[j].g, sz = msize[model], big = g_rswells[model] ? 12.0f : 2.2f;
                    float err = fabsf(l0 - l[0]) + fabsf(l1 - l[1]) + fabsf(l2 - l[2]);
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
    for (int m = 0; m < nmod; m++) if (nsum[m]) msize[m] = sum[m] / nsum[m];
    /* a wheel turns by moving its picture, so its texture coordinates are never those of the file: it is known by its picture
     * and its shape */
    if (g_rwheel) for (int i = 0; i < g_npiece; i++) {
        Piece *p = &g_piece[i]; if (p->done || !p->half || !p->wheel || p->q <= 0) continue;
        u64 h = gl3d_picture_hash(order[p->host], f); const Round *best = NULL; float berr = 0.08f; int br = 0;
        float q = p->q, pl0 = p->len[0], pl1 = p->len[1], pl2 = p->len[2];
        for (const RoundTex *t = round_worn(h, WHEEL); t && t < g_rtex + g_nrtex && t->tex == h; t++) {
            u32 md = t->model - WHEEL; if (md >= RMAX || !active[md]) continue;
            float sz = msize[md];
            int w0 = g_rwfirst[md], w1 = g_rwfirst[md + 1];
            for (int wi = w0; wi < w1; wi++) {
                const WheelTri *wt = &g_rwheel[wi];
                if (sz > 0) { float rsz = q / wt->g; if (rsz < sz * 0.8f || rsz > sz * 1.25f) continue; }
                float e0 = fabsf(pl0 - wt->l[0]) + fabsf(pl1 - wt->l[1]) + fabsf(pl2 - wt->l[2]);
                if (e0 < berr) { berr = e0; best = &g_round[wt->idx]; br = 0; }
                float e1 = fabsf(pl1 - wt->l[0]) + fabsf(pl2 - wt->l[1]) + fabsf(pl0 - wt->l[2]);
                if (e1 < berr) { berr = e1; best = &g_round[wt->idx]; br = 1; }
                float e2 = fabsf(pl2 - wt->l[0]) + fabsf(pl0 - wt->l[1]) + fabsf(pl1 - wt->l[2]);
                if (e2 < berr) { berr = e2; best = &g_round[wt->idx]; br = 2; }
            }
        }
        if (best) {
            Vtx bv[3] = { p->v[br], p->v[(br + 1) % 3], p->v[(br + 2) % 3] };
            if (!round_add(p->host, best, bv, L, 0)) return;
            p->done = 1;
        }
    }
    if (!g_nbend) return;
    for (int i = 0; i < g_npiece; i++) if (!g_piece[i].done && g_bendof[g_piece[i].host] >= 0 && !round_add(g_piece[i].host, &g_rnone, g_piece[i].v, L, 0)) return;
    /* The missing triangles can only meet neighbours at their own corners.
     * Each chain is ordered by original bend number. Use indices, since
     * round_add can move g_bend while we fill in the missing pieces. */
    int shown = g_nbend;
    static int head[CORNER_BUCKETS], *next, capacity;
    if (shown > capacity) {
        int *buf = realloc(next, (size_t)(shown + 256) * 3 * sizeof *buf);
        if (buf) { next = buf; capacity = shown + 256; }
    }
    if (shown <= capacity) {
        memset(head, -1, sizeof head);
        for (int j = shown - 1; j >= 0; j--) {
            const Round *m = g_bend[j].m;
            if (m->model >= RMAX || !active[m->model]) continue;
            for (int k = 0; k < 3; k++) {
                unsigned h = corner_bucket(m, k);
                next[3*j+k] = head[h]; head[h] = 3*j+k;
            }
        }
    }
    for (int md = 0; md < nmod; md++) if (active[md] && g_corner[md]) {
        const Corner *mc = g_corner[md];
        for (int i = g_rfirst[md]; i < g_rfirst[md + 1]; i++) {
            if (seen[i] || g_rform[i].flat) continue;
            const u16 *fv = g_rform[i].v;
            int lost = -1, many = 0;
            for (int k = 0; k < 3; k++) { const Corner *c = &mc[fv[k]]; if (c->at != g_cornerat || c->bad) { lost = k; many++; } }
            if (many > 1) continue;
            const Round *m = &g_round[i];
            Vtx v[3];
            for (int k = 0; k < 3; k++) if (k != lost) { v[k] = mc[fv[k]].v; v[k].s = m->uv[2 * k]; v[k].t = m->uv[2 * k + 1]; }
        /* Keep the same first matching neighbour even for overlapping models,
         * repeated corners and hash collisions. Fall back to a scan on OOM. */
        int best = shown;
        if (shown <= capacity) {
            for (int k = 0; k < 3; k++) {
                for (int t = head[corner_bucket(m, k)]; t >= 0 && t < 3 * best; t = next[t]) {
                    if (shares_side(&g_bend[t / 3], m, v, lost)) { best = t / 3; break; }
                }
            }
        } else {
            for (int j = 0; j < shown; j++)
                if (shares_side(&g_bend[j], m, v, lost)) { best = j; break; }
        }
        if (best == shown) continue;
        const Bend *by = &g_bend[best];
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
    }
    /* the sides two of them share */
    int cap = 1024; while (cap < g_nbend * 8) cap *= 2;
    if (cap > g_sidecap) { free(g_side); g_side = calloc((size_t)cap, sizeof(Side)); g_sidecap = g_side ? cap : 0; g_side_gen = 0; if (!g_side) { g_nbend = 0; for (int i = 0; i < n; i++) g_bendof[i] = -1; return; } }
    cap = g_sidecap;
    if (++g_side_gen == 0) { memset(g_side, 0, (size_t)cap * sizeof(Side)); g_side_gen = 1; }
    u32 sgen = g_side_gen;
    for (int i = 0; i < g_nbend; i++) {
        Bend *b = &g_bend[i];
        for (int s = 0; s < 3; s++) {
            const Vtx *A = &b->v[s], *B = &b->v[(s + 1) % 3];
            Side *other = NULL;   /* (one of another piece: two sheets one over the other, Malladus's seal, have the same sides) */
            for (u32 h = side_key(A, B);; h++) {
                Side *e = &g_side[h & (cap - 1)];
                if (e->gen != sgen) {
                    if (!other) { *e = (Side){{A->x, A->y, A->w}, {B->x, B->y, B->w}, i, s, sgen}; break; }
                    e = other;
                } else
                if (e->a[0] != B->x || e->a[1] != B->y || e->a[2] != B->w || e->b[0] != A->x || e->b[1] != A->y || e->b[2] != A->w) continue;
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
        for (int own = 0; own < 1 + (p->clipped && p->nin >= 3); own++)   /* (and its sides before the cut: the rounded one beside it has them) */
        for (int s = 0, nv = own ? p->nin : p->nv; s < nv; s++) {
            const Vtx *pv = own ? p->in : p->v, *A = &pv[s], *B = &pv[(s + 1) % nv];
            for (u32 h = side_key(A, B); g_side[h & (cap - 1)].gen == sgen; h++) {
                Side *e = &g_side[h & (cap - 1)];
                if (e->a[0] != B->x || e->a[1] != B->y || e->a[2] != B->w || e->b[0] != A->x || e->b[1] != A->y || e->b[2] != A->w) continue;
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
        b->flatcol = 1;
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
static float *round_put(const Bend *b, const Poly *p, const float *L, float *q, u32 *idx, u32 base) {
    const Vtx *v = b->v;
    float (*pt)[VTXF] = (float (*)[VTXF])q;
    float low[3] = {0};
    int flatcol = b->flatcol;
    float fcol[3];
    if ((p->attr >> 4 & 3) == 2) for (int c = 0; c < 3; c++) { low[c] = g_shade_low; for (int k = 0; k < 3; k++) if (b->rgb[k][c] < low[c]) low[c] = b->rgb[k][c]; }
    if (flatcol) for (int c = 0; c < 3; c++) { float t = b->rgb[0][c]; fcol[c] = t < low[c] ? low[c] : t > 31 ? 31 : t; }
    float L0 = L[0] * 4096.0f, L5 = L[5] * 4096.0f, L10 = L[10] * 4096.0f;
    float vwh = p->vw * 0.5f, vhh = p->vh * 0.5f, vx0 = p->vx0, vy0 = p->vy0;
    const float invRN = 1.0f / (float)RN, inv4096 = 1.0f / 4096.0f;
    int wbuf = p->wbuffer;
    for (int j = 0; j < RP; j++) {
        float w0 = g_rw[j][0] * invRN, w1 = g_rw[j][1] * invRN, w2 = g_rw[j][2] * invRN;
        #define MIX3(f) (v[0].f * w0 + v[1].f * w1 + v[2].f * w2)
        const float *d = b->d[j];
        float x = MIX3(x) + d[0] * L0, y = MIX3(y) + d[1] * L5, z = MIX3(z) + d[2] * L10, w = MIX3(w) - d[2] * 4096.0f;
        if (w < 1.0f) w = 1.0f;
        float invw = 1.0f / w;
        float *o = pt[j];
        o[0] = (x * invw + 1.0f) * vwh + vx0; o[1] = (-y * invw + 1.0f) * vhh + vy0;
        if (wbuf) o[2] = w; else { float c = (z * 16384.0f * invw + 16383.0f) * 512.0f; o[2] = c < 0 ? 0 : c > 16777215.0f ? 16777215.0f : c; }
        o[3] = w;
        if (flatcol) { o[4] = fcol[0]; o[5] = fcol[1]; o[6] = fcol[2]; }
        else {
            const float *rc = g_rcub[j];
            for (int c = 0; c < 3; c++) {
                float t = rc[0]*b->rgb[0][c] + rc[1]*b->rgb[1][c] + rc[2]*b->rgb[2][c] + rc[3]*b->rgb[3][c] + rc[4]*b->rgb[4][c]
                        + rc[5]*b->rgb[5][c] + rc[6]*b->rgb[6][c] + rc[7]*b->rgb[7][c] + rc[8]*b->rgb[8][c] + rc[9]*b->rgb[9][c];
                o[4 + c] = t < low[c] ? low[c] : t > 31 ? 31 : t;
            }
        }
        o[7] = MIX3(s); o[8] = MIX3(t);
        o[9] = x * inv4096; o[10] = y * inv4096; o[11] = w * inv4096;
        #undef MIX3
    }
    /* a straight side with a polygon drawn whole beyond it (the train's beam, cut by the edge of the picture): the points along it
     * don't fall exactly on that one's side, and dots of what is behind showed. They go a hair past it. */
    int fmt = p->tex >> 26 & 7, clear = fmt == 1 || fmt == 6 || (p->attr >> 16 & 31) != 31;   /* (only see-through ones: a solid outline stays put) */
    for (int s = 0; clear && s < 3; s++) if (!(b->met >> s & 1)) {
        const float *A = pt[g_rcorner[s]], *B = pt[g_rcorner[(s + 1) % 3]], *C = pt[g_rcorner[(s + 2) % 3]];
        float nx = B[1] - A[1], ny = A[0] - B[0], l = sqrtf(nx * nx + ny * ny); if (l < 1) continue;
        if (nx * (C[0] - A[0]) + ny * (C[1] - A[1]) > 0) l = -l;
        float invl = 1.0f / l;
        for (int k = 1; k < RN; k++) {
            int j = g_redge[s][k]; const float *d = b->d[j]; if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > 1e-10f) continue;
            float far_ = k == RN / 2 ? 0.1f : 0.2f; pt[j][0] += nx * invl * far_; pt[j][1] += ny * invl * far_;   /* (in pixels of the DS) */
        }
    }
    /* (of one turned away, the pieces that face the camera: counter-clockwise on the screen, whose y goes down) */
    #define TURN(A, B, C) (((B)[0] - (A)[0]) * ((C)[1] - (A)[1]) - ((C)[0] - (A)[0]) * ((B)[1] - (A)[1]))
    int none = b->back && TURN(pt[g_rcorner[0]], pt[g_rcorner[1]], pt[g_rcorner[2]]) < 0;   /* (it does face it: the game hides it) */
    for (int i = 0; i < RV; i++) idx[i] = base + g_rtri[i];
    if (b->back) for (int i = 0; i < RV; i += 3) {
        const float *A = pt[g_rtri[i]], *B = pt[g_rtri[i + 1]], *C = pt[g_rtri[i + 2]];
        if (none || TURN(A, B, C) >= 0) idx[i + 1] = idx[i + 2] = idx[i];
    }
    #undef TURN
    return q + RP * VTXF;
}


void gl3d_round(const Poly *const *order, int n, const GlFrame *f) {
    round_find(order, n, f);
    round_volumes(order, n, f);
    shade_low(f);
    { static int dbg = -1; if (dbg < 0) dbg = getenv("PH_MODLOG") != NULL; if (dbg && g_pictures % 60 == 0) { int k = 0; for (int i = 0; i < g_nbend; i++) k += g_bend[i].back; fprintf(stderr, "[modelos] %d of %d polygons rounded, %d added\n", g_nbend - k, n, k); } }
}

int gl3d_round_count(int i) {
    int count = 0;
    for (int b = g_bendof[i]; b >= 0; b = g_bend[b].next) count += RV;
    return count;
}

float *gl3d_round_put(int i, const Poly *p, const float *lens, float *q, u32 *idx, u32 base) {
    for (int b = g_bendof[i]; b >= 0; b = g_bend[b].next) {
        q = round_put(&g_bend[b], p, lens, q, idx, base);
        base += RP; idx += RV;
    }
    return q;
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
enum { SMAP = 4096 };
SceneCam g_scene_cam[3];
int g_new_light = 1, g_living = 1;   /* settings: New lighting; Living water and meadows */
static GLuint g_sfbo, g_stex;
static float g_lm[12];

/* Polygons wholly outside the view, kept as sun-shadow casters (gpu3d.c hands each one here as it drops it). The DS
 * drops them, so a house just off the picture cast no shadow, and parts of it came and went as the camera moved: its
 * shadow on the ground in view changed shape near the picture's edges (playtest 2026-12-19, walking in Castle Town).
 * Kept per polygon list (the game builds one while the other is drawn), only while sun shadows are on, and drawn into
 * the shadow map only; the picture, the DS's counts and everything else never see them. */
#define OFFMAX 16384
static Poly *g_off[2]; static int g_noff[2], g_off_use = -1;
/* (and the sun's way and the world's origin for each list, taken from the game's camera when the list is finished (the
 * swap), not when it is drawn: by then the game may have moved its camera on for the next picture, and a shadow map
 * placed by the next picture's camera but filled with this picture's polygons slid by the camera's step, back and forth
 * as Link walked: the shadows' edges jumped) */
static float g_list_dir[2][3], g_list_anchor[2][3]; static int g_list_has[2];
static SceneCam list_cam[2];
static u32 list_loads[2];
static Poly *saved_off;
static int saved_noff;
static const SceneCam *saved_cam;
void gl3d_shadow_source(Poly *off, int n, const SceneCam *cam) {
    saved_off = off; saved_noff = n; saved_cam = cam;
}
int gl3d_copy_offview(Poly **out, int *cap) {
    int n = g_off_use >= 0 ? g_noff[g_off_use] : 0;
    if (n > *cap) {
        Poly *p = realloc(*out, sizeof(Poly) * (size_t)n);
        if (!p) return 0;
        *out = p; *cap = n;
    }
    if (n) memcpy(*out, g_off[g_off_use], sizeof(Poly) * (size_t)n);
    return n;
}
void gl3d_offview_begin(int list, float sx, float sy, float cy) {
    list &= 1; g_noff[list] = 0;
    int prev = list ^ 1; g_list_has[prev] = 0;   /* (the list just finished: its camera now) */
    if (!g_game_ph) {
        if (scene_cam_read(&list_cam[prev])) {
            /* Match update_clip, including the vertical offset of a
             * two-screen view. The camera carries this with its list. */
            float *p = list_cam[prev].p;
            for (int j = 0; j < 16; j += 4) {
                p[j] *= sx;
                p[j+1] = p[j+1] * sy - cy * p[j+3];
            }
        }
        list_loads[prev] = g_state_loads;
    }
    static int late = -1;
    if (late < 0) late = getenv("PH_SUNLATE") != NULL;
    if (g_sun_shadows && !late) {
        if (g_sun_dir && g_sun_dir(g_list_dir[prev])) g_list_has[prev] |= 1;
        if (g_sun_anchor && g_sun_anchor(g_list_anchor[prev])) g_list_has[prev] |= 2;
    }
}
void gl3d_offview_use(int list) {
    g_off_use = list & 1;
    if (!g_game_ph && list_loads[g_off_use] != g_state_loads) {
        /* State files contain the visible list only. */
        g_list_has[g_off_use] = g_noff[g_off_use] = list_cam[g_off_use].ok = 0;
    }
}
void gl3d_list_camera(SceneCam *cam) {
    if (g_game_ph) cam->ok = 0;
    else if (g_off_use >= 0 && list_cam[g_off_use].ok) *cam = list_cam[g_off_use];
    else scene_cam_read(cam);
}
void gl3d_offview(const Vtx *in, int n, u32 attr, u32 tex, u32 pltt, int list) {
    list &= 1;
    if (!g_sun_shadows || n < 3 || n > 4 || g_noff[list] >= OFFMAX) return;
    int alpha = (attr >> 16) & 31, mode = (attr >> 4) & 3;
    if (alpha != 31 || mode == 3) return;   /* (only what would cast: solid, not the DS's own shadows) */
    int flat = 1; for (int k = 0; k < n; k++) if (in[k].w != 4096) flat = 0;
    if (flat) return;
    /* Reject a large face only when all corners lie outside the same
     * guard plane. A roof or embankment often spans the side boundary.
     * Keep the near-plane exclusion: geometry behind the eye can cover
     * the entire room. Use wide products even for extreme clip values. */
    unsigned outside = 31;
    s64 mul = g_game_ph ? 3 : 5;
    for (int k = 0; k < n; k++) {
        s64 w = in[k].w;
        if (w <= 0 || in[k].z < -w) return;
        unsigned mask = (in[k].x > mul*w) | ((in[k].x < -mul*w) << 1) |
                        ((in[k].y > mul*w) << 2) | ((in[k].y < -mul*w) << 3) |
                        ((in[k].z > w) << 4);
        if (g_game_ph && mask) return;
        outside &= mask;
    }
    if (outside) return;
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
/* The see-through net over the sea beside a beach: the widest level piece of it in the picture, how its picture lies
 * on the world (u and v from x, z) and its colour, so that the surf carries it on under its foam. */
static const Poly *sea_find(const Poly *const *order, int n, const float m[12], float uv[2][3], float col[4], float *level) {
    /* Select the scrolling depth-equal sea layer even when the last
     * foam polygon leaves the view. A shore gradient is not a sea tile. */
    const Poly *best = NULL; float top = 1.0f;
    for (int i = 0; i < n; i++) {
        const Poly *p = order[i];
        if (!p->repl || p->repl->mat != MAT_WATER || !(p->attr & (1u << 14)) ||
            ((p->tex >> 16) & 3) != 3 || ((p->attr >> 16) & 31) == 31 || !persp(p)) continue;
        const Vtx *v = p->nin >= 3 ? p->in : p->v; float w[3][3];
        for (int k = 0; k < 3; k++) for (int j = 0; j < 3; j++) w[k][j] = (m[j * 4] * v[k].x + m[j * 4 + 1] * v[k].y + m[j * 4 + 2] * v[k].w) / 4096.0f + m[j * 4 + 3];
        float ax = w[1][0] - w[0][0], az = w[1][2] - w[0][2], bx = w[2][0] - w[0][0], bz = w[2][2] - w[0][2], d = ax * bz - az * bx;
        if (fabsf(d) <= top || fabsf(w[1][1] - w[0][1]) + fabsf(w[2][1] - w[0][1]) > 0.05f) continue;
        top = fabsf(d); best = p; *level = w[0][1];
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
/* Change in clip x,y,w from the submitted list to the interpolated view.
 * Apply the delta to the original, so a stationary camera stays exact even
 * with the game's fixed-point rounding of its rotation matrix. */
static void caster_delta(const SceneCam *from, const SceneCam *to, float d[3][4]) {
    float inv[12], eye[3];
    gl3d_cam_world(from, inv, eye);
    for (int j = 0; j < 3; j++) {
        float a = j == 2 ? -1 : from->p[j*5], b = j == 2 ? -1 : to->p[j*5];
        float za = j == 2 ? 0 : from->p[8+j], zb = j == 2 ? 0 : to->p[8+j];
        d[j][3] = b*to->c[9+j] - a*from->c[9+j] + zb*to->c[11] - za*from->c[11];
        for (int i = 0; i < 3; i++) {
            float diff = b*to->c[3*i+j] - a*from->c[3*i+j] + zb*to->c[3*i+2] - za*from->c[3*i+2];
            for (int l = 0; l < 4; l++) d[j][l] += diff*inv[4*i+l];
        }
    }
}
void gl3d_cam_delta(const SceneCam *from, const SceneCam *to, float d[3][4]) { caster_delta(from, to, d); }   /* (interp3d.c) */
static inline void move_caster(float *p, const float d[3][4]) {
    float x = p[0], y = p[1], w = p[2];
    for (int j = 0; j < 3; j++)
        p[j] += d[j][0]*x + d[j][1]*y + d[j][2]*w + d[j][3];
}
/* Identical depth limits for fitting the map and for drawing it. */
static int caster_near(const Poly *p, s32 limit) {
    if (limit <= 0) return 1;
    const Vtx *v = p->nin >= 3 ? p->in : p->v;
    int n = p->nin >= 3 ? p->nin : p->nv;
    for (int k = 0; k < n; k++) if (v[k].w <= limit) return 1;
    return 0;
}
static int sun_background(const Poly *p) {
    int mat = p->repl ? p->repl->mat : MAT_NONE;
    return mat == MAT_SKY || mat == MAT_WATER || mat == MAT_SURF || mat == 9; /* door glow */
}
/* The shadow map's axes, fixed in the world and written for clip x,y,w. Axes
 * made in clip space turn with the camera, and so did the texel grid: every
 * edge crawled while the view turned. The inverse is exact because an
 * interpolated camera is not quite a rotation. */
static int sun_axes(const SceneCam *cam, float r[3], float u[3], float d[3]) {
    const float *c = cam->c, *p = cam->p;
    float k[3][3];   /* k[i]: cross product of the other two columns */
    for (int i = 0; i < 3; i++) {
        int a = (i + 1) % 3, b = (i + 2) % 3;
        k[i][0] = c[3+a]*c[6+b] - c[6+a]*c[3+b];
        k[i][1] = c[6+a]*c[b] - c[a]*c[6+b];
        k[i][2] = c[a]*c[3+b] - c[3+a]*c[b];
    }
    float det = c[0]*k[0][0] + c[3]*k[0][1] + c[6]*k[0][2];
    if (fabsf(det) < 1e-3f || fabsf(p[0]) < 1e-6f || fabsf(p[5]) < 1e-6f) return 0;
    float D[3] = { 0.66f, -1.0f, -0.38f }, l = sqrtf(D[0]*D[0] + D[1]*D[1] + D[2]*D[2]);
    for (int i = 0; i < 3; i++) D[i] /= l;
    l = sqrtf(D[0]*D[0] + D[2]*D[2]);
    float right[3] = { -D[2]/l, 0, D[0]/l };
    float U[3] = { right[1]*D[2] - right[2]*D[1], right[2]*D[0] - right[0]*D[2], right[0]*D[1] - right[1]*D[0] };
    const float *in[3] = { right, U, D }; float *out[3] = { r, u, d };
    for (int j = 0; j < 3; j++)
        for (int i = 0; i < 3; i++)
            out[j][i] = (in[j][0]*k[i][0] + in[j][1]*k[i][1] + in[j][2]*k[i][2]) / (det * (i == 2 ? -1.0f : p[i*5]));
    /* x = p0 X - p8 w, y = p5 Y - p9 w. */
    for (int j = 0; j < 3; j++) out[j][2] += out[j][0]*p[8] + out[j][1]*p[9];
    return 1;
}
/* Use one distance for the caster fit and the receiver fade, including
 * deferred pictures and the two independently submitted halves of a boss. */
static float shadow_distance(const SceneCam *cam) {
    if (!g_sun_game) return g_sun_reach_own;
    return !g_game_ph && cam->ok && cam->sun_reach > 0 ? cam->sun_reach : g_sun_reach;
}
static int sun_pass(const Poly *const *order, int n, const GlFrame *f, int nvtx) {
    static float L[3] = { 0.85f, -0.65f, 0.45f }; static int got;   /* the way the light goes (PH_SUNDIR=x,y,z for tests) */
    if (!got) { got = 1; const char *e = getenv("PH_SUNDIR"); if (e) sscanf(e, "%f,%f,%f", &L[0], &L[1], &L[2]); }
    float Lw[3]; int lu = g_off_use;
    const float *Ls = g_sun_game ? g_sun_clip : lu >= 0 && (g_list_has[lu] & 1) ? g_list_dir[lu] : g_sun_dir && g_sun_dir(Lw) ? Lw : L;
    /* A synthetic picture can be a whole game frame behind the last list.
     * Project both the sun and the texel grid with its own camera. */
    const SceneCam *cam = &g_scene_cam[f->slot];
    int st = !g_game_ph && g_sun_game && cam->ok;
    float origin[3] = {0}, delta[3][4] = {{0}};
    /* A deferred front or back picture also keeps an older camera. */
    const SceneCam *source = saved_cam ? saved_cam : lu >= 0 ? &list_cam[lu] : NULL;
    int move = st && source && source->ok &&
        (memcmp(cam->c, source->c, sizeof cam->c) || memcmp(cam->p, source->p, sizeof cam->p));
    if (move) caster_delta(source, cam, delta);
    if (st) {
        const float *c = cam->c, *p = cam->p;
        for (int j = 0; j < 3; j++) {
            float scale = j == 2 ? -1.0f : p[j * 5];
            Lw[j] = (0.66f*c[j] - c[j+3] - 0.38f*c[j+6]) * scale;
            int row = j == 2 ? 3 : j;  /* x, y, w as in st_sun_anchor */
            origin[j] = c[9]*p[row] + c[10]*p[row+4] + c[11]*p[row+8] + p[row+12];
        }
        Ls = Lw;
    }
    float distance = shadow_distance(cam);
    float reach = distance > 0 ? distance * 1.3f : 0;
    float ln = sqrtf(Ls[0] * Ls[0] + Ls[1] * Ls[1] + Ls[2] * Ls[2]); if (ln < 1e-6f) return 0;
    float d[3] = { Ls[0] / ln, Ls[1] / ln, Ls[2] / ln };
    float up0[3] = { 0, 1, 0 }; if (fabsf(d[1]) > 0.95f) { up0[0] = 1; up0[1] = 0; }
    float r[3] = { d[1] * up0[2] - d[2] * up0[1], d[2] * up0[0] - d[0] * up0[2], d[0] * up0[1] - d[1] * up0[0] };
    float rn = sqrtf(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]); r[0] /= rn; r[1] /= rn; r[2] /= rn;
    float u[3] = { r[1] * d[2] - r[2] * d[1], r[2] * d[0] - r[0] * d[2], r[0] * d[1] - r[1] * d[0] };
    if (st) sun_axes(cam, r, u, d);   /* (else the clip axes above) */
    const float inv4096 = 1.0f / 4096.0f;
    float r4[3] = { r[0] * inv4096, r[1] * inv4096, r[2] * inv4096 };
    float u4[3] = { u[0] * inv4096, u[1] * inv4096, u[2] * inv4096 };
    float d4[3] = { d[0] * inv4096, d[1] * inv4096, d[2] * inv4096 };
    float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
    int any = 0;
    s32 reach_i = reach > 0 ? (s32)(reach * 4096.0f) : 0;
    /* (casters go a guard band further, but nothing past g_sun_reach shows a shadow: no texels spent there) */
    s32 fit_i = st && reach > 0 ? (s32)(distance * 4096.0f) : reach_i;
    for (int i = 0; i < n; i++) {
        const Poly *p = order[i];
        if (!persp(p) || (st && p->repl && p->repl->mat == MAT_SKY)) continue;
        for (int k = 0; k < p->nv; k++) {
            const Vtx *v = &p->v[k];
            float px = (float)v->x, py = (float)v->y, pw = (float)v->w;
            if (st && reach > 0) {
                /* Fit the part of a face within reach, cut where its side
                 * crosses the limit: by corners alone the fit jumped as each
                 * corner of a large floor crossed it. */
                const Vtx *q = &p->v[k + 1 == p->nv ? 0 : k + 1];
                if ((v->w > fit_i) != (q->w > fit_i)) {
                    float e = ((float)fit_i - pw) / ((float)q->w - pw);
                    float ex = px + ((float)q->x - px) * e, ey = py + ((float)q->y - py) * e, ew = (float)fit_i;
                    for (int j = 0; j < 3; j++) {
                        const float *a4 = j == 0 ? r4 : j == 1 ? u4 : d4;
                        float a = ex * a4[0] + ey * a4[1] + ew * a4[2];
                        if (a < lo[j]) lo[j] = a;
                        if (a > hi[j]) hi[j] = a;
                    }
                    any = 1;
                }
            }
            if (reach > 0 && v->w > fit_i) continue;   /* (beyond the shadows' reach) */
            float a0 = px * r4[0] + py * r4[1] + pw * r4[2];
            float a1 = px * u4[0] + py * u4[1] + pw * u4[2];
            float a2 = px * d4[0] + py * d4[1] + pw * d4[2];
            if (a0 < lo[0]) lo[0] = a0; if (a0 > hi[0]) hi[0] = a0;
            if (a1 < lo[1]) lo[1] = a1; if (a1 > hi[1]) hi[1] = a1;
            if (a2 < lo[2]) lo[2] = a2; if (a2 > hi[2]) hi[2] = a2;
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
    static int s_sun_env = -1, s_whole, s_nooff, s_noanchor, s_sunfree;
    if (s_sun_env < 0) {
        s_sun_env = 1;
        s_whole = !getenv("PH_SUNCLIPPED");
        s_nooff = getenv("PH_SUNNOOFF") != NULL;
        s_noanchor = getenv("PH_SUNNOANCHOR") != NULL;
        s_sunfree = getenv("PH_SUNFREE") != NULL;
    }
    int whole = s_whole;
    if (whole)
        for (int i = 0; i < n; i++) {
            const Poly *p = order[i];
            if (p->nin < 3 || !p->clipped || !persp(p) || (st && (sun_background(p) || !caster_near(p, reach_i)))) continue;
            for (int k = 0; k < p->nin; k++) {
                float P[3] = { p->in[k].x / 4096.0f, p->in[k].y / 4096.0f, p->in[k].w / 4096.0f };
                float a[3] = { P[0] * r[0] + P[1] * r[1] + P[2] * r[2], P[0] * u[0] + P[1] * u[1] + P[2] * u[2], P[0] * d[0] + P[1] * d[1] + P[2] * d[2] };
                if (a[0] < lo[0] || a[0] > hi[0] || a[1] < lo[1] || a[1] > hi[1]) continue;
                if (a[2] < lo[2]) lo[2] = a[2];
                if (a[2] > hi[2]) hi[2] = a[2];
            }
        }
    int noff = g_off_use >= 0 && g_off[g_off_use] && !s_nooff ? g_noff[g_off_use] : 0;
    Poly *off = noff ? g_off[g_off_use] : NULL;
    if (saved_cam && !s_nooff) { noff = saved_noff; off = saved_off; }
    /* Indoor maps intentionally exclude the offscreen architecture.
     * Do not let it enlarge the depth range or displace contact shadows. */
    /* A tall boss view can have a caster in the opposite half. */
    if (st && !cam->outdoors && !g_stitched_3d) noff = 0;
    /* Offscreen faces bypass attach_replacements. Resolve their materials
     * from this frame's texture pages before fitting and drawing shadows. */
    for (int i = 0; i < noff; i++) {
        Poly *p = &off[i];
        p->repl = st && g_tex_packs && (f->disp3d & 1) && ((p->tex >> 26) & 7)
            ? texpack_find(gl3d_picture_hash(p, f)) : NULL;
    }
    for (int i = 0; i < noff; i++) if (!st || (!sun_background(&off[i]) && caster_near(&off[i], reach_i)))   /* (the casters outside the view: the same for the depth) */
        for (int k = 0; k < off[i].nin; k++) {
            float P[3] = { off[i].in[k].x / 4096.0f, off[i].in[k].y / 4096.0f, off[i].in[k].w / 4096.0f };
            if (move) move_caster(P, delta);
            float a[3] = { P[0] * r[0] + P[1] * r[1] + P[2] * r[2], P[0] * u[0] + P[1] * u[1] + P[2] * u[2], P[0] * d[0] + P[1] * d[1] + P[2] * d[2] };
            if (a[0] < lo[0] || a[0] > hi[0] || a[1] < lo[1] || a[1] > hi[1]) continue;
            if (a[2] < lo[2]) lo[2] = a[2];
            if (a[2] > hi[2]) hi[2] = a[2];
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
    static float s_half[2]; static u64 s_small[2]; float exd[2];
    static float s_dh, s_dc; static u64 s_dsmall;
    /* Another place or a loaded state: fit afresh now, not in 4 seconds. */
    static u32 s_loads, s_room; static int s_outdoors = -1;
    if (st && (s_loads != g_state_loads || s_outdoors != cam->outdoors || s_room != cam->room_key)) {
        s_room = cam->room_key;
        s_loads = g_state_loads; s_outdoors = cam->outdoors;
        s_half[0] = s_half[1] = s_dh = 0; s_small[0] = s_small[1] = s_dsmall = 0;
    }
    float A[3], an[3] = {0, 0, 0}, texel[2];
    for (int j = 0; j < 2; j++) {
        /* (Spirit Tracks: room for the receiver's fade at the map's border outside what is seen) */
        float ex = (hi[j] - lo[j]) * 0.5f * (st ? 1.10f : 1.02f) + 1e-3f; exd[j] = ex;
        /* Leave room for a train camera turn before quantizing the extent.
         * Otherwise the sea and snow routes change texel pitch mid-turn.
         * Keep the tighter fit on foot, especially during dialogue. */
        if (st && cam->outdoors == 2) ex = fmaxf(ex, distance * (j ? 0.65f : 0.8f));
        /* (since which game frame it is too large: counting pictures, 4 seconds were 1 at 240 Hz) */
        if (s_half[j] <= 0 || ex >= s_half[j] * 0.5f) s_small[j] = 0;
        else if (!s_small[j]) s_small[j] = g_frames + 1;
        if (s_half[j] <= 0 || ex > s_half[j] || (s_small[j] && g_frames + 1 - s_small[j] > 240)) {   /* (the next of the steps 1.15^n at or above it; no new maths
                                                                            * imports: they would move the save states' memory, twin-notes 111) */
            s_small[j] = 0;
            float q = 1.0f;
            while (q < ex) q *= 1.15f;
            while (q / 1.15f >= ex) q /= 1.15f;
            s_half[j] = q;
        }
        texel[j] = 2.0f * s_half[j] / SMAP;
    }
    if (st && !s_noanchor) {
        for (int j = 0; j < 2; j++) an[j] = origin[0]*ax[j][0] + origin[1]*ax[j][1] + origin[2]*ax[j][2];
    } else if (lu >= 0 && (g_list_has[lu] & 2) && !s_noanchor) { for (int j = 0; j < 2; j++) an[j] = g_list_anchor[lu][0] * ax[j][0] + g_list_anchor[lu][1] * ax[j][1] + g_list_anchor[lu][2] * ax[j][2]; }
    else if (g_sun_anchor && !s_noanchor && g_sun_anchor(A))
        for (int j = 0; j < 2; j++) an[j] = A[0] * ax[j][0] + A[1] * ax[j][1] + A[2] * ax[j][2];
    for (int j = 0; j < 3; j++) {
        float c = (lo[j] + hi[j]) * 0.5f, h = (hi[j] - lo[j]) * 0.5f * 1.02f + 1e-3f;
        if (j < 2 && !s_sunfree) { h = s_half[j]; c = an[j] + (float)lrintf((c - an[j]) / texel[j]) * texel[j]; }
        if (j == 2 && !s_sunfree) {   /* (the depth range held the same way: every change of it moved where each surface's
                                                  * depth fell between the map's steps, and the self-shadowing pattern swam) */
            if (s_dh <= 0 || h >= s_dh * 0.5f) s_dsmall = 0;
            else if (!s_dsmall) s_dsmall = g_frames + 1;
            if (s_dh <= 0 || h > s_dh || (s_dsmall && g_frames + 1 - s_dsmall > 240)) {
                s_dsmall = 0;
                float q = 1.0f; while (q < h * 1.2f) q *= 1.15f; while (q / 1.15f >= h * 1.2f) q /= 1.15f;
                s_dh = q; s_dc = c;
            }
            if (c - h < s_dc - s_dh || c + h > s_dc + s_dh) {
                float step = s_dh * (1.0f / 32.0f);
                s_dc = step > 1e-4f ? (float)lrintf(c / step) * step : c;
            }   /* (what is drawn left the range: centred on a coarse step) */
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
    /* A caster's far corner may lie before the depth range: flatten it there
     * instead of cutting a hole in its shadow. */
    if (st) qEnable(0x864F /* GL_DEPTH_CLAMP */);
    if (qPolygonOffset) { qEnable(0x8037 /* GL_POLYGON_OFFSET_FILL */); qPolygonOffset(st ? 3.5f : 2.0f, st ? 6.0f : 4.0f); }
    gl3d_shadow_begin(g_lm);
    u32 disp = f->disp3d;
    /* Batch shadow casters as GL_TRIANGLES grouped by texture state (order-independent GL_LESS depth). */
    typedef struct { u64 key; GLuint tex; int i, mode, fmt, tw, th, rw, rh, wrap, ntri, shared; } SCast;
    static GLuint sibo; static u32 *si; static int sicap;
    static GLuint svao;
    static SCast *scast; static int scastcap;
    /* Only the clip coordinates and UVs are used here. Appended casters
     * have no corresponding vertex in the main pass's edge attribute buffer. */
    if (!svao) {
        qGenVertexArrays(1, &svao);
        qBindVertexArray(svao);
        qBindBuffer(GL_ARRAY_BUFFER, g_vbo);
        qVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, VTXF * sizeof(float), (void *)(7 * sizeof(float)));
        qVertexAttribPointer(3, 3, GL_FLOAT, GL_FALSE, VTXF * sizeof(float), (void *)(9 * sizeof(float)));
        qEnableVertexAttribArray(2); qEnableVertexAttribArray(3);
        qGenBuffers(1, &sibo);
        qBindBuffer(GL_ELEMENT_ARRAY_BUFFER, sibo);
    }
    if (n + noff > scastcap) { free(scast); scastcap = n + noff + 1024; scast = malloc(sizeof *scast * (size_t)scastcap); if (!scast) { scastcap = 0; goto shadow_fail; } }
    int ncast = 0, total_vtx = 0, total_idx = 0;
    static int sunall = -1; if (sunall < 0) sunall = getenv("PH_SUNALL") != NULL;
    for (int i = 0; i < n + noff; i++) {
        const Poly *p = i < n ? order[i] : &off[i - n];
        int alpha = (p->attr >> 16) & 31, mode = (p->attr >> 4) & 3;
        if (alpha != 31 || mode == 3 || (i < n && !persp(p))) continue;
        if (i >= n && !cam->outdoors && !g_stitched_3d) continue;
        if (p->repl && p->repl->mat == MAT_INSIDE && !g_scene_cam[f->slot].outdoors) continue;
        if (st && (sun_background(p) || !caster_near(p, reach_i))) continue;
        if (!st && reach > 0) {
            /* Keep a straddling face until its nearest corner leaves the
             * guard band. The receiver fades inside that band. */
            const Vtx *rv = i < n ? p->v : p->in;
            int rn = i < n ? p->nv : p->nin, near_count = 0;
            for (int k = 0; k < rn; k++) near_count += rv[k].w <= reach_i;
            if (near_count != rn) continue;
        }
        int fmt = (disp & 1) ? (p->tex >> 26) & 7 : 0;
        if (!sunall && (fmt == 1 || fmt == 6)) continue;
        int ntri;
        if (i < n && g_bendof[i] >= 0 && g_count[i] >= RV) {
            ntri = g_count[i];
        } else {
            int use_in = i >= n || (whole && p->clipped && p->nin >= 3);
            int nv = use_in ? p->nin : p->nv;
            if (nv < 3) continue;
            ntri = (nv - 2) * 3;
        }
        GLuint tex = 0; int rw = 0, rh = 0, tw = 0, th = 0, wrap = 0;
        int need_tex = 0;
        if (fmt && mode != 1) {
            tex = gl3d_shadow_tex_at(i, n, p, f, &rw, &rh);
            if (tex && (rw > 0 || fmt == 5 || fmt == 7 || fmt == 1 || fmt == 6 || (p->tex & (1u << 29)))) {
                need_tex = 1;
                tw = 8 << ((p->tex >> 20) & 7); th = 8 << ((p->tex >> 23) & 7);
                wrap = (int)((p->tex >> 16) & 15);
            }
        }
        SCast *c = &scast[ncast++];
        c->i = i; c->ntri = ntri;
        if (need_tex) {
            c->mode = 0; c->fmt = fmt; c->tex = tex; c->tw = tw; c->th = th; c->rw = rw; c->rh = rh; c->wrap = wrap;
            c->key = ((u64)tex << 24) | ((u64)(wrap & 15) << 20) | ((u64)((p->tex >> 20) & 63) << 14) | ((u64)(rw & 0x3FFF)) | 1ull;
        } else {
            c->mode = 0; c->fmt = 0; c->tex = 0; c->tw = c->th = c->rw = c->rh = c->wrap = 0; c->key = 0;
        }
        /* Reuse the main pass when its triangles are exactly those of the
         * caster. Off-screen and unclipped originals still need their own data. */
        c->shared = i < n && (g_bendof[i] >= 0 ||
                    (!(whole && p->clipped && p->nin >= 3) && p->nv <= 4));
        total_idx += ntri;
        if (!c->shared) total_vtx += ntri / 3 + 2;
    }
    float *vertices = gl3d_reserve_vertices(nvtx + total_vtx);
    if (!vertices && (nvtx || total_vtx)) goto shadow_fail;
    qBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    if (ncast) {
        /* Partition opaque (key==0) first, then sort textured casters by key to merge state runs. */
        int n_op = 0;
        for (int k = 0; k < ncast; k++) {
            if (scast[k].key == 0) {
                if (k != n_op) { SCast tmp = scast[n_op]; scast[n_op] = scast[k]; scast[k] = tmp; }
                n_op++;
            }
        }
        /* Insertion sort / shell sort on textured slice (typically 50..400 items) */
        for (int gap = (ncast - n_op) / 2; gap > 0; gap /= 2)
            for (int k = n_op + gap; k < ncast; k++) {
                SCast tmp = scast[k]; int j = k;
                while (j >= n_op + gap && scast[j - gap].key > tmp.key) { scast[j] = scast[j - gap]; j -= gap; }
                scast[j] = tmp;
            }
        if (total_idx > sicap) {
            u32 *buf = realloc(si, (size_t)(total_idx + 4096) * sizeof *buf);
            if (!buf) goto shadow_fail;
            si = buf; sicap = total_idx + 4096;
        }
        int ni = 0, base = nvtx;
        for (int k = 0; k < ncast; k++) {
            int i = scast[k].i;
            if (scast[k].shared) {
                memcpy(si + ni, g_indices + g_first[i], (size_t)scast[k].ntri * sizeof *si);
                ni += scast[k].ntri;
                continue;
            }
            const Poly *p = i < n ? order[i] : &off[i - n];
            int use_in = i >= n || (whole && p->clipped && p->nin >= 3);
            const Vtx *vv = use_in ? p->in : p->v;
            int nv = use_in ? p->nin : p->nv;
            for (int t = 0; t < nv; t++) {
                float *q = vertices + (size_t)(base + t) * VTXF;
                pack_vertex(q, &vv[t]);
                if (move && i >= n) move_caster(q + 9, delta);
            }
            for (int t = 2; t < nv; t++) {
                si[ni++] = base; si[ni++] = base + t - 1; si[ni++] = base + t;
            }
            base += nv;
        }
        qBindVertexArray(svao);
        qBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)base * VTXF * sizeof(float), vertices, GL_STREAM_DRAW);
        qBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)ni * sizeof *si, si, GL_STREAM_DRAW);
        int at = 0, k = 0;
        while (k < ncast) {
            const SCast *c = &scast[k];
            int cnt = c->ntri;
            k++;
            while (k < ncast && scast[k].fmt == c->fmt && scast[k].tex == c->tex &&
                   scast[k].wrap == c->wrap && scast[k].tw == c->tw && scast[k].th == c->th &&
                   scast[k].rw == c->rw && scast[k].rh == c->rh) {
                cnt += scast[k].ntri; k++;
            }
            gl3d_shadow_batch(c->mode, c->fmt, c->tex, c->tw, c->th, c->rw, c->rh, c->wrap, at, cnt);
            at += cnt;
        }
    } else {
        qBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)nvtx * VTXF * sizeof(float), vertices, GL_STREAM_DRAW);
    }
    qBindVertexArray(g_vao); qBindBuffer(GL_ARRAY_BUFFER, g_vbo);   /* (the picture's own corners again) */
    if (qPolygonOffset) qDisable(0x8037);
    if (st) qDisable(0x864F);
    qEnable(GL_MULTISAMPLE);
    { static int dbg = -1; static u64 last_log = ~0ull; if (dbg < 0) { const char *e = getenv("PH_SUNDBG"); dbg = e ? (atoi(e) > 1 ? 2 : 1) : 0; }
      if (dbg && (dbg > 1 || last_log == ~0ull || g_frames - last_log >= 60)) {
          last_log = g_frames;
          int na = 0, nm = 0, no = 0, nc = 0;
          for (int i = 0; i < n; i++) { const Poly *p = order[i]; int alpha = (p->attr >> 16) & 31, mode = (p->attr >> 4) & 3;
              if (alpha != 31) na++; else if (mode == 3) nm++; else if (!persp(p)) no++; else nc++;
              if (dbg && p->v[0].sx > 110 && p->v[0].sx < 150 && p->v[0].sy > 60 && p->v[0].sy < 110)
                  fprintf(stderr, "[sun] poly %d at %.0f,%.0f alpha %d mode %d w %d %d attr %08x\n", i, p->v[0].sx, p->v[0].sy, alpha, mode, p->v[0].w, p->v[1].w, p->attr); }
          fprintf(stderr, "[sun] %d polys: %d see-through, %d DS shadows, %d flat lens, %d cast\n", n, na, nm, no, nc); } }
    return 1;
shadow_fail:
    qBindVertexArray(g_vao); qBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    if (qPolygonOffset) qDisable(0x8037);
    if (st) qDisable(0x864F);
    qEnable(GL_MULTISAMPLE);
    return 0;
}

int gl3d_sun(const Poly *const *order, int n, const GlFrame *f, int nvtx) {
    return (g_game_ph || g_sun_game) && sun_pass(order, n, f, nvtx);
}

static const char *k_ao_fs =
    "#version 330 core\n"
    "uniform sampler2DMS u_z; uniform float u_esc; uniform vec4 u_lens; uniform vec2 u_org; uniform int u_wb; uniform ivec2 u_dim;\n"
    "out vec4 o;\n"
    "float prof(ivec2 p, float zoff) { float r = texelFetch(u_z, clamp(p, ivec2(0), u_dim - 1), 0).r;\n"
    "  return u_wb != 0 ? r * 4096.0 : u_lens.w / min(r * 2.0 - zoff, -1e-5); }\n"
    "vec3 pos(ivec2 p, vec2 invs, float zoff) { float w = prof(p, zoff); return vec3((vec2(p) + 0.5 - u_org) * (w * invs), w); }\n"
    "void main() {\n"
    "  ivec2 p = ivec2(gl_FragCoord.xy) * 2;\n"
    "  vec2 invs = 1.0 / (u_org.y * u_lens.xy); float zoff = 16383.0 / 16384.0 - u_lens.z;\n"
    "  vec3 P = pos(p, invs, zoff);\n"
    "  if (P.z > 55.0 || P.z <= 0.0) { o = vec4(1.0, 60.0, 0.0, 1.0); return; }\n"
    "  vec3 a = pos(p + ivec2(2, 0), invs, zoff) - P, b = P - pos(p - ivec2(2, 0), invs, zoff), c = pos(p + ivec2(0, 2), invs, zoff) - P, d = P - pos(p - ivec2(0, 2), invs, zoff);\n"
    "  vec3 N = normalize(cross(abs(a.z) < abs(b.z) ? a : b, abs(c.z) < abs(d.z) ? c : d)); if (N.z > 0.0) N = -N;\n"
    "  float R = 0.62 / u_esc, r = clamp(R * u_lens.y * u_org.y / P.z, 6.0, 110.0), s = 0.0;\n"
    "  float g = fract(52.9829189 * fract(dot(vec2(ivec2(gl_FragCoord.xy) & 3), vec2(0.28, 0.137)) + 0.31)) * 6.2832 + float((int(gl_FragCoord.x) & 3) * 4 + (int(gl_FragCoord.y) & 3)) * 0.3927;\n"
    "  vec2 dir = vec2(cos(g), sin(g));\n"
    "  const mat2 rot = mat2(-0.73736888, 0.67549029, -0.67549029, -0.73736888);\n"
    "  float bias = 0.00216 * P.z + 0.02 / u_esc, den0 = 0.03 / (u_esc * u_esc), invR2 = 1.0 / (R * R);\n"
    "  for (int i = 0; i < 14; i++) {\n"
    "    float k = (float(i) + 0.5) * (1.0 / 14.0); vec3 v = pos(p + ivec2(dir * (k * r)), invs, zoff) - P;\n"
    "    float vv = dot(v, v); s += max(0.0, dot(v, N) - bias) / (vv + den0) * max(0.0, 1.0 - vv * invR2);\n"
    "    dir = rot * dir;\n"
    "  }\n"
    "  float ao = clamp(1.0 - s * 2.0 * R * (1.15 / 14.0), 0.0, 1.0);\n"
    "  o = vec4(mix(ao, 1.0, smoothstep(30.0, 55.0, P.z)), P.z, 0.0, 1.0);\n"
    "}\n";
static const char *k_aob_fs =
    "#version 330 core\n"
    "uniform sampler2D u_src; out vec4 o;\n"
    "void main() {\n"
    "  ivec2 p = ivec2(gl_FragCoord.xy), m = textureSize(u_src, 0) - 1; float z = texelFetch(u_src, p, 0).g, tol = 0.05 * z, s = 0.0, ws = 0.0;\n"
    "  for (int j = -2; j <= 2; j++) for (int i = -2; i <= 2; i++) { vec2 t = texelFetch(u_src, clamp(p + ivec2(i, j), ivec2(0), m), 0).rg; float w = abs(t.g - z) < tol ? 1.0 : 0.02; s += t.r * w; ws += w; }\n"
    "  o = vec4(s / ws, z, 0.0, 1.0);\n"
    "}\n";
static GLuint g_aoprog, g_aobprog, g_aofbo[2], g_aotex[2]; static int g_aow, g_aoh, g_aook = -1;
static struct { GLint lens, org, wb, dim, esc; } AO;
/* soft shade where things meet (a wall and the ground, feet, the train on its rails): half size, from the picture's depths */
GLuint gl3d_ao(const GlFrame *f, int PW, int PH, int S, int wb) {
    if (!g_aook) return 0;
    if (g_aook < 0) {
        g_aoprog = gl3d_link(k_post_vs, k_ao_fs); g_aobprog = gl3d_link(k_post_vs, k_aob_fs); g_aook = g_aoprog && g_aobprog;
        if (!g_aook) return 0;
        #define L(n) AO.n = qGetUniformLocation(g_aoprog, "u_" #n);
        L(lens) L(org) L(wb) L(dim) L(esc)
        #undef L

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
    qUniform1f(AO.esc, g_scene_cam[f->slot].outdoors == 2 ? 3.4f : 1.0f); qUniform4f(AO.lens, p[0] * 128.0f / 96.0f, p[5], p[10], p[14]); qUniform2f(AO.org, (float)PW * 0.5f, 96.0f * S); qUniform1i(AO.wb, wb); qUniform2i(AO.dim, PW, PH);
    qDrawArrays(GL_TRIANGLES, 0, 3);
    qBindFramebuffer(GL_FRAMEBUFFER, g_aofbo[1]); qUseProgram(g_aobprog);
    qBindTexture(GL_TEXTURE_2D, g_aotex[0]);
    qDrawArrays(GL_TRIANGLES, 0, 3);
    return g_aotex[1];
}
/* the effects' own pictures (textures/fx): agua.png, the water's net of light and its waves; brotes.png, 4 x 2 tufts and flowers */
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
        if (i != 1) {
            GLfloat an = 0; qGetFloatv(0x84FF /* GL_MAX_TEXTURE_MAX_ANISOTROPY */, &an);
            if (qGetError() == GL_NO_ERROR && an > 1) qTexParameteri(GL_TEXTURE_2D, 0x84FE /* anisotropy */, (GLint)(an > 16 ? 16 : an));
        }
        qGenerateMipmap(GL_TEXTURE_2D); stbi_image_free(px);
        while (qGetError() != GL_NO_ERROR) {}
    }
    return 1;
}
/* clip (x, y, w) back to the world: rows of u_wm; the eye is where clip is 0 */
void gl3d_cam_world(const SceneCam *k, float m[12], float eye[3]) {
    const float *c = k->c, *p = k->p;
    for (int i = 0; i < 3; i++) {
        const float *r = c + i * 3;
        m[i * 4] = r[0] / p[0]; m[i * 4 + 1] = r[1] / p[5]; m[i * 4 + 2] = -r[2] + m[i * 4]*p[8] + m[i * 4 + 1]*p[9];
        eye[i] = m[i * 4 + 3] = -(c[9] * r[0] + c[10] * r[1] + c[11] * r[2]);
    }
}
    /* the effects worked out in the world (water, meadows, light): only with the game's camera known */
int gl3d_world(const Poly *const *order, int n, const GlFrame *f, int sun, int *lighting, float rim[2]) {
    int lit = 0, fx = 0;
    if (!g_compare_ds && !g_game_ph && g_scene_cam[f->slot].ok) {
        lit = g_new_light != 0 && !g_stitched_3d;   /* (a half of a tall view: each would be lit by itself, with a step where they meet) */
        fx = (g_living && fx_ready() ? 1 : 0) | (lit && sun ? 2 : 0); if ((fx & 1) && g_fxtex[2]) fx |= 4;
        float m[12], eye[3], L[3] = {-0.66f, 1.0f, 0.38f}, l = sqrtf(L[0] * L[0] + L[1] * L[1] + L[2] * L[2]);
        for (int i = 0; i < 3; i++) L[i] /= l;
        gl3d_cam_world(&g_scene_cam[f->slot], m, eye);
        qUniform4fv(g_poly_uniforms.wm, 3, m); qUniform3fv(g_poly_uniforms.eye, 1, eye); qUniform3fv(g_poly_uniforms.sunw, 1, L); qUniform1f(g_poly_uniforms.time, (float)fmod(g_scene_cam[f->slot].t, 4096.0)); qUniform1i(g_poly_uniforms.out, g_scene_cam[f->slot].outdoors);
        const float *c = g_scene_cam[f->slot].c; float vx = L[0] * c[0] + L[1] * c[3] + L[2] * c[6], vy = L[0] * c[1] + L[1] * c[4] + L[2] * c[7], vl = sqrtf(vx * vx + vy * vy);
        if (vl > 0.05f) { rim[0] = vx / vl; rim[1] = -vy / vl; }
        {   float uv[2][3] = {{0}}, mc[4] = {0}, level = 0; const Poly *sea = (fx & 1) && g_scene_cam[f->slot].outdoors != 2 ? sea_find(order, n, m, uv, mc, &level) : NULL;
            if (!gl3d_sea(sea, f)) mc[3] = 0;
            qUniform1f(g_poly_uniforms.sealevel, level);
            qUniform3fv(g_poly_uniforms.maru, 1, uv[0]); qUniform3fv(g_poly_uniforms.marv, 1, uv[1]); qUniform4fv(g_poly_uniforms.marc, 1, mc); }
        if (fx & 1) { qActiveTexture(GL_TEXTURE6); qBindTexture(GL_TEXTURE_2D, g_fxtex[0]); qActiveTexture(GL_TEXTURE7); qBindTexture(GL_TEXTURE_2D, g_fxtex[1]); qActiveTexture(GL_TEXTURE0 + 8); qBindTexture(GL_TEXTURE_2D, g_fxtex[2]); }
    }
    qUniform1i(g_poly_uniforms.fx, 0);
    if (g_stex) { qActiveTexture(GL_TEXTURE5); qBindTexture(GL_TEXTURE_2D, g_stex); }
    if (sun) {   /* the shadow map, and how dark a shadow is */
        static float dark = -1, bias = -1;
        if (dark < 0) { const char *e = getenv("PH_SUNDARK"); dark = e ? (float)atof(e) : g_game_ph ? 0.55f : 0.64f; e = getenv("PH_SUNBIAS"); bias = e ? (float)atof(e) : g_game_ph ? 0.002f : 0.00045f; }
        qUniform4fv(g_poly_uniforms.lm, 3, g_lm); qUniform1f(g_poly_uniforms.sdark, dark); qUniform1f(g_poly_uniforms.stex, (g_game_ph ? 1.0f : 1.5f) / SMAP); qUniform1f(g_poly_uniforms.sbias, bias);
        qUniform1f(g_poly_uniforms.sreach, shadow_distance(&g_scene_cam[f->slot]));
    }
    *lighting = lit;
    return fx;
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
static struct { GLint S; } GB;
static struct { GLint dir, sz; } GL_;
static struct { GLint full, glow, k, gsz; } GA;
static const char *k_glow_b_fs =
    "#version 330 core\n"
    "uniform sampler2DMS u_src; uniform int u_S;\n"
    "out vec4 o;\n"
    "void main() {\n"   /* a quarter-size picture of the light: the mean of a 4 x 4 block's samples */
    "  ivec2 p = ivec2(gl_FragCoord.xy) * 4, lim = textureSize(u_src) - ivec2(1); vec3 a = vec3(0.0);\n"
    "  for (int j = 0; j < 4; j += 1) for (int i = 0; i < 4; i += 1) a += texelFetch(u_src, min(p + ivec2(i, j), lim), 0).rgb;\n"
    "  o = vec4(a / 16.0, 1.0);\n"
    "}\n";
static const char *k_glow_blur_fs =
    "#version 330 core\n"
    "uniform sampler2D u_src; uniform vec2 u_dir, u_sz;\n"
    "out vec4 o;\n"
    "const float k_w[8] = float[8](0.10611540, 0.10285057, 0.09364651, 0.08010011, 0.06436224, 0.04858317, 0.03445063, 0.02294907);\n"
    "void main() {\n"   /* a bell 15 taps wide, sigma 4 (in quarter-size pixels) */
    "  vec2 uv = gl_FragCoord.xy / u_sz, step = u_dir / u_sz;\n"
    "  vec3 a = texture(u_src, uv).rgb * k_w[0];\n"
    "  for (int k = 1; k <= 7; k++) { vec2 d = step * float(k); a += (texture(u_src, uv + d).rgb + texture(u_src, uv - d).rgb) * k_w[k]; }\n"
    "  o = vec4(a, 1.0);\n"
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
int gl3d_wide(const Poly *p) { int h = wide_at(p); return h >= 0 && g_wide[h].area > 10000; }
static int glow_ready(void) {
    if (g_gok == 0) return 0;
    if (g_gok < 0) {
        g_gprog_b = gl3d_link(k_post_vs, k_glow_b_fs); g_gprog_blur = gl3d_link(k_post_vs, k_glow_blur_fs); g_gprog_apply = gl3d_link(k_post_vs, k_glow_apply_fs);
        if (!g_gprog_b || !g_gprog_blur || !g_gprog_apply) { fprintf(stderr, "[gl3d] the glow's shaders didn't compile: no glow\n"); g_gok = 0; return 0; }
        GB.S = qGetUniformLocation(g_gprog_b, "u_S");
        GL_.dir = qGetUniformLocation(g_gprog_blur, "u_dir"); GL_.sz = qGetUniformLocation(g_gprog_blur, "u_sz");
        GA.full = qGetUniformLocation(g_gprog_apply, "u_full"); GA.glow = qGetUniformLocation(g_gprog_apply, "u_glow");
        GA.k = qGetUniformLocation(g_gprog_apply, "u_k"); GA.gsz = qGetUniformLocation(g_gprog_apply, "u_gsz");
        qUseProgram(g_gprog_apply);
        qUniform1i(GA.glow, 1); qUniform1i(GA.full, 2);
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
            if (!i) { qGenTextures(1, &g_gfull); gl3d_full_target(g_gfull, w, h); }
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
static GLuint g_dfbo, g_dtex, g_dfull, g_dprog_down, g_dprog_apply;
static int g_dw, g_dh, g_dok = -1;
static struct { GLint full, blur, z, focus, k, gsz; } DA;
static const char *k_dof_down_fs =
    "#version 330 core\n"
    "uniform sampler2D u_pic;\n"
    "out vec4 o;\n"
    "void main() {\n"   /* a quarter-size picture: the mean of a 4 x 4 block (full 8-bit colour) */
    "  ivec2 p = ivec2(gl_FragCoord.xy) * 4, lim = textureSize(u_pic, 0) - ivec2(1); vec3 a = vec3(0.0);\n"
    "  for (int j = 0; j < 4; j++) for (int i = 0; i < 4; i++) a += texelFetch(u_pic, min(p + ivec2(i, j), lim), 0).rgb;\n"
    "  o = vec4(a / 16.0, 1.0);\n"
    "}\n";
static const char *k_dof_apply_fs =
    "#version 330 core\n"
    "uniform sampler2D u_pic, u_full, u_blur; uniform sampler2DMS u_z; uniform ivec2 u_focus; uniform float u_k; uniform vec2 u_gsz;\n"
    "layout(location=0) out vec4 o; layout(location=1) out vec4 o_full;\n"
    "void main() {\n"
    "  ivec2 p = ivec2(gl_FragCoord.xy);\n"
    "  vec4 t = texelFetch(u_pic, p, 0);\n"
    "  ivec4 b = ivec4(t * 255.0 + 0.5);\n"
    "  int v = b.r | (b.g << 8);\n"
    "  vec3 c = texelFetch(u_full, p, 0).rgb;\n"
    "  if ((v & 0x8000) == 0) { o = t; o_full = vec4(c, 1.0); return; }\n"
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
    "  o_full = vec4(c, 1.0);\n"
    "  ivec3 q = clamp(ivec3(c * 31.0 + 0.5), 0, 31);\n"
    "  int w = q.r | (q.g << 5) | (q.b << 10) | 0x8000;\n"
    "  o = vec4(float(w & 255) / 255.0, float(w >> 8) / 255.0, t.b, t.a);\n"
    "}\n";
int gl3d_dof_ready(void) {
    if (g_dok == 0 || !glow_ready()) return 0;   /* (the glow's quarter-size buffers and blur are shared) */
    if (g_dok < 0) {
        g_dprog_down = gl3d_link(k_post_vs, k_dof_down_fs); g_dprog_apply = gl3d_link(k_post_vs, k_dof_apply_fs);
        if (!g_dprog_down || !g_dprog_apply) { fprintf(stderr, "[gl3d] the focus's shaders didn't compile: no cutscene focus\n"); g_dok = 0; return 0; }

        DA.full = qGetUniformLocation(g_dprog_apply, "u_full");
        DA.blur = qGetUniformLocation(g_dprog_apply, "u_blur");
        DA.z = qGetUniformLocation(g_dprog_apply, "u_z"); DA.focus = qGetUniformLocation(g_dprog_apply, "u_focus");
        DA.k = qGetUniformLocation(g_dprog_apply, "u_k"); DA.gsz = qGetUniformLocation(g_dprog_apply, "u_gsz");
        qUseProgram(g_dprog_apply);
        qUniform1i(DA.blur, 1); qUniform1i(DA.z, 2); qUniform1i(DA.full, 3);
        g_dok = 1;
    }
    if (g_dw != g_tw || g_dh != g_th) {   /* the finished picture (both RGB555 and full 8-bit), kept for the mix */
        if (g_dfbo) { qDeleteFramebuffers(1, &g_dfbo); qDeleteTextures(1, &g_dtex); qDeleteTextures(1, &g_dfull); }
        qGenFramebuffers(1, &g_dfbo); qGenTextures(1, &g_dtex); qGenTextures(1, &g_dfull);
        qBindTexture(GL_TEXTURE_2D, g_dtex);
        qTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, g_tw, g_th, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        qTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        qBindFramebuffer(GL_FRAMEBUFFER, g_dfbo);
        qFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_dtex, 0);
        gl3d_full_target(g_dfull, g_tw, g_th);
        if (qCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { fprintf(stderr, "[gl3d] no focus buffer on this card: no cutscene focus\n"); g_dok = 0; return 0; }
        g_dw = g_tw; g_dh = g_th;
    }
    return 1;
}
/* Both effects blur a quarter-size picture on unit zero, first across then down. */
static void blur_quarter(float radius) {
    qBindFramebuffer(GL_FRAMEBUFFER, g_gfbo[2]);
    qBindTexture(GL_TEXTURE_2D, g_gtex[1]);
    qUniform2f(GL_.dir, radius, 0.0f);
    qDrawArrays(GL_TRIANGLES, 0, 3);
    qBindFramebuffer(GL_FRAMEBUFFER, g_gfbo[1]);
    qBindTexture(GL_TEXTURE_2D, g_gtex[2]);
    qUniform2f(GL_.dir, 0.0f, radius);
    qDrawArrays(GL_TRIANGLES, 0, 3);
}

static void dof_pass(GLuint dst, int PW, int PH, int S) {
    int qw = (PW + 3) / 4, qh = (PH + 3) / 4;
    qBindVertexArray(g_vao);
    qBindFramebuffer(GL_FRAMEBUFFER, g_gfbo[1]); qViewport(0, 0, qw, qh);   /* a quarter the size */
    qUseProgram(g_dprog_down);
    qActiveTexture(GL_TEXTURE0); qBindTexture(GL_TEXTURE_2D, g_dfull);
    qDrawArrays(GL_TRIANGLES, 0, 3);
    qUseProgram(g_gprog_blur);   /* blurred, across then down (the glow's bell, a little narrower) */
    qUniform2f(GL_.sz, (float)qw, (float)qh);
    float k = (float)S / 4.0f; if (k < 0.5f) k = 0.5f;
    blur_quarter(k);
    qBindFramebuffer(GL_FRAMEBUFFER, dst); qViewport(0, 0, PW, PH);   /* mixed by the distance from the focus */
    qUseProgram(g_dprog_apply);
    qActiveTexture(GL_TEXTURE0); qBindTexture(GL_TEXTURE_2D, g_dtex);
    qActiveTexture(GL_TEXTURE1); qBindTexture(GL_TEXTURE_2D, g_gtex[1]);
    qActiveTexture(GL_TEXTURE2); qBindTexture(GL_TEXTURE_2D_MULTISAMPLE, g_tz);
    qActiveTexture(GL_TEXTURE3); qBindTexture(GL_TEXTURE_2D, g_dfull);
    qActiveTexture(GL_TEXTURE0);
    static float kk = -1; if (kk < 0) { const char *e = getenv("PH_DOFK"); kk = e ? (float)atof(e) : 40.0f; }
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
    qUniform1i(GB.S, S);
    qDrawArrays(GL_TRIANGLES, 0, 3);
    /* blurred: across, then down (the bell's width grows with the 3D's scale, so it covers the same part of the picture) */
    qUseProgram(g_gprog_blur);
    qUniform2f(GL_.sz, (float)qw, (float)qh);
    float st = (float)S / 3.0f; if (st < 0.5f) st = 0.5f;
    blur_quarter(st);
    blur_quarter(st * 0.45f);   /* soft core and long tail */
    /* added onto the picture */
    qBindFramebuffer(GL_FRAMEBUFFER, dst); qViewport(0, 0, PW, PH);
    qUseProgram(g_gprog_apply);
    qActiveTexture(GL_TEXTURE0); qBindTexture(GL_TEXTURE_2D, g_gtex[0]);
    qActiveTexture(GL_TEXTURE1); qBindTexture(GL_TEXTURE_2D, g_gtex[1]);
    qActiveTexture(GL_TEXTURE2); qBindTexture(GL_TEXTURE_2D, g_gfull);
    qActiveTexture(GL_TEXTURE0);
    static float ks = -1, kg = -1;
    if (ks < 0) { const char *e = getenv("PH_GLOWK"); ks = e ? (float)atof(e) : 1.0f; kg = ks * 1.8f; }
    qUniform1f(GA.k, g_glow >= 2 ? kg : ks); qUniform2f(GA.gsz, (float)qw * 4.0f, (float)qh * 4.0f);
    qDrawArrays(GL_TRIANGLES, 0, 3);
}


int gl3d_glow_ready(const Poly *const *order, int n) {
    if (!glow_ready()) return 0;
    wide_find(order, n);
    return 1;
}

GLuint gl3d_post_target(GLuint dst, int glow, int dof) {
    return glow ? g_gfbo[0] : dof ? g_dfbo : dst;
}

void gl3d_finish(GLuint dst, int glow, int dof, int PW, int PH, int S) {
    if (glow) glow_pass(dof ? g_dfbo : dst, PW, PH, S);
    if (dof) dof_pass(dst, PW, PH, S);
}

void gl3d_fx_warmup(int pw, int ph, GLuint *smap_out, GLuint *ao_out) {
    round_load();
    if (!g_game_ph) fx_ready();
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
        if (qCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            qDeleteFramebuffers(1, &g_sfbo); qDeleteTextures(1, &g_stex); g_sfbo = g_stex = 0;
        }
    }
    if (g_sfbo) {
        static const float lm[12] = {1,0,0,0, 0,1,0,0, 0,0,1,0};
        qBindFramebuffer(GL_FRAMEBUFFER, g_sfbo);
        qViewport(0, 0, 16, 16);
        qDisable(GL_SCISSOR_TEST); qDisable(GL_CULL_FACE); qDisable(GL_BLEND); qDisable(GL_STENCIL_TEST); qDisable(GL_MULTISAMPLE);
        qEnable(GL_DEPTH_TEST); qDepthFunc(GL_LESS); qDepthMask(1);
        qClear(GL_DEPTH_BUFFER_BIT);
        qBindVertexArray(g_vao);
        gl3d_shadow_begin(lm);
        qDrawArrays(GL_TRIANGLE_FAN, 0, 3);
        qDrawArrays(GL_TRIANGLES, 0, 3);
    }
    GLuint ao = 0;
    if (!g_game_ph) {
        GlFrame df = {0};
        g_scene_cam[0].p[0] = g_scene_cam[0].p[5] = 1.0f;
        g_scene_cam[0].p[10] = g_scene_cam[0].p[14] = -1.0f;
        ao = gl3d_ao(&df, pw, ph, 4, 0);
        g_scene_cam[0].ok = 0;
    }
    if (smap_out) *smap_out = g_stex;
    if (ao_out) *ao_out = ao;
}
#endif
