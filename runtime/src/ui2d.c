/* HD pieces for the 2D: hearts, buttons, icons and menu panels are sprites the DS draws from its own small pictures.
 * textures/ui2d.pak holds them drawn again at 4x (made from the game's files by the remaster's tools, like the texture
 * pack; nothing of it is in the program). Each is known by its DS picture: size and colours, as the tiles and the
 * palette give them.
 *
 * The picture the window shows is composed at the DS's size and then enlarged (single.c hd2d_get). Once the 2D of a
 * frame is drawn, the sprites it used are noted (ui2d_snapshot); when a picture is enlarged, each is looked for at its
 * own place in it and compared pixel by pixel: where the picture shows the sprite's own colour the HD piece is drawn,
 * where something covers it (a letter, another sprite) or a fade changed it, the enlarged picture stays. */
#include "rt.h"
#include "ui2d.h"
#include "bg2d.h"
#include "layers.h"
#include "texpack.h"
#include <math.h>
#include <pthread.h>

unsigned char *stbi_load_from_memory(const unsigned char *b, int len, int *x, int *y, int *n, int want);
int gpu2d_obj_wide_dx(int e, int i);
int gpu2d_obj_source(int e, int i, u16 *out, int *w, int *h, int *x, int *y, int *flip, int *aff, u64 *key);

/* ---------------------------------------------------------------- the pack */
typedef struct { u64 hash; u16 w, h; u32 off, len; } Entry;   /* (as in the file, 20 bytes each) */
typedef struct { const Entry *e; u32 *px, *at, *mini; u16 *ds; int k, bad; } Piece;   /* px: 4x, ARGB; at: the same for the size in use; ds: its DS colours */
static Entry *g_e; static Piece *g_p; static int g_n = -1; static FILE *g_f;
static u8 *g_tile; static int g_nt;   /* where each 8x8 tile with some drawing is: 12 bytes each, sorted: u64 its colours' hash, u16 piece, u8 column, u8 row */
static u64 tile_hash(int i) { u64 h; memcpy(&h, g_tile + (size_t)i * 12, 8); return h; }
static void pack_open(void) {
    g_n = 0;
    char p[1300]; snprintf(p, sizeof p, "%sui2d.pak", texpack_dir());
    g_f = fopen(p, "rb"); if (!g_f) return;
    char m[4]; u32 n = 0, nt = 0;
    if (fread(m, 1, 4, g_f) != 4 || memcmp(m, "UI2E", 4) || fread(&n, 4, 1, g_f) != 1 || fread(&nt, 4, 1, g_f) != 1 || n > 60000 || nt > 4000000) { fclose(g_f); g_f = NULL; return; }
    u8 *raw = malloc((size_t)n * 20 + 1); g_e = calloc(n + 1, sizeof *g_e); g_p = calloc(n + 1, sizeof *g_p);
    if (raw && g_e && g_p && fread(raw, 20, n, g_f) == n) {
        for (u32 i = 0; i < n; i++) {
            Entry *e = &g_e[i]; const u8 *q = &raw[i * 20];
            memcpy(&e->hash, q, 8); memcpy(&e->w, q + 8, 2); memcpy(&e->h, q + 10, 2); memcpy(&e->off, q + 12, 4); memcpy(&e->len, q + 16, 4);
            g_p[i].e = e;
        }
        g_n = (int)n;
        if ((g_tile = malloc((size_t)nt * 12 + 1)) && fread(g_tile, 12, nt, g_f) == nt) g_nt = (int)nt;
        LOG(0, "2D pack: %d pieces in %s\n", g_n, p);
    }
    free(raw);
}
int ui2d_count(void) { if (g_n < 0) pack_open(); return g_n; }
static Piece *piece(u64 h, int w, int ht) {   /* (the file is sorted by hash) */
    int a = 0, b = g_n - 1;
    while (a <= b) {
        int m = (a + b) / 2; u64 x = g_e[m].hash;
        if (x == h) return g_e[m].w == w && g_e[m].h == ht && !g_p[m].bad ? &g_p[m] : NULL;
        if (x < h) a = m + 1; else b = m - 1;
    }
    return NULL;
}
static size_t g_bytes;   /* decoded */
/* One byte after the pixel array per source texel. Opaque blocks
 * never sample the background and can be copied without blending. */
static void classify_blocks(u32 *pixels, int w, int h, int k) {
    u8 *opaque = (u8 *)(pixels + (size_t)w*h);
    for (int y = 0; y < h; y += k) for (int x = 0; x < w; x += k) {
        u32 a = ~0u;
        for (int j = 0; j < k; j++) for (int i = 0; i < k; i++)
            a &= pixels[(y+j)*w+x+i];
        *opaque++ = (a >> 24) == 255;
    }
}
static int piece_load(Piece *p) {
    if (p->px) return 1;
    if (p->bad) return 0;
    if (p->e->len > 4u << 20 || p->e->w > 64 || p->e->h > 64) { p->bad = 1; return 0; }   /* (not one of ours: a damaged file) */
    u8 *b = malloc(p->e->len + 1); int w = 0, h = 0, n; u8 *q = NULL;
    if (b && !fseek(g_f, (long)p->e->off, SEEK_SET) && fread(b, 1, p->e->len, g_f) == p->e->len) q = stbi_load_from_memory(b, (int)p->e->len, &w, &h, &n, 4);
    free(b);
    int ew = p->e->w, eh = p->e->h;
    if (q && w == ew * 4 && h == eh * 4 + eh / 4 && (p->px = malloc((size_t)ew * eh * 65)) && (p->ds = malloc((size_t)ew * eh * 2))) {
        h = eh * 4; g_bytes += (size_t)w * h * 4 + (size_t)ew * eh * 3;
        const u8 *d = q + (size_t)w * h * 4;   /* (under the picture, the DS's own, row after row) */
        for (int i = 0; i < ew * eh; i++, d += 4) p->ds[i] = d[3] ? (u16)(d[0] >> 3 | d[1] >> 3 << 5 | d[2] >> 3 << 10) : 0x8000;
        for (int i = 0; i < w * h; i++) p->px[i] = (u32)q[i * 4 + 3] << 24 | (u32)q[i * 4] << 16 | (u32)q[i * 4 + 1] << 8 | q[i * 4 + 2];
        classify_blocks(p->px, w, h, 4);
    }
    free(q);
    if (!p->px || !p->ds) { free(p->px); free(p->ds); p->px = NULL; p->ds = NULL; p->bad = 1; }
    return !p->bad;
}
/* the 4x picture at a place (in its own pixels), bilinear, see-through ones weighing nothing */
static inline u32 sample(const Piece *p, float x, float y) {
    int w = p->e->w * 4, h = p->e->h * 4;
    x -= 0.5f; y -= 0.5f;
    int x0 = (int)x - (x < 0 && x != (int)x), y0 = (int)y - (y < 0 && y != (int)y);
    float fx = x - x0, fy = y - y0;
    int ix0 = x0 < 0 ? 0 : x0 >= w ? w - 1 : x0;
    int ix1 = x0 + 1 < 0 ? 0 : x0 + 1 >= w ? w - 1 : x0 + 1;
    int iy0 = y0 < 0 ? 0 : y0 >= h ? h - 1 : y0;
    int iy1 = y0 + 1 < 0 ? 0 : y0 + 1 >= h ? h - 1 : y0 + 1;
    const u32 *r0 = p->px + (size_t)iy0 * w, *r1 = p->px + (size_t)iy1 * w;
    u32 c00 = r0[ix0], c10 = r0[ix1], c01 = r1[ix0], c11 = r1[ix1];
    float wx0 = 1.0f - fx, wy0 = 1.0f - fy;
    float q00 = wx0 * wy0 * (c00 >> 24), q10 = fx * wy0 * (c10 >> 24);
    float q01 = wx0 * fy * (c01 >> 24), q11 = fx * fy * (c11 >> 24);
    float a = q00 + q10 + q01 + q11;
    if (a < 1.0f) return 0;
    float inv = 1.0f / a;
    float r = q00 * ((c00 >> 16) & 255) + q10 * ((c10 >> 16) & 255) + q01 * ((c01 >> 16) & 255) + q11 * ((c11 >> 16) & 255);
    float g = q00 * ((c00 >> 8) & 255) + q10 * ((c10 >> 8) & 255) + q01 * ((c01 >> 8) & 255) + q11 * ((c11 >> 8) & 255);
    float b = q00 * (c00 & 255) + q10 * (c10 & 255) + q01 * (c01 & 255) + q11 * (c11 & 255);
    return (u32)(a + 0.5f) << 24 | (u32)(r * inv + 0.5f) << 16 | (u32)(g * inv + 0.5f) << 8 | (u32)(b * inv + 0.5f);
}
static const u32 *piece_at(Piece *p, int k) {
    if (k == 4) return p->px;
    /* The minimap and full-size HUD can use the same piece at two scales
     * within one frame. Keep the 2x copy until the normal cache trim. */
    u32 **slot = k == 2 ? &p->mini : &p->at;
    if (*slot && (k == 2 || p->k == k)) return *slot;
    int w = p->e->w * k, h = p->e->h * k; float s = 4.0f / k;
    if (*slot) g_bytes -= (size_t)p->e->w * p->e->h * (p->k * p->k * 4 + 1);
    free(*slot);
    size_t bytes = (size_t)w * h * 4 + (size_t)p->e->w * p->e->h;
    u32 *pixels = *slot = malloc(bytes);
    if (k != 2) p->k = k;
    if (pixels) {
        g_bytes += bytes;
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++)
            pixels[y * w + x] = sample(p, (x + 0.5f) * s, (y + 0.5f) * s);
        classify_blocks(pixels, w, h, k);
    }
    return pixels;
}

/* ---------------------------------------------------------------- the sprites of the last frames */
/* a sprite's picture, known by a quick sum of its tiles and palette: its colours and its piece (none: NULL) */
typedef struct { u64 key; Piece *p; u16 *px; int solid, plain, base; } Pic;   /* plain: a single colour; base: the game wrote on it (px: the piece's colours, without that) */
#define NPIC 8192
static Pic g_pic[NPIC]; static int g_npic;
typedef struct { const Pic *c; Piece *p; s16 x, dx, y, w, h, bw, bh; u8 flip, affine; s16 m[4]; u8 prio, e; } Spr;
typedef struct { Spr s[256]; int n; Fx2d fx[2]; } Snap;
static Snap g_snap[2]; static int g_snow;
/* The full overlay often repeats while the 3D camera moves. Cache only the
 * placement search, so loading HD pieces, pairing and drawing still use the
 * current snapshot. Pic data is immutable until g_pic is cleared. */
typedef struct { Spr sprite; Fx2d fx; int best, bx, total, blit; } Placement;
static struct {
    Placement at[256];
    int width;
    u32 pixels[192 * WIDE_WMAX];
} *g_places;
extern int g_hd2d;
/* The game writes the words of its buttons and signs into the sprites' own tiles: such a sprite isn't in the pack, but most
 * of its tiles still are the ones of a piece, at the same places. */
static Piece *written(const u16 *q, int w, int h) {
    if (!g_nt || w * h < 256) return NULL;
    static struct { int p, n; } v[512]; int used = 0, inked = 0, best = -1; memset(v, 0, sizeof v);
    for (int ty = 0; ty < h / 8; ty++) for (int tx = 0; tx < w / 8; tx++) {
        u64 a = 0xCBF29CE484222325ull ^ 8ull << 32 ^ 8ull << 40; int same = 1; u16 c0 = q[ty * 8 * w + tx * 8];
        for (int j = 0; j < 8; j++) for (int i = 0; i < 8; i++) { u16 c = q[(ty * 8 + j) * w + tx * 8 + i]; same &= c == c0; a = (a ^ (c & 255)) * 0x100000001B3ull; a = (a ^ (c >> 8)) * 0x100000001B3ull; }
        if (same) continue;
        inked++;
        int lo = 0, hi = g_nt; while (lo < hi) { int m = (lo + hi) / 2; if (tile_hash(m) < a) lo = m + 1; else hi = m; }
        for (; lo < g_nt && tile_hash(lo) == a; lo++) {
            const u8 *t = g_tile + (size_t)lo * 12; int p = t[8] | t[9] << 8;
            if (p >= g_n || t[10] != tx || t[11] != ty || g_e[p].w != w || g_e[p].h != h || g_p[p].bad) continue;
            int k = p * 37 & 511, tries = 0; while (v[k].n && v[k].p != p && tries < 512) { k = (k + 1) & 511; tries++; }
            if (tries == 512 || (!v[k].n && used > 400)) continue;
            if (!v[k].n) { v[k].p = p; used++; }
            if (++v[k].n > (best < 0 ? 0 : v[best].n)) best = k;
        }
    }
    return best >= 0 && v[best].n >= 2 && v[best].n * 5 >= inked ? &g_p[v[best].p] : NULL;
}
/* See-through sprites (the sign with a place's name): the DS blends them with the 3D pixel by pixel, at its own size, so
 * their letters and drawings came out in as many colours as the ground under them had: nothing was recognised, and the
 * scene showed through in the DS's pixels. Here each is worked out as it was before the blend; where the picture shows
 * just that blend, it goes on to the enlarger in its own colour, and is laid over the high-resolution 3D with its share
 * (gl3d.c, the composition). gpu2d_obj_source leaves them out: it is asked with the sprite's mode put to normal. */
extern u16 g_3d_wide[192][WIDE_WMAX];
typedef struct { u16 raw, mix; u8 prio; } See;   /* raw 0x8000: none here; mix: what the DS's picture shows */
static See g_see[192 * WIDE_WMAX]; static int g_seen, g_seew; static u8 g_seea; static Fx2d g_seefx;
/* Only [left,right) is initialised in each row. Clear newly covered columns
 * (including gaps) without disturbing earlier sprites or their priorities. */
static int g_see_left[192], g_see_right[192];
static void see_span(int y, int W, int left, int right) {
    See *row = g_see + y * W;
    int l = g_see_left[y], r = g_see_right[y];
    if (!r) l = r = left;
    if (left < l) memset(row + left, 0xFF, (l - left) * sizeof *row);
    if (right > r) memset(row + r, 0xFF, (right - r) * sizeof *row);
    g_see_left[y] = left < l ? left : l;
    g_see_right[y] = right > r ? right : r;
}
static int semi(int i) { return ((g_oam[i * 8 + 1] >> 2) & 3) == 1; }
static int obj_source(int e, int i, u16 *out, int *w, int *h, int *x, int *y, int *flip, int *aff, u64 *key) {
    int s = !e && g_seen && semi(i); u8 *m = &g_oam[i * 8 + 1], was = *m;
    if (s) *m &= (u8)~0x0C;
    int r = gpu2d_obj_source(e, i, out, w, h, x, y, flip, aff, key);
    if (s) *m = was;
    return r;
}
static void see_note(void) {
    g_seen = 0; Fx2d f; gpu2d_fx(0, &f);
    int any = 0; for (int i = 0; i < 128 && !any; i++) any = semi(i);
    if (!any || f.eva + f.evb != 16 || !(f.t2 & 0x21)) return;   /* (eva 0 too: a message box's first two pictures, not seen at all yet, came out as a black slab) */
    static s16 xs[1024]; static u16 q[64 * 64]; int W = gpu2d_wide_cols(0, xs), n = 0; if (W > WIDE_WMAX) return;
    memset(g_see_right, 0, sizeof g_see_right);
    g_seen = 1;
    for (int i = 127; i >= 0; i--) {   /* (the first ones are in front; the priority counts first) */
        int w, h, x, y, flip, a[6]; if (!semi(i) || !obj_source(0, i, q, &w, &h, &x, &y, &flip, a, NULL)) continue;
        int bw = a[4] == 2 ? w * 2 : w, bh = a[4] == 2 ? h * 2 : h; x += gpu2d_obj_wide_dx(0, i);
        int left = x < 0 ? 0 : x, right = x + bw > W ? W : x + bw;
        if (left >= right) continue;
        int top = y < 0 ? 0 : y, bottom = y + bh > 192 ? 192 : y + bh;
        for (int Y = top; Y < bottom; Y++) see_span(Y, W, left, right);
        for (int Y = top; Y < bottom; Y++) for (int X = left; X < right; X++) {
            int lx = X - x, ly = Y - y, tx, ty;
            if (a[4]) {
                int cx = lx - bw / 2, cy = ly - bh / 2; tx = ((a[0] * cx + a[1] * cy) >> 8) + w / 2; ty = ((a[2] * cx + a[3] * cy) >> 8) + h / 2;
                if (tx < 0 || ty < 0 || tx >= w || ty >= h) continue;
            } else { tx = flip & 1 ? w - 1 - lx : lx; ty = flip & 2 ? h - 1 - ly : ly; }
            u16 c = q[ty * w + tx]; See *o = &g_see[Y * W + X]; if ((c & 0x8000) || a[5] > o->prio) continue;
            u16 b = g_3d_wide[Y][X]; int on3d = b >> 15;
            *o = (See){c, f.t2 >> (on3d ? 0 : 5) & 1 ? fx_blend(c, on3d ? b & 0x7FFF : gpu2d_backdrop(0), f.eva, f.evb) : c, (u8)a[5]}; n++;
        }
    }
    g_seen = n; g_seew = W; g_seea = (u8)(f.eva * 255 / 16); g_seefx = f;
}
/* the 2D over the 3D (lo: as the DS has it; src: the same, 0 where the 3D shows): its see-through sprites put back in
 * their own colours, and how much of each pixel's 2D is laid over the 3D (wt); 0 when there are none */
int ui2d_see_through(u32 *src, const u32 *lo, int W, u32 *wt) {
    if (!g_seen || W != g_seew || g_compare_ds) return 0;
    #define T15(c) (u16)(((c) >> 19 & 31) | ((c) >> 11 & 31) << 5 | ((c) >> 3 & 31) << 10)
    int all = 0, ok = 0; u8 bar[192];   /* bar: a line of the cutscenes' black bars. The 3D isn't seen there, so nothing is laid over it (the message box had white specks where it met them) */
    for (int y = 0; y < 192; y++) {
        int l = g_see_left[y], r = g_see_right[y], open = 0, black = 0;
        if (!r) continue;
        /* Black bars still depend on the entire row, including both margins. */
        for (int x = 0; x < W && !open; x++) if (x < l || x >= r || (g_see[y * W + x].raw & 0x8000)) {
            u32 c = src[y * W + x]; open = !(c >> 24); black += c == 0xFF000000u;
        }
        bar[y] = !open && black >= 16;
        if (bar[y]) continue;
        for (int i = y * W + l; i < y * W + r; i++) if (!(g_see[i].raw & 0x8000) && src[i] >> 24) {
            all++; ok += T15(lo[i]) == fx_screen(&g_seefx, g_see[i].mix);
        }
    }
    if (ok < 16 || ok * 10 < all * 6) return 0;   /* (something else is going on: left as it was) */
    memset(wt, 0xFF, (size_t)192 * W * 4);
    u32 weight = g_seea * 0x01010101u;
    for (int y = 0; y < 192; y++) if (g_see_right[y] && !bar[y]) {
        int until = 0;
        for (int x = g_see_left[y]; x < g_see_right[y]; x++) {
            int i = y * W + x; if ((g_see[i].raw & 0x8000) || !(src[i] >> 24) || T15(lo[i]) != fx_screen(&g_seefx, g_see[i].mix)) continue;
            u16 c = fx_screen(&g_seefx, g_see[i].raw);
            src[i] = 0xFF000000u | (u32)((c & 31) * 255 / 31) << 16 | (u32)((c >> 5 & 31) * 255 / 31) << 8 | (u32)((c >> 10 & 31) * 255 / 31);
            wt[i] = weight;
            /* Neighbouring outlines overlap. Only the centre changes colour, and
             * it stays opaque, so each column needs testing just once per row. */
            int left = x - 2 > until ? x - 2 : until;
            until = x + 3 < W ? x + 3 : W;
            for (int Y = y < 2 ? 0 : y - 2; Y <= y + 2 && Y < 192; Y++) {
                for (int X = left; X < until; X++) if (!(src[Y * W + X] >> 24)) wt[Y * W + X] = weight;
            }
        }
    }
    #undef T15
    return ok;
}
/* q, a sprite as the game has it now, becomes the piece it is like (ds), except for a colour that is another, near one, in
 * every place it has: that is its palette, not something written on it (the message box's arrow has its black in grey) */
static void recoloured(u16 *q, const u16 *ds, int n) {
    for (int i = 0; i < n; i++) {
        u16 a = ds[i], b = q[i]; if (a == b || (a & 0x8000) || (b & 0x8000)) { q[i] = a; continue; }
        int near = 1, many = 0; for (int s = 0; s < 15; s += 5) near &= abs((a >> s & 31) - (b >> s & 31)) < 8;
        for (int j = 0; j < n && near; j++) if (ds[j] == a) { near = q[j] == b; many++; }
        if (!near || many < 4) q[i] = a;
    }
}
static const Pic *pic_of(u64 key, int e, int i) {
    u32 k = (u32)(key >> 20) & (NPIC - 1);
    while (g_pic[k].key && g_pic[k].key != key) k = (k + 1) & (NPIC - 1);
    Pic *c = &g_pic[k];
    if (c->key) return c;
    static u16 q[64 * 64]; int w, h, x, y, flip, aff[6];
    if (!obj_source(e, i, q, &w, &h, &x, &y, &flip, aff, NULL)) return NULL;
    u64 hh = 0xCBF29CE484222325ull ^ ((u64)w << 32) ^ ((u64)h << 40);
    const u8 *b = (const u8 *)q;
    for (int j = 0; j < w * h * 2; j++) { hh ^= b[j]; hh *= 0x100000001B3ull; }
    *c = (Pic){key, piece(hh, w, h), NULL, 0, 1, 0}; g_npic++;
    if (!c->p && (c->p = written(q, w, h))) {
        if (piece_load(c->p)) { recoloured(q, c->p->ds, w * h); c->base = 1; } else c->p = NULL;
    }
    if (c->p && (c->px = malloc((size_t)w * h * 2))) { memcpy(c->px, q, (size_t)w * h * 2); for (int j = 0; j < w * h; j++) if (!(q[j] & 0x8000)) { static u16 first; if (!c->solid++) first = q[j]; else if (q[j] != first) c->plain = 0; } }
    if (!c->px) c->p = NULL;
    return c;
}
/* one sprite's HD piece at k times its size, for what the port draws on its own (the row under the hearts); NULL: none */
const u32 *ui2d_object(int e, int i, int k) {
    int w, h, x, y, flip, aff[6]; u64 key; const Pic *c = NULL;
    if (!g_hd2d || g_compare_ds || k < 1 || k > 16 || ui2d_count() <= 0) return NULL;
    extern u32 g_obj_hide[2][4]; u32 *hide = &g_obj_hide[e & 1][i >> 5 & 3], was = *hide;   /* (hidden at its own place while the port draws it) */
    *hide &= ~(1u << (i & 31));
    if (obj_source(e, i, NULL, &w, &h, &x, &y, &flip, aff, &key) && !flip && !aff[4]) c = pic_of(key | 1, e, i);
    *hide = was;
    return c && c->p && !c->base && piece_load(c->p) ? piece_at(c->p, k) : NULL;
}
static int g_nf;
static void log_frame(void); static FILE *g_list;
void ui2d_snapshot(void) {
    log_frame();
    bg2d_snapshot();
    if (!g_hd2d || g_compare_ds || ui2d_count() <= 0) { g_snap[0].n = g_snap[1].n = 0; return; }
    if (g_npic > NPIC * 3 / 4) {   /* (many fades: start again) */
        for (int i = 0; i < NPIC; i++) free(g_pic[i].px);
        if (g_places) g_places->width = 0;
        memset(g_pic, 0, sizeof g_pic); g_npic = 0; g_snap[0].n = g_snap[1].n = 0; g_nf = 0;
    }
    if (g_bytes > (size_t)192 << 20) {
        for (int i = 0; i < g_n; i++) { free(g_p[i].px); free(g_p[i].at); free(g_p[i].mini); free(g_p[i].ds); g_p[i].px = g_p[i].at = g_p[i].mini = NULL; g_p[i].ds = NULL; }
        g_bytes = 0;
    }
    see_note();
    g_snow ^= 1; Snap *S = &g_snap[g_snow]; S->n = 0;
    for (int e = 0; e < 2; e++) {
        int first = S->n; gpu2d_fx(e, &S->fx[e]);
        for (int i = 127; i >= 0; i--) {   /* (the last drawn first: the first ones are in front) */
            int w, h, x, y, flip, aff[6]; u64 key;
            if (!obj_source(e, i, NULL, &w, &h, &x, &y, &flip, aff, &key)) continue;
            const Pic *c = pic_of(key | 1, e, i);
            if (!c || !c->p) continue;
            int at = S->n++; while (at > first && S->s[at - 1].prio < aff[5]) { S->s[at] = S->s[at - 1]; at--; }   /* (the priority counts first) */
            S->s[at] = (Spr){c, c->p, (s16)x, (s16)gpu2d_obj_wide_dx(e, i), (s16)y, (s16)w, (s16)h, (s16)(aff[4] == 2 ? w * 2 : w), (s16)(aff[4] == 2 ? h * 2 : h),
                                 (u8)flip, (u8)(aff[4] != 0), {(s16)aff[0], (s16)aff[1], (s16)aff[2], (s16)aff[3]}, (u8)aff[5], (u8)e};
        }
    }
}

/* ---------------------------------------------------------------- found in a picture */
typedef struct { const Spr *s; const u16 *px; int x, y; const Fx2d *fx; int lit; } Found;   /* lit: the engine's brighter or darker is on it too; fx NULL: no effect at all */
static Found g_found[256];
static const u32 *g_src; static int g_sw, g_cx, g_cy, g_cw, g_ch;
const u32 *g_ui2d_clean;   /* the crop with the letters of the text font painted out (NULL: none): under a letter the sprite it is on is drawn */
static inline u16 to15(u32 c) { return (u16)(((c >> 19) & 31) | ((c >> 11) & 31) << 5 | ((c >> 3) & 31) << 10); }
static inline u16 spr_px(const Spr *s, const u16 *px, int lx, int ly) {   /* what the DS draws at a place of the sprite's box */
    int tx, ty;
    if (s->affine) {
        int X = lx - s->bw / 2, Y = ly - s->bh / 2;
        tx = ((s->m[0] * X + s->m[1] * Y) >> 8) + s->w / 2; ty = ((s->m[2] * X + s->m[3] * Y) >> 8) + s->h / 2;
        if (tx < 0 || ty < 0 || tx >= s->w || ty >= s->h) return 0x8000;
    } else { tx = s->flip & 1 ? s->w - 1 - lx : lx; ty = s->flip & 2 ? s->h - 1 - ly : ly; }
    return px[ty * s->w + tx];
}
static inline u16 lit(const Found *f, u16 c) { if (!f->fx) return c; if (f->lit) c = fx_bright(c, f->fx->evy, f->fx->effect == 2); return fx_screen(f->fx, c); }
static inline u32 lit8(const Found *f, u32 c) { if (!f->fx) return c; if (f->lit) c = fx_bright8(c, f->fx->evy, f->fx->effect == 2); return fx_screen8(f->fx, c); }
static inline int shown(const Found *f, int lx, int ly) {   /* 1 the picture shows the sprite there, 0 not, -1 the sprite is clear there */
    if (lx < 0 || ly < 0 || lx >= f->s->bw || ly >= f->s->bh) return -1;
    u16 c = spr_px(f->s, f->px, lx, ly);
    if (c & 0x8000) return -1;
    c = lit(f, c);
    int X = f->x + lx, Y = f->y + ly;
    if (X < 0 || Y < 0 || X >= g_cw || Y >= g_ch) return 0;
    u32 p = g_src[(g_cy + Y) * g_sw + g_cx + X];
    if ((p >> 24) == 255 && to15(p) == c) return 1;
    return g_ui2d_clean && g_ui2d_clean[Y * g_cw + X] != p && ui2d_near(g_ui2d_clean[Y * g_cw + X], c);
}
/* A screen faded to black (or white) shows the black of every sprite that was on it: matches of one colour only aren't
 * the sprite, unless it has no other. */
static int same(const Found *f, int *total) {   /* pixels the picture shows as the sprite has them, of its solid ones */
    const Spr *s = f->s; int eq = 0, all = 0, other = 0; u16 c1 = 0x8000;   /* c1: the first colour matched; other: matches of another */
    if (s->affine) {
        for (int y = 0; y < s->bh; y++) for (int x = 0; x < s->bw; x++) {
            int v = shown(f, x, y); if (v < 0) continue;
            all++; if (!v) continue;
            u16 c = lit(f, spr_px(s, f->px, x, y)); eq++; if (c1 & 0x8000) c1 = c; other += c != c1;
        }
        *total = all; return other || s->c->plain ? eq : 0;
    }
    int x0 = f->x < 0 ? -f->x : 0, x1 = f->x + s->w > g_cw ? g_cw - f->x : s->w, y0 = f->y < 0 ? -f->y : 0, y1 = f->y + s->h > g_ch ? g_ch - f->y : s->h;
    int flipx = s->flip & 1, flipy = s->flip & 2;
    if (!f->fx && !flipx) {
        /* The AND and OR of the matched colours differ exactly when at least
         * two colours matched. Independent reductions let the compiler compare
         * several pixels together, without having to find the first one. */
        u32 bits_and = 0x7FFF, bits_or = 0;
        for (int y = y0; y < y1; y++) {
            const u32 *p = &g_src[(g_cy + f->y + y) * g_sw + g_cx + f->x + x0];
            const u16 *q = &f->px[(flipy ? s->h - 1 - y : y) * s->w + x0];
            for (int x = 0; x < x1 - x0; x++) {
                u32 pv = p[x], c = q[x];
                /* to15 never sets the transparent bit. */
                u32 match = ((pv >> 24) == 255) & (to15(pv) == c);
                eq += match;
                bits_and &= c | (match - 1u);
                bits_or |= c & (0u - match);
            }
        }
        other = bits_and != bits_or;
    } else {
        int st = flipx ? -1 : 1;
        for (int y = y0; y < y1; y++) {
            const u32 *p = &g_src[(g_cy + f->y + y) * g_sw + g_cx + f->x + x0];
            const u16 *q = &f->px[(flipy ? s->h - 1 - y : y) * s->w + (flipx ? s->w - 1 : 0)];
            for (int x = x0; x < x1; x++) {
                u32 pv = p[x - x0];
                if ((pv >> 24) != 255) continue;
                u16 c = q[x * st];
                if ((c & 0x8000) || to15(pv) != (c = lit(f, c))) continue;
                eq++; if (c1 & 0x8000) c1 = c; other += c != c1;
            }
        }
    }
    *total = s->c->solid; return other || s->c->plain ? eq : 0;
}
static Placement *placements(const Snap *S) {
    if (S != &g_snap[g_snow] || !S->n || g_ui2d_clean || g_cx || g_cy ||
        g_ch != 192 || g_cw != g_sw || g_sw < 256 || g_sw > WIDE_WMAX) return NULL;
    if (!g_places && !(g_places = calloc(1, sizeof *g_places))) return NULL;
    size_t bytes = (size_t)g_sw * 192 * sizeof *g_src;
    if (g_places->width != g_sw || memcmp(g_places->pixels, g_src, bytes)) {
        memcpy(g_places->pixels, g_src, bytes);
        memset(g_places->at, 0, sizeof g_places->at);
        g_places->width = g_sw;
    }
    return g_places->at;
}
static int look(const Snap *S, u32 *sig) {
    int layers, good = 0, turned = 0, engine = ui2d_engine(g_src, &layers); g_nf = 0;
    if (!(layers >> 4 & 1)) return 0;
    Placement *places = placements(S);
    static int seen[256];   /* (how much of each is seen; negative: hardly any) */
    for (int i = 0; i < S->n; i++) {
        const Spr *s = &S->s[i];
        if (engine >= 0 && s->e != engine) continue;
        if (s->affine && (turned += s->bw * s->bh) > 128 * 128) continue;   /* (each of their pixels is worked out: a few, not a screenful) */
        const Fx2d *fx = &S->fx[s->e]; int dark = fx->effect >= 2 && fx->t1 >> 4 & 1;
        Placement *p = places ? &places[i] : NULL;
        int best = 0, bx = 0, total = 0, blit = 0;
        if (p && !memcmp(&p->sprite, s, sizeof *s) && !memcmp(&p->fx, fx, sizeof *fx)) {
            best = p->best; bx = p->bx; total = p->total; blit = p->blit;
        } else {
            int off[3] = {s->dx, (g_sw - 256) / 2, 0};
            /* The ribbon is centred as a unit. The map covers its middle,
             * so matching each repeated tile separately can shift one to
             * a more exposed, identical patch under the inventory icon. */
            if (s->p->e->hash == 0x5b3db81e73c4bf27ULL) off[0] = off[2] = off[1];
            for (int o = g_sw == 256 ? 2 : 0; o < (dark ? 6 : 3); o++) {   /* (then without the engine's effect: a window may turn it off) */
                int q = o % 3; if (g_sw == 256 && q != 2) continue;
                if ((q == 1 && off[1] == off[0]) || (q == 2 && g_sw != 256 && (off[2] == off[0] || off[2] == off[1]))) continue;
                Found f = {s, s->c->px, s->x + off[q] - g_cx, s->y - g_cy, dark || fx->mm ? fx : NULL, dark && o < 3};
                if (f.x + s->bw <= 0 || f.y + s->bh <= 0 || f.x >= g_cw || f.y >= g_ch) continue;
                int all, eq = same(&f, &all);
                if (eq > best) { best = eq; bx = f.x; total = all; blit = f.lit; }
                if (eq * 10 > all * 9) break;
            }
            if (p) *p = (Placement){*s, *fx, best, bx, total, blit};
        }
        if (best < 6) continue;   /* (hidden, faded, or not in this picture) */
        if (!piece_load(s->p)) continue;
        seen[g_nf] = best * 5 < total ? -best : best;
        g_found[g_nf++] = (Found){s, s->c->px, bx, s->y - g_cy, dark || fx->mm ? fx : NULL, blit};
    }
    /* One hardly seen is taken only if the same piece is beside it, seen well: the two halves of a panel with something big
     * on one of them (the points lever over its board), whose few columns left stayed the DS's. */
    int kept = 0;
    for (int i = 0; i < g_nf; i++) {
        int ok = seen[i] > 0; Found *a = &g_found[i];
        for (int j = 0; j < g_nf && !ok; j++) {
            const Found *b = &g_found[j];
            if (seen[j] <= 0 || b->s->p != a->s->p || b->s->e != a->s->e || b->y != a->y || (b->s->flip == a->s->flip && a->s->p->e->hash != 0x5b3db81e73c4bf27ULL)) continue;
            Found t = *a; t.x = a->s->x + b->x - b->s->x; t.lit = b->lit;   /* (where the other one is, the picture was moved as much) */
            int all, eq = t.x + a->s->w > 0 && t.x < g_cw ? same(&t, &all) : 0;
            if (eq >= 6) { *a = t; seen[i] = -eq; ok = 1; }
        }
        if (!ok) seen[i] = 0;
    }
    for (int i = 0; i < g_nf; i++) {
        if (!seen[i]) continue;
        const Found f = g_found[i]; const Spr *s = f.s; const Fx2d *fx = &S->fx[s->e]; int dark = fx->effect >= 2 && fx->t1 >> 4 & 1, bx = f.x, blit = f.lit;
        g_found[kept++] = f;
        good += abs(seen[i]);
        *sig = ((((*sig ^ (u32)s->p->e->hash) * 16777619u) ^ (u32)(bx & 0xFFFF)) * 16777619u ^ (u32)(s->y - g_cy) ^ s->flip << 20) * 16777619u;
        if (dark || fx->mm) *sig = (*sig ^ (u32)(blit | fx->evy << 1 | fx->mm << 8 | fx->mf << 12)) * 16777619u;
        if (s->affine) for (int q = 0; q < 4; q++) *sig = (*sig ^ (u32)(u16)s->m[q]) * 16777619u;
    }
    g_nf = kept;
    return good;
}
int ui2d_engine(const u32 *src, int *layers) {
    extern u32 g_screen[2][256 * 192], g_screen_wide[2][192 * WIDE_WMAX]; *layers = 0x1F;
    for (int e = 0; e < 2; e++) if (src == g_screen[e] || src == g_screen_wide[e]) return e;
    for (int i = 0; i < g_nljobs; i++) if (src == g_ljobs[i].out) { *layers = g_ljobs[i].layers; return g_ljobs[i].engine; }
    return -1;
}
static int g_bg;
static void log_found(void);
static int sprites(const u32 *src, int sw, int cx, int cy, int cw, int ch, u32 *sig);
int ui2d_prepare(const u32 *src, int sw, int cx, int cy, int cw, int ch, u32 *sig) {
    g_ui2d_clean = NULL;
    u32 s = 0; int n = sprites(src, sw, cx, cy, cw, ch, sig);
    g_bg = bg2d_prepare(src, sw, cx, cy, cw, ch, &s); *sig ^= s;
    log_found();
    return n + g_bg;
}
static int sprites(const u32 *src, int sw, int cx, int cy, int cw, int ch, u32 *sig) {
    *sig = 2166136261u; g_nf = 0;
    g_src = src; g_sw = sw; g_cx = cx; g_cy = cy; g_cw = cw; g_ch = ch;
    if (g_compare_ds || (!g_snap[0].n && !g_snap[1].n)) return 0;
    /* this frame's sprites, or the frame's before (a picture kept from it) */
    u32 s1 = *sig, s0 = *sig;
    int a = look(&g_snap[g_snow], &s1);
    if (a) { *sig = s1; return g_nf; }
    look(&g_snap[g_snow ^ 1], &s0); *sig = s0;
    return g_nf;
}
/* Back to front, as layers: under a sprite's pixels the ones behind it are drawn too, so that its smooth outline (see-
 * through in part) lets the right thing show. Behind the last one there is only the picture, which holds the sprite's
 * own colour there: what is beside it, where the sprite is clear, is taken instead. */
static u16 *g_own; static u8 *g_done; static size_t g_owncap;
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
/* Mark the square neighbourhood of a run [x0,x1). On the train, controls
 * on opposite edges leave most pixels between them outside both masks. */
static void mark_run(u8 *mask, int y, int x0, int x1, int radius) {
    int l = x0 > radius ? x0 - radius : 0, r = x1 + radius < g_cw ? x1 + radius : g_cw;
    int top = y > radius ? y - radius : 0, bottom = y + radius < g_ch ? y + radius : g_ch - 1;
    for (int row = top; row <= bottom; row++)
        memset(mask + (size_t)row * g_cw + l, 1, (size_t)(r - l));
}
/* The enlarged picture still holds the DS's own sprites, smoothed by the filter: around an HD piece drawn finer than its
 * DS one they would show as specks. So what is behind is put there first: the pixels a found sprite has, up to REACH deep,
 * get the nearest place free of it, and those just outside, where only the 3D shows, are cleared of its rim. */
static void behind(u32 *dst, int k) {
    if (!g_nf) return;
    enum { REACH = 5 };
    static u8 *st; static int *from, *q; static size_t cap;   /* st: 0 free, 1 the sprite's, 2 beside it (the filter's rim may reach in) */
    size_t N = (size_t)g_cw * g_ch;
    if (N > cap) { free(st); free(from); free(q); st = malloc(3 * N); from = malloc(N * sizeof *from); q = malloc(N * sizeof *q); cap = st && from && q ? N : 0; if (!cap) return; }
    size_t W = (size_t)g_cw * k;
    #define SRC(x, y) (g_src[(g_cy + (y)) * g_sw + g_cx + (x)])
    /* A rim can surround any sprite. Flood seeds must be within two
     * pixels of a sprite that still needs a background. */
    u8 *rim = st + N, *seed = rim + N;
    memset(st, 0, 3 * N);
    int any = 0, need = 0;
    for (int y = 0; y < g_ch; y++) {
        size_t row = (size_t)y * g_cw;
        int owned = -1, uncovered = -1;
        for (int x = 0; x < g_cw; x++) {
            size_t i = row + x;
            if (g_own[i]) {
                if (owned < 0) { owned = x; any = 1; }
                if (!g_done[i]) {
                    if (uncovered < 0) { uncovered = x; need = 1; }
                    st[i] = 1;
                    continue;
                }
            } else if (owned >= 0) { mark_run(rim, y, owned, x, 1); owned = -1; }
            if (uncovered >= 0) { mark_run(seed, y, uncovered, x, 2); uncovered = -1; }
        }
        if (owned >= 0) mark_run(rim, y, owned, g_cw, 1);
        if (uncovered >= 0) mark_run(seed, y, uncovered, g_cw, 2);
    }
    if (!any) return;
    int n = 0, a = 0;
    for (int y = 0; y < g_ch; y++) for (int x = 0; x < g_cw; x++) {
        size_t i = (size_t)y * g_cw + x;
        if (!rim[i] || g_own[i]) continue;
        int other = 0;
        for (int j = -1; j < 2 && !other; j++) for (int l = -1; l < 2; l++) {
            int X = x + l, Y = y + j; if (X < 0 || Y < 0 || X >= g_cw || Y >= g_ch) continue;
            if (!g_own[(size_t)Y * g_cw + X] && SRC(X, Y) >> 24) { other = 1; break; }
        }
        if (!other) for (int yy = 0; yy < k; yy++) memset(&dst[((size_t)y * k + yy) * W + (size_t)x * k], 0, (size_t)k * 4);   /* (nothing but the 3D here) */
        else {
            st[i] = 2;
            /* over one flat colour (the black of a dark room, which isn't the 3D, up to where it ends) the rim goes too: it left white specks around the hearts */
            u32 c = SRC(x, y); int flat = c == 0xFF000000u || !(c >> 24) || (!g_bg && c >> 24 == 255);
            for (int j = -1; j < 2 && flat; j++) for (int l = -1; l < 2; l++) { int X = x + l, Y = y + j; if (X >= 0 && Y >= 0 && X < g_cw && Y < g_ch && !g_own[(size_t)Y * g_cw + X] && SRC(X, Y) != (c ? c : 0xFF000000u) && SRC(X, Y) >> 24) flat = 0; }
            if (flat) { st[i] = 0; for (int yy = 0; yy < k; yy++) for (int xx = 0; xx < k; xx++) dst[((size_t)y * k + yy) * W + (size_t)x * k + xx] = c; }
        }
    }
    #undef SRC
    if (!need) return;
    /* st is already cleared for this pass. Its high bit marks queued
     * pixels, so the source-index array needs no separate clear. */
    /* Preserve row-major seed order so ties use exactly the same colour. */
    for (int pass = 0; pass < 2 && !n; pass++)   /* starting places: free ones beside; without any, the rim itself */
        for (size_t i = 0; i < N; i++) {
            if (!seed[i] || g_own[i] || (st[i] == 2 && !pass)) continue;
            st[i] |= 128; from[i] = (int)i; q[n++] = (int)i;
        }
    for (int d = 0; d < REACH + 1 && a < n; d++)
        for (int e = n; a < e; a++) {
            int at = q[a], x = at % g_cw;
            int lo = x ? -1 : 0, hi = x+1 < g_cw ? 1 : 0;
            int top = at >= g_cw ? at-g_cw : at;
            int bottom = at < (g_ch-1)*g_cw ? at+g_cw : at;
            for (int row = top; row <= bottom; row += g_cw) {
                for (int i = row+lo; i <= row+hi; i++) {
                    if (!st[i] || (st[i] & 128)) continue;
                    st[i] |= 128;
                    from[i] = from[at]; q[n++] = i;
                }
            }
        }
    for (int m = 0; m < n; m++) {
        int i = q[m]; if (st[i] != (128 | 1)) continue;
        size_t to = ((size_t)(i / g_cw) * W + i % g_cw) * k, fr = ((size_t)(from[i] / g_cw) * W + from[i] % g_cw) * k;
        for (int yy = 0; yy < k; yy++) memcpy(&dst[to + yy * W], &dst[fr + yy * W], (size_t)k * 4);
        g_done[i] = 1;
    }
}
typedef struct { int x0, y0, x1, y1, r; u32 c0, c1; } Frame;   /* x1, y1 past the end */
static Frame g_fr[4]; static int g_nfr;
/* the sprites a message box's own cells are, the first ones drawn: how many, up to the last of them (its arrow and buttons are of livelier colours) */
static int box_cells(void) {
    int last = 0;
    for (int n = 0; n < g_nf; n++) {
        const Spr *s = g_found[n].s; int all = 0, vivid = 0; if (s->affine || !g_found[n].px) continue;
        int on = 0; for (int i = 0; i < g_nfr; i++) on |= g_found[n].x < g_fr[i].x1 && g_found[n].x + s->w > g_fr[i].x0 && g_found[n].y < g_fr[i].y1 && g_found[n].y + s->h > g_fr[i].y0;
        if (!on) continue;
        for (int i = 0; i < s->w * s->h; i++) { u16 c = g_found[n].px[i]; if (c & 0x8000) continue; int r = c & 31, b = c >> 10 & 31; all++; vivid += r - b > 8 || b - r > 8; }
        if (all && vivid * 20 < all) last = n + 1;
    }
    return last;
}
void ui2d_draw(u32 *dst, int k, const u32 *box) {   /* box: the picture, when a message box's frame goes in it too */
    int W = g_cw * k; size_t N = (size_t)g_cw * g_ch;
    if (N > g_owncap) { free(g_own); free(g_done); g_own = malloc(N * 2); g_done = malloc(N); g_owncap = g_own && g_done ? N : 0; if (!g_owncap) return; }
    memset(g_own, 0, N * 2); memset(g_done, 0, N);
    for (int n = 0; n < g_nf; n++) {   /* the foremost sprite each pixel shows */
        const Found *f = &g_found[n]; const Spr *s = f->s;
        if (!s->affine && !f->fx && !g_ui2d_clean) {
            int x0 = f->x < 0 ? -f->x : 0, x1 = f->x + s->w > g_cw ? g_cw - f->x : s->w;
            int y0 = f->y < 0 ? -f->y : 0, y1 = f->y + s->h > g_ch ? g_ch - f->y : s->h;
            int flipx = s->flip & 1, flipy = s->flip & 2;
            for (int ly = y0; ly < y1; ly++) {
                int Y = f->y + ly;
                const u32 *p = &g_src[(g_cy + Y) * g_sw + g_cx + f->x];
                const u16 *q = &f->px[(flipy ? s->h - 1 - ly : ly) * s->w];
                u16 *own = &g_own[Y * g_cw + f->x];
                if (!flipx) {
                    for (int lx = x0; lx < x1; lx++) {
                        u32 pv = p[lx]; u16 c = q[lx];
                        if (!(c & 0x8000) && (pv >> 24) == 255 && to15(pv) == c) own[lx] = (u16)(n + 1);
                    }
                } else {
                    for (int lx = x0; lx < x1; lx++) {
                        u32 pv = p[lx]; u16 c = q[s->w - 1 - lx];
                        if (!(c & 0x8000) && (pv >> 24) == 255 && to15(pv) == c) own[lx] = (u16)(n + 1);
                    }
                }
            }
        } else {
            for (int ly = 0; ly < s->bh; ly++) for (int lx = 0; lx < s->bw; lx++)
                if (shown(f, lx, ly) == 1) g_own[(f->y + ly) * g_cw + f->x + lx] = (u16)(n + 1);
        }
    }
    if (g_bg) bg2d_draw(dst, k, g_own, g_done);   /* (the backgrounds first: also behind the sprites) */
    behind(dst, k);
    int cells = box ? box_cells() : 0; if (box && !cells) frame_draw(dst, k, box, g_cw, g_ch);
    for (int n = 0; n < g_nf; n++) {
        if (box && cells == n && n) frame_draw(dst, k, box, g_cw, g_ch);   /* (over the box's own cells, under its arrow) */
        const Found *f = &g_found[n]; const Spr *s = f->s;
        const u32 *hd = s->affine ? s->p->px : piece_at(s->p, k);
        if (!hd) continue;
        int pw = s->w * k, ph = s->h * k;
        int bw = s->bw, bh = s->bh;
        const u8 *opaque = !s->affine && !f->fx ? (const u8 *)(hd + (size_t)pw*ph) : NULL;
        /* Only the outside ends of the green action bar have a rounded cap.
         * Its overlapping middle tiles reuse the same image as both ends. */
        int middle = 0;
        if (!s->affine && s->p->e->hash == 0x5b3db81e73c4bf27ULL) {
            for (int j = 0; j < g_nf; ++j) {
                const Found *b = &g_found[j];
                if (b->s->p != s->p || b->y != f->y) continue;
                int dx = (b->x - f->x) * ((s->flip & 1) ? -1 : 1);
                if (dx > 0 && dx <= bw) { middle = 1; opaque = NULL; break; }
            }
        }
        static s8 vis[128 * 128];
        if (bw <= 128 && bh <= 128) {
            for (int ly = 0; ly < bh; ly++) {
                int Y = f->y + ly;
                for (int lx = 0; lx < bw; lx++) {
                    /* The ownership pass already checked colour and lighting.
                     * A solid pixel is drawn if it won or a later sprite won. */
                    int X = f->x + lx;
                    int covered = X >= 0 && Y >= 0 && X < g_cw && Y < g_ch && g_own[Y * g_cw + X] >= n + 1;
                    vis[ly * bw + lx] = (spr_px(s, f->px, lx, ly) & 0x8000) ? -1 : (s8)covered;
                }
            }
        }
        /* 1 drawn there (shown, or behind a sprite in front that is drawn too), 0 hidden by something else, -1 clear */
        #define SEEN(lx, ly) ((lx) >= 0 && (ly) >= 0 && (lx) < bw && (ly) < bh ? (int)vis[(ly) * bw + (lx)] : -1)
        for (int pass = 0; pass < 2; pass++)   /* the outline's reach outside first (it reads the picture beside), then the sprite */
        for (int ly = 0; ly < bh; ly++) {
            int Y = f->y + ly; if (Y < 0 || Y >= g_ch) continue;
            for (int lx = 0; lx < bw; lx++) {
                int X = f->x + lx; if (X < 0 || X >= g_cw) continue;
                int v = SEEN(lx, ly);
                if (!v || (v < 0) != pass) continue;
                if (v < 0) {   /* clear in the DS's: the smoother outline may reach in from a pixel that shows */
                    v = 0; for (int j = -1; j < 2 && !v; j++) for (int i = -1; i < 2; i++) if (SEEN(lx + i, ly + j) == 1) { v = 1; break; }
                    if (!v) continue;
                    v = -1;
                }
                if (opaque) {
                    int flipx = s->flip & 1, flipy = s->flip & 2;
                    int sx = flipx ? bw-1-lx : lx, sy = flipy ? bh-1-ly : ly;
                    if (opaque[sy*bw + sx]) {
                        if (v > 0) g_done[Y * g_cw + X] = 1;
                        /* Merge adjacent visible blocks in this pass. A clear
                         * DS pixel still needs its own outline test. */
                        int run = 1;
                        if (v > 0 && !flipx) {
                            while (lx+run < bw && X+run < g_cw &&
                                   vis[ly*bw + lx+run] == 1 && opaque[sy*bw + sx+run]) {
                                g_done[Y*g_cw + X+run] = 1;
                                run++;
                            }
                        }
                        for (int yy = 0; yy < k; yy++) {
                            int hy = ly*k + yy;
                            const u32 *p = hd + (size_t)(flipy ? ph-1-hy : hy)*pw + sx*k;
                            u32 *d = dst + (size_t)(Y*k+yy)*W + X*k;
                            if (!flipx) memcpy(d, p, (size_t)run*k*sizeof *d);
                            else for (int xx = 0; xx < k; xx++) d[xx] = p[k-1-xx];
                        }
                        lx += run-1;
                        continue;
                    }
                }
                int nx = 0, ny = 0;   /* where to look for what is behind */
                if (v > 0 && !g_done[Y * g_cw + X]) {
                    static const s8 nb[8][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}, {-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
                    for (int out = 0; out < 2 && !nx && !ny; out++)   /* (inside the sprite's box first) */
                        for (int q = 0; q < 8; q++) {
                            int ax = lx + nb[q][0], ay = ly + nb[q][1], in = ax >= 0 && ay >= 0 && ax < bw && ay < bh;
                            int PX = f->x + ax, PY = f->y + ay;
                            if (in == out || PX < 0 || PY < 0 || PX >= g_cw || PY >= g_ch || (in && vis[ay * bw + ax] != -1)) continue;
                            nx = nb[q][0]; ny = nb[q][1]; break;
                        }
                }
                if (v > 0) g_done[Y * g_cw + X] = 1;
                if (s->affine) {
                    float invk = 1.0f / (float)k;
                    float m0 = s->m[0] * (1.0f / 256.0f), m1 = s->m[1] * (1.0f / 256.0f);
                    float m2 = s->m[2] * (1.0f / 256.0f), m3 = s->m[3] * (1.0f / 256.0f);
                    float ax0 = lx + 0.5f * invk - bw * 0.5f;
                    float cx0 = ax0 - (s->m[0] < 0), cx2 = ax0 - (s->m[2] < 0);
                    float dtx = m0 * invk, dty = m2 * invk;
                    for (int yy = 0; yy < k; yy++) {
                        float ay = ly + (yy + 0.5f) * invk - bh * 0.5f;
                        float tx = m0 * cx0 + m1 * (ay - (s->m[1] < 0)) + s->w * 0.5f;
                        float ty = m2 * cx2 + m3 * (ay - (s->m[3] < 0)) + s->h * 0.5f;
                        u32 *d = &dst[(size_t)(Y * k + yy) * W + X * k];
                        for (int xx = 0; xx < k; xx++, d++, tx += dtx, ty += dty) {
                            u32 c = tx < 0 || ty < 0 || tx >= s->w || ty >= s->h ? 0 : sample(s->p, tx * 4, ty * 4);
                            if ((nx || ny) && (c >> 24) < 255)
                                *d = dst[(size_t)((Y + ny) * k + (ny < 0 ? 0 : ny > 0 ? k - 1 : yy)) * W + (X + nx) * k + (nx < 0 ? 0 : nx > 0 ? k - 1 : xx)];
                            *d = over(lit8(f, c), *d);
                        }
                    }
                } else {
                    int flipx = s->flip & 1, flipy = s->flip & 2, plain = !f->fx && !(nx || ny);
                    for (int yy = 0; yy < k; yy++) {
                        int hy = ly * k + yy;
                        const u32 *hrow = &hd[(size_t)(flipy ? ph - 1 - hy : hy) * pw];
                        u32 *d = &dst[(size_t)(Y * k + yy) * W + X * k];
                        if (plain && !flipx) {
                            const u32 *hr = hrow + (middle ? bw / 2 : lx) * k;
                            for (int xx = 0; xx < k; xx++, d++) {
                                u32 c = hr[xx], ca = c >> 24;
                                if (ca == 255) *d = c;
                                else if (ca) *d = over(c, *d);
                            }
                        } else {
                            for (int xx = 0; xx < k; xx++, d++) {
                                int hx = (middle ? bw / 2 : lx) * k + xx;
                                u32 c = hrow[flipx ? pw - 1 - hx : hx];
                                if ((nx || ny) && (c >> 24) < 255)
                                    *d = dst[(size_t)((Y + ny) * k + (ny < 0 ? 0 : ny > 0 ? k - 1 : yy)) * W + (X + nx) * k + (nx < 0 ? 0 : nx > 0 ? k - 1 : xx)];
                                if (f->fx) c = lit8(f, c);
                                u32 ca = c >> 24;
                                if (ca == 255) *d = c;
                                else if (ca) *d = over(c, *d);
                            }
                        }
                    }
                }
            }
        }
        #undef SEEN
    }
    if (box && cells == g_nf && cells) frame_draw(dst, k, box, g_cw, g_ch);
}
/* for the tests: the sprites drawn in the last picture, and (PATH.bin) every sprite and layer on show with its colours */
void ui2d_dump(FILE *o) {
    static u16 q[64 * 64]; int w, h, x, y, flip, aff[6]; u64 key;
    for (int e = 0; e < 2; e++) for (int i = 0; i < 128; i++) {
        if (!obj_source(e, i, NULL, &w, &h, &x, &y, &flip, aff, &key) || !obj_source(e, i, q, &w, &h, &x, &y, &flip, aff, NULL)) continue;
        const Pic *c = pic_of(key | 1, e, i);
        s16 v[12] = {0x5053, (s16)e, (s16)i, (s16)w, (s16)h, (s16)x, (s16)y, (s16)flip, (s16)aff[4], (s16)aff[5], (s16)(c && c->p ? c->base ? 2 : 1 : 0), 0};
        fwrite(v, 2, 12, o); fwrite(q, 2, (size_t)w * h, o);
    }
    bg2d_dump(o);
}
static int g_logn;
void ui2d_list(FILE *o) { bg2d_list(o); if (!g_list) { g_list = o; g_logn = 2; } else fclose(o); }   /* (the pictures of the next frame follow; closes it) */
static void log_frame(void) { if (g_list && !g_logn--) { fclose(g_list); g_list = NULL; } }
static void log_found(void) {
    if (!g_list) return;
    int layers = 0, engine = ui2d_engine(g_src, &layers);
    fprintf(g_list, "imagen %p de %d, recorte %d,%d %dx%d, motor %d, capas %x, fondo %d\n", (const void *)g_src, g_sw, g_cx, g_cy, g_cw, g_ch, engine, layers, g_bg);
    for (int n = 0; n < g_nf; n++) {
        const Found *f = &g_found[n]; int all, eq = same(f, &all);
        fprintf(g_list, "  %016llx %dx%d en %d,%d%s%s%s: %d de %d puntos\n", (unsigned long long)f->s->p->e->hash, f->s->w, f->s->h, f->x, f->y, f->s->flip ? " volteada" : "", f->s->affine ? " girada" : "", f->s->c->base ? " escrita" : "", eq, all);
    }
}

/* ---------------------------------------------------------------- the message box's frame
 * The box the messages are written in is a layer of small cells: a light sheet with round corners and a grey line one
 * DS pixel wide around it. Enlarged by the 2D filter its line keeps the corners' steps. Where a picture shows such a
 * box, its line and the lighter one inside are drawn again at the window's size, as a true rounded rectangle in the
 * box's own colours; what isn't the box's (the arrow at its foot, a button over it) stays as it was. */
static inline int grey_line(u32 c) {
    int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
    return c >> 24 == 255 && r >= 0x42 && r <= 0x7C && abs(r - g) < 25 && g >= b - 10 && g - b < 28;
}
static inline int light(u32 c) { return c >> 24 == 255 && ((c >> 16) & 255) > 0xB4 && ((c >> 8) & 255) > 0xB4 && (c & 255) > 0x98; }
int frame_find(const u32 *p, int w, int h, u32 *sig) {
    g_nfr = 0;
    for (int y = 0; y + 24 < h && g_nfr < 4; y++) {
        const u32 *row = &p[y * w];
        for (int x = 0; x < w; x++) {
            if ((row[x] >> 24) != 255 || !grey_line(row[x]) || (y && p[(y - 1) * w + x] >> 24)) continue;
            int e = x; while (e < w && grey_line(p[y * w + e]) && !(y && p[(y - 1) * w + e] >> 24) && light(p[(y + 1) * w + e])) e++;
            if (e - x < 48) { if (e > x) x = e; continue; }
            /* a top line from x to e: down from a little before it, the left side; as much past its end, the right one */
            int ym = y + 16, rl = 0, rr = 0;   /* (its corners: how far the sides are from the line's ends) */
            if (ym + 12 < h) for (int r = 4; r <= 14; r++) {
                int a = x - r, b = e + r - 1;
                if (!rl && a >= 0 && grey_line(p[ym * w + a]) && light(p[ym * w + a + 1])) rl = r;
                if (!rr && b < w && grey_line(p[ym * w + b]) && light(p[ym * w + b - 1])) rr = r;
            }
            if (rl && rr && abs(rl - rr) < 3) {
                int X0 = x - rl, X1 = e + rr, b = ym;
                while (b < h && grey_line(p[b * w + X0])) b++;
                b += rl;   /* the foot: as far below the side's end as the top is above its start */
                for (int q = b - 5; q <= b + 3; q++) {
                    int m = 0; if (q < 1 || q >= h) continue;
                    for (int i = x; i < x + 24; i++) m += grey_line(p[q * w + i]) && light(p[(q - 1) * w + i]);
                    if (m >= 20) { g_fr[g_nfr++] = (Frame){X0, y, X1, q + 1, rl, p[y * w + x + 4], p[(y + 1) * w + x + 4]}; break; }
                }
            }
            x = e;
        }
    }
    for (int i = 0; i < g_nfr; i++) { const u32 *q = (const u32 *)&g_fr[i]; for (size_t k = 0; k < sizeof g_fr[i] / 4; k++) *sig = (*sig ^ q[k]) * 16777619u; }
    return g_nfr;
}
static inline u32 blend2(u32 a, u32 b, float t) {   /* colours only */
    u32 o = 0; for (int s = 0; s < 24; s += 8) o |= (u32)(((a >> s) & 255) * (1 - t) + ((b >> s) & 255) * t + 0.5f) << s;
    return o;
}
void frame_draw(u32 *dst, int k, const u32 *p, int w, int h) {
    int W = w * k;
    for (int n = 0; n < g_nfr; n++) {
        const Frame *f = &g_fr[n];
        float cx = (f->x0 + f->x1) * 0.5f, cy = (f->y0 + f->y1) * 0.5f, hx = (f->x1 - f->x0) * 0.5f, hy = (f->y1 - f->y0) * 0.5f, rr = (float)f->r;
        for (int Y = (f->y0 > 0 ? f->y0 - 1 : 0) * k; Y < (f->y1 + 1 < h ? f->y1 + 1 : h) * k; Y++)
            for (int X = (f->x0 > 0 ? f->x0 - 1 : 0) * k; X < (f->x1 + 1 < w ? f->x1 + 1 : w) * k; X++) {
                float x = (X + 0.5f) / k - cx, y = (Y + 0.5f) / k - cy, ax = fabsf(x) - (hx - rr), ay = fabsf(y) - (hy - rr);
float in = (rr - 4.2f) * 0.7f;   /* (the sheet's middle: skipped to the other side) */
                if (ax < in && ay < in) { int to = (int)((cx + hx - rr + in) * k) - 1; if (x < 0 && to > X) X = to; continue; }
                float d = ax > 0 && ay > 0 ? rr - sqrtf(ax * ax + ay * ay) : rr - (ax > ay ? ax : ay);   /* how far inside, in DS pixels */
                if (d > 4.0f || d < -1.6f) continue;
                u32 s = p[(Y / k) * w + X / k];
                if (s >> 24 && !grey_line(s) && !light(s)) { int r = (s >> 16) & 255, b = s & 255; if (abs(r - b) > 48 || s >> 24 != 255 || r < 0x4A) continue; }
                u32 *o = &dst[Y * W + X];
                /* the lines' colours here: they let a little of what is behind through. Along a side, its own pixels'; round a corner, those of where the corner begins */
                u32 c0 = f->c0, c1 = f->c1;
                {   int qx = X / k, qy = Y / k, lx = f->x0 + f->r, hx2 = f->x1 - 1 - f->r, ly = f->y0 + f->r, hy2 = f->y1 - 1 - f->r;
                    qx = qx < lx ? lx : qx > hx2 ? hx2 : qx; qy = qy < ly ? ly : qy > hy2 ? hy2 : qy;
                    u32 u0, u1;
                    if (ax > ay) { int e = x < 0 ? f->x0 : f->x1 - 1, m = x < 0 ? 1 : -1; u0 = p[qy * w + e]; u1 = p[qy * w + e + m]; }
                    else { int e = y < 0 ? f->y0 : f->y1 - 1, m = y < 0 ? w : -w; u0 = p[e * w + qx]; u1 = p[e * w + qx + m]; }
                    if (grey_line(u0) && light(u1)) { c0 = u0; c1 = u1; }
                }
                if (d > 2) {   /* just inside the lines: the sheet, as it is a little farther in */
                    float nx, ny; if (ax > 0 && ay > 0) { float l = sqrtf(ax * ax + ay * ay); nx = ax / l; ny = ay / l; } else { nx = ax > ay; ny = !(ax > ay); }
                    float t = 4.1f - d; int uu = X - (int)lroundf((x < 0 ? -nx : nx) * t * k), vv = Y - (int)lroundf((y < 0 ? -ny : ny) * t * k);
                    if (uu < 0 || vv < 0 || uu >= W || vv >= h * k) continue;
                    u32 q = dst[vv * W + uu]; if (!light(q)) continue;
                    float a = (d - 2) * k + 0.5f; if (a > 1) a = 1;
                    *o = 0xFF000000u | blend2(c1, q, a);
                    continue;
                }
                float a = d * k + 0.5f, b = (d - 1) * k + 0.5f; a = a < 0 ? 0 : a > 1 ? 1 : a; b = b < 0 ? 0 : b > 1 ? 1 : b;
                u32 rgb = blend2(c0, c1, b);
                if (d <= 0.5f / k && (s >> 24) && !grey_line(s)) {
                    if (a <= 0.0f) continue;
                    if (a < 1.0f) {
                        u32 bg = *o, ba = bg >> 24;
                        if (ba) {
                            float oa = a + (ba / 255.0f) * (1.0f - a);
                            float t = a / (oa > 1e-6f ? oa : 1.0f);
                            *o = (u32)(oa * 255.0f + 0.5f) << 24 | blend2(bg, rgb, t);
                            continue;
                        }
                    }
                }
                *o = (u32)(a * 255 + 0.5f) << 24 | rgb;
            }
    }
}
