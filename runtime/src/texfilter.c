/* Texture filters for the 3D drawn on the graphics card (Settings > Display > Texture filter).
 *
 * The game's textures are small pictures (8 to 1024 texels a side, mostly 32-128) that the DS
 * draws without any smoothing. Here a texture is enlarged once, when it is first decoded, and
 * kept with the others in gl3d.c's texture cache:
 *   xBR 2x / 3x / 4x  Hyllian's xBR (level 2), written here in C from his shader (MIT licence,
 *                     notice below): edges are found by the brightness differences around each
 *                     texel and the corners are filled along the edge's direction.
 *   HQ2x / 3x / 4x    Maxim Stepin's hqx, from runtime/third_party/hqx (LGPL 2.1 or later).
 *   HD 4x / 6x        the port's own (texfilter_hd.c): areas become rounded shapes with clean
 *                     edges, as in the "remastered" looks people make for these games.
 * Both see a texel's transparency as part of its colour, so the outline of a see-through
 * texture (leaves, fences, hair) is smoothed like any other edge. Before enlarging, the
 * colour of each fully see-through texel is taken from its visible neighbours: the filters
 * blend across the outline, and the hidden colour (often black) would otherwise show as a
 * dark fringe.
 *
 * Kept outside the save states (link_order.mk): only buffers.
 *
 * ---- Hyllian's xBR-lv2, from which xbr_scale() below is written ----
 * Copyright (C) 2011-2016 Hyllian - sergiogdb@gmail.com
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of this software
 * and associated documentation files (the "Software"), to deal in the Software without
 * restriction, including without limitation the rights to use, copy, modify, merge, publish,
 * distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all copies or
 * substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING
 * BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
 * NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
 * DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "texfilter.h"

/* hqx (LGPL 2.1+): built in texfilter_hq2.c / _hq3.c / _hq4.c (one each: their macros clash) */
#include "../third_party/hqx/hqx.h"

const char *const k_tex_filter_names[TF_COUNT] = {
    "Off (as the DS)", "Smooth", "xBR 2x", "xBR 3x", "xBR 4x", "HQ2x", "HQ3x", "HQ4x", "HD 4x", "HD 6x"
};

int texfilter_scale(int mode) {
    switch (mode) {
    case TF_XBR2: case TF_HQ2: return 2;
    case TF_XBR3: case TF_HQ3: return 3;
    case TF_XBR4: case TF_HQ4: case TF_HD4: return 4;
    case TF_HD6: return 6;
    default: return 1;
    }
}

/* ---- xBR level 2 (Hyllian), per output texel ---- */
typedef struct { float r, g, b, a; } C4;
static inline C4 c4(uint32_t c) {
    const float inv = 1.0f / 255.0f;
    C4 o = { ((c >> 16) & 255) * inv, ((c >> 8) & 255) * inv, (c & 255) * inv, (c >> 24) * inv };
    return o;
}
static inline float luma32(uint32_t c) {
    return ((c >> 16) & 255) * (14.352f / 255.0f) + ((c >> 8) & 255) * (28.176f / 255.0f)
         + (c & 255) * (5.472f / 255.0f) + (c >> 24) * (48.0f / 255.0f);
}
static inline C4 mix4(C4 a, C4 b, float t) {
    C4 o = { a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t };
    return o;
}
static inline float cdf(C4 a, C4 b) { return fabsf(a.r - b.r) + fabsf(a.g - b.g) + fabsf(a.b - b.b) + fabsf(a.a - b.a); }
static inline float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
static inline float stepf(float edge, float x) { return x >= edge ? 1.0f : 0.0f; }
#define EQ_T 15.0f
static inline float df(float a, float b) { return fabsf(a - b); }
static inline float eq(float a, float b) { return df(a, b) <= EQ_T ? 1.0f : 0.0f; }
static inline float neq(float a, float b) { return 1.0f - eq(a, b); }
static inline float dif(float a, float b) { return a != b ? 1.0f : 0.0f; }

static void bleed(uint32_t *p, int w, int h);

static void xbr_rect_core(const uint32_t *src, int w, int h, int k, int rx, int ry, int rw, int rh, uint32_t *dst, int stride, int do_bleed) {
    /* Thread-safe xBR level 2 on [rx, rx+rw) x [ry, ry+rh) with a 2-texel clamped halo. */
    if (k < 2 || k > 4 || rw <= 0 || rh <= 0 || w <= 0 || h <= 0) return;
    int bx0 = rx - 2, by0 = ry - 2, bw = rw + 4, bh = rh + 4;
    size_t n = (size_t)bw * bh;
    uint32_t tile_s[4624]; float ll_s[4624];
    uint32_t *tile = n <= 4624 ? tile_s : malloc(n * sizeof *tile);
    float *ll = n <= 4624 ? ll_s : malloc(n * sizeof *ll);
    if (!tile || !ll) {
        if (tile != tile_s) free(tile);
        if (ll != ll_s) free(ll);
        return;
    }
    int any_clear = 0, any_opaque = 0;
    for (int y = 0; y < bh; y++) {
        int sy = by0 + y; if (sy < 0) sy = 0; else if (sy >= h) sy = h - 1;
        const uint32_t *srow = &src[(size_t)sy * w];
        uint32_t *trow = &tile[(size_t)y * bw];
        for (int x = 0; x < bw; x++) {
            int sx = bx0 + x; if (sx < 0) sx = 0; else if (sx >= w) sx = w - 1;
            uint32_t v = srow[sx];
            if (v >> 24) any_opaque = 1; else any_clear = 1;
            trow[x] = v;
        }
    }
    if (!any_opaque) {
        for (int y = 0; y < rh * k; y++)
            memset(&dst[(size_t)(ry * k + y) * stride + (size_t)rx * k], 0, (size_t)rw * k * 4);
        if (tile != tile_s) free(tile);
        if (ll != ll_s) free(ll);
        return;
    }
    if (do_bleed && any_clear) bleed(tile, bw, bh);
    for (size_t i = 0; i < n; i++) ll[i] = luma32(tile[i]);
    #define IX(dx, dy) ((size_t)(hy + (dy)) * bw + (hx + (dx)))
    #define L(dx, dy) ll[IX(dx, dy)]
    const float S = (float)k;
    const float delta = 1.0f / S;
    const float dl[4] = {0.5f / S, 1.0f / S, 0.5f / S, 1.0f / S};
    const float du[4] = {1.0f / S, 0.5f / S, 1.0f / S, 0.5f / S};
    const float Ao[4] = {1, -1, -1, 1}, Bo[4] = {1, 1, -1, -1}, Co[4] = {1.5f, 0.5f, -0.5f, 0.5f};
    const float Bx[4] = {0.5f, 2, -0.5f, -2}, Cx[4] = {1, 1, -0.5f, 0};
    const float By[4] = {2, 0.5f, -2, -0.5f}, Cy[4] = {2, 0, -1, 0.5f};
    float r45i[16][4], r45[16][4], r30[16][4], r60[16][4];
    for (int oy = 0; oy < k; oy++)
        for (int ox = 0; ox < k; ox++) {
            float fpx = (ox + 0.5f) / S, fpy = (oy + 0.5f) / S;
            int o = oy * k + ox;
            for (int j = 0; j < 4; j++) {
                float fx = Ao[j] * fpy + Bo[j] * fpx;
                float fx_l = Ao[j] * fpy + Bx[j] * fpx;
                float fx_u = Ao[j] * fpy + By[j] * fpx;
                r45i[o][j] = clamp01((fx + delta - Co[j] - 0.25f) / (2.0f * delta));
                r45[o][j] = clamp01((fx + delta - Co[j]) / (2.0f * delta));
                r30[o][j] = clamp01((fx_l + dl[j] - Cx[j]) / (2.0f * dl[j]));
                r60[o][j] = clamp01((fx_u + du[j] - Cy[j]) / (2.0f * du[j]));
            }
        }
    for (int y = 0; y < rh; y++) {
        int hy = y + 2;
        for (int x = 0; x < rw; x++) {
            int hx = x + 2;
            float b[4] = {L(0, -1), L(-1, 0), L(0, 1), L(1, 0)};
            float e = ll[(size_t)hy * bw + hx];
            float f[4] = {b[3], b[0], b[1], b[2]};
            float hh[4] = {b[2], b[3], b[0], b[1]};
            float irlv0[4], edri[4], edr[4], edr_l[4], edr_u[4];
            int any = 0;
            for (int j = 0; j < 4; j++) {
                irlv0[j] = dif(e, f[j]) * dif(e, hh[j]);
                edri[j] = edr[j] = edr_l[j] = edr_u[j] = 0;
                any |= irlv0[j] != 0;
            }
            const uint32_t E32 = tile[(size_t)hy * bw + hx];
            uint32_t *out0 = &dst[(size_t)(ry + y) * k * stride + (size_t)(rx + x) * k];
            if (!any) {   /* (no edge through this texel: it is only enlarged) */
                for (int oy = 0; oy < k; oy++) { uint32_t *orow = out0 + (size_t)oy * stride; for (int ox = 0; ox < k; ox++) orow[ox] = E32; }
                continue;
            }
            float c[4] = {L(1, -1), L(-1, -1), L(-1, 1), L(1, 1)};
            float d[4] = {b[1], b[2], b[3], b[0]};
            float g[4] = {c[2], c[3], c[0], c[1]};
            float ii[4] = {c[3], c[0], c[1], c[2]};
            float i4[4] = {L(2, 1), L(1, -2), L(-2, -1), L(-1, 2)};
            float i5[4] = {L(1, 2), L(2, -1), L(-1, -2), L(-2, 1)};
            float h5[4] = {L(0, 2), L(2, 0), L(0, -2), L(-2, 0)};
            float f4[4] = {h5[1], h5[2], h5[3], h5[0]};
            any = 0;
            for (int j = 0; j < 4; j++) {
                if (irlv0[j] == 0) continue;
                float irlv1 = irlv0[j] * (neq(f[j], b[j]) * neq(f[j], c[j]) + neq(hh[j], d[j]) * neq(hh[j], g[j]) +
                                          eq(e, ii[j]) * (neq(f[j], f4[j]) * neq(f[j], i4[j]) + neq(hh[j], h5[j]) * neq(hh[j], i5[j])) +
                                          eq(e, g[j]) + eq(e, c[j]));
                float irlv2l = dif(e, g[j]) * dif(d[j], g[j]);
                float irlv2u = dif(e, c[j]) * dif(b[j], c[j]);
                float wd1 = df(e, c[j]) + df(e, g[j]) + df(ii[j], h5[j]) + df(ii[j], f4[j]) + 4.0f * df(hh[j], f[j]);
                float wd2 = df(hh[j], d[j]) + df(hh[j], i5[j]) + df(f[j], i4[j]) + df(f[j], b[j]) + 4.0f * df(e, ii[j]);
                edri[j] = stepf(wd1, wd2) * irlv0[j];
                edr[j] = stepf(wd1 + 0.1f, wd2) * stepf(0.5f, irlv1);
                edr_l[j] = stepf(2.0f * df(f[j], g[j]), df(hh[j], c[j])) * irlv2l * edr[j];
                edr_u[j] = stepf(2.0f * df(hh[j], c[j]), df(f[j], g[j])) * irlv2u * edr[j];
                any |= edri[j] != 0 || edr[j] != 0;
            }
            if (!any) {
                for (int oy = 0; oy < k; oy++) { uint32_t *orow = out0 + (size_t)oy * stride; for (int ox = 0; ox < k; ox++) orow[ox] = E32; }
                continue;
            }
            const C4 E = c4(E32), B = c4(tile[IX(0, -1)]), D = c4(tile[IX(-1, 0)]), F = c4(tile[IX(1, 0)]), H = c4(tile[IX(0, 1)]);
            const C4 p0 = df(e, hh[0]) >= df(e, f[0]) ? F : H;
            const C4 p1 = df(e, hh[1]) >= df(e, f[1]) ? B : F;
            const C4 p2 = df(e, hh[2]) >= df(e, f[2]) ? D : B;
            const C4 p3 = df(e, hh[3]) >= df(e, f[3]) ? H : D;
            for (int oy = 0; oy < k; oy++) {
                uint32_t *orow = out0 + (size_t)oy * stride;
                for (int ox = 0; ox < k; ox++) {
                    int o = oy * k + ox;
                    float mx[4];
                    for (int j = 0; j < 4; j++) {
                        float fx45i = r45i[o][j] * edri[j], fx45 = r45[o][j] * edr[j];
                        float fx30 = r30[o][j] * edr_l[j], fx60 = r60[o][j] * edr_u[j];
                        float m1 = fx30 > fx60 ? fx30 : fx60, m2 = fx45 > fx45i ? fx45 : fx45i;
                        mx[j] = m1 > m2 ? m1 : m2;
                    }
                    if (mx[0] == 0.0f && mx[1] == 0.0f && mx[2] == 0.0f && mx[3] == 0.0f) { orow[ox] = E32; continue; }
                    C4 r1 = E, r2 = E;
                    if (mx[0] != 0.0f) r1 = mix4(r1, p0, mx[0]);
                    if (mx[2] != 0.0f) r1 = mix4(r1, p2, mx[2]);
                    if (mx[1] != 0.0f) r2 = mix4(r2, p1, mx[1]);
                    if (mx[3] != 0.0f) r2 = mix4(r2, p3, mx[3]);
                    C4 r = cdf(E, r2) >= cdf(E, r1) ? r2 : r1;
                    orow[ox] = ((uint32_t)(clamp01(r.a) * 255.0f + 0.5f) << 24) | ((uint32_t)(clamp01(r.r) * 255.0f + 0.5f) << 16) |
                               ((uint32_t)(clamp01(r.g) * 255.0f + 0.5f) << 8) | (uint32_t)(clamp01(r.b) * 255.0f + 0.5f);
                }
            }
        }
    }
    #undef L
    #undef IX
    if (tile != tile_s) free(tile);
    if (ll != ll_s) free(ll);
}

void texxbr_scale_rect(const uint32_t *src, int w, int h, int k, int rx, int ry, int rw, int rh, uint32_t *dst, int stride) {
    xbr_rect_core(src, w, h, k, rx, ry, rw, rh, dst, stride, 1);
}

static void xbr_scale(const uint32_t *src, int w, int h, int k, uint32_t *dst) {
    xbr_rect_core(src, w, h, k, 0, 0, w, h, dst, w * k, 0);
}

void texhq4_scale_rect(const uint32_t *src, int w, int h, int rx, int ry, int rw, int rh, uint32_t *dst, int stride) {
    if (rw <= 0 || rh <= 0 || w <= 0 || h <= 0) return;
    int bx0 = rx - 1, by0 = ry - 1, bw = rw + 2, bh = rh + 2;
    size_t n = (size_t)bw * bh, m = n * 16;
    uint32_t tile_s[1296], out_s[20736];
    uint32_t *tile = n <= 1296 ? tile_s : malloc(n * sizeof *tile);
    uint32_t *out = m <= 20736 ? out_s : malloc(m * sizeof *out);
    if (!tile || !out) {
        if (tile != tile_s) free(tile);
        if (out != out_s) free(out);
        return;
    }
    int any_clear = 0;
    for (int y = 0; y < bh; y++) {
        int sy = by0 + y; if (sy < 0) sy = 0; else if (sy >= h) sy = h - 1;
        const uint32_t *srow = &src[(size_t)sy * w];
        uint32_t *trow = &tile[(size_t)y * bw];
        for (int x = 0; x < bw; x++) {
            int sx = bx0 + x; if (sx < 0) sx = 0; else if (sx >= w) sx = w - 1;
            uint32_t v = srow[sx];
            if (!(v >> 24)) any_clear = 1;
            trow[x] = v;
        }
    }
    if (any_clear) bleed(tile, bw, bh);
    hq4x_32_rb(tile, (uint32_t)bw * 4, out, (uint32_t)bw * 16, bw, bh);
    for (int yy = 0; yy < rh * 4; yy++)
        memcpy(&dst[(size_t)(ry * 4 + yy) * stride + (size_t)rx * 4], &out[(size_t)(yy + 4) * (bw * 4) + 4], (size_t)rw * 16);
    if (tile != tile_s) free(tile);
    if (out != out_s) free(out);
}

/* see-through texels take their visible neighbours' colour (two rings out from the outline),
 * so blending across an outline doesn't pull in the hidden colour (often black) */
static void bleed(uint32_t *p, int w, int h) {
    size_t n = (size_t)w * h;
    uint8_t known_s[4624], next_s[4624];
    uint8_t *known = n <= 4624 ? known_s : malloc(n);
    uint8_t *next = n <= 4624 ? next_s : malloc(n);
    if (!known || !next) { if (known != known_s) free(known); if (next != next_s) free(next); return; }
    for (size_t i = 0; i < n; i++) known[i] = (p[i] >> 24) != 0;
    for (int pass = 0; pass < 2; pass++) {
        memcpy(next, known, n);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                if (known[y * w + x]) continue;
                int r = 0, g = 0, b = 0, cnt = 0;
                for (int dy = -1; dy <= 1; dy++)
                    for (int dx = -1; dx <= 1; dx++) {
                        int xx = x + dx, yy = y + dy;
                        if (xx < 0 || yy < 0 || xx >= w || yy >= h || !known[yy * w + xx]) continue;
                        uint32_t q = p[yy * w + xx];
                        r += (q >> 16) & 255; g += (q >> 8) & 255; b += q & 255; cnt++;
                    }
                if (!cnt) continue;
                p[y * w + x] = ((uint32_t)(r / cnt) << 16) | ((uint32_t)(g / cnt) << 8) | (uint32_t)(b / cnt);   /* (alpha stays 0) */
                next[y * w + x] = 1;
            }
        memcpy(known, next, n);
    }
    if (known != known_s) free(known);
    if (next != next_s) free(next);
}

typedef struct { uint32_t *src, *dst; size_t srccap, dstcap; uint8_t *res; size_t rescap; } TfBufs;   /* one set per thread */
static int run_into(TfBufs *B, int mode, const uint8_t *in5, int w, int h, int hard_alpha, int wrap, uint8_t **out5, int *ow, int *oh) {
    int k = texfilter_scale(mode);
    if (k < 2 || w <= 0 || h <= 0) return 0;
    if (mode == TF_HD4 || mode == TF_HD6)   /* (big textures less, to 1024 a side: the time it takes, and the card's memory) */
        while (k > 2 && (w > h ? w : h) * k > 1024) k--;
    size_t n = (size_t)w * h, m = n * k * k;
    if (n > B->srccap) { free(B->src); B->src = malloc(n * 4); B->srccap = B->src ? n : 0; if (!B->src) return 0; }
    if (m > B->dstcap) { free(B->dst); B->dst = malloc(m * 4); B->dstcap = B->dst ? m : 0; if (!B->dst) return 0; }
    uint32_t *src = B->src, *dst = B->dst;
    if (!hard_alpha) {   /* soft see-through pictures (light beams, glows, shadows, smoke): the edge
                          * finders take each step of transparency for an edge and draw streaks;
                          * such a texture is left to the smooth sampling instead (gl3d.c) */
        size_t part = 0;
        for (size_t i = 0; i < n; i++) part += in5[i * 4 + 3] > 0 && in5[i * 4 + 3] < 31;
        if (part * 4 > n) return 0;
    }
    int any_clear = 0;
    for (size_t i = 0; i < n; i++) {
        const uint8_t *q = &in5[i * 4];
        uint32_t a = q[3] >= 31 ? 255 : (uint32_t)q[3] * 255 / 31;
        if (!a) any_clear = 1;
        src[i] = (a << 24) | ((uint32_t)(q[0] * 255 / 31) << 16) | ((uint32_t)(q[1] * 255 / 31) << 8) | (uint32_t)(q[2] * 255 / 31);
    }
    if (any_clear) bleed(src, w, h);
    switch (mode) {
    case TF_HQ2: hq2x_32(src, dst, w, h); break;
    case TF_HQ3: hq3x_32(src, dst, w, h); break;
    case TF_HQ4: hq4x_32(src, dst, w, h); break;
    case TF_HD4: case TF_HD6: texhd_scale(src, w, h, k, wrap, dst); break;
    default: xbr_scale(src, w, h, k, dst); break;
    }
    if (m * 4 > B->rescap) { free(B->res); B->res = malloc(m * 4); B->rescap = B->res ? m * 4 : 0; if (!B->res) return 0; }
    uint8_t *res = B->res;
    for (size_t i = 0; i < m; i++) {
        uint32_t c = dst[i], a = c >> 24;
        uint8_t *o = &res[i * 4];
        o[0] = (uint8_t)((((c >> 16) & 255) * 31 + 127) / 255);
        o[1] = (uint8_t)((((c >> 8) & 255) * 31 + 127) / 255);
        o[2] = (uint8_t)(((c & 255) * 31 + 127) / 255);
        /* a texture the DS draws with on / off transparency stays on / off (at half way), or the
         * opaque pass would drop the blended outline; a see-through format keeps the blend */
        o[3] = hard_alpha ? (a >= 128 ? 31 : 0) : (uint8_t)((a * 31 + 127) / 255);
    }
    *out5 = res; *ow = w * k; *oh = h * k;
    return 1;
}
int texfilter_run(int mode, const uint8_t *in5, int w, int h, int hard_alpha, int wrap, uint8_t **out5, int *ow, int *oh) {
    static TfBufs B;
    return run_into(&B, mode, in5, w, h, hard_alpha, wrap, out5, ow, oh);
}

/* ---- enlarging in the background (the HD filters take 5 to 30 ms a texture; a new place
 * brings a hundred textures, which would stop the game for a second or more) ---- */
#include <pthread.h>
typedef struct { uint64_t tag; int mode, w, h, hard, wrap, ow, oh; uint8_t *in, *out; } TfJob;
#define TFQ 1024
static TfJob g_todo[TFQ], g_done[TFQ];
static int g_todo_r, g_todo_w, g_done_r, g_done_w;
static pthread_mutex_t g_tfmx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_tfcv = PTHREAD_COND_INITIALIZER;
static int g_tf_started, g_tf_busy;

static void *tf_worker(void *arg) {
    (void)arg;
    TfBufs B = {0};
    for (;;) {
        pthread_mutex_lock(&g_tfmx);
        while (g_todo_r == g_todo_w) pthread_cond_wait(&g_tfcv, &g_tfmx);
        TfJob j = g_todo[g_todo_r % TFQ]; g_todo_r++; g_tf_busy++;
        pthread_mutex_unlock(&g_tfmx);
        uint8_t *o = NULL; j.out = NULL;
        if (run_into(&B, j.mode, j.in, j.w, j.h, j.hard, j.wrap, &o, &j.ow, &j.oh)) {
            size_t sz = (size_t)j.ow * j.oh * 4;
            j.out = malloc(sz);
            if (j.out) memcpy(j.out, o, sz);
        }
        free(j.in); j.in = NULL;
        pthread_mutex_lock(&g_tfmx);
        if (g_done_w - g_done_r < TFQ) { g_done[g_done_w % TFQ] = j; __atomic_store_n(&g_done_w, g_done_w + 1, __ATOMIC_RELEASE); } else free(j.out);
        g_tf_busy--;
        pthread_mutex_unlock(&g_tfmx);
    }
    return NULL;
}
int texfilter_async(int mode, const uint8_t *in5, int w, int h, int hard_alpha, int wrap, uint64_t tag) {
    if (texfilter_scale(mode) < 2 || w <= 0 || h <= 0) return 0;
    pthread_mutex_lock(&g_tfmx);
    if (!g_tf_started) {
        int host_cpu_count(void);
        int nw = host_cpu_count() / 2; if (nw < 1) nw = 1; if (nw > 4) nw = 4;
        int ok_th = 0;
        for (int i = 0; i < nw; i++) {
            pthread_t th;
            if (pthread_create(&th, NULL, tf_worker, NULL) == 0) { pthread_detach(th); ok_th++; }
        }
        g_tf_started = ok_th > 0 ? 1 : -1;
    }
    int ok = g_tf_started == 1 && g_todo_w - g_todo_r < TFQ;
    if (ok) {
        uint8_t *in = malloc((size_t)w * h * 4);
        if (!in) ok = 0;
        else {
            memcpy(in, in5, (size_t)w * h * 4);
            TfJob j = { tag, mode, w, h, hard_alpha, wrap, 0, 0, in, NULL };
            g_todo[g_todo_w++ % TFQ] = j;
            pthread_cond_broadcast(&g_tfcv);   /* (broadcast, not signal: the program already imports it, so its import table, and the pinned memory after it, stay put) */
        }
    }
    pthread_mutex_unlock(&g_tfmx);
    return ok;
}
int texfilter_collect(uint64_t *tag, uint8_t **out5, int *ow, int *oh) {
    if (__atomic_load_n(&g_done_r, __ATOMIC_ACQUIRE) == __atomic_load_n(&g_done_w, __ATOMIC_ACQUIRE)) return 0;
    int got = 0;
    pthread_mutex_lock(&g_tfmx);
    while (g_done_r < g_done_w && !got) {
        TfJob j = g_done[g_done_r % TFQ];
        __atomic_store_n(&g_done_r, g_done_r + 1, __ATOMIC_RELEASE);
        if (!j.out) continue;   /* (not enlarged: the texture stays as it is) */
        *tag = j.tag; *out5 = j.out; *ow = j.ow; *oh = j.oh; got = 1;
    }
    pthread_mutex_unlock(&g_tfmx);
    return got;
}
int texfilter_waiting(void) {
    pthread_mutex_lock(&g_tfmx);
    int n = (g_todo_w - g_todo_r) + g_tf_busy + (g_done_w - g_done_r);
    pthread_mutex_unlock(&g_tfmx);
    return n;
}
