/* Text font (Settings > Display > Text font; an enhancement, off by default): the game's text drawn again in
 * another font (RocknRoll One, built in) at the picture's own resolution, where the DS draws its 12-pixel font.
 *
 * Every letter the game writes goes through NNS_G2dCharCanvasDrawChar (PH main 020296e0, ST 02008a0c; wrapped:
 * hle_canvas_draw_char), with its canvas, font, place in the canvas, colour and character; the port notes it and
 * lets the game draw it as usual. A canvas is a block of tiles (sprites or a background) the game shows somewhere
 * on a screen; where, the port finds out from the picture itself: the letter's own pixels from the game's font
 * (read from the game's memory) are looked for in the 2D picture that is being enlarged (single.c hd2d_get), the
 * place where every letter of the canvas lines up is the canvas's place. There the DS's letters are painted out
 * of the picture (filled from the pixels beside them) and, once the picture is enlarged, the new font's letters are
 * drawn at the same places, each centred on its DS letter, in its DS colour. Characters the new font hasn't got
 * (the game's own symbols) keep the DS's drawing. */
#include "rt.h"
#include "textfont.h"
#include <math.h>

#define STBTT_STATIC
#define STBTT_sqrt(x) sqrtf((float)(x))   /* (a function the program already imports: a new import would move the save states' memory, twin-notes item 111) */
#define STBTT_pow(x, y) powf((float)(x), (float)(y))
#define STB_TRUETYPE_IMPLEMENTATION
#include "../third_party/stb_truetype.h"
#include "textfont_data.inc"

int g_text_font;   /* 0 the game's (DS) font, 1 RocknRoll One */

/* ---------------------------------------------------------------- the letters the game draws */
typedef struct { u32 canvas, font; s16 x, y; u16 ch; u8 cl; u64 frame; } TfGlyph;
#define TF_MAX 1536
static TfGlyph g_gl[TF_MAX];
static int g_ngl;
static u32 g_tf_change;   /* counts changes to the list */

/* the game's font in its memory (NNSG2dFont: +0 the FINF block's data, its offsets already pointers) */
static inline int in_main(u32 a, u32 n) { return a >= 0x02000000u && a + n <= 0x02400000u; }
static inline u8 m8(u32 a) { return g_main[a & 0x3FFFFF]; }
static inline u16 m16(u32 a) { u16 v; memcpy(&v, &g_main[a & 0x3FFFFF], 2); return v; }
static inline u32 m32(u32 a) { u32 v; memcpy(&v, &g_main[a & 0x3FFFFF], 4); return v; }
typedef struct { int cw, chh, size, base, bpp; int left, gw, adv; u32 bits; } DsGlyph;
static int ds_glyph(u32 font, u16 code, DsGlyph *g) {
    if (!in_main(font, 4)) return 0;
    u32 fi = m32(font);
    if (!in_main(fi, 0x14)) return 0;
    u32 pg = m32(fi + 8), pw = m32(fi + 12), pm = m32(fi + 16);
    if (!in_main(pg, 8)) return 0;
    int idx = -1;
    for (int guard = 0; in_main(pm, 12) && guard < 64; guard++, pm = m32(pm + 8)) {
        u16 b = m16(pm), e = m16(pm + 2), meth = m16(pm + 4);
        if (code < b || code > e) continue;
        if (meth == 0) idx = m16(pm + 12) + (code - b);
        else if (meth == 1) { idx = m16(pm + 12 + 2 * (code - b)); if (idx == 0xFFFF) idx = -1; }
        else { int n = m16(pm + 12); for (int i = 0; i < n; i++) if (m16(pm + 14 + 4 * i) == code) { idx = m16(pm + 16 + 4 * i); break; } }
        if (idx >= 0) break;
    }
    if (idx < 0) return 0;
    g->cw = m8(pg); g->chh = m8(pg + 1); g->size = m16(pg + 2); g->base = (s8)m8(pg + 4); g->bpp = m8(pg + 6);
    if (g->cw <= 0 || g->cw > 32 || g->chh <= 0 || g->chh > 32 || g->bpp < 1 || g->bpp > 4) return 0;
    g->bits = pg + 8 + (u32)idx * g->size;
    g->left = 0; g->gw = g->cw; g->adv = g->cw;
    for (int guard = 0; in_main(pw, 8) && guard < 64; guard++, pw = m32(pw + 4)) {
        u16 b = m16(pw), e = m16(pw + 2);
        if (idx < b || idx > e) continue;
        u32 w = pw + 8 + 3 * (u32)(idx - b);
        g->left = (s8)m8(w); g->gw = m8(w + 1); g->adv = (s8)m8(w + 2);
        break;
    }
    return in_main(g->bits, g->size);
}
static inline int ds_px(const DsGlyph *g, int i, int j) {   /* the cell's pixel value (0 clear) */
    int bit = (j * g->cw + i) * g->bpp;
    int v = m8(g->bits + (bit >> 3));
    return (v >> (8 - g->bpp - (bit & 7))) & ((1 << g->bpp) - 1);
}

/* (Spirit Tracks: work that must run in the game's own context, called after a letter is drawn; assist_st.c sets it:
 * the shop's prices, from the game's own price function while the shopkeeper speaks) */
void (*g_tf_ctx_cb)(Cpu *c);
void hle_canvas_draw_char_orig(Cpu *c);   /* (the wrapped original by the hook's name: PH main 020296e0, ST 02008a0c) */
void hle_canvas_draw_char(Cpu *c) {
    u32 cv = c->r[0], font = c->r[1], sp = c->r[13];
    int x = (int)c->r[2], y = (int)c->r[3];
    u32 cl = rd32(sp), ch = rd32(sp + 4) & 0xFFFF;
    static int dbg = -1; if (dbg < 0) dbg = getenv("PH_TFLOG") != NULL;
    if (dbg) fprintf(stderr, "[tf] f%llu cv %08x font %08x x %d y %d cl %d ch %04x lr %08x\n", (unsigned long long)g_frames, cv, font, x, y, (int)cl, (unsigned)ch, c->r[14]);
    DsGlyph g;
    if (ch > 0x20 && ds_glyph(font, (u16)ch, &g)) {
        /* a letter drawn over others of its canvas replaces them (a new page, a menu redrawn) */
        int x0 = x + g.left, x1 = x0 + g.gw;
        int n = 0;
        for (int i = 0; i < g_ngl; i++) {
            TfGlyph *o = &g_gl[i];
            int keep = 1;
            if (o->canvas == cv && o->y < y + g.chh && y < o->y + g.chh) {
                DsGlyph og; int ox0 = o->x, ox1 = o->x + 8;
                if (ds_glyph(o->font, o->ch, &og)) { ox0 = o->x + og.left; ox1 = ox0 + og.gw; }
                if (ox0 < x1 && x0 < ox1) keep = 0;
            }
            if (keep) g_gl[n++] = *o;
        }
        g_ngl = n;
        if (g_ngl == TF_MAX) { memmove(g_gl, g_gl + TF_MAX / 4, sizeof g_gl[0] * (TF_MAX - TF_MAX / 4)); g_ngl -= TF_MAX / 4; }
        g_gl[g_ngl++] = (TfGlyph){cv, font, (s16)x, (s16)y, (u16)ch, (u8)cl, g_frames};
        g_tf_change++;
    }
    hle_canvas_draw_char_orig(c);
    if (g_tf_ctx_cb) g_tf_ctx_cb(c);
}

/* ---------------------------------------------------------------- the new font */
static stbtt_fontinfo g_tt;
static int g_tt_ok = -1;
static float g_tt_scale1;   /* stbtt scale for 1 pixel per em */
static int tt_init(void) {
    if (g_tt_ok >= 0) return g_tt_ok;
    g_tt_ok = stbtt_InitFont(&g_tt, k_tf_rocknroll, stbtt_GetFontOffsetForIndex(k_tf_rocknroll, 0)) != 0;
    if (g_tt_ok) g_tt_scale1 = stbtt_ScaleForMappingEmToPixels(&g_tt, 1.0f);
    return g_tt_ok;
}
int tf_has_char(u32 code) {
    if (!tt_init()) return 0;
    static struct { u32 code; u8 ok, has; } hc[256];
    u32 h = (code * 2654435761u) >> 24;
    if (hc[h].ok && hc[h].code == code) return hc[h].has;
    u8 v = stbtt_FindGlyphIndex(&g_tt, (int)code) != 0;
    hc[h].code = code; hc[h].has = v; hc[h].ok = 1;
    return v;
}
/* a letter's coverage at an em size, with a quarter-pixel shift (cached) */
typedef struct { u32 code; int em4, sub; int w, h, x0, y0; float ix0, ix1; u8 *cov; u64 used; } TtGlyph;
#define TT_CACHE 512
static TtGlyph g_ttc[TT_CACHE];
static struct { u32 code; int ix0, ix1; u8 ok; } g_boxc[256];
static inline void tt_code_box(u32 code, int *ix0, int *ix1) {
    u32 h = (code * 2654435761u) >> 24;
    if (g_boxc[h].ok && g_boxc[h].code == code) { *ix0 = g_boxc[h].ix0; *ix1 = g_boxc[h].ix1; return; }
    int a, b, c, d; stbtt_GetCodepointBox(&g_tt, (int)code, &a, &b, &c, &d);
    g_boxc[h].code = code; g_boxc[h].ix0 = a; g_boxc[h].ix1 = c; g_boxc[h].ok = 1;
    *ix0 = a; *ix1 = c;
}
/* The system face is local to the PC. Dialogue keeps the embedded face.
 * Cache advances in em units so measuring a menu never rasterizes a glyph. */
static stbtt_fontinfo ui_face;
static float ui_scale;
static int ui_init(void) {
    static int tried;
    if (tried) return ui_scale > 0;
    tried = 1;
#ifdef _WIN32
    const char *root = getenv("SystemRoot");
    char path[512];
    if (!root || snprintf(path, sizeof path, "%s\\Fonts\\seguisb.ttf", root) >= (int)sizeof path) return 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    u8 *bytes = n > 1024 && n < 16*1024*1024 ? malloc((size_t)n) : NULL;
    int ok = bytes && fread(bytes, 1, n, f) == (size_t)n && stbtt_InitFont(&ui_face, bytes, 0);
    fclose(f);
    if (!ok) { free(bytes); return 0; }
    ui_scale = stbtt_ScaleForMappingEmToPixels(&ui_face, 1);
#endif
    return ui_scale > 0;
}
float tf_ui_advance(u32 c) {
    static float widths[256];
    if (!g_text_font || g_game_ph || !ui_init() || c < 32 || c > 0xffff) return 0;
    if (c < 256 && widths[c]) return widths[c];
    int glyph = stbtt_FindGlyphIndex(&ui_face, c), adv;
    if (!glyph) return 0;
    stbtt_GetGlyphHMetrics(&ui_face, glyph, &adv, NULL);
    float w = adv * ui_scale * 13.6f;
    if (c < 256) widths[c] = w;
    return w;
}
static const TtGlyph *tt_glyph(u32 code, float em, int sub, int ui) {
    u32 key = code | (ui ? 0x80000000u : 0);
    const stbtt_fontinfo *face = ui ? &ui_face : &g_tt;
    int em4 = (int)lroundf(em * 4);
    u32 h0 = ((code * 2654435761u) ^ ((u32)em4 * 40503u) ^ ((u32)sub * 101u)) & (TT_CACHE - 1);
    /* 8-way set-associative probe in g_ttc[512]: O(1) hit instead of 384-entry linear scan per letter. */
    TtGlyph *old = &g_ttc[h0];
    for (int p = 0; p < 8; p++) {
        TtGlyph *t = &g_ttc[(h0 + p) & (TT_CACHE - 1)];
        if (t->cov && t->code == key && t->em4 == em4 && t->sub == sub) { t->used = g_frames; return t; }
        if (!t->cov || (old->cov && t->used < old->used)) old = t;
    }
    free(old->cov); memset(old, 0, sizeof *old);
    float s = (ui ? ui_scale : g_tt_scale1) * em4 * 0.25f;
    int x0, y0, x1, y1;
    stbtt_GetCodepointBitmapBoxSubpixel(face, (int)code, s, s, sub * 0.25f, 0, &x0, &y0, &x1, &y1);
    int w = x1 - x0, h = y1 - y0;
    if (w <= 0 || h <= 0) { w = h = 0; }
    old->cov = malloc(w * h > 0 ? (size_t)w * h : 1);
    if (old->cov && w * h > 0) stbtt_MakeCodepointBitmapSubpixel(face, old->cov, w, h, w, s, s, sub * 0.25f, 0, (int)code);
    if (!old->cov) w = h = 0;
    int ix0 = 0, ix1 = 0;   /* the letter's outline box, unshifted (centring) */
    if (ui) stbtt_GetCodepointBox(face, code, &ix0, NULL, &ix1, NULL);
    else tt_code_box(code, &ix0, &ix1);
    old->code = key; old->em4 = em4; old->sub = sub; old->w = w; old->h = h; old->x0 = x0; old->y0 = y0;
    old->ix0 = ix0 * s; old->ix1 = ix1 * s; old->used = g_frames;
    return old;
}

/* ---------------------------------------------------------------- finding the letters in a picture */
typedef struct { const u32 *pic; u32 canvas; int ox, oy, found; u64 frame, retry; u32 change; int had; u64 used; u32 hash; int tries, fresh; } Where;   /* (had: ox, oy are where it was last, also when not found now) */
static Where g_where[256];
static int match_glyph(const u32 *s, int sw, int cx, int cy, int cw, int ch, const TfGlyph *t, const DsGlyph *g, int ox, int oy, u32 *col) {
    /* 1: every full pixel of the letter in one colour, unlike most clear pixels of its cell; 0 not; -1 outside */
    int x0 = ox + t->x + g->left, y0 = oy + t->y;
    if (x0 < cx || y0 < cy || x0 + g->cw > cx + cw || y0 + g->chh > cy + ch) return -1;
    u32 c3 = 0; int n3 = 0, nclear = 0, ndiff = 0, full = (1 << g->bpp) - 1, cnt[16] = {0}, most = 0;
    /* (Spirit Tracks' credits have a font of their own whose body is another value, the highest one only a grey of its
     * edges, and not in every letter: those were left in the DS's drawing, the others came out in the grey) */
    for (int j = 0; j < g->chh; j++) for (int i = 0; i < g->cw; i++) cnt[ds_px(g, i, j)]++;
    for (int v = 1; v <= full; v++) if (!most || cnt[v] > cnt[most]) most = v;
    if (!cnt[full]) full = most;
    for (int j = 0; j < g->chh; j++)
        for (int i = 0; i < g->cw; i++) {
            if (ds_px(g, i, j) != full) continue;
            u32 p = s[(y0 + j) * sw + x0 + i];
            if (!(p >> 24)) return 0;
            if (!n3) c3 = p; else if (p != c3) return 0;
            n3++;
        }
    if (!n3) return 0;
    for (int j = 0; j < g->chh; j++)
        for (int i = 0; i < g->gw && i < g->cw; i++)
            if (!ds_px(g, i, j)) { nclear++; ndiff += s[(y0 + j) * sw + x0 + i] != c3; }
    if (nclear && ndiff * 4 < nclear * 3) return 0;
    if (nclear && most != full && cnt[most] >= 2 * n3) {   /* the body's colour, if the one found is a blend of it and what is behind */
        u32 body = 0, back = 0; int nb = 0, ok = 1;
        for (int j = 0; j < g->chh && ok; j++)
            for (int i = 0; i < g->gw && i < g->cw; i++) {
                int v = ds_px(g, i, j); u32 p = s[(y0 + j) * sw + x0 + i];
                if (!v) back = p; else if (v == most) { if (!nb++) body = p; else if (p != body) { ok = 0; break; } }
            }
        for (int sh = 0; sh < 24 && ok; sh += 8) {
            int a = (back >> sh) & 255, m = (c3 >> sh) & 255, z = (body >> sh) & 255;
            if (m < (a < z ? a : z) || m > (a < z ? z : a)) ok = 0;
        }
        if (ok && nb) c3 = body;
    }
    *col = c3;
    return 1;
}
/* the credits (single.c place_credits): a smaller font of the game's is drawn smaller (the headings), and a line is found by
 * all of its letters: headings share a word ("... PROGRAMMING"), and by its end a new one was found where the last one was */
int g_tf_fit;
/* the credits write each line over an older one's canvas: what is left of that isn't in the picture any more */
static u64 stale_before(u32 canvas) {
    u64 nw = 0; if (g_tf_fit != 1) return 0;
    for (int i = 0; i < g_ngl; i++) if (g_gl[i].canvas == canvas && g_gl[i].frame > nw) nw = g_gl[i].frame;
    return nw > 30 ? nw - 30 : 0;
}
/* The file selector overwrites the placeholder with the save name in
 * the same frame. Ignore surviving letters on either side of the name. */
static int line_start(u32 canvas) {
    if (g_tf_fit != 2) return 0;
    int first = -1;
    for (int i = g_ngl - 1; i >= 0; --i) {
        if (g_gl[i].canvas != canvas) continue;
        if (first >= 0 && g_gl[i].y == g_gl[first].y && g_gl[i].x >= g_gl[first].x) break;
        first = i;
    }
    return first < 0 ? 0 : first;
}
/* where the canvas's letters are in this picture (crop): its offset, or 0 */
static int locate(const u32 *s, int sw, int cx, int cy, int cw, int ch, u32 canvas, u32 hash, int *ox, int *oy) {
    /* the letters of this canvas, newest first, at most 24 */
    int idx[24], n = 0, start = line_start(canvas);
    u64 nw = stale_before(canvas);
    for (int i = g_ngl - 1; i >= start && n < 24; i--) if (g_gl[i].canvas == canvas && g_gl[i].frame >= nw) idx[n++] = i;
    if (!n) return 0;
    /* (only this run of letters: an earlier page of a message stays in the list, but it was cleared, so its letters are in no
     * picture; a pause of more than 40 frames before a letter, the player reading, starts a new run) */
    if (!g_tf_fit) for (int k = 1; k < n; k++) if (g_gl[idx[k - 1]].frame - g_gl[idx[k]].frame > 40) { n = k; break; }
    u32 chg = (u32)g_gl[idx[0]].frame * 64 + (u32)n;   /* (this canvas's own letters: those of another are no reason to look again) */
    int typing = g_gl[idx[0]].frame + 40 > g_frames;   /* (letters still coming) */
    Where *w = NULL, *old = &g_where[0];
    for (int i = 0; i < 256; i++) {
        if (g_where[i].pic == s && g_where[i].canvas == canvas) { w = &g_where[i]; break; }
        if (g_where[i].used < old->used) old = &g_where[i];
    }
    if (w) w->used = g_frames;
    if (w && !w->found && !w->fresh && w->change == chg && w->hash == hash) return 0;   /* (searched: neither the letters nor the picture are new since) */
    /* the place found before, if the letters still match there */
    DsGlyph g[24];
    int ng = 0;
    for (int k = 0; k < n; k++) if (ds_glyph(g_gl[idx[k]].font, g_gl[idx[k]].ch, &g[k])) ng++; else g[k].cw = 0;
    if (!ng) return 0;
    /* (a letter just written isn't in the picture yet: that it is missing says nothing about the place. Before, a message
     * being typed out kept losing its place and showed the DS's letters until a third of a second after its end) */
    #define FRESH(k) (!g_tf_fit && g_gl[idx[k]].frame + 5 > g_frames)
    if (w && w->had) {
        int good = 0, bad = 0; u32 col;
        for (int k = 0; k < n && good + bad < (g_tf_fit ? 24 : 6); k++) {
            if (!g[k].cw) continue;
            int r = match_glyph(s, sw, cx, cy, cw, ch, &g_gl[idx[k]], &g[k], w->ox, w->oy, &col);
            if (r > 0) good++; else if (r == 0 && !FRESH(k)) bad++;
        }
        if ((good && good >= bad * (g_tf_fit == 1 ? 4 : 2)) || (w->found && !good && !bad)) { w->found = 1; w->frame = g_frames; *ox = w->ox; *oy = w->oy; return 1; }
    }
    if (w && !w->found && g_frames < w->retry && w->change == chg) return 0;   /* (not here a moment ago, nothing new) */
    /* searched for: the newest letter with ink that the picture must show by now (else the newest), its first full pixel against every pixel of the picture */
    /* (not by its full stops while it has letters: three dots were "found" on any three dark specks, the rest of the message
     * outside the picture, and a message that ended in "..." kept the DS's letters) */
    int r0 = -1, i0 = 0, j0 = 0, big = 0; u8 ink[24];
    for (int k = 0; k < n; k++) {
        ink[k] = 0;
        if (g[k].cw) for (int j = 0; j < g[k].chh; j++) for (int i = 0; i < g[k].cw; i++) if (ds_px(&g[k], i, j) && ink[k] < 200) ink[k]++;
        big += ink[k] > 9;
    }
    #define SPECK(k) (big && ink[k] <= 9)
    for (int pass = 0; pass < 2 && r0 < 0; pass++) for (int k = 0; k < n && r0 < 0; k++) {
        if (!g[k].cw || (!pass && FRESH(k)) || SPECK(k)) continue;
        if (g_tf_fit && !pass && g_gl[idx[k]].ch < 128 && strchr("gjpqy,", g_gl[idx[k]].ch)) continue;   /* (their tails are cut off by the line's canvas) */
        int full = (1 << g[k].bpp) - 1;
        for (int j = 0; j < g[k].chh && r0 < 0; j++)
            for (int i = 0; i < g[k].cw; i++) if (ds_px(&g[k], i, j) == full) { r0 = k; i0 = i; j0 = j; break; }
    }
    if (r0 < 0) return 0;
    const TfGlyph *t0 = &g_gl[idx[r0]];
    /* a quick look first: some of its full pixels (all must be the first one's colour) and of its clear ones (not all of them) */
    int fo[6], co[6], nf = 0, nc = 0, full0 = (1 << g[r0].bpp) - 1, step = 0;
    for (int j = 0; j < g[r0].chh; j++) for (int i = 0; i < g[r0].gw && i < g[r0].cw; i++) {
        int v = ds_px(&g[r0], i, j), o = (j - j0) * sw + i - i0;
        if (v == full0 && o && nf < 6 && step++ % 3 == 0) fo[nf++] = o; else if (!v && nc < 6 && (i * 7 + j * 5) % 11 == 0) co[nc++] = o;
    }
    int bx0 = cx + i0, by0 = cy + j0, bx1 = cx + cw - (g[r0].cw - i0), by1 = cy + ch - (g[r0].chh - j0);
    int y0_ = by0 < cy ? cy : by0, y1_ = by1 < cy + ch ? by1 : cy + ch - 1;
    int x0_ = bx0 < cx ? cx : bx0, x1_ = bx1 < cx + cw ? bx1 : cx + cw - 1;
    for (int y = y0_; y <= y1_; y++)
        for (int x = x0_; x <= x1_; x++) {
            const u32 *q = &s[y * sw + x]; u32 c0 = *q;
            if (!(c0 >> 24)) continue;
            int k0 = 0; while (k0 < nf && q[fo[k0]] == c0) k0++;
            if (k0 < nf) continue;
            for (k0 = 0; k0 < nc && q[co[k0]] == c0;) k0++;
            if (nc && k0 == nc) continue;
            int tx = x - (t0->x + g[r0].left + i0), ty = y - (t0->y + j0);
            u32 col;
            if (match_glyph(s, sw, cx, cy, cw, ch, t0, &g[r0], tx, ty, &col) <= 0) continue;
            int good = 1, bad = 0, out = 0;
            for (int k = 0; k < n && good + bad < (g_tf_fit ? 24 : 8); k++) {
                if (k == r0 || !g[k].cw || SPECK(k)) continue;
                int r = match_glyph(s, sw, cx, cy, cw, ch, &g_gl[idx[k]], &g[k], tx, ty, &col);
                if (r > 0) good++; else if (r < 0) out++; else if (!FRESH(k)) bad++;
            }
            if (out > good) continue;
            if (bad * (g_tf_fit == 1 ? 4 : 3) > good || good < (ng < 3 ? ng : big && big < 3 ? big : 3)) continue;
            if (!w) { w = old; }
            *w = (Where){s, canvas, tx, ty, 1, g_frames, 0, chg, 1, g_frames, hash, 0, 0};
            *ox = tx; *oy = ty;
            return 1;
        }
    int tries = w && !w->found && w->change == chg && !typing ? w->tries + 1 : 0;
    if (!w) w = old;
    int had = w->pic == s && w->canvas == canvas && w->had;
    /* searched again on new letters or a changed picture: in 4 frames while the message is being written, then every 20 .. 320 */
    *w = (Where){s, canvas, had ? w->ox : 0, had ? w->oy : 0, 0, g_frames, g_frames + (typing ? 4u : 20u << (tries < 4 ? tries : 4)), chg, had, g_frames, hash, tries, typing};
    return 0;
}

/* ---------------------------------------------------------------- for single.c */
int tf_active(void) { extern int g_compare_ds; return g_text_font && !g_compare_ds && g_ngl > 0 && tt_init(); }
u32 tf_change(void) { return g_tf_change; }

/* The letters shown in a picture's crop: a copy of the crop with the DS letters painted out (pitch cw, in
 * *clean, which this keeps per picture), and the letters to draw (crop coordinates). The count, 0 if none. */
static TfPlaced g_pl[TF_MAX];
typedef struct { const u32 *pic; int cx, cy, cw, ch; u32 *buf; u8 *mask; u64 used; } Clean;
static Clean g_clean[8];
const u8 *g_tf_mask;   /* the last tf_prepare's painted-out pixels (its crop, pitch cw) */
int tf_prepare(const u32 *s, int sw, int cx, int cy, int cw, int ch, const u32 **clean, const TfPlaced **out) {
    *clean = NULL; *out = NULL;
    if (!tf_active() || cw <= 0 || ch <= 0) return 0;
    /* the canvases with letters */
    u32 cvs[16]; int ncv = 0;
    for (int i = g_ngl - 1; i >= 0 && ncv < 16; i--) {
        int k = 0; while (k < ncv && cvs[k] != g_gl[i].canvas) k++;
        if (k == ncv) cvs[ncv++] = g_gl[i].canvas;
    }
    int np = 0;
    Clean *cl = NULL;
    u32 hash = 2166136261u;   /* (the crop's pixels, for locate: a picture unchanged since a search that failed isn't searched again) */
    for (int y = cy; y < cy + ch; y++) {
        const u32 *r = &s[y * sw + cx];
        u32 h0 = 0, h1 = 0, h2 = 0, h3 = 0;
        int x = 0;
        for (; x + 3 < cw; x += 4) {
            h0 = (h0 ^ r[x]) * 16777619u + (u32)x;
            h1 = (h1 ^ r[x + 1]) * 16777619u + (u32)(x + 1);
            h2 = (h2 ^ r[x + 2]) * 16777619u + (u32)(x + 2);
            h3 = (h3 ^ r[x + 3]) * 16777619u + (u32)(x + 3);
        }
        for (; x < cw; x++) h0 = (h0 ^ r[x]) * 16777619u + (u32)x;
        hash = (hash ^ h0 ^ (h1 * 2654435761u) ^ (h2 * 40503u) ^ (h3 * 65537u)) * 16777619u;
    }
    for (int c = 0; c < ncv; c++) {
        int ox, oy;
        int lok = locate(s, sw, cx, cy, cw, ch, cvs[c], hash, &ox, &oy);
        if (!lok) {   /* a canvas not seen anywhere for half a minute since its last letter: forgotten */
            u64 newest = 0; for (int i = 0; i < g_ngl; i++) if (g_gl[i].canvas == cvs[c] && g_gl[i].frame > newest) newest = g_gl[i].frame;
            int seen = 0; for (int i = 0; i < 256; i++) if (g_where[i].canvas == cvs[c] && g_where[i].found && g_frames - g_where[i].frame < 1800) seen = 1;
            if (!seen && g_frames - newest > 1800) { int n = 0; for (int i = 0; i < g_ngl; i++) if (g_gl[i].canvas != cvs[c]) g_gl[n++] = g_gl[i]; g_ngl = n; g_tf_change++; }
        }
        { static int dbg = -1; if (dbg < 0) dbg = getenv("PH_TFLOG") != NULL;
          if (dbg && g_frames % 30 == 0) fprintf(stderr, "[tf]   canvas %08x located %d at %d,%d\n", cvs[c], lok, lok ? ox : 0, lok ? oy : 0); }
        if (!lok) continue;
        u32 line = 0; int first = np;   /* (its colour) */
        u64 nw = stale_before(cvs[c]);
        for (int i = line_start(cvs[c]); i < g_ngl && np < TF_MAX; i++) {
            const TfGlyph *t = &g_gl[i];
            if (t->canvas != cvs[c] || t->frame < nw || !tf_has_char(t->ch)) continue;
            DsGlyph g; u32 col;
            if (!ds_glyph(t->font, t->ch, &g)) continue;
            int r = match_glyph(s, sw, cx, cy, cw, ch, t, &g, ox, oy, &col);
            if (r > 0) line = col;
            else if (!r && g_tf_fit && line) col = line;   /* (a letter its neighbour lies over) */
            else continue;
            if (g_tf_fit) {   /* (two canvases may hold the same heading: once is enough) */
                int k = 0; while (k < np && !(g_pl[k].ch == t->ch && fabsf(g_pl[k].pen - (ox + t->x - cx)) < 2 && fabsf(g_pl[k].y - (oy + t->y - cy)) < 2)) k++;
                if (k < np) continue;
            }
            if (!cl) {   /* this picture's copy */
                Clean *old = &g_clean[0];
                for (int k = 0; k < 8; k++) {
                    if (g_clean[k].pic == s && g_clean[k].cx == cx && g_clean[k].cy == cy && g_clean[k].cw == cw && g_clean[k].ch == ch) { cl = &g_clean[k]; break; }   /* (by the crop's place too:
                                                                         * two crops of one picture of the same size shared a copy,
                                                                         * and the 2D filter's cache, keyed by it, mixed them) */
                    if (g_clean[k].used < old->used) old = &g_clean[k];
                }
                if (!cl) {
                    cl = old; free(cl->buf); free(cl->mask);
                    *cl = (Clean){s, cx, cy, cw, ch, malloc((size_t)cw * ch * 4), malloc((size_t)cw * ch), 0};
                    if (!cl->buf || !cl->mask) { free(cl->buf); free(cl->mask); memset(cl, 0, sizeof *cl); return 0; }
                }
                cl->used = g_frames;
                for (int y = 0; y < ch; y++) memcpy(&cl->buf[y * cw], &s[(cy + y) * sw + cx], (size_t)cw * 4);
                memset(cl->mask, 0, (size_t)cw * ch);
            }
            int x0 = ox + t->x + g.left - cx, y0 = oy + t->y - cy;
            for (int j = 0; j < g.chh; j++) for (int ii = 0; ii < g.cw; ii++) if (ds_px(&g, ii, j)) cl->mask[(y0 + j) * cw + x0 + ii] = 1;
            g_pl[np++] = (TfPlaced){(float)(ox + t->x - cx), (float)(y0), (float)g.left, (float)g.gw, (float)g.adv, (float)g.chh, (float)g.base, col, t->ch};
        }
        if (g_tf_fit) {   /* a line has one colour, its letters' most common one (a tail may be of the grey of the edges only) */
            int best = 0; for (int i = first; i < np; i++) { int k = 0; for (int q = first; q < np; q++) k += g_pl[q].col == g_pl[i].col; if (k > best) { best = k; line = g_pl[i].col; } }
            for (int i = first; i < np; i++) g_pl[i].col = line;
        }
    }
    { static int dbg = -1; if (dbg < 0) dbg = getenv("PH_TFLOG") != NULL;
      if (dbg && g_frames % 30 == 0) fprintf(stderr, "[tf] prepare f%llu pic %p %dx%d+%d+%d sw %d: %d letters noted, %d canvases, %d placed\n", (unsigned long long)g_frames, (const void *)s, cw, ch, cx, cy, sw, g_ngl, ncv, np); }
    if (!np || !cl) return 0;
    /* the DS letters painted out: each of their pixels from the nearest clear pixels beside it in its row */
    for (int y = 0; y < ch; y++) {
        u32 *row = &cl->buf[y * cw]; const u8 *m = &cl->mask[y * cw];
        for (int x = 0; x < cw; x++) {
            if (!m[x]) continue;
            int a = x - 1; while (a >= 0 && m[a]) a--;
            int b = x + 1; while (b < cw && m[b]) b++;
            int run = b - a;
            if (a < 0 && b >= cw) continue;
            if (a < 0) { for (int k = x; k < b; k++) row[k] = row[b]; x = b; continue; }
            if (b >= cw || run > 24) { for (int k = x; k < b && k < cw; k++) row[k] = row[a]; x = b; continue; }
            u32 pa = row[a], pb = row[b];
            for (int k = x; k < b; k++) {
                int f = (k - a) * 256 / run;
                u32 o = 0;
                for (int sh = 0; sh < 32; sh += 8) { int va = (pa >> sh) & 255, vb = (pb >> sh) & 255; o |= (u32)((va * (256 - f) + vb * f) >> 8) << sh; }
                row[k] = o;
            }
            x = b;
        }
    }
    *clean = cl->buf; *out = g_pl; g_tf_mask = cl->mask;
    return np;
}

/* the new font's letters drawn into an enlarged picture (k times the crop; pitch in pixels) */
float g_tf_em = 12.6f, g_tf_base = 0.0f;
void tf_draw(u32 *dst, int dw, int dh, int pitch, float k, const TfPlaced *p, int n) {
    if (!tt_init()) return;
    { static int env = -1; if (env < 0) { const char *e = getenv("PH_TFEM"); if (e) g_tf_em = (float)atof(e); e = getenv("PH_TFBASE"); if (e) g_tf_base = (float)atof(e); env = 1; } }
    for (int i = 0; i < n; i++) {
        const TfPlaced *q = &p[i];
        float em = g_tf_em * k * (g_tf_fit && q->base < 14 ? q->base / 14.0f : 1);   /* (14: the talk's font) */
        /* the DS letter's middle and baseline */
        float mx = (q->pen + q->left + q->gw * 0.5f) * k;
        float by = (q->y + q->base + g_tf_base) * k;
        int ui = g_tf_fit && tf_ui_advance(q->ch) > 0;
        if (ui) em *= 1.05f;
        float s = (ui ? ui_scale : g_tt_scale1) * em;
        int ix0 = 0, ix1 = 0;
        if (ui) stbtt_GetCodepointBox(&ui_face, q->ch, &ix0, NULL, &ix1, NULL);
        else tt_code_box(q->ch, &ix0, &ix1);
        float gx = mx - (ix0 + ix1) * 0.5f * s;   /* the pen position that centres the letter */
        int px = (int)floorf(gx); int sub = (int)((gx - px) * 4) & 3;
        const TtGlyph *t = tt_glyph(q->ch, em, sub, ui);
        if (!t->w) continue;
        int x0 = px + t->x0, y0 = (int)lroundf(by) + t->y0;
        u32 c = q->col, crgb = c & 0x00FFFFFFu, cfull = 0xFF000000u | crgb;
        int cr = (c >> 16) & 255, cg = (c >> 8) & 255, cb = c & 255;
        int j0 = y0 < 0 ? -y0 : 0, j1 = y0 + t->h > dh ? dh - y0 : t->h;
        int i0 = x0 < 0 ? -x0 : 0, i1 = x0 + t->w > dw ? dw - x0 : t->w;
        for (int j = j0; j < j1; j++) {
            const u8 *crow = &t->cov[j * t->w];
            u32 *drow = &dst[(y0 + j) * pitch + x0];
            for (int ii = i0; ii < i1; ii++) {
                int a = crow[ii]; if (!a) continue;
                if (a == 255) { drow[ii] = cfull; continue; }
                u32 o = drow[ii];
                int da = o >> 24;
                if (!da) { drow[ii] = (u32)a << 24 | crgb; continue; }
                if (da == 255) {
                    int ia = 255 - a;
                    int r = ((((o >> 16) & 255) * ia + cr * a + 128) * 257) >> 16;
                    int g = ((((o >> 8) & 255) * ia + cg * a + 128) * 257) >> 16;
                    int b = (((o & 255) * ia + cb * a + 128) * 257) >> 16;
                    drow[ii] = 0xFF000000u | (u32)r << 16 | (u32)g << 8 | (u32)b;
                    continue;
                }
                int oa = da + ((255 - da) * a + 127) / 255;
                if (!oa) continue;
                int wd = da * (255 - a) / 255;
                int r = ((((o >> 16) & 255) * wd) + cr * a + oa / 2) / oa;
                int g = ((((o >> 8) & 255) * wd) + cg * a + oa / 2) / oa;
                int b = (((o & 255) * wd) + cb * a + oa / 2) / oa;
                drow[ii] = (u32)oa << 24 | (u32)(r > 255 ? 255 : r) << 16 | (u32)(g > 255 ? 255 : g) << 8 | (u32)(b > 255 ? 255 : b);
            }
        }
    }
}
/* one letter of the new font (the port's own text): its coverage, placed with its middle at mx and its baseline at
 * by (canvas pixels), at an em size; 0 if the font hasn't got it */
int tf_letter(u32 code, float em, float mx, float by, int *x0, int *y0, int *w, int *h, const u8 **cov) {
    if (!tf_has_char(code)) return 0;
    float s = g_tt_scale1 * em;
    int ix0, ix1; tt_code_box(code, &ix0, &ix1);
    float gx = mx - (ix0 + ix1) * 0.5f * s;
    int px = (int)floorf(gx); int sub = (int)((gx - px) * 4) & 3;
    const TtGlyph *t = tt_glyph(code, em, sub, 0);
    *x0 = px + t->x0; *y0 = (int)lroundf(by) + t->y0; *w = t->w; *h = t->h; *cov = t->cov;
    return 1;
}
/* after a save state's load the letters noted belong to another moment */
void tf_reset(void) { g_ngl = 0; memset(g_where, 0, sizeof g_where); g_tf_change++; }
/* (after a state load: the place cache's frames are from a later time than the clock now, so "not found, don't look again
 * until frame N" held for minutes and old entries were never evicted; review 2026-12-21. The letters noted stay) */
void tf_state_loaded(void) { memset(g_where, 0, sizeof g_where); g_tf_change++; }

int tf_ui_letter(u32 c, float px, float x, float y, int *x0, int *y0, int *w, int *h, const u8 **cov) {
    int left = (int)floorf(x);
    const TtGlyph *t = tt_glyph(c, px * 13.6f, (int)((x-left)*4) & 3, 1);
    *x0 = left + t->x0; *y0 = (int)lroundf(y + 12.2f*px) + t->y0;
    *w = t->w; *h = t->h; *cov = t->cov;
    return t->cov != NULL;
}
