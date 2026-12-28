/* HD backgrounds for the 2D. The game's maps (the corner map, the Map screen) and menu screens are layers of 8x8 cells
 * taken from pictures in its files; textures/bg2d.pak holds each of those pictures whole, drawn again at 4x, and where
 * every cell of them is (by its 64 colours). A layer's cells are looked up, and the picture most of them come from, at
 * one and the same place, is the one on show: its HD version is then drawn cell by cell, read across them, so it has no
 * seams. A cell the game changed, or any pixel that doesn't show the layer's own colour (something over it, a fade), is
 * left to the 2D filter. Pictures are read by a thread of their own; the filter's stay until one is ready.
 * The train map's tracks are in no file: the game draws the ones the player has, in one colour, on a layer over the
 * map. Such a layer gets a picture made here, its stepped edges turned into smooth ones (line_art). */
#include "rt.h"
#include "bg2d.h"
#include "ui2d.h"
#include "texpack.h"
#include <math.h>
#include <pthread.h>
unsigned char *stbi_load_from_memory(const unsigned char *b, int len, int *x, int *y, int *n, int want);
void pool_run_n(void (*fn)(void *, int, int), void *ctx, int bands);

/* ---------------------------------------------------------------- the pack */
enum { NLINE = 16 };   /* pictures made here, after the pack's: one for each table (engine, layer, 2) */
typedef struct { int w, h; u32 off, len; u64 *cell; u32 *px; int solid; volatile int state; u64 used; } Img;   /* w, h: cells; state: 0 not read, 1 asked for, 2 ready, 3 bad */
static Img *g_img; static int g_nimg = -1, g_nent; static u8 *g_ent;   /* g_ent: 12 bytes each, sorted: u64 colours' hash, u16 picture, u8 column, u8 row */
static pthread_mutex_t g_mx = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static volatile u32 g_gen; static size_t g_bytes;
static u64 ent_hash(int i) { u64 h; memcpy(&h, g_ent + (size_t)i * 12, 8); return h; }
static void ent_at(int i, int *img, int *cx, int *cy) { const u8 *p = g_ent + (size_t)i * 12; *img = p[8] | p[9] << 8; *cx = p[10]; *cy = p[11]; }
static void *reader(void *a) {
    FILE *f = a;
    for (;;) {
        pthread_mutex_lock(&g_mx);
        Img *m = NULL;
        while (!m) { for (int i = 0; i < g_nimg && !m; i++) if (g_img[i].state == 1) m = &g_img[i]; if (!m) pthread_cond_wait(&g_cv, &g_mx); }
        pthread_mutex_unlock(&g_mx);
        u8 *b = malloc((size_t)m->len + 1), *q = NULL; int w = 0, h = 0, n = 0; u32 *px = NULL;
        if (b && !fseek(f, (long)m->off, SEEK_SET) && fread(b, 1, m->len, f) == m->len) q = stbi_load_from_memory(b, (int)m->len, &w, &h, &n, 4);
        free(b);
        int solid = 1;
        if (q && w == m->w * 32 && h == m->h * 32 && (px = malloc((size_t)w * h * 4)))
            for (int i = 0; i < w * h; i++) {
                u32 a = q[i * 4 + 3];
                if (a != 255) solid = 0;
                px[i] = a << 24 | (u32)q[i * 4] << 16 | (u32)q[i * 4 + 1] << 8 | q[i * 4 + 2];
            }
        free(q);
        pthread_mutex_lock(&g_mx);
        m->px = px; m->solid = solid; if (px) g_bytes += (size_t)w * h * 4;
        __atomic_store_n(&m->state, px ? 2 : 3, __ATOMIC_RELEASE); g_gen++;
        pthread_mutex_unlock(&g_mx);
    }
    return NULL;
}
static void pack_open(void) {
    g_nimg = 0;
    char p[1300]; snprintf(p, sizeof p, "%sbg2d.pak", texpack_dir());
    FILE *f = fopen(p, "rb"); if (!f) return;
    char m[4]; u32 ni = 0, ne = 0; int ok = 0;
    if (fread(m, 1, 4, f) == 4 && !memcmp(m, "BG2D", 4) && fread(&ni, 4, 1, f) == 1 && fread(&ne, 4, 1, f) == 1 && ni && ni < 4096 && ne < 4000000) {
        u8 *raw = malloc((size_t)ni * 12); size_t total = 0;
        g_img = calloc(ni + NLINE, sizeof *g_img); g_ent = malloc((size_t)ne * 12 + 1);
        if (raw && g_img && g_ent && fread(raw, 12, ni, f) == ni && fread(g_ent, 12, ne, f) == ne) {
            ok = 1;
            for (u32 i = 0; i < ni; i++) {
                u16 w, h; memcpy(&w, raw + i * 12, 2); memcpy(&h, raw + i * 12 + 2, 2); memcpy(&g_img[i].off, raw + i * 12 + 4, 4); memcpy(&g_img[i].len, raw + i * 12 + 8, 4);
                g_img[i].w = w / 8; g_img[i].h = h / 8; total += (size_t)(w / 8) * (h / 8);
                if (w > 1024 || h > 1024 || g_img[i].len > 64u << 20) ok = 0;
            }
            u64 *c = ok ? calloc(total + 1, 8) : NULL; if (!c) ok = 0;
            for (u32 i = 0; i < ni && ok; i++) { g_img[i].cell = c; c += g_img[i].w * g_img[i].h; }
            for (int i = 0; i < (int)ne && ok; i++) { int a, x, y; ent_at(i, &a, &x, &y); if (a >= (int)ni || x >= g_img[a].w || y >= g_img[a].h) ok = 0; else g_img[a].cell[y * g_img[a].w + x] = ent_hash(i); }
        }
        if (!ok) { if (g_img) free(g_img[0].cell); free(g_img); free(g_ent); g_img = NULL; g_ent = NULL; }
        free(raw);
    }
    if (!ok) { fclose(f); return; }
    g_nent = (int)ne; g_nimg = (int)ni;
    pthread_t t; if (pthread_create(&t, NULL, reader, f)) { g_nimg = 0; fclose(f); return; }
    pthread_detach(t);
    LOG(0, "2D pack: %d backgrounds in %s\n", g_nimg, p);
}
u32 bg2d_gen(void) { return g_gen; }

/* ---------------------------------------------------------------- the layers of the last frames */
typedef struct { u64 key; int at, n; u16 px[64]; } Cell;   /* a cell's colours and where the pack's index has it (n places from at) */
#define NCELL 32768
static Cell g_cell[NCELL]; static int g_ncell;
typedef struct { Cell *c; s16 img; u8 cx, cy; } Ref;   /* img -1: not in the pack */
typedef struct { u64 sum; u32 ver; int w, h, hd; Ref r[4096]; } Table;
static Table g_tab[2][4][2]; static u32 g_ver;
typedef struct { BgInfo b; const Table *t; int bg; } Lay;
typedef struct { Lay l[2][4]; int n[2], pic[2];   /* pic: a layer from the pack is on show (line art counts only with one) */
    s16 xs[2][1024]; int W; u16 back[2]; Fx2d fx[2]; } Snap;
static Snap g_snap[2]; static int g_cur;
extern int g_hd2d;
static Cell *cell_of(u64 key, int e, const BgInfo *b, int cx, int cy) {
    u32 k = (u32)(key >> 18) & (NCELL - 1);
    while (g_cell[k].key && g_cell[k].key != key) k = (k + 1) & (NCELL - 1);
    Cell *c = &g_cell[k]; if (c->key) return c;
    c->key = key; g_ncell++; gpu2d_bg_cell(e, b, cx, cy, c->px);
    u64 h = 0xCBF29CE484222325ull ^ 8ull << 32 ^ 8ull << 40; const u8 *p = (const u8 *)c->px; int clear = 1;
    for (int i = 0; i < 64; i++) if (c->px[i] != 0x8000) clear = 0;
    for (int i = 0; i < 128; i++) { h ^= p[i]; h *= 0x100000001B3ull; }
    c->n = 0; if (clear) return c;
    int lo = 0, hi = g_nent; while (lo < hi) { int m = (lo + hi) / 2; if (ent_hash(m) < h) lo = m + 1; else hi = m; }
    c->at = lo; while (lo < g_nent && ent_hash(lo) == h) lo++;
    c->n = lo - c->at;
    return c;
}
static void resolve(Table *t) {   /* which picture each cell is from: the ones most cells agree on, at one place */
    int w = t->w, h = t->h, N = w * h; t->hd = 0;
    typedef struct { u32 id; int n; } Vote; static Vote v[4096];
    for (int round = 0; round < 6; round++) {
        memset(v, 0, sizeof v); int used = 0; Vote *best = NULL;
        for (int i = 0; i < N; i++) {
            Ref *r = &t->r[i]; if (r->img >= 0 || !r->c->n || r->c->n > 64) continue;
            for (int k = 0; k < r->c->n; k++) {
                int m, cx, cy; ent_at(r->c->at + k, &m, &cx, &cy);
                u32 id = 1u + ((u32)m << 12 | (u32)(((i % w) - cx) & (w - 1)) << 6 | (u32)(((i / w) - cy) & (h - 1)));
                u32 q = (id * 2654435761u) >> 20; while (v[q].id && v[q].id != id) q = (q + 1) & 4095;
                if (!v[q].id) { if (used > 3000) continue; v[q].id = id; used++; }
                if (++v[q].n > (best ? best->n : 0)) best = &v[q];
            }
        }
        if (!best || best->n < 4) break;
        u32 id = best->id - 1; int m = (int)(id >> 12), ox = (int)(id >> 6) & 63, oy = (int)id & 63; const Img *g = &g_img[m];
        for (int y = 0; y < g->h && y < h; y++) for (int x = 0; x < g->w && x < w; x++) {
            Ref *r = &t->r[((y + oy) & (h - 1)) * w + ((x + ox) & (w - 1))];
            if (r->img >= 0 || !r->c->n || ent_hash(r->c->at) != g->cell[y * g->w + x]) continue;
            r->img = (s16)m; r->cx = (u8)x; r->cy = (u8)y; t->hd++;
        }
    }
    for (int i = 0; i < N; i++) {   /* the rest: any place that has it, among the pictures in use */
        Ref *r = &t->r[i]; if (r->img >= 0 || !r->c->n) continue;
        for (int k = 0; k < r->c->n && k < 256; k++) { int m, cx, cy; ent_at(r->c->at + k, &m, &cx, &cy); if (!g_img[m].state) continue; r->img = (s16)m; r->cx = (u8)cx; r->cy = (u8)cy; t->hd++; break; }
    }
}
/* A layer of thick lines in one colour: its picture at 4x, from how much of the colour is around each point (a bell curve
 * 1.1 pixels wide), cut at a half: straight edges stay where they are, stairs and corners come out round. */
static void line_art(Table *t, int slot) {
    enum { MAXW = 512 };
    int w = t->w * 8, h = t->h * 8, n = 0, thin = 0; u16 col = 0x8000;
    static u8 on[MAXW * MAXW], fat[MAXW * MAXW]; static float row[MAXW * MAXW * 4];
    if (w > MAXW || h > MAXW) return;
    for (int i = 0; i < t->w * t->h; i++) {
        const u16 *p = t->r[i].c->px; int x0 = i % t->w * 8, y0 = i / t->w * 8;
        for (int k = 0; k < 64; k++) {
            int v = !(p[k] & 0x8000); on[(y0 + (k >> 3)) * w + x0 + (k & 7)] = (u8)v;
            if (!v) continue;
            if (col & 0x8000) col = p[k]; else if (p[k] != col) return;
            n++;
        }
    }
    if (n < 64 || n > w * h * 6 / 10) return;
    memset(fat, 0, (size_t)w * h);   /* letters and hatching are too thin for this: nearly all of it has to be in 3x3 blocks */
    for (int y = 0; y + 2 < h; y++) for (int x = 0; x + 2 < w; x++) {
        const u8 *a = &on[y * w + x]; if (!(a[0] & a[1] & a[2] & a[w] & a[w + 1] & a[w + 2] & a[2 * w] & a[2 * w + 1] & a[2 * w + 2])) continue;
        for (int j = 0; j < 3; j++) memset(&fat[(y + j) * w + x], 1, 3);
    }
    for (int i = 0; i < w * h; i++) thin += on[i] && !fat[i];
    if (thin * 20 > n) return;
    Img *m = &g_img[g_nimg + slot]; int W = w * 4, H = h * 4;
    if (m->w != t->w || m->h != t->h) { free(m->px); m->px = NULL; }
    if (!m->px && !(m->px = malloc((size_t)W * H * 4))) return;
    m->w = t->w; m->h = t->h; m->solid = 0; m->state = 2;
    float f[4][7]; for (int q = 0; q < 4; q++) { float s = 0; for (int i = 0; i < 7; i++) { float d = (float)(i - 3) - ((float)q + 0.5f) / 4 + 0.5f; s += f[q][i] = expf(-d * d / (2 * 1.1f * 1.1f)); } for (int i = 0; i < 7; i++) f[q][i] /= s; }
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        int any = 0; u8 v[7]; for (int i = 0; i < 7; i++) { int X = x + i - 3; any |= v[i] = on[y * w + (X < 0 ? 0 : X >= w ? w - 1 : X)]; }
        for (int q = 0; q < 4; q++) { float s = 0; if (any) for (int i = 0; i < 7; i++) if (v[i]) s += f[q][i]; row[(y * w + x) * 4 + q] = s; }
    }
    u32 rgb = (u32)((col & 31) * 255 / 31) << 16 | (u32)(((col >> 5) & 31) * 255 / 31) << 8 | (u32)(((col >> 10) & 31) * 255 / 31);
    for (int y = 0; y < H; y++) {
        const float *r[7]; for (int i = 0; i < 7; i++) { int Y = (y >> 2) + i - 3; r[i] = &row[(size_t)(Y < 0 ? 0 : Y >= h ? h - 1 : Y) * W]; }
        const float *g = f[y & 3]; u32 *d = &m->px[(size_t)y * W];
        for (int x = 0; x < W; x++) {
            float s = r[0][x] * g[0] + r[1][x] * g[1] + r[2][x] * g[2] + r[3][x] * g[3] + r[4][x] * g[4] + r[5][x] * g[5] + r[6][x] * g[6];
            int a = (int)((s - 0.5f) * 1900 + 128); d[x] = (u32)(a < 0 ? 0 : a > 255 ? 255 : a) << 24 | rgb;
        }
    }
    for (int i = 0; i < t->w * t->h; i++) { t->r[i].img = (s16)(g_nimg + slot); t->r[i].cx = (u8)(i % t->w); t->r[i].cy = (u8)(i / t->w); }
    t->hd = t->w * t->h;
}
static void forget(void) { g_snap[0].n[0] = g_snap[0].n[1] = g_snap[1].n[0] = g_snap[1].n[1] = 0; }
static u64 g_bg_tick;
void bg2d_snapshot(void) {
    if (!g_hd2d || g_compare_ds) { forget(); return; }
    if (g_nimg < 0) pack_open();
    if (g_nimg <= 0) return;
    g_bg_tick++;
    if (g_ncell > NCELL * 3 / 4) { memset(g_cell, 0, sizeof g_cell); memset(g_tab, 0, sizeof g_tab); g_ncell = 0; forget(); }
    if (__atomic_load_n(&g_bytes, __ATOMIC_RELAXED) > (size_t)160 << 20) {
        pthread_mutex_lock(&g_mx);
        if (g_bytes > (size_t)160 << 20) {
            for (int i = 0; i < g_nimg; i++) if (g_img[i].state == 2 && g_img[i].used + 120 < g_bg_tick) { g_bytes -= (size_t)g_img[i].w * g_img[i].h * 4096; free(g_img[i].px); g_img[i].px = NULL; __atomic_store_n(&g_img[i].state, 0, __ATOMIC_RELEASE); }
        }
        pthread_mutex_unlock(&g_mx);
    }
    const Snap *P = &g_snap[g_cur]; g_cur ^= 1; Snap *S = &g_snap[g_cur];
    gpu2d_bg_begin(); int ask = 0;
    for (int e = 0; e < 2; e++) {
        S->n[e] = S->pic[e] = 0; S->W = gpu2d_wide_cols(e, S->xs[e]); S->back[e] = gpu2d_backdrop(e); gpu2d_fx(e, &S->fx[e]);
        for (int prio = 0; prio < 4; prio++) for (int bg = 0; bg < 4; bg++) {   /* front to back */
            BgInfo b;
            if (!gpu2d_bg_info(e, bg, &b) || b.prio != prio) continue;
            int w = b.w / 8, h = b.h / 8; if (w * h > 4096) continue;
            static u64 key[4096]; u64 sum = (u64)w << 32 ^ (u64)h ^ 0x9E3779B97F4A7C15ull;
            for (int cy = 0, i = 0; cy < h; cy++) for (int cx = 0; cx < w; cx++, i++) {
                key[i] = gpu2d_bg_key(e, &b, cx, cy) | 1;
                sum = (sum ^ key[i]) * 0xD6E8FEB86659FD93ull; sum ^= sum >> 32;
            }
            Table *t = &g_tab[e][bg][0];
            if (t->sum != sum || !t->ver) t = &g_tab[e][bg][1];
            if (t->sum != sum || !t->ver) {   /* a new map: into the table the frame before doesn't use */
                for (int i = 0; i < P->n[e]; i++) if (P->l[e][i].t == t) { t = &g_tab[e][bg][0]; break; }
                t->sum = sum; t->ver = ++g_ver; t->w = w; t->h = h;
                for (int cy = 0, i = 0; cy < h; cy++) for (int cx = 0; cx < w; cx++, i++) t->r[i] = (Ref){cell_of(key[i], e, &b, cx, cy), -1, 0, 0};
                resolve(t);
                if (!t->hd) line_art(t, e * 8 + bg * 2 + (t == &g_tab[e][bg][1]));
            }
            S->l[e][S->n[e]++] = (Lay){b, t, bg};
            if (t->hd && t->r[0].img < g_nimg) for (int i = 0; i < w * h; i++) if (t->r[i].img >= 0) {
                S->pic[e] = 1; Img *m = &g_img[t->r[i].img]; m->used = g_bg_tick;
                if (__atomic_load_n(&m->state, __ATOMIC_ACQUIRE) == 0) {
                    pthread_mutex_lock(&g_mx);
                    if (m->state == 0) { __atomic_store_n(&m->state, 1, __ATOMIC_RELEASE); ask = 1; }
                    pthread_mutex_unlock(&g_mx);
                }
            }
        }
    }
    if (ask) { pthread_mutex_lock(&g_mx); pthread_cond_signal(&g_cv); pthread_mutex_unlock(&g_mx); }
}

/* ---------------------------------------------------------------- drawn over a picture */
static const u32 *g_src; static int g_sw, g_cx, g_cy, g_cw, g_ch, g_clear;
static const Snap *g_s; static int g_e, g_layers;   /* g_layers: the ones the picture holds */
static inline int ready(const Ref *r) { return r->img >= 0 && (r->img < g_nimg ? __atomic_load_n(&g_img[r->img].state, __ATOMIC_ACQUIRE) == 2 : g_s->pic[g_e]); }   /* its HD picture can be drawn (one not read yet: as if it had none) */
static inline u16 to15(u32 c) { return (u16)(((c >> 19) & 31) | ((c >> 11) & 31) << 5 | ((c >> 3) & 31) << 10); }
/* the cell a layer shows at a DS pixel, and the pixel in it; NULL outside the layer */
static inline const Ref *ref_at(const Lay *l, int x, int y, int *px, int *py) {
    const BgInfo *b = &l->b; int tx, ty;
    if (!b->kind) { tx = (x + b->hofs) & (b->w - 1); ty = (y + b->vofs) & (b->h - 1); }
    else {
        tx = (b->rx + x * b->pa + y * b->pb) >> 8; ty = (b->ry + x * b->pc + y * b->pd) >> 8;
        if (b->wrap) { tx &= b->w - 1; ty &= b->h - 1; } else if (tx < 0 || ty < 0 || tx >= b->w || ty >= b->h) return NULL;
    }
    *px = tx & 7; *py = ty & 7;
    return &l->t->r[(ty >> 3) * l->t->w + (tx >> 3)];
}
static int ds_col(int X) { return g_sw == 256 ? X : g_sw == g_s->W ? g_s->xs[g_e][X] : -1; }
/* what a DS pixel shows: its first layer (top), what that is blended with (below: a layer, -1 the backdrop), and the colours it may
 * have on screen: with the engine's effect, and (a window may turn it off) without */
typedef struct { const Ref *r[4]; int px[4], py[4], top, below, fringe, fx; u16 c, c0; } At;
static inline u16 at_col(const At *a, int i) { return i < 0 ? g_s->back[g_e] : a->r[i]->c->px[a->py[i] * 8 + a->px[i]]; }
/* Scoring only needs the top tile and, for an opaque sample, its possible
 * colours. Fringe coverage and HD filtering belong to the drawing pass. */
static inline void look_at(At *a, int c, int y, int scoring, int opaque) {
    const Lay *L = g_s->l[g_e]; const Fx2d *f = &g_s->fx[g_e]; a->top = a->below = -1; a->fringe = a->fx = 0;
    for (int i = 0; i < g_s->n[g_e]; i++) {
        if (!(g_layers >> L[i].bg & 1)) { a->r[i] = NULL; continue; }
        const Ref *r = a->r[i] = ref_at(&L[i], c, y, &a->px[i], &a->py[i]);
        if (!r) continue;
        if (r->c->px[a->py[i] * 8 + a->px[i]] & 0x8000) {
            if (!scoring && a->top < 0 && ready(r) && !g_img[r->img].solid) a->fringe |= 1 << i;
            continue;
        }
        if (a->top >= 0) { a->below = i; break; }
        a->top = i;
        if (scoring) {
            if (!ready(r)) { a->top = -1; return; }
            if (!opaque) return;
            if (f->effect != 1 || !(f->t1 >> L[i].bg & 1)) break;
        } else if (f->effect != 1 && (!ready(r) || g_img[r->img].solid)) break;
    }
    if (a->top < 0) return;
    u16 t = at_col(a, a->top); a->c0 = a->c = fx_screen(f, t);
    if (f->effect && f->t1 >> L[a->top].bg & 1) {
        if (f->effect == 1) { if (f->t2 >> (a->below < 0 ? 5 : L[a->below].bg) & 1) { a->fx = 1; a->c = fx_screen(f, fx_blend(t, at_col(a, a->below), f->eva, f->evb)); } }
        else { a->fx = f->effect; a->c = fx_screen(f, fx_bright(t, f->evy, f->effect == 2)); }
    }
}
static int score(int *of) {   /* a sample of the picture's pixels: how many show the engine's layers where those have an HD picture */
    int hit = 0, all = 0, other = 0; u16 c1 = 0x8000; *of = 0;
    if (g_sw != 256 && g_sw != g_s->W) return 0;
    for (int y = 2; y < g_ch; y += 5) for (int x = 2 + y % 3; x < g_cw; x += 5) {
        int c = ds_col(g_cx + x); if (c < 0) continue;
        u32 p = g_src[(g_cy + y) * g_sw + g_cx + x];
        int opaque = (p >> 24) == 255; At a; look_at(&a, c, g_cy + y, 1, opaque);
        if (a.top < 0) continue;
        all++; u16 q = to15(p);
        if (opaque && (q == a.c || q == a.c0)) { hit++; if (c1 & 0x8000) c1 = q; other += q != c1; }
    }
    *of = all; return other || hit > 60 ? hit * 3 - all * 2 + 1000 : 0;   /* (a miss counts for two hits) */
}
int bg2d_prepare(const u32 *src, int sw, int cx, int cy, int cw, int ch, u32 *sig) {
    g_s = NULL; *sig = 0;
    if (g_compare_ds || cy + ch > 192) return 0;
    g_src = src; g_sw = sw; g_cx = cx; g_cy = cy; g_cw = cw; g_ch = ch;
    const Snap *bs = NULL; int be = 0, best = 0, good = 0, engine = ui2d_engine(src, &g_layers);
    for (int q = 0; q < 2 && !good; q++) for (int e = 0; e < 2; e++) {
        if (engine >= 0 && e != engine) continue;
        const Snap *S = &g_snap[q ? g_cur ^ 1 : g_cur]; int hd = 0, of;
        for (int i = 0; i < S->n[e]; i++) hd += S->l[e][i].t->hd;
        if (!hd) continue;
        g_s = S; g_e = e; int n = score(&of), hit = n ? (n - 1000 + of * 2) / 3 : 0;
        if (n > best && hit >= 4 && hit * 5 >= of) { best = n; bs = S; be = e; }
        if (engine >= 0 && hit > 8 && hit * 10 >= of * 8) good = 1;   /* (this frame's: no need for the one before) */
    }
    g_s = bs; g_e = be; if (!bs) return 0;
    u32 h = 2166136261u ^ (u32)be ^ (u32)bs->pic[be] << 1 ^ g_gen << 8;
    for (int i = 0; i < bs->n[be]; i++) {
        const BgInfo *b = &bs->l[be][i].b; const int v[8] = {(int)bs->l[be][i].t->ver, b->hofs, b->vofs, b->rx, b->ry, b->pa ^ b->pb << 16, b->pc ^ b->pd << 16, b->prio};
        for (int k = 0; k < 8; k++) h = (h ^ (u32)v[k]) * 16777619u;
    }
    const u8 *fb = (const u8 *)&bs->fx[be]; for (size_t k = 0; k < sizeof bs->fx[be]; k++) h = (h ^ fb[k]) * 16777619u;
    g_clear = 0; for (int i = cy * sw + cx; i < (cy + ch) * sw && !g_clear; i += 7) g_clear = !(src[i] >> 24);
    *sig = h; return 1;
}
static inline u32 over(u32 c, u32 o) {
    u32 a = c >> 24; if (a == 255) return c; if (!a) return o;
    u32 oa = o >> 24;
    if (oa == 255) {
        u32 ia = 255 - a;
        u32 r = (((c >> 16) & 255) * a + ((o >> 16) & 255) * ia + 128) * 257 >> 16;
        u32 g = (((c >> 8) & 255) * a + ((o >> 8) & 255) * ia + 128) * 257 >> 16;
        u32 b = ((c & 255) * a + (o & 255) * ia + 128) * 257 >> 16;
        return 0xFF000000u | (r << 16) | (g << 8) | b;
    }
    u32 na = a + oa * (255 - a) / 255, wo = na - a;
    return na << 24 | ((((c >> 16) & 255) * a + ((o >> 16) & 255) * wo) / na) << 16 | ((((c >> 8) & 255) * a + ((o >> 8) & 255) * wo) / na) << 8 | (((c & 255) * a + (o & 255) * wo) / na);
}
static inline u32 mix4(const Img *m, int u, int v) {   /* the HD picture at u, v (its pixels, 1/256ths), bilinear */
    int W = m->w * 32, H = m->h * 32, x = u >> 8, y = v >> 8, fx = u & 255, fy = v & 255;
    if (!fx && !fy) {
        if (x < 0) x = 0; else if (x >= W) x = W - 1;
        if (y < 0) y = 0; else if (y >= H) y = H - 1;
        return m->px[(size_t)y * W + x];
    }
    int x1 = x + 1 < W ? x + 1 : W - 1, y1 = y + 1 < H ? y + 1 : H - 1; if (x < 0) x = 0; if (y < 0) y = 0; if (x >= W) x = W - 1; if (y >= H) y = H - 1;
    u32 p[4] = {m->px[y * W + x], m->px[y * W + x1], m->px[y1 * W + x], m->px[y1 * W + x1]};
    u32 w[4] = {(u32)((256 - fx) * (256 - fy)), (u32)(fx * (256 - fy)), (u32)((256 - fx) * fy), (u32)(fx * fy)};
    if (m->solid || ((p[0] & p[1] & p[2] & p[3]) >> 24) == 255) {
        u32 r = 32768, g = 32768, b = 32768;
        for (int i = 0; i < 4; i++) { r += w[i] * ((p[i] >> 16) & 255); g += w[i] * ((p[i] >> 8) & 255); b += w[i] * (p[i] & 255); }
        return 0xFF000000u | (r >> 16) << 16 | (g >> 16) << 8 | b >> 16;
    }
    u32 a = 0, r = 0, g = 0, b = 0;
    for (int i = 0; i < 4; i++) { u32 q = w[i] * (p[i] >> 24); a += q; r += q * ((p[i] >> 16) & 255); g += q * ((p[i] >> 8) & 255); b += q * (p[i] & 255); }
    if (a < 65536) return 0;
    return ((a + 32768) >> 16) << 24 | ((r + a / 2) / a) << 16 | ((g + a / 2) / a) << 8 | ((b + a / 2) / a);
}
/* At 2x each subpixel of an aligned 4x map is exactly halfway between
 * four samples. Cancel the common weight (16384) in mix4, including in
 * the alpha-weighted division. Only aligned cells use this path. */
static inline u32 half_sample(const u32 *p, int stride) {
    u32 a = p[0], b = p[1], c = p[stride], d = p[stride+1];
    if (!((a | b | c | d) >> 24)) return 0;
    if ((a & b & c & d) >> 24 == 255) {
        u32 rb = (a & 0xFF00FF) + (b & 0xFF00FF) + (c & 0xFF00FF) + (d & 0xFF00FF);
        u32 g = (a & 0xFF00) + (b & 0xFF00) + (c & 0xFF00) + (d & 0xFF00);
        return 0xFF000000u | (((rb + 0x20002) >> 2) & 0xFF00FF) | (((g + 0x200) >> 2) & 0xFF00);
    }
    u32 wa = a >> 24, wb = b >> 24, wc = c >> 24, wd = d >> 24;
    u32 sum = wa + wb + wc + wd;
    if (sum < 4) return 0;
    u32 out = ((sum + 2) >> 2) << 24;
    for (int s = 0; s < 24; s += 8) {
        u32 n = wa*((a >> s)&255) + wb*((b >> s)&255) + wc*((c >> s)&255) + wd*((d >> s)&255);
        out |= ((n + sum/2) / sum) << s;
    }
    return out;
}
static inline const u32 *cell4(const Ref *r, int x, int y, int *stride) {
    const Img *m = &g_img[r->img];
    *stride = m->w * 32;
    return m->px + (size_t)(r->cy*8 + y)*4*(*stride) + (r->cx*8 + x)*4;
}
static inline void half_cell(const Ref *r, int x, int y, u32 out[4]) {
    int stride;
    const u32 *p = cell4(r, x, y, &stride);
    out[0] = half_sample(p, stride); out[1] = half_sample(p+2, stride);
    out[2] = half_sample(p+2*stride, stride); out[3] = half_sample(p+2*stride+2, stride);
}
typedef struct { u32 *dst; int k; const u16 *own; u8 *done; int aligned; } Job;
static void band(void *ctx, int n, int of) {
    const Job *J = ctx; const int k = J->k, W = g_cw * k; const Lay *L = g_s->l[g_e]; const Fx2d *F = &g_s->fx[g_e];
    int sub[8]; for (int i = 0; i < k; i++) sub[i] = (i * 2 + 1) * 512 / k;   /* a subpixel's middle, 1/1024ths of a pixel */
    for (int Y = g_ch * n / of; Y < g_ch * (n + 1) / of; Y++) for (int X = 0; X < g_cw; X++) {
        int c = ds_col(g_cx + X); if (c < 0) continue;
        At A; look_at(&A, c, g_cy + Y, 0, 1); const Ref *const *r = A.r; const int *px = A.px, *py = A.py, top = A.top, below = A.below, fringe = A.fringe;
        u32 p = g_src[(g_cy + Y) * g_sw + g_cx + X]; int at = Y * g_cw + X, hd = 0, fx = A.fx;
        if (top >= 0) {
            u16 q = to15(p); int seen = (p >> 24) == 255;
            if (seen && q != A.c) { if (q == A.c0) fx = 0; else seen = 0; }
            if (!seen && g_ui2d_clean && g_ui2d_clean[at] != p && ui2d_near(g_ui2d_clean[at], A.c)) seen = 1;
            if (!seen && !J->own[at]) continue;
            hd = ready(r[top]);
        } else if (p >> 24 && !J->own[at]) continue;   /* (none of the layers: something else is there) */
        if (!hd && !fringe) continue;
        if (hd) J->done[at] = 1;
        u32 *d0 = &J->dst[(size_t)(Y * k) * W + X * k];
        #define C8(q) ({ u16 q_ = (q); 0xFF000000u | (u32)((q_ & 31) * 255 / 31) << 16 | (u32)(((q_ >> 5) & 31) * 255 / 31) << 8 | (u32)(((q_ >> 10) & 31) * 255 / 31); })
        u32 flat = below >= 0 ? C8(at_col(&A, below)) : !g_clear || fx == 1 ? C8(g_s->back[g_e]) : 0;   /* under the first layer, where it has no picture */
        int bhd = below >= 0 && ready(r[below]);
        /* The train chart alternates between a track over the map
         * and the transparent fringe of a track over the same map. */
        if (J->aligned && hd && !F->mm && F->effect <= 1 && (!fringe || !(fringe & (fringe-1))) && (fringe || fx || bhd || L[top].b.kind)) {
            if (k == 4) {
                /* Identity transforms address exact texel centres at 4x.
                 * The fringe has no effect wherever its alpha is zero. */
                int fi = fringe ? __builtin_ctz((unsigned)fringe) : -1;
                int blend = fringe && F->effect == 1 && (F->t1 >> L[fi].bg & 1);
                int sa = 0, sb = 0, se = 0;
                const u32 *a = cell4(r[top], px[top], py[top], &sa);
                const u32 *b = bhd ? cell4(r[below], px[below], py[below], &sb) : NULL;
                const u32 *edge = fringe ? cell4(r[fi], px[fi], py[fi], &se) : NULL;
                if (!b && !fx && g_img[r[top]->img].solid) {
                    for (int y = 0; y < 4; y++) {
                        u32 *d = d0 + y*W;
                        memcpy(d, a + y*sa, 4*sizeof *d);
                        if (!edge) continue;
                        const u32 *e = edge + y*se;
                        if (!((e[0] | e[1] | e[2] | e[3]) >> 24)) continue;
                        for (int x = 0; x < 4; x++) if (e[x] >> 24)
                            d[x] = over(blend ? fx_blend8(e[x], d[x], F->eva, F->evb) : e[x], d[x]);
                    }
                } else {
                    for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) {
                        u32 u = b ? over(b[y*sb+x], flat) : flat;
                        u32 o = over(a[y*sa+x], u);
                        if (fx) o = fx_blend8(o, u, F->eva, F->evb);
                        if (edge) {
                            u32 q = edge[y*se+x];
                            if (q >> 24) o = over(blend ? fx_blend8(q, o, F->eva, F->evb) : q, o);
                        }
                        d0[y*W+x] = o;
                    }
                }
                continue;
            }
            u32 a[4], b[4], edge[4];
            half_cell(r[top], px[top], py[top], a);
            if (bhd) half_cell(r[below], px[below], py[below], b);
            int blend = 0;
            if (fringe) {
                int i = __builtin_ctz((unsigned)fringe);
                half_cell(r[i], px[i], py[i], edge);
                blend = F->effect == 1 && (F->t1 >> L[i].bg & 1);
            }
            for (int j = 0; j < 4; j++) {
                u32 u = bhd ? over(b[j], flat) : flat;
                u32 o = over(a[j], u);
                if (fx) o = fx_blend8(o, u, F->eva, F->evb);
                if (fringe && edge[j] >> 24) {
                    u32 q = blend ? fx_blend8(edge[j], o, F->eva, F->evb) : edge[j];
                    o = over(q, o);
                }
                d0[(j >> 1)*W + (j & 1)] = o;
            }
            continue;
        }
        if (hd && !bhd && !fringe && !fx && !F->mm && !L[top].b.kind) {
            const Img *m = &g_img[r[top]->img];
            if (k == 4) {
                int mw = m->w * 32, sx0 = (r[top]->cx * 8 + px[top]) * 4, sy0 = (r[top]->cy * 8 + py[top]) * 4;
                if (m->solid) {
                    for (int yy = 0; yy < 4; yy++) memcpy(&d0[yy * W], &m->px[(size_t)(sy0 + yy) * mw + sx0], 16);
                } else {
                    for (int yy = 0; yy < 4; yy++) {
                        const u32 *sp = &m->px[(size_t)(sy0 + yy) * mw + sx0];
                        u32 *dp = &d0[yy * W];
                        for (int xx = 0; xx < 4; xx++) dp[xx] = over(sp[xx], flat);
                    }
                }
            } else {
                int mw = m->w * 32, mh = m->h * 32;
                int u0 = (r[top]->cx * 8 + px[top]) * 1024 - 128, v0 = (r[top]->cy * 8 + py[top]) * 1024 - 128;
                int ux[8], ux1[8], ufx[8];
                for (int xx = 0; xx < k; xx++) {
                    int u = u0 + sub[xx], x = u >> 8;
                    ufx[xx] = u & 255;
                    int x1 = x + 1 < mw ? x + 1 : mw - 1;
                    if (x < 0) x = 0; else if (x >= mw) x = mw - 1;
                    ux[xx] = x; ux1[xx] = x1;
                }
                if (m->solid) {
                    for (int yy = 0; yy < k; yy++) {
                        int v = v0 + sub[yy], y = v >> 8, fy = v & 255;
                        int y1 = y + 1 < mh ? y + 1 : mh - 1;
                        if (y < 0) y = 0; else if (y >= mh) y = mh - 1;
                        const u32 *r0 = &m->px[(size_t)y * mw], *r1 = &m->px[(size_t)y1 * mw];
                        u32 *dp = &d0[yy * W];
                        int ify = 256 - fy;
                        for (int xx = 0; xx < k; xx++) {
                            int fx = ufx[xx], ifx = 256 - fx, x0 = ux[xx], x1 = ux1[xx];
                            u32 p0 = r0[x0], p1 = r0[x1], p2 = r1[x0], p3 = r1[x1];
                            u32 w0 = (u32)(ifx * ify), w1 = (u32)(fx * ify), w2 = (u32)(ifx * fy), w3 = (u32)(fx * fy);
                            u32 rr = 32768 + w0 * ((p0 >> 16) & 255) + w1 * ((p1 >> 16) & 255) + w2 * ((p2 >> 16) & 255) + w3 * ((p3 >> 16) & 255);
                            u32 gg = 32768 + w0 * ((p0 >> 8) & 255) + w1 * ((p1 >> 8) & 255) + w2 * ((p2 >> 8) & 255) + w3 * ((p3 >> 8) & 255);
                            u32 bb = 32768 + w0 * (p0 & 255) + w1 * (p1 & 255) + w2 * (p2 & 255) + w3 * (p3 & 255);
                            dp[xx] = 0xFF000000u | (rr >> 16) << 16 | (gg >> 16) << 8 | (bb >> 16);
                        }
                    }
                } else {
                    for (int yy = 0; yy < k; yy++) {
                        u32 *dp = &d0[yy * W]; int vv = v0 + sub[yy];
                        for (int xx = 0; xx < k; xx++) dp[xx] = over(mix4(m, u0 + sub[xx], vv), flat);
                    }
                }
            }
            continue;
        }
        for (int yy = 0; yy < k; yy++) for (int xx = 0; xx < k; xx++) {
            u32 *d = &d0[yy * W + xx], o = *d;
            #define HD(i) ({ const BgInfo *b_ = &L[i].b; const Img *m_ = &g_img[r[i]->img]; int u_, v_; \
                if (!b_->kind) { u_ = (r[i]->cx * 8 + px[i]) * 1024 + sub[xx]; v_ = (r[i]->cy * 8 + py[i]) * 1024 + sub[yy]; } \
                else {   /* (from the cell's pixel, the part of one the turned layer moves on inside this one) */ \
                    int fx_ = (b_->rx + c * b_->pa + (g_cy + Y) * b_->pb) & 255, fy_ = (b_->ry + c * b_->pc + (g_cy + Y) * b_->pd) & 255, sx_ = sub[xx], sy_ = sub[yy]; \
                    u_ = (r[i]->cx * 8 + px[i]) * 1024 + fx_ * 4 + (((sx_ - (b_->pa < 0 ? 1024 : 0)) * b_->pa + (sy_ - (b_->pb < 0 ? 1024 : 0)) * b_->pb) >> 8); v_ = (r[i]->cy * 8 + py[i]) * 1024 + fy_ * 4 + (((sx_ - (b_->pc < 0 ? 1024 : 0)) * b_->pc + (sy_ - (b_->pd < 0 ? 1024 : 0)) * b_->pd) >> 8); } \
                mix4(m_, u_ - 128, v_ - 128); })   /* (1024ths of a DS pixel are 256ths of an HD one) */
            if (hd) {
                o = flat; if (bhd) o = over(HD(below), o);
                u32 u = o; o = over(HD(top), o);
                if (fx == 1) o = fx_blend8(o, u, F->eva, F->evb); else if (fx) o = fx_bright8(o, F->evy, fx == 2);
                o = fx_screen8(F, o);
            }
            for (int i = 3; i >= 0; i--) if (fringe >> i & 1) {
                u32 q = HD(i);
                if (A.fx >= 2 && F->t1 >> L[i].bg & 1) q = fx_bright8(q, F->evy, A.fx == 2); else if (F->effect == 1 && F->t1 >> L[i].bg & 1) q = fx_blend8(q, o, F->eva, F->evb);
                o = over(fx_screen8(F, q), o);
            }
            *d = o;
            #undef HD
        }
        #undef C8
    }
}
void bg2d_draw(u32 *dst, int k, const u16 *own, u8 *done) {
    if (!g_s) return;
    int aligned = k == 2 || k == 4;
    for (int i = 0; aligned && i < g_s->n[g_e]; i++) {
        const BgInfo *b = &g_s->l[g_e][i].b;
        if (b->kind && (b->pa != 256 || b->pd != 256 || b->pb || b->pc || ((b->rx | b->ry) & 255))) aligned = 0;
    }
    Job J = {dst, k, own, done, aligned};
    if (g_cw * g_ch * k * k > 60000) pool_run_n(band, &J, 16); else band(&J, 0, 1);
}
void bg2d_list(FILE *o) {
    for (int e = 0; e < 2; e++) for (int i = 0; i < g_snap[g_cur].n[e]; i++) {
        const Lay *l = &g_snap[g_cur].l[e][i]; int m = -1; for (int q = 0; q < l->t->w * l->t->h && m < 0; q++) m = l->t->r[q].img;
        fprintf(o, "motor %d tipo %d %dx%d prio %d: %d de %d baldosas en alta, imagen %d%s\n", e, l->b.kind, l->b.w, l->b.h, l->b.prio, l->t->hd, l->t->w * l->t->h, m, g_s == &g_snap[g_cur] && g_e == e ? " *" : "");
    }
}
void bg2d_dump(FILE *o) {
    for (int e = 0; e < 2; e++) for (int i = 0; i < g_snap[g_cur].n[e]; i++) {
        const Lay *l = &g_snap[g_cur].l[e][i]; const Table *t = l->t;
        s16 v[12] = {0x4742, (s16)e, (s16)i, (s16)t->w, (s16)t->h, (s16)l->b.hofs, (s16)l->b.vofs, (s16)l->b.kind, (s16)l->b.prio, 0, 0, 0}; fwrite(v, 2, 12, o);
        for (int q = 0; q < t->w * t->h; q++) { s16 m = t->r[q].img; fwrite(&m, 2, 1, o); fwrite(t->r[q].c->px, 2, 64, o); }
    }
}
