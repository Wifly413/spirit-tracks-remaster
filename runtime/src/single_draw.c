/* Canvas drawing, dirty regions, HD scaling and glyphs. */
#include "single_internal.h"
#include "keybind.h"
#include "padbind.h"
#include "perf.h"
#include "texpack.h"
#include "bg2d.h"
#include "ui2d.h"
#include "textfont.h"
#include "texfilter.h"
void pool_run_n(void (*fn)(void *, int, int), void *ctx, int bands);
void pool_run(void (*fn)(void *, int, int), void *ctx);

/* ------------------------------------------------------------- what changed
 * Over the main picture the canvas is mostly empty (hearts, a corner map, two
 * buttons), yet it used to be cleared and handed to the window whole every frame:
 * tens of megabytes at 1440p. Every draw notes where it lands, in bands of 16
 * rows and for each half of the width: the next frame clears only that, and the
 * window is given only what differs from what it holds (single_overlay_dirty). */
#define DROWS 16
#define DBANDS 256
typedef struct { short x0, x1; } DSpan;   /* x1 <= x0: nothing */
static DSpan g_dnow[2][DBANDS], g_dacc[2][DBANDS], g_dshown[2][DBANDS];   /* this frame; since the last hand-over; as handed over */
static int g_dnow_all, g_dacc_all = 1, g_dshown_all = 1;
int g_dtrack;

void sc_canvas_reset(void) {
    memset(g_dnow, 0, sizeof g_dnow);
    g_dnow_all = g_dacc_all = g_dshown_all = 1;
}
static inline void span_add(DSpan *d, int x0, int x1) {
    if (d->x1 <= d->x0) { d->x0 = (short)x0; d->x1 = (short)x1; }
    else { if (x0 < d->x0) d->x0 = (short)x0; if (x1 > d->x1) d->x1 = (short)x1; }
}
void sc_touched(int x0, int y0, int x1, int y1) {
    if (!g_dtrack || g_dnow_all) return;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > g_cw) x1 = g_cw;
    if (y1 > g_ch) y1 = g_ch;
    if (x0 >= x1 || y0 >= y1) return;
    int mid = g_cw / 2, b0 = y0 / DROWS, b1 = (y1 - 1) / DROWS;
    if (b1 >= DBANDS) { g_dnow_all = 1; return; }
    for (int b = b0; b <= b1; b++) {
        if (x0 < mid) span_add(&g_dnow[0][b], x0, x1 < mid ? x1 : mid);
        if (x1 > mid) span_add(&g_dnow[1][b], x0 > mid ? x0 : mid, x1);
    }
}
void sc_touched_all(void) { if (g_dtrack) g_dnow_all = 1; }
/* a new frame: wipe what the last one drew (to transparent), and start noting */
int g_canvas_kept;   /* the canvas holds a kept picture (canvas_restore): wipe all of it */
void sc_canvas_begin(int transparent) {
    int nb = (g_ch + DROWS - 1) / DROWS;
    if (g_canvas_kept) { g_canvas_kept = 0; g_dnow_all = 1; g_dacc_all = 1; }
    if (!transparent || g_dnow_all || nb > DBANDS) {
        if (transparent) memset(g_canvas, 0, (size_t)g_cw * g_ch * 4);
        else for (int i = 0; i < g_cw * g_ch; i++) g_canvas[i] = 0xFF000000u;
    } else
        for (int hlf = 0; hlf < 2; hlf++) for (int b = 0; b < nb; b++) {
            DSpan d = g_dnow[hlf][b];
            if (d.x1 <= d.x0) continue;
            int ya = b * DROWS, yb = ya + DROWS > g_ch ? g_ch : ya + DROWS;
            for (int y = ya; y < yb; y++) memset(&g_canvas[(size_t)y * g_cw + d.x0], 0, (size_t)(d.x1 - d.x0) * 4);
        }
    memset(g_dnow, 0, sizeof g_dnow);
    g_dnow_all = !transparent;
    g_dtrack = 1;
}
/* A scene whose picture is the same from frame to frame but for a few pieces (the shop
 * ledger) keeps its unchanging part in `kept` (a whole canvas): a new frame then puts
 * back only what the last frame drew, from there, instead of wiping and redrawing. */
void sc_canvas_restore(const u32 *kept) {
    int nb = (g_ch + DROWS - 1) / DROWS;
    if (g_dnow_all || nb > DBANDS) memcpy(g_canvas, kept, (size_t)g_cw * g_ch * 4);
    else
        for (int hlf = 0; hlf < 2; hlf++) for (int b = 0; b < nb; b++) {
            DSpan d = g_dnow[hlf][b];
            if (d.x1 <= d.x0) continue;
            int ya = b * DROWS, yb = ya + DROWS > g_ch ? g_ch : ya + DROWS;
            for (int y = ya; y < yb; y++) memcpy(&g_canvas[(size_t)y * g_cw + d.x0], &kept[(size_t)y * g_cw + d.x0], (size_t)(d.x1 - d.x0) * 4);
        }
    int all = g_dnow_all;
    memset(g_dnow, 0, sizeof g_dnow);
    g_dnow_all = 0;
    g_dtrack = 1;
    g_canvas_kept = 1;
    if (all) sc_touched_all();
}
void sc_canvas_end(void) {
    g_dtrack = 0;
    if (g_dnow_all) g_dacc_all = 1;
    else for (int hlf = 0; hlf < 2; hlf++) for (int b = 0; b < DBANDS; b++) { DSpan d = g_dnow[hlf][b]; if (d.x1 > d.x0) span_add(&g_dacc[hlf][b], d.x0, d.x1); }
}
int sc_canvas_empty_rect(int x0, int y0, int x1, int y1) {
    if (!g_dtrack || g_dnow_all) return 0;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > g_cw) x1 = g_cw;
    if (y1 > g_ch) y1 = g_ch;
    if (x0 >= x1 || y0 >= y1) return 1;
    int b0 = y0 / DROWS, b1 = (y1 - 1) / DROWS;
    if (b1 >= DBANDS) return 0;
    for (int hlf = 0; hlf < 2; hlf++)
        for (int b = b0; b <= b1; b++) {
            DSpan d = g_dnow[hlf][b];
            if (d.x1 > d.x0 && d.x0 < x1 && d.x1 > x0) return 0;
        }
    return 1;
}
/* For the window: the rectangles (x, y, w, h) of the overlay that may differ from
 * what it was last given; -1: all of it. Runs of bands become one rectangle each. */
int single_overlay_dirty(int (*r)[4], int max) {
    int all = g_dacc_all || g_dshown_all, n = 0, nb = (g_ch + DROWS - 1) / DROWS;
    if (nb > DBANDS) all = 1;
    for (int hlf = 0; hlf < 2 && !all; hlf++) {
        int run = -1, x0 = 0, x1 = 0;
        for (int b = 0; b <= nb; b++) {
            DSpan d = {0, 0};
            if (b < nb) { d = g_dacc[hlf][b]; DSpan e = g_dshown[hlf][b]; if (e.x1 > e.x0) span_add(&d, e.x0, e.x1); }
            if (d.x1 > d.x0) {
                if (run < 0) { run = b; x0 = d.x0; x1 = d.x1; } else { if (d.x0 < x0) x0 = d.x0; if (d.x1 > x1) x1 = d.x1; }
            } else if (run >= 0) {
                if (n >= max) { all = 1; break; }
                int ya = run * DROWS, yb = b * DROWS > g_ch ? g_ch : b * DROWS;
                r[n][0] = x0; r[n][1] = ya; r[n][2] = x1 - x0; r[n][3] = yb - ya; n++;
                run = -1;
            }
        }
    }
    memcpy(g_dshown, g_dnow, sizeof g_dshown); g_dshown_all = g_dnow_all;
    memset(g_dacc, 0, sizeof g_dacc); g_dacc_all = 0;
    { static int off = -1; if (off < 0) off = getenv("PH_NODIRTY") != NULL; if (off) return -1; }   /* (testing: everything, every time) */
    return all ? -1 : n;
}

/* ------------------------------------------------------------- drawing */
/* The canvas is premultiplied ARGB: drawing starts from transparent (0) when the
 * main picture is its own layer (see place_main), and blending every byte, alpha
 * included, is then exactly "over". On an opaque canvas alpha stays 0xFF. */

/* Draw src (sw x sh, crop cx,cy,cw,ch) into the canvas rectangle dx,dy,dw,dh.
 * Nearest-neighbour when scaling up by a whole number, bilinear otherwise.
 * alpha: 0..256 overall opacity; radius: rounded corners (canvas px), 0 = square;
 * circle: draw as an ellipse filling the rectangle; srcalpha: honour the source's
 * alpha byte (layer jobs with a transparent backdrop). */
/* draws rows [ya, yb) of a blit (see blit); every cache is this call's own, so
 * bands of rows can run on several threads */
typedef struct {
    const u32 *src; int sw, cx, cy, cw, ch;
    float dx, dy, dw, dh, sy, radius; int alpha, circle, srcalpha, nearest, x0, x1, y0, y1;
    const int *ca, *cb, *ct;
} BlitJob;
/* Composite before filtering so a clear pixel never bleeds black into
 * the outline of a moving panel or letter. */
static inline u32 over_panel(u32 bg, u32 fg) {
    unsigned a = fg >> 24;
    return a == 255 ? fg : a ? mix(bg, fg | 0xff000000u, a + 1) : bg;
}
static void blit_rows(const BlitJob *J, int ya, int yb) {
    const u32 *src = J->src; int sw = J->sw, cx = J->cx, cy = J->cy, cw = J->cw, ch = J->ch;
    float dx = J->dx, dy = J->dy, dw = J->dw, dh = J->dh, sy = J->sy, radius = J->radius;
    int alpha = J->alpha, circle = J->circle, srcalpha = J->srcalpha, nearest = J->nearest, x0 = J->x0, x1 = J->x1;
    const int *ca = J->ca, *cb = J->cb, *ct = J->ct;
    (void)cw;
    int shaped = circle || radius > 0;
    /* plain bilinear: each source row is resampled to canvas columns once */
    u32 *hrow[2], hbuf[2][4096]; hrow[0] = hbuf[0]; hrow[1] = hbuf[1];   /* (on the stack: bands run on several threads) */
    int hkey[2] = {-1, -1};
    const u32 *last_row = NULL; int last_any = 0;
    int fast0 = !nearest && !srcalpha;
    int solid = J->cw == 1 && J->ch == 1 && !srcalpha;   /* fill(): one colour */
    u32 sc = solid ? src[cy * sw + cx] | 0xFF000000u : 0;
    for (int y = ya; y < yb; y++) {
        float pyr = y + 0.5f - dy;
        /* rounded corners only touch the top and bottom rows */
        int fast = fast0 && (!shaped || (!circle && pyr >= radius && pyr <= dh - radius));
        if (solid && fast) {
            u32 *row = &g_canvas[y * g_cw];
            if (alpha >= 256) for (int x = x0; x < x1; x++) row[x] = sc;
            else for (int x = x0; x < x1; x++) row[x] = mix(row[x], sc, alpha);
            continue;
        }
        int ay, by, ty;
        if (nearest) {
            int iy = (int)((y - dy) * sy);
            ay = by = iy < 0 ? 0 : iy >= ch ? ch - 1 : iy; ty = 0;
        } else {
            float fy = (y + 0.5f - dy) * sy - 0.5f;
            int iy = (int)floorf(fy);
            ty = (int)((fy - iy) * 256);
            ay = iy < 0 ? 0 : iy >= ch ? ch - 1 : iy;
            by = iy + 1 >= ch ? ch - 1 : iy + 1 < 0 ? 0 : iy + 1;
        }
        if (srcalpha == 1) { if (ty >= 128) ay = by; ty = 0; }
        const u32 *r0 = &src[(cy + ay) * sw + cx], *r1 = &src[(cy + by) * sw + cx];
        if (srcalpha == 2) {
            u32 *row = &g_canvas[y * g_cw];
            for (int x = x0; x < x1; x++) {
                int l = ca[x], r = cb[x], t = ct[x];
                u32 a = r0[l], b = r0[r], c = r1[l], d = r1[r];
                if (!((a | b | c | d) >> 24)) continue;
                if ((a & b & c & d) >> 24 != 255) {
                    u32 bg = row[x];
                    a = over_panel(bg,a); b = over_panel(bg,b);
                    c = over_panel(bg,c); d = over_panel(bg,d);
                }
                row[x] = lerp_px(lerp_px(a,b,t), lerp_px(c,d,t), ty);
            }
            continue;
        }
        if (srcalpha) {   /* rows with nothing to draw are common (HUD, logos) */
            if (r0 != last_row) {
                last_row = r0; last_any = 0;
                for (int k = 0; k < J->cw; k++) if (r0[k] >> 24) { last_any = 1; break; }
            }
            if (!last_any) continue;
        }
        u32 *row = &g_canvas[y * g_cw];
        if (fast) {
            int want[2] = {ay, by};
            for (int k = 0; k < 2; k++) {
                if (hkey[k] == want[k]) continue;
                if (hkey[1 - k] == want[k]) { memcpy(&hrow[k][x0], &hrow[1 - k][x0], (size_t)(x1 - x0) * 4); hkey[k] = want[k]; continue; }
                const u32 *r = &src[(cy + want[k]) * sw + cx];
                for (int x = x0; x < x1; x++) hrow[k][x] = lerp_px(r[ca[x]], r[cb[x]], ct[x]) | 0xFF000000u;
                hkey[k] = want[k];
            }
            if (alpha >= 256) {
                if (!ty) memcpy(&row[x0], &hrow[0][x0], (size_t)(x1 - x0) * 4);
                else for (int x = x0; x < x1; x++) row[x] = lerp_px(hrow[0][x], hrow[1][x], ty);
            } else for (int x = x0; x < x1; x++) row[x] = mix(row[x], ty ? lerp_px(hrow[0][x], hrow[1][x], ty) : hrow[0][x], alpha);
            continue;
        }
        if (srcalpha && !shaped && alpha >= 256) {
            for (int x = x0; x < x1; x++) {
                u32 c = r0[ca[x]];
                u32 a = c >> 24;
                if (!a) continue;
                if (a == 255) row[x] = c;
                else row[x] = mix(row[x], c | 0xFF000000u, (int)(a + 1));
            }
            continue;
        }
        float py = y + 0.5f - dy;
        for (int x = x0; x < x1; x++) {
            int a = alpha;
            if (shaped) {
                if (circle) {
                    float nx = (x + 0.5f - dx) / dw * 2 - 1, ny = py / dh * 2 - 1;
                    float d = sqrtf(nx * nx + ny * ny);
                    if (d > 1) continue;
                    float edge = (1 - d) * dw * 0.5f;   /* px from the rim */
                    if (edge < 1.5f) a = (int)(a * edge / 1.5f);
                } else {
                    float px = x + 0.5f - dx;
                    float qx = px < radius ? radius - px : px > dw - radius ? px - (dw - radius) : 0;
                    float qy = py < radius ? radius - py : py > dh - radius ? py - (dh - radius) : 0;
                    if (qx > 0 && qy > 0) {
                        float d = sqrtf(qx * qx + qy * qy) - radius;
                        if (d > 0.5f) continue;
                        if (d > -0.5f) a = (int)(a * (0.5f - d));
                    }
                }
            }
            u32 c;
            if (srcalpha) {
                c = r0[ca[x]];
                if (!(c >> 24)) continue;
                if (c >> 24 < 255) a = a * (int)((c >> 24) + 1) >> 8;   /* (a layer partly over the left-out backdrop: gpu2d.c) */
            } else if (nearest) c = r0[ca[x]];
            else {
                int t = ct[x];
                u32 p = lerp_px(r0[ca[x]], r0[cb[x]], t);
                c = ty ? lerp_px(p, lerp_px(r1[ca[x]], r1[cb[x]], t), ty) : p;
            }
            row[x] = a >= 256 ? (c | 0xFF000000u) : mix(row[x], c | 0xFF000000u, a);
        }
    }
}
static void blit_band(void *ctx, int k, int n) {
    const BlitJob *J = ctx;
    int h = J->y1 - J->y0;
    blit_rows(J, J->y0 + h * k / n, J->y0 + h * (k + 1) / n);
}

/* ---- the 2D filter (Settings > Display > 2D filter): the game's 2D pictures (text boxes, menus,
 * maps, the HUD) enlarged by the HD filter (texfilter_hd.c) before they are placed, so they read as
 * smooth shapes rather than big pixels. Each picture drawn so keeps its enlarged copy; a frame
 * redoes only the parts whose texels changed (a letter of a text box, an animated icon).
 * What a blit shows is set by its caller (g_blit_role): the 3D and pictures with 3D in them
 * are never filtered, and "All but HUD" keeps the field HUD as the DS's pixel art. */

int g_hd2d;   /* 0 off, 1 all 2D, 2 all but the HUD (the setting; off by default) */
int g_blit_role;

typedef struct { const u32 *src; int sw, cx, cy, cw, ch, k, style; u64 used; u32 *copy, *big, *out; u32 tfsig, ver, msig; size_t bytes; u8 otile[12 * 32]; u8 out_init, mn, mn_valid; } Hd2d;
int g_hd2d_style;   /* the 2D filter's scaler: 0 HD (texfilter_hd.c), 1 xBR 4x, 2 HQ4x (texfilter.c), 3 Crisp (texfilter_hd.c: text and line art) */
/* (room for a board's pieces: the train boards draw ~40 different crops of their art, and with 12 places every whole drawing
 * enlarged most of them again: 2026-12-21, playtest) */
#define HD2D_N 64
static Hd2d g_hd2c[HD2D_N];
static u64 g_hd2_tick;
static size_t g_hd2_bytes;
static void hd2d_free_entry(Hd2d *c) {
    if (c->bytes && g_hd2_bytes >= c->bytes) g_hd2_bytes -= c->bytes;
    else if (c->bytes) g_hd2_bytes = 0;
    free(c->copy); free(c->big); free(c->out);
    memset(c, 0, sizeof *c);
}
/* while set, the pictures drawn are the port's own art (the boards' pieces from menuart.c), which never hold the DS's
 * letters: the text font doesn't look for them there (it searched each new crop for every canvas with letters: most
 * of a board's first drawing, 0.1-0.3 s) */
int g_blit_noletters;
typedef struct { const u32 *copy; int cw, ch, k, style; u32 *big; int n; int r[256][4]; } Hd2dJob;
/* The scrolling stone relief has hundreds of colours. Almost all of it comes
 * from the HD background pack. Give the uncovered pixels (and the first frame
 * while the pack loads) a smooth base without running the line-art filter
 * over the entire moving relief. Each worker owns complete rows. */
static void frieze_band(void *ctx, int b, int n) {
    const Hd2dJob *j = ctx;
    int k = j->k, w = j->cw, h = j->ch, W = w * k;
    int frac[6];
    for (int i = 0; i < k; i++) frac[i] = (2 * i + 1 - k) * 128 / k;
    for (int y = h * b / n; y < h * (b + 1) / n; y++) {
        const u32 *row = j->copy + y * w;
        for (int v = 0; v < k; v++) {
            int dy = frac[v] < 0 ? -1 : 1;
            const u32 *other = y + dy < 0 || y + dy >= h ? row : row + dy * w;
            u32 *dst = j->big + (y * k + v) * W;
            u32 left = lerp_px(row[0], other[0], abs(frac[v])), mid = left;
            for (int x = 0; x < w; x++) {
                u32 right = x + 1 < w ? lerp_px(row[x + 1], other[x + 1], abs(frac[v])) : mid;
                for (int u = 0; u < k; u++)
                    *dst++ = lerp_px(mid, frac[u] < 0 ? left : right, abs(frac[u]));
                left = mid; mid = right;
            }
        }
    }
}
static void hd2d_band(void *ctx, int b, int n) {
    Hd2dJob *J = ctx;
    for (int i = b; i < J->n; i += n) {
        int rx = J->r[i][0], ry = J->r[i][1], rw = J->r[i][2], rh = J->r[i][3];
        if (J->style == 4) {   /* (the text font with the 2D filter off: the rest stays the DS's pixels) */
            int k = J->k, W = J->cw * k;
            for (int y = ry; y < ry + rh; y++)
                for (int x = rx; x < rx + rw; x++) {
                    u32 c = J->copy[y * J->cw + x];
                    for (int v = 0; v < k; v++) { u32 *d = &J->big[(y * k + v) * W + x * k]; for (int u = 0; u < k; u++) d[u] = c; }
                }
        } else if (J->style == 3) texcrisp_scale_rect(J->copy, J->cw, J->ch, J->k, rx, ry, rw, rh, J->big, J->cw * J->k);
        else if (J->style == 2) texhq4_scale_rect(J->copy, J->cw, J->ch, rx, ry, rw, rh, J->big, J->cw * J->k);
        else if (J->style == 1) texxbr_scale_rect(J->copy, J->cw, J->ch, J->k, rx, ry, rw, rh, J->big, J->cw * J->k);
        else texhd_scale_rect(J->copy, J->cw, J->ch, J->k, 0, rx, ry, rw, rh, J->big, J->cw * J->k);
    }
}
static u32 g_hd2d_version;   /* counts the changes to any enlarged picture (gl3d.c uploads one only when it changed) */
int g_hd2d_dy0, g_hd2d_dy1;  /* dirty output Y band [dy0, dy1) for the most recent single_hd2d update */
/* Letters on a see-through sheet (the message box): the sheet is laid over the 3D with a share per DS pixel (gl3d.c, g_wt),
 * and under a DS letter that share is whole, so the sheet painted there came out as white steps round the new letter.
 * Round the letters each pixel's share (the sheet's, where a DS letter was) goes into the enlarged picture itself, and the
 * new letters are drawn over that, whole. */
u32 *g_tf_wt; int g_tf_wtw;   /* the shares, while gl3d.c asks for the picture they go with; NULL: none */
static u8 g_share[192 * WIDE_WMAX];   /* 0: far from any letter */
static u32 share_find(int w, int h) {
    extern const u8 *g_tf_mask; const u8 *m = g_tf_mask; u32 sig = 2166136261u;
    memset(g_share, 0, (size_t)w * h);
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        if (!m[y * w + x]) continue;
        int a = x - 1, b = x; while (b < w && m[y * w + b]) b++;
        u8 l = a >= 0 ? (u8)g_tf_wt[y * w + a] : 255, r = b < w ? (u8)g_tf_wt[y * w + b] : 255, s = l < r ? l : r;
        for (int q = x; q < b; q++) if ((u8)g_tf_wt[y * w + q] == 255) for (int j = -2; j < 3; j++) for (int i = -2; i < 3; i++) {   /* (a sign's letters let the 3D through as their sheet does: those are left to its share) */
            int X = q + i, Y = y + j; if (X < 0 || Y < 0 || X >= w || Y >= h) continue;
            if (!m[Y * w + X]) g_share[Y * w + X] = (u8)g_tf_wt[Y * w + X]; else if (!i && !j) g_share[Y * w + X] = s;
        }
        x = b;
    }
    for (int i = 0; i < w * h; i++) if (g_share[i]) { sig = (sig ^ (u32)i ^ (u32)g_share[i] << 20) * 16777619u; g_tf_wt[i] = 0xFFFFFFFFu; }
    return sig;
}
static void share_put(u32 *d, int k, int w, int h) {
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        u32 s = g_share[y * w + x]; if (!s || s == 255) continue;
        for (int v = 0; v < k; v++) { u32 *o = &d[(y * k + v) * w * k + x * k]; for (int u = 0; u < k; u++) o[u] = (o[u] & 0xFFFFFF) | ((o[u] >> 24) * s + 127) / 255 << 24; }
    }
}
/* filt: the 2D filter covers this picture (else only the text font enlarges it, the DS's pixels kept: "style" 4) */
static int hd2d_get_v(const u32 **src, int *sw, int *cx, int *cy, int *cw, int *ch, int k, int filt, u32 *ver_out) {
    /* the text font: the DS's letters painted out of the picture first, the new font's drawn after */
    const TfPlaced *tp = NULL; int tn = 0;
    const u32 *src0 = *src; int sw0 = *sw, cx0 = *cx, cy0 = *cy;
    /* A brightness step changes every sprite at once. Scale the moving
     * panels as a single sheet during the fade, keeping the HD lettering.
     * The relief and the patterned board never contain text. */
    int fade = g_blit_role == R2D_FILE_FADE;
    int art = !g_game_ph && (src0 == g_job_fs_bg || src0 == g_job_fs_top);
    u32 usig = 0; int un = filt && !fade ? ui2d_prepare(*src, *sw, *cx, *cy, *cw, *ch, &usig) : 0;
    if (g_text_font && !g_blit_noletters && !art) {
        const u32 *clean;
        tn = tf_prepare(*src, *sw, *cx, *cy, *cw, *ch, &clean, &tp);
        if (tn) { *src = clean; *sw = *cw; *cx = 0; *cy = 0; }
    }
    if (!filt && !tn) return 0;
    int style = !filt ? 4 : g_hd2d_style >= 1 && g_hd2d_style <= 3 ? g_hd2d_style : 0;
    if (style == 1 || style == 2) k = 4;
    if (k > 6) k = 6;
    while (k > 2 && (size_t)*cw * *ch * k * k > (size_t)4 << 20) k--;   /* (at most 16 MB a picture) */
    if (k < 2) { *src = src0; *sw = sw0; *cx = cx0; *cy = cy0; return 0; }
    /* (cached by the picture and crop the caller gave, not by the text font's cleaned copy: that copy is shared by every
     * picture it cleans in turn, so keyed by it two pictures of one size took each other's enlargement: white pieces of the
     * message box over the item box, the box drawn in pieces (playtest videos, text font and 2D filter on)) */
    Hd2d *e = NULL, *old = &g_hd2c[0];
    for (int i = 0; i < HD2D_N; i++) {
        Hd2d *c = &g_hd2c[i];
        if (c->big && c->src == src0 && c->sw == sw0 && c->cx == cx0 && c->cy == cy0 && c->cw == *cw && c->ch == *ch && c->k == k && c->style == style) { e = c; break; }
        if (old->big && (!c->big || c->used < old->used)) old = c;   /* (a free one, else the longest unused) */
    }
    static Hd2dJob J;
    J.n = 0;
    const int T = 16;
    if (!e) {   /* a picture not seen (at this size): all of it */
        e = old; hd2d_free_entry(e);
        /* keep total 2D cache memory bounded under ~96 MiB */
        size_t need_bytes = (size_t)*cw * *ch * (1 + (size_t)k * k) * 4;
        while (g_hd2_bytes + need_bytes > (size_t)96 << 20) {
            Hd2d *vic = NULL;
            for (int i = 0; i < HD2D_N; i++) if (g_hd2c[i].big && &g_hd2c[i] != e && (!vic || g_hd2c[i].used < vic->used)) vic = &g_hd2c[i];
            if (!vic) break;
            hd2d_free_entry(vic);
        }
        *e = (Hd2d){ src0, sw0, cx0, cy0, *cw, *ch, k, style, 0, malloc((size_t)*cw * *ch * 4), malloc((size_t)*cw * *ch * k * k * 4), NULL, 0, 0, 0, 0, {0}, 0, 0, 0 };
        if (!e->copy || !e->big) { hd2d_free_entry(e); *src = src0; *sw = sw0; *cx = cx0; *cy = cy0; return 0; }
        e->bytes = need_bytes; g_hd2_bytes += need_bytes;
        for (int y = 0; y < *ch; y++) memcpy(&e->copy[y * *cw], &(*src)[(*cy + y) * *sw + *cx], (size_t)*cw * 4);
        int T2 = *cw * *ch > 256 * 32 * 32 ? 64 : 32;   /* (pieces for the worker threads) */
        for (int ty = 0; ty < *ch; ty += T2)
            for (int tx = 0; tx < *cw; tx += T2)
                if (J.n < 256) { int *r = J.r[J.n++]; r[0] = tx; r[1] = ty; r[2] = tx + T2 > *cw ? *cw - tx : T2; r[3] = ty + T2 > *ch ? *ch - ty : T2; }
    } else {   /* the changed texels, and the two around them that vote for the same pixels */
        u8 row_chg[512];
        int use_rchg = *ch <= 512;
        if (use_rchg) {
            for (int y = 0; y < *ch; y++)
                row_chg[y] = memcmp(&(*src)[(*cy + y) * *sw + *cx], &e->copy[y * *cw], (size_t)*cw * 4) != 0;
        }
        for (int ty = 0; ty < *ch; ty += T) {
            int th = ty + T > *ch ? *ch - ty : T;
            if (use_rchg) {
                int any_r = 0;
                for (int y = ty; y < ty + th; y++) if (row_chg[y]) { any_r = 1; break; }
                if (!any_r) continue;
            }
            for (int tx = 0; tx < *cw; tx += T) {
                int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1;
                int tw = tx + T > *cw ? *cw - tx : T;
                for (int y = ty; y < ty + th; y++) {
                    if (use_rchg && !row_chg[y]) continue;
                    const u32 *a = &(*src)[(*cy + y) * *sw + *cx], *b = &e->copy[y * *cw];
                    if (!memcmp(&a[tx], &b[tx], (size_t)tw * 4)) continue;
                    for (int x = tx; x < tx + tw; x++) if (a[x] != b[x]) { if (x < x0) x0 = x; if (x > x1) x1 = x; }
                    if (y < y0) y0 = y;
                    y1 = y;
                }
                if (x1 < 0) continue;
                x0 -= 2; y0 -= 2; x1 += 2; y1 += 2;
                if (x0 < 0) x0 = 0;
                if (y0 < 0) y0 = 0;
                if (x1 >= *cw) x1 = *cw - 1;
                if (y1 >= *ch) y1 = *ch - 1;
                if (J.n < 256) { int *r = J.r[J.n++]; r[0] = x0; r[1] = y0; r[2] = x1 - x0 + 1; r[3] = y1 - y0 + 1; }
                else J.n = 257;   /* (too many: the whole at once, below) */
            }
        }
        if (J.n) {
            for (int y = 0; y < *ch; y++)
                if (!use_rchg || row_chg[y]) memcpy(&e->copy[y * *cw], &(*src)[(*cy + y) * *sw + *cx], (size_t)*cw * 4);
        }
        if (J.n > 256) {
            J.n = 0;
            int T2 = *cw * *ch > 256 * 32 * 32 ? 64 : 32;
            for (int ty = 0; ty < *ch; ty += T2)
                for (int tx = 0; tx < *cw; tx += T2)
                    if (J.n < 256) { int *r = J.r[J.n++]; r[0] = tx; r[1] = ty; r[2] = tx + T2 > *cw ? *cw - tx : T2; r[3] = ty + T2 > *ch ? *ch - ty : T2; }
        }
    }
    int changed = J.n != 0;
    J.style = style;
    int dy0 = *ch * k, dy1 = 0;
    if (J.n) {
        e->ver = ++g_hd2d_version;
        for (int i = 0; i < J.n; i++) {
            int y0 = J.r[i][1] * k, y1 = (J.r[i][1] + J.r[i][3]) * k;
            if (y0 < dy0) dy0 = y0;
            if (y1 > dy1) dy1 = y1;
        }
        J.copy = e->copy; J.cw = *cw; J.ch = *ch; J.k = k; J.big = e->big;
        if (!g_game_ph && src0 == g_job_fs_top && style != 4) pool_run_n(frieze_band, &J, 12);
        else if (J.n > 1) pool_run_n(hd2d_band, &J, J.n < 16 ? J.n : 16);
        else hd2d_band(&J, 0, 1);
    }
    e->used = ++g_hd2_tick;
    if (changed) e->tfsig = 0;   /* (also when nothing is drawn over it now: the copy is out of date) */
    const u32 *pic = e->big;
    u32 msig = 0; int mn = 0;
    if (filt) {
        if (changed || !e->mn_valid) {
            e->msig = 0;
            e->mn = (u8)frame_find(e->copy, *cw, *ch, &e->msig);
            e->mn_valid = 1;
        }
        mn = e->mn; msig = e->msig;
    }
    if (changed && !(tn || un || mn)) e->out_init = 0;
    if (tn || un || mn) {   /* the HD sprites, and the new font's letters over the enlarged picture (a copy, redone when either changed) */
        u32 sig = 2166136261u ^ usig ^ msig * 31;
        int share = tn && g_tf_wt && *cw == g_tf_wtw && *cw * *ch <= (int)sizeof g_share; if (share) sig ^= share_find(*cw, *ch) * 7;
        for (int i = 0; i < tn; i++) { const u32 *w = (const u32 *)&tp[i]; for (size_t q = 0; q < sizeof tp[i] / 4; q++) sig = (sig ^ w[q]) * 16777619u; }
        if (!e->out) {
            size_t ob = (size_t)*cw * *ch * k * k * 4;
            e->out = malloc(ob); e->tfsig = 0; e->out_init = 0;
            if (e->out) { e->bytes += ob; g_hd2_bytes += ob; }
        }
        if (!sig) sig = 1;
        if (e->out && sig != e->tfsig) {
            int w = *cw, h = *ch, W = w * k;
            int tx_n = (w + 15) >> 4, ty_n = (h + 15) >> 4;
            if (!e->out_init || tx_n > 32 || ty_n > 12) {
                memcpy(e->out, e->big, (size_t)w * h * k * k * 4);
                if (tx_n <= 32 && ty_n <= 12) memset(e->otile, 1, (size_t)ty_n * 32);
                e->out_init = 1;
                dy0 = 0; dy1 = h * k;
            } else {
                /* 16x16 DS tile bitmap: restores only tiles holding 2D pixels (dilated 1 tile for
                 * outlines/text/frames), changed tiles in e->big, or tiles touched on the prior tick.
                 * Avoids copying ~85% empty 3D center even when HUD sits on both left and right edges. */
                u8 raw[12 * 32] = {0}, cur[12 * 32] = {0};
                for (int ty = 0; ty < ty_n; ty++) {
                    int ya = ty << 4, yb = ya + 16 > h ? h : ya + 16;
                    for (int tx = 0; tx < tx_n; tx++) {
                        int xa = tx << 4, xb = xa + 16 > w ? w : xa + 16, any = 0;
                        for (int y = ya; y < yb && !any; y++) {
                            const u32 *row = &e->copy[y * w];
                            int x = xa;
                            for (; x + 3 < xb; x += 4) if ((row[x] | row[x + 1] | row[x + 2] | row[x + 3]) >> 24) { any = 1; break; }
                            for (; !any && x < xb; x++) if (row[x] >> 24) { any = 1; break; }
                        }
                        if (any) raw[ty * 32 + tx] = 1;
                    }
                }
                for (int ty = 0; ty < ty_n; ty++) {
                    for (int tx = 0; tx < tx_n; tx++) {
                        if (!raw[ty * 32 + tx]) continue;
                        int y0 = ty > 0 ? ty - 1 : 0, y1 = ty + 1 < ty_n ? ty + 1 : ty_n - 1;
                        int x0 = tx > 0 ? tx - 1 : 0, x1 = tx + 1 < tx_n ? tx + 1 : tx_n - 1;
                        for (int yy = y0; yy <= y1; yy++)
                            for (int xx = x0; xx <= x1; xx++) cur[yy * 32 + xx] = 1;
                    }
                }
                for (int i = 0; i < J.n; i++) {
                    int x0 = J.r[i][0] >> 4, y0 = J.r[i][1] >> 4;
                    int x1 = (J.r[i][0] + J.r[i][2] - 1) >> 4, y1 = (J.r[i][1] + J.r[i][3] - 1) >> 4;
                    if (x1 >= tx_n) x1 = tx_n - 1;
                    if (y1 >= ty_n) y1 = ty_n - 1;
                    for (int yy = y0; yy <= y1; yy++)
                        for (int xx = x0; xx <= x1; xx++) cur[yy * 32 + xx] = 1;
                }
                for (int ty = 0; ty < ty_n; ty++) {
                    int ya = ty << 4, yb = ya + 16 > h ? h : ya + 16;
                    int tx = 0, row_dirty = 0;
                    while (tx < tx_n) {
                        while (tx < tx_n && !(cur[ty * 32 + tx] | e->otile[ty * 32 + tx])) tx++;
                        if (tx >= tx_n) break;
                        row_dirty = 1;
                        int t0 = tx;
                        while (tx < tx_n && (cur[ty * 32 + tx] | e->otile[ty * 32 + tx])) tx++;
                        int xa = t0 << 4, xb = tx << 4; if (xb > w) xb = w;
                        size_t off = (size_t)xa * k, bytes = (size_t)(xb - xa) * k * 4;
                        for (int y = ya * k; y < yb * k; y++)
                            memcpy(&e->out[(size_t)y * W + off], &e->big[(size_t)y * W + off], bytes);
                    }
                    if (row_dirty) {
                        if (ya * k < dy0) dy0 = ya * k;
                        if (yb * k > dy1) dy1 = yb * k;
                    }
                }
                memcpy(e->otile, cur, (size_t)ty_n * 32);
            }
            g_ui2d_clean = tn ? e->copy : NULL;
            if (un) ui2d_draw(e->out, k, mn ? e->copy : NULL); else if (mn) frame_draw(e->out, k, e->copy, *cw, *ch);
            if (share) share_put(e->out, k, *cw, *ch);
            if (tn) tf_draw(e->out, *cw * k, *ch * k, *cw * k, (float)k, tp, tn);
            e->tfsig = sig; e->ver = ++g_hd2d_version;
        }
        if (e->out) pic = e->out;
    }
    if (ver_out) { *ver_out = e->ver; g_hd2d_dy0 = dy0 < dy1 ? dy0 : 0; g_hd2d_dy1 = dy0 < dy1 ? dy1 : *ch * k; }
    *src = pic; *sw = *cw * k; *cx = 0; *cy = 0; *cw *= k; *ch *= k;
    return k;
}
static int hd2d_get(const u32 **src, int *sw, int *cx, int *cy, int *cw, int *ch, int k, int filt) {
    return hd2d_get_v(src, sw, cx, cy, cw, ch, k, filt, NULL);
}
/* Maps use single DS texels for contours, hatching and symbols. Recover
 * local contrast from the original chart after its HD layers are drawn.
 * Work in source coordinates, including when the quick view crops the map. */
typedef struct {
    const u32 *hd, *ds;
    u32 *dst;
    int pitch, w, h, k, left;
} Chart;
static inline int chart_luma(u32 c) {
    return (3 * ((c >> 16) & 255) + 6 * ((c >> 8) & 255) + (c & 255)) / 10;
}
static inline int chart_limit(int x, int lo, int hi) {
    return x < lo ? lo : x > hi ? hi : x;
}
static void chart_band(void *ctx, int b, int n) {
    const Chart *m = ctx;
    int w = m->w, k = m->k, pitch = m->pitch;
    for (int y = m->h*b/n; y < m->h*(b+1)/n; y++) {
        const u32 *row = m->hd + y*w;
        u32 *out = m->dst + y*w;
        memcpy(out, row, (size_t)w * sizeof *row);
        if (y < k || y >= m->h-k) continue;
        int sy = y/k, dy = 2*(y%k)+1-k;
        const u32 *p = m->ds + sy*pitch;
        const u32 *q = p + (dy < 0 ? -pitch : pitch);
        int fy = abs(dy)*128/k;
        for (int x = m->left; x < w-k; x++) {
            u32 c = row[x];
            int l = chart_luma(c);
            if (l < 56 || l > 243 || (c >> 24) != 255) continue;
            int sx = x/k, dx = 2*(x%k)+1-k, nx = sx + (dx < 0 ? -1 : 1);
            int fx = abs(dx)*128/k;
            /* Centre-aligned reconstruction, with a slightly narrower kernel
             * than bilinear so isolated ink marks survive magnification. */
            fx = fx*fx/128; int wy = fy*fy/128;
            int a = chart_luma(lerp_px(p[sx], p[nx], fx));
            int z = chart_luma(lerp_px(q[sx], q[nx], fx));
            int ref = a + ((z-a)*wy >> 8);
            int mean = (chart_luma(row[x-k]) + chart_luma(row[x+k]) +
                        chart_luma(row[x-w*k]) + chart_luma(row[x+w*k])) >> 2;
            /* Bound the correction at HD sprites and annotations. Their
             * antialiased edges need not coincide with the DS silhouette. */
            int delta = chart_limit(ref-l, -16, 16);
            int edge = chart_limit(l-mean, -24, 24);
            int shade = (delta*6 + edge*3) / 8;
            int r = (c>>16)&255, g = (c>>8)&255, blue = c&255;
            r = chart_limit(r + shade + (r-l)/8, 0, 255);
            g = chart_limit(g + shade + (g-l)/8, 0, 255);
            blue = chart_limit(blue + shade + (blue-l)/8, 0, 255);
            out[x] = 0xff000000u | (u32)r<<16 | (u32)g<<8 | (u32)blue;
        }
    }
}
static const u32 *chart_detail(const u32 *hd, const u32 *ds, int pitch,
                               int w, int h, int k, int toolbar, u32 ver) {
    static u32 *buf, last;
    static size_t cap;
    static int last_toolbar;
    if (buf && ver == last && toolbar == last_toolbar) return buf;
    size_t size = (size_t)w*h;
    if (size > cap) {
        u32 *tmp = realloc(buf, size * sizeof *buf);
        if (!tmp) return hd;
        buf = tmp; cap = size;
    }
    Chart job = {hd, ds, buf, pitch, w, h, k, (toolbar ? 30 : 1)*k};
    pool_run_n(chart_band, &job, 16);
    last = ver; last_toolbar = toolbar;
    return buf;
}
int sc_hd2d_swap_v(const u32 **src, int *sw, int *cx, int *cy, int *cw, int *ch, float dw, int filt, u32 *ver_out) {
    int k = (int)floorf(dw / *cw + 0.25f);
    if (filt && g_blit_role == R2D_MAP) {
        int pitch = *sw, toolbar = *cx == 0;
        const u32 *ds = *src + *cy*pitch + *cx;
        u32 ver = 0;
        int scale = hd2d_get_v(src, sw, cx, cy, cw, ch, 4, filt, &ver);
        if (scale) *src = chart_detail(*src, ds, pitch, *cw, *ch, scale, toolbar, ver);
        if (ver_out) *ver_out = ver;
        return scale;
    }
    if (!g_game_ph && *src == g_job_fs_top && filt) {
        k = (int)ceilf(dw / *cw);
        if (k > 4) k = 4;   /* native resolution of bg2d.pak */
    }
    return hd2d_get_v(src, sw, cx, cy, cw, ch, k < 2 ? 2 : k, filt, ver_out);
}
int sc_hd2d_swap(const u32 **src, int *sw, int *cx, int *cy, int *cw, int *ch, float dw, int filt) {
    return sc_hd2d_swap_v(src, sw, cx, cy, cw, ch, dw, filt, NULL);
}
/* gpu2d.c: the main picture's 2D (w x h, see-through where the 3D shows) enlarged k times (or
 * less: *k_out), if the 2D filter covers it (hud: it holds the field HUD); NULL if not. */
const u32 *single_hd2d(const u32 *src, int w, int h, int k, int hud, int *k_out, u32 *version) {
    int filt = g_hd2d && !g_compare_ds && !(g_hd2d == 2 && hud);
    if (!filt && !tf_active()) return NULL;
    int sw = w, cx = 0, cy = 0, cw = w, ch = h; u32 ver = 0;
    int kk = hd2d_get_v(&src, &sw, &cx, &cy, &cw, &ch, k, filt, &ver);
    if (!kk) return NULL;
    *k_out = kk; *version = ver;
    return src;
}

void sc_blit(const u32 *src, int sw, int sh, int cx, int cy, int cw, int ch,
                 float dx, float dy, float dw, float dh, int alpha, float radius, int circle, int srcalpha) {
    (void)sh;
    {   int filt = g_hd2d && !g_compare_ds && g_blit_role && !(g_hd2d == 2 && g_blit_role == R2D_HUD);
        if ((filt || (g_blit_role && !g_blit_noletters && tf_active())) && !circle && cw >= 4 && ch >= 4 && dw >= cw * (filt ? 1.15f : 1.75f) && dh >= ch * (filt ? 1.15f : 1.75f))
            sc_hd2d_swap(&src, &sw, &cx, &cy, &cw, &ch, dw, filt); }
    int x0 = (int)floorf(dx), y0 = (int)floorf(dy), x1 = (int)ceilf(dx + dw), y1 = (int)ceilf(dy + dh);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > g_cw) x1 = g_cw;
    if (y1 > g_ch) y1 = g_ch;
    if (x0 >= x1 || y0 >= y1 || cw <= 0 || ch <= 0) return;
    sc_touched(x0, y0, x1, y1);
    float sx = cw / dw, sy = ch / dh;
    int nearest = fabsf(dw / cw - roundf(dw / cw)) < 0.01f && dw >= cw;
    if (srcalpha && !nearest && !circle && radius == 0 && alpha == 256 &&
        g_hd2d && !g_compare_ds && !g_game_ph && (g_blit_role == R2D_UI || g_blit_role == R2D_FILE_FADE))
        srcalpha = 2;
    /* source columns (and bilinear weights) per canvas column, computed once */
    static int ca[4096], cb[4096], ct[4096];
    for (int x = x0; x < x1; x++) {
        if (nearest) {
            int ix = (int)((x - dx) * sx);
            ca[x] = ix < 0 ? 0 : ix >= cw ? cw - 1 : ix; cb[x] = ca[x]; ct[x] = 0;
        } else {
            float fx = (x + 0.5f - dx) * sx - 0.5f;
            int ix = (int)floorf(fx);
            ct[x] = (int)((fx - ix) * 256);
            ca[x] = ix < 0 ? 0 : ix >= cw ? cw - 1 : ix;
            cb[x] = ix + 1 >= cw ? cw - 1 : ix + 1 < 0 ? 0 : ix + 1;
        }
        if (srcalpha == 1) { if (ct[x] >= 128) ca[x] = cb[x]; ct[x] = 0; }   /* transparent texels: nearest, no colour bleeding */
    }
    BlitJob J = {src, sw, cx, cy, cw, ch, dx, dy, dw, dh, sy, radius, alpha, circle, srcalpha, nearest, x0, x1, y0, y1, ca, cb, ct};
    /* Bilinear HUD panels with rounded corners (notably the moving
     * minimap) need more work per pixel than a straight copy or fill. */
    int bands_at = g_blit_role == R2D_HUD && radius > 0 && !srcalpha && !nearest && cw > 1 ? 65536 : 150000;
    if ((long)(x1 - x0) * (y1 - y0) >= bands_at) pool_run(blit_band, &J);
    else blit_rows(&J, y0, y1);
}

void sc_fill(float dx, float dy, float dw, float dh, u32 color, int alpha, float radius) {
    int x0 = (int)floorf(dx), y0 = (int)floorf(dy);
    int x1 = (int)ceilf(dx + dw), y1 = (int)ceilf(dy + dh);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > g_cw) x1 = g_cw;
    if (y1 > g_ch) y1 = g_ch;
    if (x0 >= x1 || y0 >= y1) return;
    if ((long)(x1-x0)*(y1-y0) >= 150000) {
        sc_blit(&color, 1, 1, 0, 0, 1, 1, dx, dy, dw, dh, alpha, radius, 0, 0);
        return;
    }
    /* A constant fill needs neither sampling tables nor bilinear filtering.
     * Retain the blitter's exact coverage at the four rounded corners. */
    sc_touched(x0, y0, x1, y1);
    color |= 0xFF000000u;
    int left = x0, right = x1;
    if (radius > 0) {
        while (left < right && left + 0.5f - dx < radius) left++;
        while (right > left && right - 1 + 0.5f - dx > dw - radius) right--;
    }
    for (int y = y0; y < y1; y++) {
        float py = y + 0.5f - dy;
        float qy = py < radius ? radius - py : py > dh - radius ? py - (dh - radius) : 0;
        u32 *row = &g_canvas[y*g_cw];
        int l = x0, r = x1;
        if (radius > 0 && qy > 0) {
            l = left; r = right;
            for (int side = 0; side < 2; side++) {
                int end = side ? x1 : l;
                for (int x = side ? r : x0; x < end; x++) {
                    float px = x + 0.5f - dx;
                    float qx = px < radius ? radius - px : px - (dw - radius);
                    float d = sqrtf(qx*qx + qy*qy) - radius;
                    if (d > 0.5f) continue;
                    int a = d > -0.5f ? (int)(alpha * (0.5f - d)) : alpha;
                    row[x] = a >= 256 ? color : mix(row[x], color, a);
                }
            }
        }
        if (alpha >= 256) for (int x = l; x < r; x++) row[x] = color;
        else for (int x = l; x < r; x++) row[x] = mix(row[x], color, alpha);
    }
}

/* A soft, darkened version of a picture filling the canvas (behind menus). */

int g_backdrop_direct;   /* drawn into the canvas itself (the settings menu's own picture) */
/* the scene behind a board, out of focus and darkened: 32x24 samples spread over the
 * canvas (darkened while still small; the graphics card spreads them when it can) */
void sc_backdrop_blur(const u32 *img, int w, int h, int darken) {
    static u32 small[32 * 24];
    for (int y = 0; y < 24; y++) for (int x = 0; x < 32; x++) {
        u32 r = 0, g = 0, b = 0, n = 0;
        int x0 = x * w / 32, x1 = (x + 1) * w / 32, y0 = y * h / 24, y1 = (y + 1) * h / 24;
        for (int yy = y0; yy < y1; yy += 2) for (int xx = x0; xx < x1; xx += 2) {
            u32 c = img[yy * w + xx]; r += (c >> 16) & 0xFF; g += (c >> 8) & 0xFF; b += c & 0xFF; n++;
        }
        if (!n) n = 1;
        small[y * 32 + x] = mix(0xFF000000u | (r / n) << 16 | (g / n) << 8 | (b / n), 0xFF000000u, darken);
    }
    if (g_backdrop_direct) { sc_blit(small, 32, 24, 0, 0, 32, 24, 0, 0, (float)g_cw + 1.0f, (float)g_ch + 1.0f, 256, 0, 0, 0); return; }
    sc_main_layer(small, 32, 24, 0, 0, (float)g_cw + 1.0f, (float)g_ch + 1.0f);   /* (not a whole multiple: smooth) */
    if (sc_g_mainl_soft_ok(small)) return;
}

void sc_dim(int amount /* 0..256 darker */) {
    for (int i = 0; i < g_cw * g_ch; i++) g_canvas[i] = mix(g_canvas[i], 0xFF000000u, amount);
    sc_touched_all();
}

/* A framed panel: soft shadow, dark rim, then the picture. */
void sc_framed(const u32 *src, int sw, int sh, int cx, int cy, int cw, int ch,
                   float dx, float dy, float dw, float dh, int alpha) {
    float r = g_ch * 0.02f, b = g_ch * 0.006f;
    sc_fill(dx - b + g_ch * 0.006f, dy - b + g_ch * 0.008f, dw + 2 * b, dh + 2 * b, 0xFF000000u, alpha / 3, r + b);
    sc_fill(dx - b, dy - b, dw + 2 * b, dh + 2 * b, 0xFF2A2018u, alpha, r + b);
    sc_blit(src, sw, sh, cx, cy, cw, ch, dx, dy, dw, dh, alpha, r, 0, 0);
}

/* A focus ring that reads on any background: a dark outline around a bright core. */
void sc_outline(float x, float y, float w, float h, float t, u32 c, int a) {
    sc_fill(x - t, y - t, w + 2 * t, t, c, a, 0);
    sc_fill(x - t, y + h, w + 2 * t, t, c, a, 0);
    sc_fill(x - t, y, t, h, c, a, 0);
    sc_fill(x + w, y, t, h, c, a, 0);
}
/* An anti-aliased rounded-rectangle band: the pixels whose distance from the rounded
 * rect (x, y, w, h, corner r) is between d0 and d1 (negative: inside), the colour's
 * alpha fading over a pixel at each edge (soft > 0: over that many pixels outside,
 * a glow). */

static void rr_band(float x, float y, float w, float h, float r, float d0, float d1, float soft, u32 c, int alpha) {
    if (w <= 0 || h <= 0 || alpha <= 0) return;
    if (r > w * 0.5f) r = w * 0.5f;
    if (r > h * 0.5f) r = h * 0.5f;
    float reach = d1 + soft + 1;
    int X0 = (int)floorf(x - reach), Y0 = (int)floorf(y - reach), X1 = (int)ceilf(x + w + reach), Y1 = (int)ceilf(y + h + reach);
    if (X0 < 0) X0 = 0;
    if (Y0 < 0) Y0 = 0;
    if (X1 > g_cw) X1 = g_cw;
    if (Y1 > g_ch) Y1 = g_ch;
    if (X0 >= X1 || Y0 >= Y1) return;
    sc_touched(X0, Y0, X1, Y1);
    float cx = x + w * 0.5f, cy = y + h * 0.5f, hx = w * 0.5f - r, hy = h * 0.5f - r;
    for (int py = Y0; py < Y1; py++) {
        u32 *row = &g_canvas[py * g_cw];
        float qy = fabsf(py + 0.5f - cy) - hy;
        /* (between the corners (qy <= 0) the distance is max(qx, qy) - r, so the middle of the row, where qx <= qy, is
         * one distance: skipped or filled at one alpha without the per-pixel work. The file screen's ring round a file
         * panel was most of the screen's time: five bands over ~300,000 pixels each) */
        int m0 = X1, m1 = X1;
        {
            float half = qy <= 0 ? hx + qy : hx;   /* (|px + 0.5 - cx| <= half: d = qy - r is constant) */
            if (half > 0) {
                int a0 = (int)ceilf(cx - half - 0.5f), a1 = (int)floorf(cx + half - 0.5f) + 1;
                if (a0 < X0) a0 = X0;
                if (a1 > X1) a1 = X1;
                if (a0 < a1) {
                    float d = qy - r, a;
                    int k = 0;
                    if (d >= d0 - 0.5f) {
                        if (d <= d1) a = fminf(1.0f, d - (d0 - 0.5f)) * fminf(1.0f, d1 + 0.5f - d);
                        else if (soft > 0) { a = 1.0f - (d - d1) / soft; a = a > 0 ? a * a : 0; }
                        else { a = d1 + 0.5f - d; if (a < 0) a = 0; }
                        k = (int)(a * alpha); if (k > 256) k = 256;
                    }
                    if (k == 256) {
                        for (int px = a0; px < a1; px++) row[px] = c | 0xFF000000u;
                    } else if (k > 0) for (int px = a0; px < a1; px++) row[px] = mix(row[px], c | 0xFF000000u, k);
                    m0 = a0; m1 = a1;
                }
            }
        }
        for (int px = X0; px < X1; px++) {
            if (px == m0) { px = m1 - 1; continue; }
            float qx = fabsf(px + 0.5f - cx) - hx;
            float d = qx <= 0 && qy <= 0 ? (qx > qy ? qx : qy) - r : qx <= 0 ? qy - r : qy <= 0 ? qx - r : sqrtf(qx * qx + qy * qy) - r;   /* signed distance */
            float a;
            if (d < d0 - 0.5f) continue;
            if (d <= d1) a = fminf(1.0f, d - (d0 - 0.5f)) * fminf(1.0f, d1 + 0.5f - d);
            else if (soft > 0) { a = 1.0f - (d - d1) / soft; if (a <= 0) continue; a = a * a; }
            else { a = d1 + 0.5f - d; if (a <= 0) continue; }
            int k = (int)(a * alpha);
            if (k > 0) row[px] = mix(row[px], c | 0xFF000000u, k > 256 ? 256 : k);
        }
    }
}
/* The selection highlight: a rounded gold border with a dark edge and a soft warm glow,
 * a faint warm tint inside, and gold corner brackets that breathe outward. */
int g_ring_a = 256;   /* the ring fades with the screen it marks (the game's fades darken its own cursor too) */
#define RA(a) ((int)(a) * g_ring_a >> 8)
void sc_focus_ring(float x, float y, float w, float h, float t) {
    if (g_ring_a <= 0) return;
    float ph = (float)host_seconds() * 3.2f, br = 0.5f + 0.5f * sinf(ph);   /* 0..1, ~2 s a breath */
    float T = fmaxf(t, 1.5f);
    /* Keep the border and corner brackets cleanly inside the canvas edges. */
    float x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    float pad_edge = T * 1.4f;
    if (x0 < pad_edge) x0 = pad_edge;
    if (y0 < pad_edge) y0 = pad_edge;
    if (x1 > (float)g_cw - pad_edge) x1 = (float)g_cw - pad_edge;
    if (y1 > (float)g_ch - pad_edge) y1 = (float)g_ch - pad_edge;
    if (x1 - x0 < T * 2.0f || y1 - y0 < T * 2.0f) return;
    x = x0; y = y0; w = x1 - x0; h = y1 - y0;
    float r = fminf(fminf(w, h) * 0.22f, T * 6.0f);
    rr_band(x, y, w, h, r, -9999, -T * 0.2f, 0, 0xFFFFF2C8u, RA((int)(22 + 18 * br)));          /* the warm tint */
    rr_band(x, y, w, h, r, T * 0.9f, T * 0.9f, T * (3.0f + 2.0f * br), 0xFFFFD25Au, RA((int)(70 + 50 * br)));   /* the glow */
    rr_band(x, y, w, h, r, -T * 0.15f, T * 1.25f, 0, 0xFF3A2410u, RA(210));                      /* the dark edge */
    rr_band(x, y, w, h, r, T * 0.1f, T * 0.95f, 0, 0xFFFFDF78u, RA(256));                        /* the gold line */
    rr_band(x, y, w, h, r, T * 0.1f, T * 0.4f, 0, 0xFFFFF6D8u, RA(150));                         /* its highlight */
    /* corner brackets, just outside, breathing out and in */
    float o = T * (2.2f + 1.6f * br), L = fminf(fminf(w, h) * 0.32f, T * 9.0f), bt = T * 1.15f;
    for (int k = 0; k < 4; k++) {
        float sxn = (k & 1) ? 1.0f : -1.0f, syn = (k & 2) ? 1.0f : -1.0f;
        float cx = (k & 1) ? fminf(x + w + o, (float)g_cw - 2.0f) : fmaxf(x - o, 2.0f);
        float cy = (k & 2) ? fminf(y + h + o, (float)g_ch - 2.0f) : fmaxf(y - o, 2.0f);
        /* (cx, cy) is the bracket's outer corner: an arm along x and one along y, inward */
        float hx0 = sxn > 0 ? cx - L : cx, hy0 = syn > 0 ? cy - bt : cy;
        float vx0 = sxn > 0 ? cx - bt : cx, vy0 = syn > 0 ? cy - L : cy;
        float sh = T * 0.35f;   /* shadow, then gold */
        sc_fill(hx0 + sh, hy0 + sh, L, bt, 0xFF2A1A0Cu, RA(150), bt * 0.5f);
        sc_fill(vx0 + sh, vy0 + sh, bt, L, 0xFF2A1A0Cu, RA(150), bt * 0.5f);
        sc_fill(hx0, hy0, L, bt, 0xFFFFE08Au, RA(256), bt * 0.5f);
        sc_fill(vx0, vy0, bt, L, 0xFFFFE08Au, RA(256), bt * 0.5f);
    }
}

/* ------------------------------------------------------------- text and prompts */
/* text in the game's font: top-left at x,y, px canvas pixels per font pixel */
/* (the game's font is pixel art: where a whole number of canvas pixels per font
 * pixel is near the size asked for, it is drawn at that, from a whole pixel, so it
 * stays crisp) */
static int font_crisp(void);
float sc_snap_px(float px) { float r = floorf(px + 0.5f); return px >= 1.5f && fabsf(r - px) <= px * 0.18f && !font_crisp() ? r : px; }
/* With the 2D filter on, the port's own text is drawn crisp too: the glyph's coverage enlarged smoothly, then its edge
 * (half coverage) made sharp, about a screen pixel wide: clean curved letters at any size, as the filter's Crisp style
 * gives the game's text (texfilter_hd.c) */
static int font_crisp(void) { return g_hd2d != 0 && !g_compare_ds; }
/* a glyph's coverage at a size and a quarter-pixel position, drawn once and kept */

static GMask g_gmask[4096];
const GMask *sc_glyph_mask(u32 c, const FontGlyph *g, float px, float gx, float y) {
    int fxq = (int)((gx - floorf(gx)) * 4) & 3, fyq = (int)((y - floorf(y)) * 4) & 3;
    u32 h = (c * 2654435761u) ^ (u32)(px * 977.0f) ^ (u32)(fxq * 131 + fyq * 7919);
    GMask *e = &g_gmask[h & 4095];
    int crisp = font_crisp() && px >= 1.75f;
    if (e->set && e->c == c && e->px == px && e->fx == fxq && e->fy == fyq && e->crisp == crisp) return e;
    float ox = fxq / 4.0f, oy = fyq / 4.0f;   /* the glyph's origin inside its first pixel */
    int w = (int)ceilf(ox + g->w * px) + 1, hh = (int)ceilf(oy + g->h * px) + 1;
    u8 *m = calloc((size_t)w * hh, 1);
    if (!m) return NULL;
    for (int yy = 0; yy < hh; yy++) {
        float sy = (yy + 0.5f - oy) / px - 0.5f;
        int iy = (int)floorf(sy); float fy = sy - iy;
        for (int xx = 0; xx < w; xx++) {
            float sx = (xx + 0.5f - ox) / px - 0.5f;
            int ix = (int)floorf(sx); float fx = sx - ix;
            float v = 0;
            for (int k = 0; k < 4; k++) {
                int cx = ix + (k & 1), cy = iy + (k >> 1);
                if (cx < 0 || cy < 0 || cx >= g->w || cy >= g->h) continue;
                v += g->cov[cy * 32 + cx] * ((k & 1) ? fx : 1 - fx) * ((k >> 1) ? fy : 1 - fy);
            }
            if (crisp) {
                float wd = 0.55f / px; if (wd > 0.5f) wd = 0.5f;
                float t = (v / 255.0f - 0.5f + wd) / (2 * wd); t = t < 0 ? 0 : t > 1 ? 1 : t;
                v = t * t * (3 - 2 * t) * 255.0f;
            }
            int a = (int)(v + 0.5f);
            m[yy * w + xx] = (u8)(a > 255 ? 255 : a);
        }
    }
    free(e->m);
    *e = (GMask){c, px, (u8)fxq, (u8)fyq, 1, (u8)crisp, w, hh, m};
    return e;
}
float sc_draw_text(float x, float y, float px, const char *s, u32 color, int alpha) {
    FontGlyph g;
    s = tr(s);
    float want = px;
    px = sc_snap_px(px);
    if (px != want) { x = floorf(x + 0.5f); y = floorf(y + (14 * (want - px)) * 0.5f + 0.5f); }
    float pen = x;
    while (*s) {
        u32 c = font_next(&s);
        float adv = !g_compare_ds ? tf_ui_advance(c) : 0;
        if (adv && c == 32) { pen += adv * px; continue; }
        if (!adv && !font_glyph(c, &g)) { pen += 6 * px; continue; }
        float gx = adv ? pen : pen + g.left * px;
        if (g_text_font && c > 0x20) {   /* the text font: the new font's letter in the game font's place */
            int X0, Y0, w, h; const u8 *cv;
            if (adv ? tf_ui_letter(c, px, pen, y, &X0, &Y0, &w, &h, &cv) : tf_letter(c, g_tf_em * px, gx + g.width * px * 0.5f, y + (12.8f + g_tf_base) * px, &X0, &Y0, &w, &h, &cv)) {
                if (w > 0) sc_touched(X0, Y0, X0 + w, Y0 + h);
                for (int j = 0; j < h; j++) {
                    int yy = Y0 + j; if (yy < 0 || yy >= g_ch) continue;
                    u32 *row = g_canvas + (size_t)yy * g_cw;
                    for (int i = 0; i < w; i++) {
                        int xx = X0 + i, a0 = cv[j * w + i]; if (!a0 || xx < 0 || xx >= g_cw) continue;
                        int a = a0 * alpha / 255;
                        if (a > 0) row[xx] = mix(row[xx], color | 0xFF000000u, a > 256 ? 256 : a);
                    }
                }
                pen += (adv ? adv : g.adv) * px;
                continue;
            }
        }
        if (adv && !font_glyph(c, &g)) { pen += adv * px; continue; }
        const GMask *m = sc_glyph_mask(c, &g, px, gx, y);
        if (m) {
            int X0 = (int)floorf(gx), Y0 = (int)floorf(y);
            sc_touched(X0, Y0, X0 + m->w, Y0 + m->h);
            for (int j = 0; j < m->h; j++) {
                int yy = Y0 + j; if (yy < 0 || yy >= g_ch) continue;
                u32 *row = g_canvas + (size_t)yy * g_cw; const u8 *mr = m->m + (size_t)j * m->w;
                for (int i = 0; i < m->w; i++) {
                    int xx = X0 + i; if (!mr[i] || xx < 0 || xx >= g_cw) continue;
                    int a = mr[i] * alpha / 255;
                    if (a > 0) row[xx] = mix(row[xx], color | 0xFF000000u, a > 256 ? 256 : a);
                }
            }
        }
        pen += g.adv * px;
    }
    return pen - x;
}
float sc_text_width(const char *s, float px) {
    s = tr(s); px = sc_snap_px(px);
    if (g_compare_ds || !tf_ui_advance(32)) return font_text_width(s) * px;
    float w = 0;
    while (*s) {
        u32 c = font_next(&s); float adv = tf_ui_advance(c);
        FontGlyph g;
        w += adv ? adv : font_glyph(c, &g) ? g.adv : 6;
    }
    return w * px;
}

/* a controller button as bound (padbind.c): a face button is a coloured circle, any
 * other a dark rounded cap with its name; returns the width (drawn when draw) */
void sc_ring(float cx, float cy, float r, float t, u32 c, int a);
float sc_pad_cap(float x, float y, float h, int action, int alpha, int draw) {
    int style = dlg_pad_style(dialogue_scheme()), face = padbind_face(action);   /* 0 Xbox, 1 PlayStation, 2 Nintendo */
    const char *lab = padbind_name(action, style);
    if (face >= 0) {
        if (!draw) return h;
        static const u32 xcol[4] = {0xFF3F9B3Au, 0xFFC8392Eu, 0xFF2F6FD0u, 0xFFD9A422u};   /* A B X Y */
        static const u32 pcol[4] = {0xFF9CC2F5u, 0xFFF08A8Au, 0xFFE59AC8u, 0xFF6FD6B8u};   /* × ○ □ △ */
        u32 one[1] = {style == 1 ? 0xFF262A33u : style == 2 ? 0xFFE6E8ECu : xcol[face]};   /* Nintendo: light grey, dark letter */
        sc_blit(one, 1, 1, 0, 0, 1, 1, x, y, h, h, alpha, 0, 1, 0);
        if (style == 2) sc_ring(x + h / 2, y + h / 2, h * 0.47f, h * 0.05f, 0xFF7A808Cu, alpha);
        float px = h * 0.62f / 16.0f;
        sc_draw_text(x + (h - sc_text_width(lab, px)) * 0.5f, y + (h - 14 * px) * 0.5f - px, px, lab, style == 1 ? pcol[face] : style == 2 ? 0xFF22252Bu : 0xFFFFFFFFu, alpha);
        return h;
    }
    float px = h * 0.5f / 16.0f * 1.6f, w = sc_text_width(lab, px) + h * 0.7f;
    if (w < h) w = h;
    if (!draw) return w;
    sc_fill(x, y, w, h, 0xFF2C2F38u, alpha, h * 0.3f);
    sc_draw_text(x + (w - sc_text_width(lab, px)) * 0.5f, y + (h - 16 * px) * 0.5f + px, px, lab, 0xFFFFFFFFu, alpha);
    return w;
}
/* the action button as the player knows it: a key cap, or the pad's face button */
/* (roll: the roll button's cap instead, for a second choice in a prompt) */
float sc_button_width2(float h, int roll) {
    if (dialogue_scheme() == DLG_KBM) { float w = sc_text_width(keybind_name(roll ? KB_ROLL : KB_ACTION), h * 0.5f / 16.0f * 1.6f) + h * 0.7f; return w < h ? h : w; }
    return sc_pad_cap(0, 0, h, roll ? PB_ROLL : PB_ACTION, 0, 0);
}
float sc_button_width(float h) { return sc_button_width2(h, 0); }
void sc_draw_button2(float x, float y, float h, int alpha, int roll) {
    int sch = dialogue_scheme();
    if (sch == DLG_KBM) {
        float px = h * 0.5f / 16.0f * 1.6f, w = sc_button_width2(h, roll);
        sc_fill(x, y + h * 0.08f, w, h, 0xFF15130Fu, alpha * 3 / 4, h * 0.22f);              /* key's side */
        sc_fill(x, y, w, h * 0.92f, 0xFFEDE6D2u, alpha, h * 0.22f);
        const char *t = keybind_name(roll ? KB_ROLL : KB_ACTION);
        sc_draw_text(x + (w - sc_text_width(t, px)) * 0.5f, y + (h * 0.92f - 16 * px) * 0.5f + px, px, t, 0xFF2A241Au, alpha);
        return;
    }
    sc_pad_cap(x, y, h, roll ? PB_ROLL : PB_ACTION, alpha, 1);
}
void sc_draw_button(float x, float y, float h, int alpha) { sc_draw_button2(x, y, h, alpha, 0); }

void sc_ring(float cx, float cy, float r, float t, u32 c, int a) {
    for (int k = 0; k < 48; k++) {
        float a0 = k * 6.2831853f / 48;
        sc_fill(cx + cosf(a0) * r - t / 2, cy + sinf(a0) * r - t / 2, t, t, c, a, 0);
    }
}
