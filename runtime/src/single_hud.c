/* HUD overlays, minimap, shop ledger and vehicle boards. */
#include "single_internal.h"
#include "menuart.h"
#include "gamestate.h"
#include "padbind.h"
#include "keybind.h"
#include "gpu3d_poly.h"
#include "perf.h"
#include "texpack.h"
#include "bg2d.h"
#include "ui2d.h"
#include "textfont.h"
int assist_yard_list(void);
int gpu2d_obj_wide_dx(int e, int i);
enum { G_ACTION, G_SLASH, G_SPIN, G_ROLL, G_MAP, G_MINI, G_CAM, G_STICK, G_FOLD, G_ITEM, G_LB, G_PARTNER, G_MENU, G_IBAR };   /* (G_IBAR: PH's item bar button, LB / the DS A key) */
#include "hud_icons.h"

/* THE SHOP LEDGER: the pieces of the two 3D views it shows (the shopkeeper from the
 * upper one, the wares from the lower one), at the high resolution when there is
 * one; taken as each view is rendered (the two alternate). Only the piece is
 * brought back from the graphics card (gpu3d_grab), and the wares' only when their
 * pictures are to be made again. A wares pixel keeps its polygon ID in the top byte
 * (0x80 | ID; 0: nothing drawn): the game gives every ware an ID of its own, which
 * cuts it cleanly out of the counter. */
int g_ledger_on;
static int g_ledger_want_wares;
typedef struct { u32 *px; size_t cap; int w, h, S; u64 frame; } LedgerPic;
static LedgerPic g_lpic[2];
static const int k_lcrop[2][4] = {{51, 0, 154, 140}, {16, 16, 224, 148}};   /* x, y, w, h (DS pixels) */
void sc_ledger_grab(int scr) {
    if (scr == 1 && !g_ledger_want_wares) return;
    const int *cr = k_lcrop[scr];
    LedgerPic *p = &g_lpic[scr];
    size_t need = (size_t)cr[2] * cr[3] * HD_SMAX * HD_SMAX;
    if (need > p->cap) { free(p->px); p->px = malloc(need * 4); p->cap = p->px ? need : 0; }
    int S;
    if (!p->px || !gpu3d_grab(cr[0], cr[1], cr[2], cr[3], p->px, p->cap, &S)) return;
    p->w = cr[2] * S; p->h = cr[3] * S; p->S = S; p->frame = g_frames;
    if (scr == 1) g_ledger_want_wares = 0;
    { const char *d = single_env.ledgerdump; static int k;
      if (d && k < 6) { char path[300]; snprintf(path, sizeof path, "%s/grab%d_scr%d.png", d, k++, scr); int write_png(const char *p, const u32 *argb, int w, int h);
          u32 *t = malloc((size_t)p->w * p->h * 4); for (size_t i = 0; i < (size_t)p->w * p->h; i++) t[i] = p->px[i] | 0xFF000000u; write_png(path, t, p->w, p->h);
          for (size_t i = 0; i < (size_t)p->w * p->h; i++) { u32 id = p->px[i] >> 24; t[i] = 0xFF000000u | (id & 0x80 ? ((id & 63) * 37 % 256) << 16 | ((id & 63) * 91 % 256) << 8 | ((id & 63) * 53 % 256) : 0); }
          snprintf(path, sizeof path, "%s/id%d_scr%d.png", d, k - 1, scr); write_png(path, t, p->w, p->h); free(t); } }
    if (scr == 0) for (size_t i = 0, n = (size_t)p->w * p->h; i < n; i++) p->px[i] = p->px[i] ? p->px[i] | 0xFF000000u : 0xFF000000u;
    { int lg = single_env.ledgerlog;
      if (lg) fprintf(stderr, "[ledger] f%llu grab scr %d S %d\n", (unsigned long long)g_frames, scr, S); }
}

/* The bottom screen's HUD at full size with its elements at the screen edges, as in
 * the field view; a touch on one of its pixels goes to the HUD (single_touch). */
void sc_draw_hud(int touch) {
    float hs = (float)g_ch / 192.0f;
    int w = g_hudw_w;
    float width = w * hs;
    float x = (g_cw - width) * 0.5f;
    ROLE(R2D_HUD, sc_blit(g_hudw, w, 192, 0, 0, w, 192, x, 0, width, (float)g_ch, 256, 0, 0, 1));
    g_hud_place = (Placed){x, 0, hs, w, 192, touch, w > 256};
    g_hud_img = g_hudw; g_hud_ok = 1;
}

/* The "look at the top screen" icon in messages (code 01:15, a little DS with its
 * top screen lit, a 16x16 sprite with an 8x8 one over its upper half, palette 2):
 * the top screen is the map here, so it becomes the control that shows the map. */

int g_map_icon;   /* shown this frame */
int single_map_icon(void) { return g_map_icon; }
static int find_map_icon(int e, int *x, int *y, int *dx) {
    /* the 8x8 piece is the lit top screen, and it blinks: it changes tile, is gone for 10
     * frames out of every ~44, and can stay off once the page is written out; so once the
     * pair has been seen, the body alone (same place, same tile) counts for as long as it
     * stays there. Without that the D-pad / key drawn over the icon flashed off (the DS
     * icon showing through) and D-pad down went to the game instead of showing the map. */
    static int last_x = -1, last_y, last_tile, last_e;
    const u8 *oam = g_oam + e * 0x400;
    int body = -1;
    for (int i = 0; i < 128; i++) {
        u16 a0 = (u16)(oam[i * 8] | oam[i * 8 + 1] << 8), a1 = (u16)(oam[i * 8 + 2] | oam[i * 8 + 3] << 8), a2 = (u16)(oam[i * 8 + 4] | oam[i * 8 + 5] << 8);
        if ((a0 & 0x300) == 0x200 || (a0 >> 14) != 0 || (a1 >> 14) != 1 || (a2 >> 12) != 2) continue;   /* 16x16, palette 2 */
        int ox = a1 & 0x1FF, oy = a0 & 0xFF;
        if (ox >= 256 || oy >= 192) continue;
        if (ox == last_x && oy == last_y && e == last_e && (a2 & 0x3FF) == last_tile) body = i;
        for (int j = 0; j < 128; j++) {
            u16 b0 = (u16)(oam[j * 8] | oam[j * 8 + 1] << 8), b1 = (u16)(oam[j * 8 + 2] | oam[j * 8 + 3] << 8), b2 = (u16)(oam[j * 8 + 4] | oam[j * 8 + 5] << 8);
            if (j == i || (b0 & 0x300) == 0x200 || (b0 >> 14) || (b1 >> 14) || (b2 >> 12) != 2) continue;   /* 8x8, palette 2 */
            int bx = b1 & 0x1FF, by = b0 & 0xFF;
            if (bx - ox >= 1 && bx - ox <= 5 && by == oy) {
                *x = ox; *y = oy; *dx = gpu2d_obj_wide_dx(e, i);
                last_x = ox; last_y = oy; last_e = e; last_tile = a2 & 0x3FF;
                return 1;
            }
        }
    }
    if (body >= 0) { *x = last_x; *y = last_y; *dx = gpu2d_obj_wide_dx(e, body); return 1; }
    last_x = -1;   /* the icon has gone: the next one is matched whole first */
    return 0;
}
void sc_draw_map_icon(void) {
    g_map_icon = 0;
    if (!g_touch_ok) return;
    int e = gpu_a_on_top() ? 1 : 0, ix, iy, dx;
    if (!find_map_icon(e, &ix, &iy, &dx)) return;
    g_map_icon = 1;
    if (g_peek) return;   /* the map is up */
    const Placed *p = &g_touch_place;
    float s = p->s, cx = p->x + (ix + 8 + (p->wide ? dx : 0)) * s, cy = p->y + (iy + 8) * s;
    float h = 19 * s;
    if (dialogue_scheme() == DLG_KBM) {   /* the M key */
        float px = h * 0.8f / 16.0f, w = h * 1.05f;
        sc_fill(cx - w / 2, cy - h / 2 + h * 0.08f, w, h, 0xFF15130Fu, 220, h * 0.2f);
        sc_fill(cx - w / 2, cy - h / 2, w, h * 0.92f, 0xFFEDE6D2u, 256, h * 0.2f);
        sc_draw_text(cx - sc_text_width("M", px) / 2, cy - h / 2 + (h * 0.92f - 14 * px) / 2 - px, px, "M", 0xFF2A241Au, 256);
        return;
    }
    /* a D-pad with the down arm lit */
    sc_fill(cx - h / 2, cy - h / 2, h, h, 0xFF2A2420u, 240, h * 0.22f);
    float a = h * 0.14f, l = h * 0.40f;   /* arm half-width, arm length from the centre */
    sc_fill(cx - a, cy - l, 2 * a, 2 * l, 0xFFE4DCC8u, 256, 0);
    sc_fill(cx - l, cy - a, 2 * l, 2 * a, 0xFFE4DCC8u, 256, 0);
    sc_fill(cx - a, cy + a, 2 * a, l - a, 0xFFFFC23Cu, 256, 0);
    for (int i = 0; i < (int)(h * 0.16f); i++) {   /* an arrow under it */
        float hw = h * 0.2f * (1.0f - i / (h * 0.16f));
        sc_fill(cx - hw, cy + h * 0.5f + h * 0.04f + i, 2 * hw, 1, 0xFFFFC23Cu, 256, 0);
    }
}

/* the map pen (assist.c): a cursor where the pen is, a line being placed, and what
 * the buttons do, in the column beside the map */
static void legend_button(float x, float y, float h, int which) {
    /* which: 0 action, 1 slash, 2 spin, 3 roll */
    int sch = dialogue_scheme();
    if (sch == DLG_KBM) {
        const char *k[] = {keybind_name(KB_ACTION), keybind_name(KB_SLASH), keybind_name(KB_SPIN), keybind_name(KB_ROLL)};
        float px = h * 0.5f / 16.0f * 1.6f, w = sc_text_width(k[which], px) + h * 0.7f;
        if (w < h) w = h;
        sc_fill(x, y + h * 0.08f, w, h, 0xFF15130Fu, 200, h * 0.22f);
        sc_fill(x, y, w, h * 0.92f, 0xFFEDE6D2u, 256, h * 0.22f);
        sc_draw_text(x + (w - sc_text_width(k[which], px)) * 0.5f, y + (h * 0.92f - 16 * px) * 0.5f + px, px, k[which], 0xFF2A241Au, 256);
        return;
    }
    static const int act[4] = {PB_ACTION, PB_SLASH, PB_SPIN, PB_ROLL};
    sc_pad_cap(x, y, h, act[which], 256, 1);
}
static float legend_button_w(float h, int which) {
    static const int act[4] = {PB_ACTION, PB_SLASH, PB_SPIN, PB_ROLL};
    if (dialogue_scheme() != DLG_KBM) return sc_pad_cap(0, 0, h, act[which], 0, 0);
    const char *k[] = {keybind_name(KB_ACTION), keybind_name(KB_SLASH), keybind_name(KB_SPIN), keybind_name(KB_ROLL)};
    float w = sc_text_width(k[which], h * 0.5f / 16.0f * 1.6f) + h * 0.7f;
    return w < h ? h : w;
}
/* the pen's legend: a dark panel of button + what it does, its foot near the bottom edge
 * (the map's right-hand column) or the top (the drawing panels) */
static void pen_legend(float bx, float pw, const int *keys, const char *const *lab, int rows, int top) {
    float h = g_ch * 0.05f, gap = h * 0.35f, px = h * 0.6f / 16.0f;
    float ph = rows * h + (rows + 1) * gap, by = top ? g_ch * 0.04f : g_ch - ph - g_ch * 0.04f;
    sc_fill(bx, by, pw, ph, 0xFF1B1D24u, 225, h * 0.4f);
    for (int i = 0; i < rows; i++) {
        float ry = by + gap + i * (h + gap);
        legend_button(bx + gap, ry, h, keys[i]);
        float tx = gap * 2 + legend_button_w(h, keys[i]), tw = sc_text_width(lab[i], px), lp = tx + tw + gap * 0.5f > pw ? px * (pw - tx - gap * 0.5f) / tw : px;   /* (a longer language: smaller) */
        sc_draw_text(bx + tx, ry + (h - 14 * lp) * 0.5f - lp, lp, lab[i], 0xFFF6F1E4u, 256);
    }
}
static float pen_legend_w(const int *keys, const char *const *lab, int rows) {
    float h = g_ch * 0.05f, gap = h * 0.35f, px = h * 0.6f / 16.0f, w = 0;
    for (int i = 0; i < rows; i++) { float r = gap * 3 + legend_button_w(h, keys[i]) + sc_text_width(lab[i], px); if (r > w) w = r; }
    return w;
}
/* the pen cursor (the map's and the drawing panels' alike): a ring, red while drawing, and
 * the straight line's dotted preview from where it starts */
static void pen_cursor(const Placed *p, float x, float y, int drawing, int line, float lx, float ly) {
    float s = p->s, ox = p->wide ? g_screen_wide_ext : 0, X = p->x + (x + ox) * s, Y = p->y + y * s;
    if (line) {   /* dotted preview */
        float LX = p->x + (lx + ox) * s, LY = p->y + ly * s, dx = X - LX, dy = Y - LY, d = sqrtf(dx * dx + dy * dy);
        int n = (int)(d / (s * 4));
        for (int i = 0; i <= n; i++) { float t = n ? (float)i / n : 0; sc_fill(LX + dx * t - s * 0.7f, LY + dy * t - s * 0.7f, s * 1.4f, s * 1.4f, 0xFF201810u, 200, 0); }
        sc_ring(LX, LY, s * 2.5f, s * 1.0f, 0xFF201810u, 220);
    }
    sc_ring(X, Y, s * 6.0f, s * 2.2f, 0xFF201810u, 170);
    sc_ring(X, Y, s * 6.0f, s * 1.0f, drawing ? 0xFFE84A3Au : 0xFFFFF4D6u, 255);
    sc_fill(X - s * 0.8f, Y - s * 0.8f, s * 1.6f, s * 1.6f, drawing ? 0xFFE84A3Au : 0xFF201810u, 255, 0);
}
void sc_draw_pen(void) {
    float x, y, lx, ly; int drawing, line;
    int kind = g_touch_ok ? assist_pen(&x, &y, &drawing, &line, &lx, &ly) : 0;
    if (kind == 2 && !strcmp(g_ctx_name, "mark")) {   /* marking a picture: a ring with a flame-coloured heart */
        const Placed *p = &g_touch_place;
        float s = p->s, X = p->x + x * s, Y = p->y + y * s;
        float pulse = 1.0f + 0.08f * sinf((float)g_frames * 0.15f);
        sc_ring(X, Y, s * 7.0f * pulse, s * 2.0f, 0xFF201810u, 170);
        sc_ring(X, Y, s * 7.0f * pulse, s * 0.9f, 0xFFFFF4D6u, 255);
        sc_fill(X - s * 1.2f, Y - s * 1.2f, s * 2.4f, s * 2.4f, 0xFF201810u, 200, s * 1.2f);
        sc_fill(X - s * 0.7f, Y - s * 0.7f, s * 1.4f, s * 1.4f, drawing ? 0xFFFFE070u : 0xFFE84A3Au, 255, s * 0.7f);
        return;
    }
    if (kind != 1 || strcmp(g_ctx_name, "map")) return;
    const Placed *p = &g_touch_place;
    float s = p->s;
    { Placed q = *p; q.wide = 0; pen_cursor(&q, x, y, drawing, line, lx, ly); }   /* (the map is drawn without the widescreen shift) */
    /* the legend, bottom of the right-hand column */
    static const char *txt[] = {"Draw / press", "Pen / eraser", "Straight line", "Back"};
    float colx = 256 * s, colw = g_cw - colx;
    if (colw < g_ch * 0.3f) return;
    const int keys[4] = {0, 1, 2, 3};
    const char *lab[4] = {txt[0], txt[1], line ? "Draw the line" : txt[2], line ? "Cancel line" : txt[3]};
    float pw = colw - g_ch * 0.08f, need = pen_legend_w(keys, lab, 4);
    if (pw < need) pw = need < colw - g_ch * 0.02f ? need : colw - g_ch * 0.02f;
    pen_legend(colx + (colw - pw) * 0.5f, pw, keys, lab, 4, 0);
}

/* aiming an item: a reticle on the ground (or a small ring on the path's head) */
void sc_draw_aim(void) {
    float x, y; int path;
    if (!g_touch_ok || !assist_aim(&x, &y, &path)) return;
    const Placed *p = &g_touch_place;
    float s = p->s, X = p->x + (x + (p->wide ? g_screen_wide_ext : 0)) * s, Y = p->y + y * s;
    if (path) { sc_ring(X, Y, s * 4.0f, s * 1.6f, 0xFF201810u, 170); sc_ring(X, Y, s * 4.0f, s * 0.8f, 0xFFFFF4D6u, 255); return; }
    float r = s * 7.0f;
    extern int g_range, g_range_warn;
    u32 col = g_range && g_range_warn ? 0xFFE84A3Au : 0xFFFFE070u;   /* (the shooting range: a girl in the way) */
    { int assist_st_aim_locked(void); if (!g_game_ph && assist_st_aim_locked()) col = 0xFFFF8A3Au; }   /* (Spirit Tracks' train crosshair on a creature) */
    sc_ring(X, Y, r, s * 2.4f, 0xFF201810u, 150);
    sc_ring(X, Y, r, s * 1.1f, col, 255);
    for (int k = 0; k < 4; k++) {   /* four ticks pointing in */
        float dx = k == 0 ? 1.f : k == 1 ? -1.f : 0.f, dy = k == 2 ? 1.f : k == 3 ? -1.f : 0.f;
        float ax = X + dx * r * 0.45f, ay = Y + dy * r * 0.45f, w = dx ? r * 0.35f : s * 1.1f, h = dy ? r * 0.35f : s * 1.1f;
        sc_fill(ax - (dx > 0 ? 0 : dx < 0 ? w : w * 0.5f), ay - (dy > 0 ? 0 : dy < 0 ? h : h * 0.5f), w, h, col, 255, 0);
    }
    sc_fill(X - s * 0.9f, Y - s * 0.9f, s * 1.8f, s * 1.8f, col, 255, 0);
}

static struct { float x, y, w, h; u64 at; } g_minihint;   /* the corner map's Map / Hide, as last drawn (draw_field_hud) */
/* "[A] Speak" above the target, pointing down at it */
void sc_draw_rail_marks(void);
void sc_draw_prompt(void) {
    static const char *last; static int age; static float lx, ly;
    float ax, ay; const char *verb;
    if (!g_touch_ok || g_peek) { last = NULL; age = 0; return; }
    if (assist_prompt(&ax, &ay, &verb)) {
        if (verb != last && (!last || fabsf(ax - lx) + fabsf(ay - ly) > 24)) age = 0;   /* (the same thing's other verb: no new fade) */
        last = verb; lx = ax; ly = ay;
        if (age < 8) age++;
    } else {   /* gone: it fades where it was */
        if (!last || (age -= 2) <= 0) { last = NULL; age = 0; return; }
        verb = last; ax = lx; ay = ly;
    }
    int alpha = 256 * age / 8;
    const Placed *p = &g_touch_place;
    float X = p->x + (ax + (p->wide ? g_screen_wide_ext : 0)) * p->s, Y = p->y + ay * p->s;
    float h = g_ch * 0.052f, px = h * 0.62f / 16.0f, pad = h * 0.28f, bh = h * 0.78f;
    /* "Throw|Place": a second choice on the roll button ("[A] Throw  [B] Place") */
    char v1[32], v2[32] = ""; { const char *bar = strchr(verb, '|'); size_t n = bar ? (size_t)(bar - verb) : strlen(verb);
        if (n > 31) n = 31;
        memcpy(v1, verb, n); v1[n] = 0;
        if (bar) { snprintf(v2, sizeof v2, "%s", bar + 1); } }
    float tw = sc_text_width(v1, px), bw = sc_button_width(bh);
    float bw2 = v2[0] ? sc_button_width2(bh, 1) : 0, tw2 = v2[0] ? sc_text_width(v2, px) : 0;
    float w = pad + bw + pad * 1.1f + tw + pad * 1.3f, tip = h * 0.22f;
    if (v2[0]) w += pad * 0.8f + bw2 + pad * 1.1f + tw2;
    float x = X - w * 0.5f, y = Y - h - tip - h * 0.1f;
    if (x < g_ch * 0.02f) x = g_ch * 0.02f;
    if (x + w > g_cw - g_ch * 0.02f) x = g_cw - g_ch * 0.02f - w;
    if (y < g_ch * 0.11f) y = g_ch * 0.11f;   /* below the hearts row */
    if (y + h > g_ch) y = g_ch - h;
    if (g_minihint.at + 2 > g_frames && x < g_minihint.x + g_minihint.w && x + w > g_minihint.x && y < g_minihint.y + g_minihint.h && y + h + tip > g_minihint.y) {   /* beside those, not over them */
        float gap = g_ch * 0.014f;
        x = g_minihint.x < g_cw * 0.5f ? g_minihint.x + g_minihint.w + gap : g_minihint.x - gap - w;
    }
    sc_fill(x + g_ch * 0.004f, y + g_ch * 0.006f, w, h, 0xFF000000u, alpha / 4, h * 0.5f);   /* shadow */
    sc_fill(x, y, w, h, 0xFF1B1D24u, alpha * 238 / 256, h * 0.5f);
    for (int i = 0; i < (int)tip; i++) {   /* the pointer under the pill */
        float hw = tip * (1.0f - (float)i / tip);
        float cx = fminf(fmaxf(X, x + h * 0.5f), x + w - h * 0.5f);
        sc_fill(cx - hw, y + h + i, 2 * hw, 1, 0xFF1B1D24u, alpha * 238 / 256, 0);
    }
    sc_draw_button(x + pad, y + (h - bh) * 0.5f, bh, alpha);
    sc_draw_text(x + pad + bw + pad * 1.1f, y + (h - 14 * px) * 0.5f - px, px, v1, 0xFFF6F1E4u, alpha);
    if (v2[0]) {
        float x2 = x + pad + bw + pad * 1.1f + tw + pad * 0.8f;
        sc_draw_button2(x2 + pad * 0.5f, y + (h - bh) * 0.5f, bh, alpha, 1);
        sc_draw_text(x2 + pad * 0.5f + bw2 + pad * 1.1f, y + (h - 14 * px) * 0.5f - px, px, v2, 0xFFF6F1E4u, alpha);
    }
}

/* the map without its parchment margin and labels */

/* the corner map's size (Settings > Display > Corner map size): its height as a share of the
 * picture's height. Normal (2) is the size it always had. */
int g_mini_size = 2;
static const float k_mini_h[5] = {0.22f, 0.28f, 0.34f, 0.42f, 0.50f};
static const char *const k_mini_names[5] = {"Smallest", "Small", "Normal", "Large", "Largest"};
float sc_mini_h(void) { int i = g_mini_size < 0 ? 0 : g_mini_size > 4 ? 4 : g_mini_size; return g_ch * k_mini_h[i]; }
const char *single_minimap_size_name(int i) { return k_mini_names[i < 0 ? 0 : i > 4 ? 4 : i]; }
/* the map as the corner map last showed it (the settings menu previews the size with it
 * when the picture behind the menu has no corner map: a cutscene, a menu bar) */
u32 g_mini_copy[244 * 170]; int g_mini_copy_ok, g_mini_drawn;
/* the corner map's top: under the item icon on land; at sea the top-right corner is
 * free and the ship's Stop / Go panel stands at the right edge below, so it goes up */
float sc_mini_top(void) { return g_ch * (sc_course_is("sea") ? 0.035f : 0.185f); }
/* the corner map's left edge: the top-right corner, except in Spirit Tracks' train scenes,
 * where the gear lever and whistle cord own the right edge: there it sits on the left,
 * under the hearts */
float sc_mini_x(float w) {
    int assist_st_left_handed(void);
    float x = g_cw - w - g_ch * 0.025f;
    if (!g_game_ph && gs_is_train()) return assist_st_left_handed() ? x : g_ch * 0.025f;   /* (a left-handed save: the lever is on the left) */
    /* at sea the ship's Go / Stop panel stands at the right edge from 45% of the height down
     * (about 40 DS pixels wide): a corner map tall enough to reach it moves left of it */
    if (g_game_ph && sc_course_is("sea") && sc_mini_top() + sc_mini_h() > g_ch * 0.44f) x -= g_ch * 0.21f;
    return x;
}
/* Spirit Tracks: a line that points at the top screen ("Look, my dear. The closest one is here...": the DS shows the
 * realm's map up there, an arrow and a blinking ring on the place). The single picture has no top screen, so while such a
 * line is up the top screen is shown in a frame of its own at the top right, live (the arrow and the ring move), and
 * stays while the top screen keeps that picture (the next lines are about it too), until it changes (back to the floor's
 * map) or play goes on. Playtest 2026-12-19. */
void sc_top_look(const u32 *top, int alpha, int cine) {
    int assist_st_top_look_msg(void);
    /* (what the top screen shows in ordinary play (outside the letterboxed talk: the floor's map) is remembered; such a
     * line opens the frame whenever the top screen shows something else, whether the game put it up before the line
     * (Anjean's "South of the Forest Temple ...": the map came with the line before) or just after it ("Look, my dear":
     * looked up a moment before); it closes when the top screen is back to the ordinary picture) */
    static int on, done; static float fade; static u8 base[32 * 24], snap[32 * 24]; static int have_base;
    u8 cur[32 * 24];
    for (int y = 0; y < 24; y++) for (int x = 0; x < 32; x++) {
        u32 c = top[(y * 8 + 4) * 256 + x * 8 + 4];
        cur[y * 32 + x] = (u8)((((c >> 16) & 255) * 2 + ((c >> 8) & 255) * 3 + (c & 255)) / 6);
    }
    int game_ui_mode(void);
    if (!cine) { memcpy(base, cur, sizeof base); have_base = 1; on = done = 0; }
    int db = 0, ds = 0;
    for (int i = 0; i < 32 * 24; i++) { db += abs((int)cur[i] - (int)base[i]); ds += abs((int)cur[i] - (int)snap[i]); }
    db /= 32 * 24; ds /= 32 * 24;
    int msg = cine && have_base && assist_st_top_look_msg() && game_ui_mode() == 1;
    if (!msg) done = 0;
    if (msg && !on && !done && db > 24) { on = 1; memcpy(snap, cur, sizeof snap); }
    else if (on && ds > 24) {
        if (db <= 24) { on = 0; done = msg; }   /* (the ordinary picture again) */
        else memcpy(snap, cur, sizeof snap);      /* (another special picture: shown too) */
    }
    if (on && game_ui_mode() != 1) on = 0;
    if (on && ds <= 24 && ds > 2) { for (int i = 0; i < 32 * 24; i++) snap[i] = (u8)((snap[i] * 7 + cur[i]) / 8); }   /* (the arrow and ring move: follow slowly) */
    if (single_env.toplook) on = 1;
    fade += ((on ? 1.0f : 0.0f) - fade) * 0.2f;
    if (fade < 0.02f) return;
    int a = (int)(alpha * fade);
    float h = g_ch * 0.50f, w = h * 256 / 192, m = g_ch * 0.03f;
    float x = g_cw - w - m * 2, y = g_ch * 0.07f;
    sc_fill(x - m * 0.5f + 4, y - m * 0.5f + 6, w + m, h + m, 0xFF000000u, a * 90 / 256, m);
    static u32 held[256 * 192];   /* (while it fades out: the last picture it showed, not the ordinary one come back) */
    if (on) memcpy(held, top, sizeof held);
    sc_framed(on ? top : held, 256, 192, 0, 0, 256, 192, x, y, w, h, a);
}
typedef struct {
    const u32 *px;
    int w, h, stride, alpha, smooth, on, dy0, dy1, framed, role;
    u32 ver;
    float x, y, dw, dh, r, b, shx, shy;
    const u32 *src; int sw, cx, cy, cw, ch;
    u32 rim_col, sh_col; int sh_alpha; float outer_rad;
} MiniLayer;
static MiniLayer g_minil;
void sc_mini_reset(void) { g_minil.on = 0; }
void sc_mini_flatten(void) {
    if (!g_minil.on) return;
    if (g_minil.framed == 2) {
        float f = g_minil.b, r = g_minil.outer_rad;
        sc_fill(g_minil.x - f + g_minil.shx, g_minil.y - f + g_minil.shy, g_minil.dw + 2 * f, g_minil.dh + 2 * f, 0xFF000000u | g_minil.sh_col, g_minil.sh_alpha, r);
        sc_fill(g_minil.x - f, g_minil.y - f, g_minil.dw + 2 * f, g_minil.dh + 2 * f, 0xFF000000u | g_minil.rim_col, g_minil.alpha, r);
        ROLE(g_minil.role, sc_blit(g_minil.src, g_minil.sw, 192, g_minil.cx, g_minil.cy, g_minil.cw, g_minil.ch,
                                   g_minil.x, g_minil.y, g_minil.dw, g_minil.dh, g_minil.alpha, 0, 0, 0));
    } else if (g_minil.framed)
        ROLE(g_minil.role, sc_framed(g_minil.src, g_minil.sw, 192, g_minil.cx, g_minil.cy, g_minil.cw, g_minil.ch,
                                     g_minil.x, g_minil.y, g_minil.dw, g_minil.dh, g_minil.alpha));
    else
        ROLE(g_minil.role, sc_blit(g_minil.src, g_minil.sw, 192, g_minil.cx, g_minil.cy, g_minil.cw, g_minil.ch,
                                   g_minil.x, g_minil.y, g_minil.dw, g_minil.dh, g_minil.alpha, 0, 0, 0));
}
int sc_map_gpu(const u32 *img, float dw, float dh, int role) {
    if (!g_split_ok || !glshow_active() || !sc_main_layer_active()) return 0;
    int bx1 = (int)floorf(dw), by1 = (int)ceilf(dh);
    if (!sc_canvas_empty_rect(0, 0, bx1, by1)) return 0;
    static u32 copy[256 * 192]; static int copy_ok;
    static int gl_hd = -1, gl_role = -1, gl_w, gl_h, gl_stride, gl_smooth, gl_dy0, gl_dy1;
    static const u32 *gl_px;
    static u32 gl_ver, raw_ver;
    static float gl_dw;
    int hd_key = (int)(bg2d_gen() << 8) + g_compare_ds * 64 + g_hd2d * 4 + g_hd2d_style;
    int same = gl_px != NULL && copy_ok && gl_hd == hd_key && gl_role == role && fabsf(gl_dw - dw) < 0.5f &&
               !memcmp(copy, img, sizeof copy);
    if (!same) {
        memcpy(copy, img, sizeof copy);
        copy_ok = 1;
        const u32 *src = img; int sw = 256, scx = 0, scy = 0, scw = 256, sch = 192;
        u32 ver = 0; int dy0 = 0, dy1 = 192;
        int filt = g_hd2d && !g_compare_ds && role && !(g_hd2d == 2 && role == R2D_HUD);
        int scaled = 0;
        if ((filt || (role && !g_blit_noletters && tf_active())) && dw >= 256 * (filt ? 1.15f : 1.75f) && dh >= 192 * (filt ? 1.15f : 1.75f)) {
            ROLE(role, scaled = sc_hd2d_swap_v(&src, &sw, &scx, &scy, &scw, &sch, dw, filt, &ver));
            if (scaled) {
                if (role == R2D_MAP) { dy0 = 0; dy1 = sch; }
                else { extern int g_hd2d_dy0, g_hd2d_dy1; dy0 = g_hd2d_dy0; dy1 = g_hd2d_dy1; }
            }
        }
        if (!scaled) {
            src = copy; sw = 256; scx = 0; scy = 0; scw = 256; sch = 192;
            ver = 0x40000000u | (++raw_ver & 0x3FFFFFFFu);
            dy0 = 0; dy1 = 192;
        }
        gl_px = src + (size_t)scy * sw + scx;
        gl_w = scw; gl_h = sch; gl_stride = sw;
        gl_ver = ver; gl_dy0 = dy0; gl_dy1 = dy1;
        gl_smooth = !(fabsf(dw / scw - roundf(dw / scw)) < 0.01f && dw >= scw);
        gl_hd = hd_key; gl_role = role; gl_dw = dw;
    }
    g_minil = (MiniLayer){
        gl_px, gl_w, gl_h, gl_stride, 256, gl_smooth, 1, gl_dy0, gl_dy1, 0, role, gl_ver,
        0, 0, dw, dh, 0, 0, 0, 0, img, 256, 0, 0, 256, 192,
        0x2A2018u, 0x000000u, -1, -1.0f
    };
    return 1;
}
int sc_frieze_gpu(const u32 *img, int x0, int y0, int w, int h, float lx, float ly, float dw, float dh, float ls) {
    if (!g_split_ok || !glshow_active() || !sc_main_layer_active()) return 0;
    float f = ls * 4.0f, orad = ls * 3.0f, shx = ls * 3.0f, shy = ls * 4.0f;
    int bx0 = (int)floorf(lx - f), by0 = (int)floorf(ly - f);
    int bx1 = (int)ceilf(lx + dw + f + shx), by1 = (int)ceilf(ly + dh + f + shy);
    if (bx0 < 0) bx0 = 0;
    if (by0 < 0) by0 = 0;
    if (bx1 > g_cw) bx1 = g_cw;
    if (by1 > g_ch) by1 = g_ch;
    if (!sc_canvas_empty_rect(bx0, by0, bx1, by1)) return 0;
    static u32 copy[256 * 192]; static int copy_ok, copy_x0, copy_y0, copy_w, copy_h;
    static int gl_hd = -1, gl_w, gl_h, gl_stride, gl_smooth, gl_dy0, gl_dy1;
    static const u32 *gl_px;
    static u32 gl_ver, raw_ver;
    static float gl_dw;
    int hd_key = (int)(bg2d_gen() << 8) + g_compare_ds * 64 + g_hd2d * 4 + g_hd2d_style;
    int same = gl_px != NULL && copy_ok && gl_hd == hd_key && copy_x0 == x0 && copy_y0 == y0 &&
               copy_w == w && copy_h == h && fabsf(gl_dw - dw) < 0.5f;
    for (int yy = 0; same && yy < h; yy++)
        same = !memcmp(&copy[yy * w], &img[(y0 + yy) * 256 + x0], (size_t)w * 4);
    if (!same) {
        for (int yy = 0; yy < h; yy++) memcpy(&copy[yy * w], &img[(y0 + yy) * 256 + x0], (size_t)w * 4);
        copy_ok = 1; copy_x0 = x0; copy_y0 = y0; copy_w = w; copy_h = h;
        const u32 *src = img; int sw = 256, scx = x0, scy = y0, scw = w, sch = h;
        u32 ver = 0; int dy0 = 0, dy1 = h;
        int filt = g_hd2d && !g_compare_ds;
        int scaled = 0;
        if (filt && dw >= w * 1.15f && dh >= h * 1.15f) {
            ROLE(R2D_UI, scaled = sc_hd2d_swap_v(&src, &sw, &scx, &scy, &scw, &sch, dw, filt, &ver));
            if (scaled) {
                extern int g_hd2d_dy0, g_hd2d_dy1;
                dy0 = g_hd2d_dy0; dy1 = g_hd2d_dy1;
            }
        }
        if (!scaled) {
            src = copy; sw = w; scx = 0; scy = 0; scw = w; sch = h;
            ver = 0x20000000u | (++raw_ver & 0x1FFFFFFFu);
            dy0 = 0; dy1 = h;
        }
        gl_px = src + (size_t)scy * sw + scx;
        gl_w = scw; gl_h = sch; gl_stride = sw;
        gl_ver = ver; gl_dy0 = dy0; gl_dy1 = dy1;
        gl_smooth = !(fabsf(dw / scw - roundf(dw / scw)) < 0.01f && dw >= scw);
        gl_hd = hd_key; gl_dw = dw;
    }
    g_minil = (MiniLayer){
        gl_px, gl_w, gl_h, gl_stride, 256, gl_smooth, 1, gl_dy0, gl_dy1, 2, R2D_UI, gl_ver,
        lx, ly, dw, dh, 0.0f, f, shx, shy, img, 256, x0, y0, w, h,
        0x4A2A12u, 0x0A1A08u, 90, orad
    };
    return 1;
}
void single_mini_style(u32 *rim, u32 *shc, int *sha, float *orad) {
    if (!g_minil.on) { *rim = 0x2A2018u; *shc = 0x000000u; *sha = -1; *orad = -1.0f; return; }
    *rim = g_minil.rim_col; *shc = g_minil.sh_col; *sha = g_minil.sh_alpha; *orad = g_minil.outer_rad;
}
int single_mini_layer(const u32 **px, int *w, int *h, int *stride, u32 *ver, int *dy0, int *dy1,
                      float *x, float *y, float *dw, float *dh, float *r, float *b, float *shx, float *shy, int *alpha, int *smooth) {
    if (!g_minil.on || !g_minil.px) return 0;
    *px = g_minil.px; *w = g_minil.w; *h = g_minil.h; *stride = g_minil.stride;
    *ver = g_minil.ver; *dy0 = g_minil.dy0; *dy1 = g_minil.dy1;
    *x = g_minil.x; *y = g_minil.y; *dw = g_minil.dw; *dh = g_minil.dh;
    *r = g_minil.r; *b = g_minil.b; *shx = g_minil.shx; *shy = g_minil.shy;
    *alpha = g_minil.alpha; *smooth = g_minil.smooth;
    return 1;
}
void sc_minimap(const u32 *img, int big, int alpha) {
    double t0 = sc_cp_on() ? host_seconds() : 0;
    int cx = 6, cy = 6, cw = 244, ch = 170;
    float h = big ? g_ch * 0.80f : sc_mini_h(), w = h * cw / ch;
    float x = big ? (g_cw - w) * 0.5f : sc_mini_x(w);
    float y = big ? (g_ch - h) * 0.5f : sc_mini_top();
    if (big) sc_dim(110);
    int a = (big ? 256 : 235) * alpha / 256;
    static struct { u32 *px; size_t cap; int x0, y0, w, h, a, cw, ch, ok, hd; float fx, fy; } mc;
    int keep = !big && g_split_ok && sc_main_layer_active();
    int bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
    if (keep) {
        float m = g_ch * 0.02f + 3;
        bx0 = (int)(x - m); by0 = (int)(y - m); bx1 = (int)(x + w + m) + 1; by1 = (int)(y + h + m) + 1;
        if (bx0 < 0) bx0 = 0;
        if (by0 < 0) by0 = 0;
        if (bx1 > g_cw) bx1 = g_cw;
        if (by1 > g_ch) by1 = g_ch;
        if (!sc_canvas_empty_rect(bx0, by0, bx1, by1)) {
            for (int yy = by0; yy < by1 && keep; yy++) {   /* (nothing drawn there yet?) */
                const u32 *row = &g_canvas[(size_t)yy * g_cw];
                int xx = bx0;
                for (; xx + 3 < bx1; xx += 4) if (row[xx] | row[xx + 1] | row[xx + 2] | row[xx + 3]) { keep = 0; break; }
                for (; xx < bx1 && keep; xx++) if (row[xx]) { keep = 0; break; }
            }
        }
    }
    /* GPU-composited corner minimap: keeps exact HD2D/sprites/shadow/rim/rounded
     * corners while avoiding CPU bilinear scaling, canvas clearing and upload. */
    if (keep && glshow_active()) {
        int hd_key = (int)(bg2d_gen() << 8) + g_compare_ds * 64 + g_hd2d * 4 + g_hd2d_style;
        static int gl_hd = -1, gl_w, gl_h, gl_stride, gl_smooth, gl_dy0, gl_dy1;
        static const u32 *gl_px;
        static u32 gl_ver, raw_ver;
        static float gl_dw;
        int same = gl_px != NULL && g_mini_copy_ok && gl_hd == hd_key && fabsf(gl_dw - w) < 0.5f;
        for (int yy = 0; same && yy < ch; yy++)
            same = !memcmp(&g_mini_copy[yy * cw], &img[(cy + yy) * 256 + cx], (size_t)cw * 4);
        if (!same) {
            for (int yy = 0; yy < ch; yy++) memcpy(&g_mini_copy[yy * cw], &img[(cy + yy) * 256 + cx], (size_t)cw * 4);
            g_mini_copy_ok = 1;
            const u32 *src = img; int sw = 256, scx = cx, scy = cy, scw = cw, sch = ch;
            u32 ver = 0; int dy0 = 0, dy1 = ch;
            int filt = g_hd2d && !g_compare_ds && g_hd2d != 2;
            int scaled = 0;
            if ((filt || (!g_blit_noletters && tf_active())) && w >= scw * (filt ? 1.15f : 1.75f) && h >= sch * (filt ? 1.15f : 1.75f)) {
                ROLE(R2D_HUD, scaled = sc_hd2d_swap_v(&src, &sw, &scx, &scy, &scw, &sch, w, filt, &ver));
                if (scaled) {
                    extern int g_hd2d_dy0, g_hd2d_dy1;
                    dy0 = g_hd2d_dy0; dy1 = g_hd2d_dy1;
                }
            }
            if (!scaled) {
                src = g_mini_copy; sw = cw; scx = 0; scy = 0; scw = cw; sch = ch;
                ver = 0x80000000u | (++raw_ver & 0x7FFFFFFFu);
                dy0 = 0; dy1 = ch;
            }
            gl_px = src + (size_t)scy * sw + scx;
            gl_w = scw; gl_h = sch; gl_stride = sw;
            gl_ver = ver; gl_dy0 = dy0; gl_dy1 = dy1;
            gl_smooth = !(fabsf(w / scw - roundf(w / scw)) < 0.01f && w >= scw);
            gl_hd = hd_key; gl_dw = w;
        }
        g_mini_drawn = 1;
        g_minil = (MiniLayer){
            gl_px, gl_w, gl_h, gl_stride, a, gl_smooth, 1, gl_dy0, gl_dy1, 1, R2D_HUD, gl_ver,
            x, y, w, h, g_ch * 0.02f, g_ch * 0.006f, g_ch * 0.006f, g_ch * 0.008f,
            img, 256, cx, cy, cw, ch,
            0x2A2018u, 0x000000u, -1, -1.0f
        };
        if (sc_cp_on()) g_cp[3] += host_seconds() - t0;
        return;
    }
    if (keep) {
        /* The unscaled crop is already kept for the HUD. Compare it
         * directly and stop at the first changed row. The cached pixels
         * and the crop must be invalidated together on an uncached draw. */
        int same = mc.ok && g_mini_copy_ok;
        for (int yy = 0; same && yy < ch; yy++)
            same = !memcmp(&g_mini_copy[yy * cw], &img[(cy + yy) * 256 + cx], (size_t)cw * 4);
        int rw = bx1 - bx0, rh = by1 - by0;
        if (same && mc.x0 == bx0 && mc.y0 == by0 && mc.w == rw && mc.h == rh && mc.a == a && mc.cw == g_cw && mc.ch == g_ch && mc.fx == x && mc.fy == y && mc.hd == (int)(bg2d_gen() << 8) + g_compare_ds * 64 + g_hd2d * 4 + g_hd2d_style) {
            for (int yy = 0; yy < rh; yy++) memcpy(&g_canvas[(size_t)(by0 + yy) * g_cw + bx0], &mc.px[(size_t)yy * rw], (size_t)rw * 4);
            sc_touched(bx0, by0, bx1, by1);
            if (!big) { g_mini_drawn = 1; g_mini_copy_ok = 1; }
            if (sc_cp_on()) g_cp[3] += host_seconds() - t0;
            return;
        }
    }
    if (!big) {
        mc.ok = 0;
        g_mini_drawn = 1;
        for (int yy = 0; yy < ch; yy++) memcpy(&g_mini_copy[yy * cw], &img[(cy + yy) * 256 + cx], (size_t)cw * 4);
        g_mini_copy_ok = 1;
    }
    ROLE(big && !g_game_ph && g_hd2d == 1 ? R2D_MAP : R2D_HUD,
         sc_framed(img, 256, 192, cx, cy, cw, ch, x, y, w, h, a));
    if (keep) {
        int rw = bx1 - bx0, rh = by1 - by0; size_t need = (size_t)rw * rh;
        if (need > mc.cap) { free(mc.px); mc.px = malloc(need * 4); mc.cap = mc.px ? need : 0; }
        if (mc.px && need) {
            for (int yy = 0; yy < rh; yy++) memcpy(&mc.px[(size_t)yy * rw], &g_canvas[(size_t)(by0 + yy) * g_cw + bx0], (size_t)rw * 4);
            mc.x0 = bx0; mc.y0 = by0; mc.w = rw; mc.h = rh; mc.a = a; mc.cw = g_cw; mc.ch = g_ch; mc.fx = x; mc.fy = y; mc.hd = (int)(bg2d_gen() << 8) + g_compare_ds * 64 + g_hd2d * 4 + g_hd2d_style; mc.ok = 1;
        }
    }
    if (sc_cp_on()) g_cp[3] += host_seconds() - t0;
}

/* ------------------------------------------------------------ port HUD
 * The port's own HUD pieces in play (original icons, tools/hud/icons.py):
 *  - next to the corner map, a Map button (opens the full map: D-pad down, Z) and a Hide / Show button for the corner map (as a tap of M / R3);
 *  - at sea in the ship's view, the sailing controls (steer, stop / go, cannon,
 *    jump, camera) with this device's buttons, words while the ship is slow or
 *    just out of port, icons and buttons only once it is under way.
 * Each shows the button that does it; a mouse click on one does it too
 * (single_click). */
int g_hud_alpha;   /* this frame: the field's HUD may show (0: dialogue, cutscene, fade) */

HudHit g_hit[24]; int g_nhit;
int g_hud_press;   /* frames D-pad down stays pressed (the Map button clicked) */

int g_settings_req;   /* the file screen's Settings button was clicked */
int single_settings_request(void) { int r = g_settings_req; g_settings_req = 0; return r; }

static void icon(int which, float x, float y, float h, int alpha) {
    ROLE(R2D_HUD, sc_blit(k_icons[which], 16, 16, 0, 0, 16, 16, x, y, h, h, alpha, 0, 0, 1));
}
static void dpad_down(float cx, float cy, float h, int alpha) {
    sc_fill(cx - h / 2, cy - h / 2, h, h, 0xFF2A2420u, alpha * 15 / 16, h * 0.22f);
    float a = h * 0.14f, l = h * 0.40f;
    sc_fill(cx - a, cy - l, 2 * a, 2 * l, 0xFFE4DCC8u, alpha, 0);
    sc_fill(cx - l, cy - a, 2 * l, 2 * a, 0xFFE4DCC8u, alpha, 0);
    sc_fill(cx - a, cy + a, 2 * a, l - a, 0xFFFFC23Cu, alpha, 0);
}
static void dpad_up(float cx, float cy, float h, int alpha) {
    sc_fill(cx - h / 2, cy - h / 2, h, h, 0xFF2A2420u, alpha * 15 / 16, h * 0.22f);
    float a = h * 0.14f, l = h * 0.40f;
    sc_fill(cx - a, cy - l, 2 * a, 2 * l, 0xFFE4DCC8u, alpha, 0);
    sc_fill(cx - l, cy - a, 2 * l, 2 * a, 0xFFE4DCC8u, alpha, 0);
    sc_fill(cx - a, cy - l, 2 * a, l - a, 0xFFFFC23Cu, alpha, 0);
}
static const char *key_label(int g) {
    static const int act[] = {KB_ACTION, KB_SLASH, KB_SPIN, KB_ROLL, KB_DSB, KB_MAP, -1, -2, KB_LID, KB_ITEM, KB_DSL, KB_PARTNER, KB_MENU, KB_DSA};
    if (act[g] == -1) {   /* the camera: DS L and R */
        static char b[48]; snprintf(b, sizeof b, "%s %s", keybind_name(KB_DSL), keybind_name(KB_DSR)); return b;
    }
    if (act[g] == -2) return keybind_move_name();
    return keybind_name(act[g]);
}
/* this device's button for an action; returns its width */

static float glyph_w(float h, int g) {
    if (dialogue_scheme() == DLG_KBM) { float w = sc_text_width(key_label(g), h * 0.5f / 16.0f * 1.6f) + h * 0.7f; return w < h ? h : w; }
    if (g <= G_ROLL) { static const int act[4] = {PB_ACTION, PB_SLASH, PB_SPIN, PB_ROLL}; return sc_pad_cap(0, 0, h, act[g], 0, 0); }
    if (g == G_FOLD) return sc_pad_cap(0, 0, h, PB_LID, 0, 0);
    if (g == G_ITEM) return sc_pad_cap(0, 0, h, PB_ITEM, 0, 0);
    if (g == G_LB || g == G_IBAR) return sc_pad_cap(0, 0, h, PB_ITEMBAR, 0, 0);
    if (g == G_MENU) return sc_pad_cap(0, 0, h, PB_MENU, 0, 0);
    if (g == G_PARTNER && !(g_padbind[PB_PARTNER][0] == PS_DUP && g_padbind[PB_PARTNER][1] < 0)) return sc_pad_cap(0, 0, h, PB_PARTNER, 0, 0);
    if (g == G_MAP && !(g_padbind[PB_DOWN][0] == PS_DDOWN && g_padbind[PB_DOWN][1] < 0)) return sc_pad_cap(0, 0, h, PB_DOWN, 0, 0);
    if (g == G_MINI && !(g_padbind[PB_MAP][0] == PS_RS && g_padbind[PB_MAP][1] < 0)) return sc_pad_cap(0, 0, h, PB_MAP, 0, 0);
    return h;
}
static float glyph(float x, float y, float h, int g, int alpha) {
    int sch = dialogue_scheme();
    if (sch == DLG_KBM) {
        const char *t = key_label(g);
        float px = h * 0.5f / 16.0f * 1.6f, w = glyph_w(h, g);
        sc_fill(x, y + h * 0.08f, w, h, 0xFF15130Fu, alpha * 3 / 4, h * 0.22f);
        sc_fill(x, y, w, h * 0.92f, 0xFFEDE6D2u, alpha, h * 0.22f);
        sc_draw_text(x + (w - sc_text_width(t, px)) * 0.5f, y + (h * 0.92f - 16 * px) * 0.5f + px, px, t, 0xFF2A241Au, alpha);
        return w;
    }
    if (g <= G_ROLL) { static const int act[4] = {PB_ACTION, PB_SLASH, PB_SPIN, PB_ROLL}; return sc_pad_cap(x, y, h, act[g], alpha, 1); }
    if (g == G_FOLD) return sc_pad_cap(x, y, h, PB_LID, alpha, 1);
    if (g == G_ITEM) return sc_pad_cap(x, y, h, PB_ITEM, alpha, 1);
    if (g == G_LB || g == G_IBAR) return sc_pad_cap(x, y, h, PB_ITEMBAR, alpha, 1);
    if (g == G_MENU) return sc_pad_cap(x, y, h, PB_MENU, alpha, 1);
    if (g == G_PARTNER) {
        if (g_padbind[PB_PARTNER][0] == PS_DUP && g_padbind[PB_PARTNER][1] < 0) { dpad_up(x + h / 2, y + h / 2, h, alpha); return h; }
        return sc_pad_cap(x, y, h, PB_PARTNER, alpha, 1);
    }
    if (g == G_MAP) {
        if (g_padbind[PB_DOWN][0] == PS_DDOWN && g_padbind[PB_DOWN][1] < 0) { dpad_down(x + h / 2, y + h / 2, h, alpha); return h; }
        return sc_pad_cap(x, y, h, PB_DOWN, alpha, 1);
    }
    if (g == G_MINI && !(g_padbind[PB_MAP][0] == PS_RS && g_padbind[PB_MAP][1] < 0)) return sc_pad_cap(x, y, h, PB_MAP, alpha, 1);
    /* sticks: a dark round cap with its name */
    int lr = sch == DLG_PS || sch == DLG_NS;   /* PlayStation and Nintendo call the sticks L / R */
    const char *t = g == G_MINI ? (sch == DLG_NS ? "RS" : "R3") : g == G_CAM ? (lr ? "R" : "RS") : (lr ? "L" : "LS");
    u32 one[1] = {0xFF2C2F38u};
    sc_blit(one, 1, 1, 0, 0, 1, 1, x, y, h, h, alpha, 0, 1, 0);
    sc_ring(x + h / 2, y + h / 2, h * 0.47f, h * 0.06f, 0xFF8E99A8u, alpha);
    float px = h * (t[1] ? 0.48f : 0.6f) / 16.0f;
    sc_draw_text(x + (h - sc_text_width(t, px)) * 0.5f, y + (h - 14 * px) * 0.5f - px, px, t, 0xFFFFFFFFu, alpha);
    return h;
}
/* TITLE LETTERING: the game's font drawn big in the title's own style (a thick dark
 * outline round a fill shading from top to bottom, a soft shadow), for the port's
 * own words on the title ("Press ... to start", the copyright line). Returns the
 * width; draw = 0 only measures. */
static float styled_text(float x, float y, float px, const char *s, u32 top, u32 bot, u32 line, float olw, int alpha, int draw) {
    s = tr(s);
    float w = sc_text_width(s, px);
    if (!draw) return w + 2 * olw;
    int o = (int)ceilf(olw) + 2, W = (int)ceilf(w) + 2 * o + 2, H = (int)ceilf(16 * px) + 2 * o + 2;
    if (W <= 0 || H <= 0 || W > 4096 || H > 1024) return w;
    /* the letters and their outline are made once per text and size and kept: the
     * outline's disc search costs tens of millions of steps at a big window, which
     * held the title to ~15 fps when it ran every frame */
    static struct { char s[64]; float px, olw; int W, H; u8 *cov, *dil; } cache[8]; static int next;
    const float key_px = px;
    u8 *cov = NULL, *dil = NULL;
    for (int i = 0; i < 8; i++)
        if (cache[i].cov && cache[i].px == px && cache[i].olw == olw && cache[i].W == W && cache[i].H == H && !strncmp(cache[i].s, s, 63)) { cov = cache[i].cov; dil = cache[i].dil; break; }
    if (!cov) {
    cov = calloc((size_t)W * H, 1); dil = calloc((size_t)W * H, 1);
    if (!cov || !dil) { free(cov); free(dil); return w; }
    {   /* the letters' coverage, at (o, o) of the buffer */
        FontGlyph g; const char *t = s; float pen = (float)o; px = sc_snap_px(px);
        while (*t) {
            u32 c = font_next(&t);
            if (!font_glyph(c, &g)) { pen += 6 * px; continue; }
            const GMask *m = sc_glyph_mask(c, &g, px, pen + g.left * px, (float)o);
            if (m) {
                int X0 = (int)floorf(pen + g.left * px);
                for (int j = 0; j < m->h && o + j < H; j++)
                    for (int i = 0; i < m->w && X0 + i < W; i++) { u8 v = m->m[j * m->w + i]; if (v > cov[(o + j) * W + X0 + i]) cov[(o + j) * W + X0 + i] = v; }
            }
            pen += g.adv * px;
        }
    }
    {   /* the outline: the coverage grown by olw (a disc), soft at its edge */
        int r = (int)ceilf(olw);
        for (int yy = 0; yy < H; yy++) for (int xx = 0; xx < W; xx++) {
            int best = 0;
            for (int dy = -r; dy <= r && best < 255; dy++) {
                int sy = yy + dy; if (sy < 0 || sy >= H) continue;
                for (int dx = -r; dx <= r; dx++) {
                    int sx = xx + dx; if (sx < 0 || sx >= W) continue;
                    float d = sqrtf((float)(dx * dx + dy * dy)) - olw;
                    if (d > 1) continue;
                    int v = cov[sy * W + sx]; if (d > 0) v = (int)(v * (1 - d));
                    if (v > best) best = v;
                }
            }
            dil[yy * W + xx] = (u8)best;
        }
    }
    {   /* keep it */
        int i = next; next = (next + 1) & 7;
        free(cache[i].cov); free(cache[i].dil);
        snprintf(cache[i].s, sizeof cache[i].s, "%s", s); cache[i].px = key_px; cache[i].olw = olw; cache[i].W = W; cache[i].H = H;
        cache[i].cov = cov; cache[i].dil = dil;
    }
    }
    int X0 = (int)floorf(x), Y0 = (int)floorf(y), sh = (int)ceilf(olw * 0.9f) + 1;
    sc_touched(X0, Y0, X0 + W + sh, Y0 + H + sh);
    for (int pass = 0; pass < 3; pass++)   /* shadow, outline, fill */
        for (int j = 0; j < H; j++) {
            int yy = Y0 + j + (pass == 0 ? sh : 0); if (yy < 0 || yy >= g_ch) continue;
            float f = (j - o) / (16 * px); f = f < 0 ? 0 : f > 1 ? 1 : f;
            u32 fc = 0xFF000000u;
            for (int k = 0; k < 24; k += 8) { int a = (top >> k) & 255, b = (bot >> k) & 255; fc |= (u32)(a + (b - a) * f) << k; }
            u32 *row = g_canvas + (size_t)yy * g_cw;
            for (int i = 0; i < W; i++) {
                int xx = X0 + i + (pass == 0 ? sh : 0); if (xx < 0 || xx >= g_cw) continue;
                int v = pass == 2 ? cov[j * W + i] : dil[j * W + i];
                if (!v) continue;
                int a = v * alpha / 255 * (pass == 0 ? 90 : 256) / 256;
                row[xx] = mix(row[xx], pass == 0 ? 0xFF000000u : pass == 1 ? (line | 0xFF000000u) : fc, a > 256 ? 256 : a);
            }
        }
    return w + 2 * olw;
}
/* the title's prompt in place of the DS's "Touch the screen!": "Press [action] to
 * start" in the title's lettering, with the button as the port draws it, blinking
 * as the original does; and the copyright line the bottom screen carried */
void sc_draw_title_words(void) {
    float px = g_ch * 0.075f / 16.0f * 1.0f, ol = px * 1.6f;
    float h = 16 * px, cap = h * 0.92f, gap = h * 0.45f;
    float w1 = styled_text(0, 0, px, "Press", 0, 0, 0, ol, 255, 0), w3 = styled_text(0, 0, px, "to start", 0, 0, 0, ol, 255, 0);
    float wc = glyph_w(cap, G_ACTION), tw = w1 + gap + wc + gap + w3;
    double t = host_seconds();
    float ph = (float)fmod(t, 1.6) / 1.6f;   /* on, then a short fade out and back */
    int a = ph < 0.72f ? 255 : (int)(255 * (0.5f + 0.5f * cosf((ph - 0.72f) / 0.28f * 6.2831853f)));
    float x = (g_cw - tw) * 0.5f, y = g_ch * 0.735f;
    /* in the logo's own colours: Phantom Hourglass's flame orange; Spirit Tracks' gold on deep green */
    const u32 top = g_game_ph ? 0xFFB8461Eu : 0xFFFFE27Au, bot = g_game_ph ? 0xFFF0A040u : 0xFFD8961Eu, line = g_game_ph ? 0xFF2E160Au : 0xFF0E3422u;
    styled_text(x, y, px, "Press", top, bot, line, ol, a, 1);
    glyph(x + w1 + gap, y + ol + (h - cap) * 0.5f + px, cap, G_ACTION, a);
    styled_text(x + w1 + gap + wc + gap, y, px, "to start", top, bot, line, ol, a, 1);
    {   /* the copyright line */
        FontGlyph g; const char *c = font_glyph(0xA9, &g) ? (g_game_ph ? "\xC2\xA9" "2007 Nintendo" : "\xC2\xA9" "2009 Nintendo") : (g_game_ph ? "(C) 2007 Nintendo" : "(C) 2009 Nintendo");
        float cpx = g_ch * 0.045f / 16.0f, col = cpx * 1.4f, cw = styled_text(0, 0, cpx, c, 0, 0, 0, col, 255, 0);
        styled_text((g_cw - cw) * 0.5f, g_ch * 0.885f, cpx, c, 0xFF1E2C9Cu, 0xFF2A3CC8u, 0xFFFFFFFFu, col, 255, 1);
    }
}
/* the Spirit Flute (Spirit Tracks): its six pipes on six buttons, as the ocarina in Ocarina of
 * Time 3D; a row under the picture shows each pipe's colour with its button, the one being
 * played lit (assist_st.c plays them) */
int assist_st_flute(int *sel, int *blowing);
static float glyph(float x, float y, float h, int g, int alpha);
static float pill(float x, float y, float h, int ic, int g, const char *word, int alpha, int draw);
void single_draw_flute(void) {
    int sel, blow;
    if (g_game_ph || !assist_st_flute(&sel, &blow)) return;
    static const u32 col[6] = {0xFF7CC838u, 0xFFE8E8E0u, 0xFF2FA89Cu, 0xFFEE7A22u, 0xFFF2CC2Cu, 0xFFA87CD8u};
    static const int g[6] = {G_LB, G_SLASH, G_SPIN, G_ACTION, G_ROLL, G_ITEM};
    int staff_last = -1, staff_rows = 0;
    {   const u32 *im = g_s2d[0][0];
        for (int yy = 0; yy < 96; yy++) {
            int n = 0;
            for (int xx = 40; xx < 216; xx++) { u32 c = im[yy * 256 + xx]; if ((c >> 24) && ((c >> 16) & 255) + ((c >> 8) & 255) + (c & 255) < 120) n++; }
            if (n > 140) { staff_rows++; staff_last = yy; }
        }
    }
    int r[4], has_box = 0;
    { int assist_st_touch_msgbox(int r[4]); has_box = assist_st_touch_msgbox(r); }
    /* During Lokomo / Zelda duets the staff sits at the top and Link & Zelda's faces sit right below it:
     * place the key bar along the bottom over the lower pipe stems when no lesson text box is up. */
    int bottom = staff_rows >= 2 && !has_box;
    float h = g_ch * (bottom ? 0.058f : 0.075f), gap = h * 0.45f, sw = h * 0.55f, gh = h * 0.72f, inner = h * 0.18f;
    float cw[6], w = 0;
    for (int i = 0; i < 6; i++) { cw[i] = sw + inner + glyph_w(gh, g[i]); w += cw[i] + (i ? gap : 0); }
    float x = (g_cw - w) * 0.5f;
    float y = bottom ? g_ch - h - g_ch * 0.025f
            : (staff_rows >= 2 && staff_last >= 0) ? (staff_last + 7) * (float)g_ch / 192.0f
            : g_ch * 0.045f;
    sc_fill(x - gap, y - gap * 0.5f, w + 2 * gap, h + gap, 0xFF1B1D24u, 205, h * 0.45f);
    for (int i = 0; i < 6; i++) {
        int on = i == sel;
        float ph = h * (on ? 1.0f : 0.78f), py = y + (h - ph) * 0.5f;
        if (on && blow) sc_fill(x - h * 0.1f, py - h * 0.1f, sw + h * 0.2f, ph + h * 0.2f, col[i], 110, ph * 0.3f);
        sc_fill(x, py, sw, ph, col[i], on ? 256 : 160, ph * 0.25f);   /* the pipe's colour */
        glyph(x + sw + inner, y + (h - gh) * 0.5f, gh, g[i], on ? 256 : 190);
        x += cw[i] + gap;
    }
    /* how to put it away (playtest: "nothing on the flute screen showing how to exit"): the Menu button, as the DS's
     * back arrow, beside the notes */
    float ph = h * 0.86f, pw = pill(0, 0, ph, -1, G_MENU, "Put away", 256, 0), px = x + gap;
    if (px + pw > g_cw - g_ch * 0.02f) px = g_cw - g_ch * 0.02f - pw;
    pill(px, y + (h - ph) * 0.5f, ph, -1, G_MENU, "Put away", 230, 1);
}

/* a pill: icon (or none), button, word; returns its width (drawn when draw) */
static float pill(float x, float y, float h, int ic, int g, const char *word, int alpha, int draw) {
    float px = h * 0.56f / 16.0f, pad = h * 0.2f, ih = h * 0.74f;
    float w = pad + (ic >= 0 ? ih + pad : 0) + glyph_w(ih, g) + (word ? pad + sc_text_width(word, px) : 0) + pad;
    if (!draw) return w;
    sc_fill(x, y, w, h, 0xFF1B1D24u, alpha * 200 / 256, h * 0.3f);
    float cx = x + pad;
    if (ic >= 0) { icon(ic, cx, y + (h - ih) / 2, ih, alpha); cx += ih + pad; }
    cx += glyph(cx, y + (h - ih) / 2, ih, g, alpha) + pad;
    if (word) sc_draw_text(cx, y + (h - 14 * px) / 2 - px, px, word, 0xFFF6F1E4u, alpha);
    return w;
}
void sc_hit(float x, float y, float w, float h, int what) {
    if (g_nhit < 24) g_hit[g_nhit++] = (HudHit){x, y, w, h, what};
}
/* drawing on a surface the game gives (assist.c draw_scene_now: the Cyclone Slate,
 * ...): the pen cursor where the stick put it, red while the pen is down, and what
 * the buttons do along the bottom */
/* Spirit Tracks' rail map by buttons: the route's waypoints, numbered gold rings, and what the keys do there */
void sc_draw_rail_marks(void) {
    int assist_st_rail_vias(float (*xy)[2], int max);
    float v[8][2]; int n;
    if (g_game_ph || !g_touch_ok || g_peek || (n = assist_st_rail_vias(v, 8)) < 0) return;
    const Placed *p = &g_touch_place;
    for (int i = 0; i < n; i++) {
        float X = p->x + (v[i][0] + (p->wide ? g_screen_wide_ext : 0)) * p->s, Y = p->y + v[i][1] * p->s, r = 7.5f * p->s;
        sc_fill(X - r - p->s, Y - r - p->s, 2 * r + 2 * p->s, 2 * r + 2 * p->s, 0xFF000000u, 110, r + p->s);
        sc_fill(X - r, Y - r, 2 * r, 2 * r, 0xFFE8B83Au, 255, r);
        sc_fill(X - r * 0.72f, Y - r * 0.72f, 1.44f * r, 1.44f * r, 0xFF3A2A12u, 255, r * 0.72f);
        char num[4]; snprintf(num, sizeof num, "%d", i + 1);
        float px = r * 1.2f / 14.0f, tw = sc_text_width(num, px);
        sc_draw_text(X - tw * 0.5f, Y - 7 * px - px, px, num, 0xFFF6E6B0u, 255);
    }
    int assist_st_rail_lesson(void);
    if (assist_st_rail_lesson()) return;   /* (a lesson's message is up: the map's keys do nothing meanwhile) */
    float h = g_ch * 0.05f, gap = h * 0.25f;
    const char *w0 = "Route here / stop at a fork", *w1 = "Stop at this station", *w2 = "Clear the stops";
    float a = pill(0, 0, h, -1, G_ACTION, w0, 255, 0), b = pill(0, 0, h, -1, G_SPIN, w1, 255, 0), c = n ? pill(0, 0, h, -1, G_ROLL, w2, 255, 0) : 0;
    float x = g_cw - g_ch * 0.03f - fmaxf(a, fmaxf(b, c)), y = g_ch - g_ch * 0.04f - 3 * h - 2 * gap;   /* (bottom right: the train's own picture is top right) */
    pill(x, y, h, -1, G_ACTION, w0, 225, 1); y += h + gap;
    pill(x, y, h, -1, G_SPIN, w1, 225, 1); y += h + gap;
    if (n) pill(x, y, h, -1, G_ROLL, w2, 225, 1);
}
/* the Cyclone Slate by the chart (assist.c assist_frog_view): over the stone, the whole sea (its four quadrants as
 * the chart lays them out: NW NE over SW SE), the islands of the quadrants whose chart Link has, and the six Golden
 * Frogs, each with its symbol (drawn from the game's own prototype strokes) and the island it is by; frogs not
 * found yet are grey with a "?". The chosen one has the gold ring; Action plays its symbol on the stone. */
static void glyph_lines(float cx, float cy, float size, int i, u32 col, int alpha) {
    short p[64][2]; int n = assist_frog_glyph(i, p, 64);
    float k = size / 64.0f, w = fmaxf(size * 0.075f, 1.5f);
    for (int j = 0; j + 1 < n; j++) {
        if (p[j][0] == -1 || p[j + 1][0] == -1) continue;
        float ax = cx + (p[j][0] - 32) * k, ay = cy + (p[j][1] - 32) * k, bx = cx + (p[j + 1][0] - 32) * k, by = cy + (p[j + 1][1] - 32) * k;
        float dx = bx - ax, dy = by - ay, L = sqrtf(dx * dx + dy * dy);
        int m = (int)(L / (w * 0.5f)) + 1;
        for (int t = 0; t <= m; t++) { float u = (float)t / m; sc_fill(ax + dx * u - w * 0.5f, ay + dy * u - w * 0.5f, w, w, col, alpha, w * 0.5f); }
    }
}
static int draw_frog_chooser(void) {
    FrogView v;
    if (!g_game_ph || !g_touch_ok || !assist_frog_view(&v)) return 0;
    const Placed *p = &g_touch_place;
    float ox = p->wide ? g_screen_wide_ext : 0, S = p->s;
    float h = g_ch * 0.05f, gap = h * 0.3f;
    if (v.playing) return 1;   /* (its symbol going onto the stone: no pen, no keys) */
    if (v.drawing) {   /* the pen: a way back to the chooser, under the pen's own legend */
        const char *w = "Choose a frog";
        float pw = pill(0, 0, h, -1, G_ITEM, w, 255, 0), x = g_cw - pw - g_ch * 0.03f, y = g_ch * 0.30f;
        pill(x, y, h, -1, G_ITEM, w, 230, 1); sc_hit(x, y, pw, h, HUD_FROG + 9);
        return 0;
    }
    /* the panel: over the stone's drawing area (the game's Back and Sea Chart buttons stay below it) */
    float X0 = p->x + (14 + ox) * S, Y0 = p->y + 14 * S, W = 228 * S, H = 150 * S;
    sc_fill(X0 - S, Y0 - S + S * 1.5f, W + 2 * S, H + 2 * S, 0xFF000000u, 120, S * 5);
    sc_fill(X0, Y0, W, H, 0xFF6A4A2Au, 256, S * 4);
    sc_fill(X0 + S * 1.5f, Y0 + S * 1.5f, W - S * 3, H - S * 3, 0xFFEAD9B0u, 256, S * 3);
    float tpx = S * 9 / 14.0f;
    sc_draw_text(X0 + S * 6, Y0 + S * 3.5f, tpx, "Cyclone Slate: choose a Golden Frog", 0xFF4A3218u, 255);
    /* the sea: 512 x 384 chart pixels in the rest of the panel */
    float mx0 = X0 + S * 6, my0 = Y0 + S * 16, mw = W - S * 12, mh = H - S * 22;
    float k = fminf(mw / 512.0f, mh / 384.0f);
    float sx0 = mx0 + (mw - 512 * k) * 0.5f, sy0 = my0 + (mh - 384 * k) * 0.5f;
    sc_fill(sx0, sy0, 512 * k, 384 * k, 0xFF7FB3C4u, 256, S * 2);
    for (int q = 0; q < 4; q++) {
        float qx = sx0 + ((q == 2 || q == 3) ? 256 : 0) * k, qy = sy0 + ((q == 0 || q == 2) ? 192 : 0) * k;
        if (!(v.charts >> q & 1)) sc_fill(qx, qy, 256 * k, 192 * k, 0xFF5E7F8Au, 256, 0);   /* (no chart: the sea unknown) */
    }
    sc_fill(sx0 + 256 * k - S * 0.4f, sy0, S * 0.8f, 384 * k, 0xFF4F7480u, 200, 0);
    sc_fill(sx0, sy0 + 192 * k - S * 0.4f, 512 * k, S * 0.8f, 0xFF4F7480u, 200, 0);
    for (int i = 0; i < v.ni; i++) {
        int q = v.iq[i]; if (q > 3 || !(v.charts >> q & 1)) continue;
        float ix = sx0 + (v.ix[i] + ((q == 2 || q == 3) ? 256 : 0)) * k, iy = sy0 + (v.iy[i] + ((q == 0 || q == 2) ? 192 : 0)) * k, r = S * 3.2f;
        sc_fill(ix - r, iy - r, 2 * r, 2 * r, 0xFF6E9C4Eu, 256, r);
    }
    for (int i = 0; i < v.n; i++) {
        int q = v.quad[i];
        float fx = sx0 + (v.x[i] + ((q == 2 || q == 3) ? 256 : 0)) * k, fy = sy0 + (v.y[i] + ((q == 0 || q == 2) ? 192 : 0)) * k;
        float r = S * 8.5f, sel = i == v.sel;
        if (sel) { sc_ring(fx, fy, r + S * 2.6f, S * 1.6f, 0xFFF2C14Eu, 255); sc_ring(fx, fy, r + S * 4.0f, S * 0.8f, 0xFF4A3218u, 160); }
        sc_fill(fx - r, fy - r, 2 * r, 2 * r, v.found[i] ? 0xFFC9962Eu : 0xFF8C8C8Cu, 256, r);
        sc_fill(fx - r * 0.82f, fy - r * 0.82f, 1.64f * r, 1.64f * r, v.found[i] ? 0xFF3A2A16u : 0xFF5A5A5Au, 256, r * 0.82f);
        if (v.found[i]) glyph_lines(fx, fy, r * 1.15f, i, 0xFFF6E6B0u, 255);
        else { float qp = r * 1.1f / 14.0f, qw = sc_text_width("?", qp); sc_draw_text(fx - qw * 0.5f, fy - 8 * qp, qp, "?", 0xFFB8B8B8u, 255); }
        float lp = S * (sel ? 7.5f : 6.5f) / 14.0f, lw = sc_text_width(v.name[i], lp), lx = fx - lw * 0.5f, ly = fy + r + S * 2.5f;
        lx = fminf(fmaxf(lx, sx0 + S), sx0 + 512 * k - lw - S);
        if (ly + 14 * lp > sy0 + 384 * k) ly = fy - r - S * 2 - 14 * lp;   /* (near the bottom: above it) */
        sc_fill(lx - S * 1.5f, ly - S * 0.2f, lw + S * 3, 14 * lp + S * 1.2f, 0xFFEAD9B0u, sel ? 235 : 190, S * 2);
        sc_draw_text(lx, ly, lp, v.name[i], v.found[i] ? 0xFF3A2A16u : 0xFF8A8A8Au, 255);
        sc_hit(fx - r - S * 3, fy - r - S * 3, 2 * r + S * 6, 2 * r + S * 6, HUD_FROG + i);
    }
    /* the keys, at the side: Action warps, Item draws by hand, roll goes back */
    const char *w0 = v.found[v.sel] ? "Warp to this frog" : "Not found yet", *w1 = "Draw it yourself", *w2 = "Back";
    float a = pill(0, 0, h, -1, G_ACTION, w0, 255, 0), b = pill(0, 0, h, -1, G_ITEM, w1, 255, 0), c = pill(0, 0, h, -1, G_ROLL, w2, 255, 0);
    float right = p->x + (256 + 2 * ox) * S, colw = g_cw - right, pw = fmaxf(a, fmaxf(b, c));
    float x = colw >= pw + g_ch * 0.04f ? right + (colw - pw) * 0.5f : g_cw - pw - g_ch * 0.03f, y = g_ch * 0.06f;
    pill(x, y, h, -1, G_ACTION, w0, v.found[v.sel] ? 235 : 140, 1); y += h + gap;
    pill(x, y, h, -1, G_ITEM, w1, 235, 1); sc_hit(x, y, b, h, HUD_FROG + 9); y += h + gap;
    pill(x, y, h, -1, G_ROLL, w2, 235, 1);
    sc_hit(X0, Y0, W, H, HUD_FROG + 8);   /* (last: a click elsewhere on the panel isn't a stroke on the stone) */
    return 1;
}
void sc_draw_surface_pen(void) {
    float x, y, lx, ly; int drawing, line;
    if (draw_frog_chooser()) return;
    if (!g_touch_ok || assist_pen(&x, &y, &drawing, &line, &lx, &ly) != 3) return;
    int assist_draw_scene(void);
    int kind = assist_draw_scene();
    /* the same pen and legend as the map's (the number sign used to draw unlike the map) */
    pen_cursor(&g_touch_place, x, y, drawing, line, lx, ly);
    const int keys[3] = {0, 2, 3};
    const char *lab[3] = {kind == 1 ? "Draw a symbol" : kind == 4 ? "Draw the crest" : kind == 5 ? "Sign" : "Draw", line ? "Draw the line" : "Straight line", line ? "Cancel line" : kind == 4 ? "Leave" : kind == 5 ? "Done" : "Back"};
    if (!g_game_ph) {   /* Spirit Tracks' Crested Doors: straight lines make one stroke (assist_st.c), lifting the pen ends it */
        lab[0] = line ? "Draw on" : "Draw a symbol"; lab[1] = line ? "Next corner" : "Straight lines"; lab[2] = line ? "Lift the pen" : "Back";
    }
    const Placed *p = &g_touch_place;
    float pw = pen_legend_w(keys, lab, 3) + g_ch * 0.02f;
    float right = p->x + (256 + (p->wide ? 2 * g_screen_wide_ext : 0)) * p->s;   /* the panel's right edge */
    float colw = g_cw - right;
    float bx = colw >= pw + g_ch * 0.06f ? right + (colw - pw) * 0.5f : g_cw - pw - g_ch * 0.03f;
    pen_legend(bx, pw, keys, lab, 3, 1);   /* (at the top: the panels keep their own buttons in the bottom corners) */
}
/* the DS gimmicks (assist.c): "mash to shout" with a level bar, "fold to press the
 * chart" while the map is up */
static void draw_gimmicks(void) {
    extern int g_salvage, g_fishing, g_cannon_game;
    {   /* Bellum: the hourglass icon is up: one button stops time (assist.c hourglass_frame) */
        int assist_hourglass(float *x, float *y0); float hx, hy;
        if ((g_touch_ok || g_hud_ok) && assist_hourglass(&hx, &hy)) {
            const Placed *p = g_hud_ok ? &g_hud_place : &g_touch_place;   /* (fights draw the touch screen's HUD full size) */
            float X = p->x + (hx + (p->wide ? g_screen_wide_ext : 0)) * p->s, Y = p->y + hy * p->s;
            float h = g_ch * 0.058f, w = pill(0, 0, h, -1, G_MAP, "Stop time", 255, 0);
            float x = X - w * 0.5f, y = Y - h - g_ch * 0.015f;
            if (x < g_ch * 0.02f) x = g_ch * 0.02f;
            if (x + w > g_cw - g_ch * 0.02f) x = g_cw - g_ch * 0.02f - w;
            if (y > g_ch - h * 2.2f) y = g_ch - h * 2.2f;
            pill(x, y, h, -1, G_MAP, "Stop time", 240, 1);
        }
    }
    {   /* the shooting range (assist.c range_frame): stick aims, Action shoots */
        extern int g_range;
        if (g_range && !g_peek) {
            float h = g_ch * 0.058f, gap = h * 0.25f;
            float w0 = pill(0, 0, h, -1, G_STICK, "Aim", 255, 0), w1 = pill(0, 0, h, -1, G_ACTION, "Shoot", 255, 0);
            float x0 = (g_cw - w0 - gap - w1) * 0.5f, y0 = g_ch - h - g_ch * 0.025f;
            pill(x0, y0, h, -1, G_STICK, "Aim", 230, 1);
            pill(x0 + w0 + gap, y0, h, -1, G_ACTION, "Shoot", 230, 1);
        }
    }
    if (g_cannon_game) {   /* the cannon game: one button */
        float h = g_ch * 0.062f, w = pill(0, 0, h, -1, G_ACTION, "Fire at the nearest target", 255, 0);
        pill((g_cw - w) * 0.5f, g_ch * 0.86f, h, -1, G_ACTION, "Fire at the nearest target", 230, 1);
    }
    if (g_fishing) {   /* fishing: pull down, circle to reel */
        float h = g_ch * 0.062f, gap = h * 0.25f;
        float w1 = pill(0, 0, h, -1, G_STICK, "Pull down, circle to reel", 255, 0), w2 = pill(0, 0, h, -1, G_ROLL, "Back", 255, 0);
        float x = g_cw - w1 - w2 - gap - g_ch * 0.03f, y = g_ch * 0.04f;   /* (top right: the distance is at the top middle) */
        pill(x, y, h, -1, G_STICK, "Pull down, circle to reel", 240, 1);
        pill(x + w1 + gap, y, h, -1, G_ROLL, "Back", 240, 1);
    }
    if (g_salvage) {   /* the Salvage Arm: how to steer it */
        float h = g_ch * 0.062f, gap = h * 0.25f;
        float w1 = pill(0, 0, h, -1, G_STICK, "Steer, up / down: speed", 255, 0), w2 = pill(0, 0, h, -1, G_ROLL, "Back", 255, 0);
        float x = (g_cw - w1 - w2 - gap) * 0.5f, y = g_ch * 0.05f;
        pill(x, y, h, -1, G_STICK, "Steer, up / down: speed", 240, 1);
        pill(x + w1 + gap, y, h, -1, G_ROLL, "Back", 240, 1);
    }
    float lv; int k = assist_gimmick(&lv);
    u32 ui = gs_ui_mode();
    if (!k || (k == 2 && strcmp(g_ctx_name, "map") && !(ui == 55 && !strcmp(g_ctx_name, "panel")))) return;
    float h = g_ch * 0.07f;
    if (k == 3) return;   /* (the clash's: draw_rub, in every layout) */
    const char *w = k == 1 ? "Mash to shout!" :
                    ui == 55 ? "Open the Sea Chart, then hold to press it onto the crest" :
                    ui == 44 ? "Choose the sea, then hold to press the chart onto the crest" : "Hold to press the chart to the crest";
    int g = k == 1 ? G_ACTION : G_FOLD;
    float pw = pill(0, 0, h, -1, g, w, 255, 0), x = (g_cw - pw) * 0.5f, y = g_ch * 0.80f;
    if (k == 2) y = g_ch * 0.88f;
    pill(x, y, h, -1, g, w, 240, 1);
    if (k == 1) {   /* the voice's level */
        float bw = pw, bh = h * 0.34f, by = y + h + h * 0.18f;
        sc_fill(x, by, bw, bh, 0xFF1B1D24u, 200, bh * 0.5f);
        if (lv > 0.01f) sc_fill(x, by, bw * lv, bh, lv > 0.7f ? 0xFF6BD36Bu : 0xFFF0C040u, 255, bh * 0.5f);
    }
}
/* closing the DS: the picture folds shut along the middle, like a book (g_fold eased) */
void sc_draw_fold(void) {
    extern int g_fold;
    static float amt;
    amt += ((g_fold ? 1.0f : 0.0f) - amt) * 0.18f;
    static int was_fold;
    int starting = g_fold && !was_fold; was_fold = g_fold;
    if (amt < 0.004f && !g_fold) { amt = 0; return; }
    sc_merge_main(); sc_touched_all();
    static u32 *copy, *frozen; static int cn, have_frozen;
    if (cn != g_cw * g_ch) {
        free(copy); free(frozen); cn = g_cw * g_ch;
        copy = malloc(sizeof(u32) * (size_t)cn); frozen = malloc(sizeof(u32) * (size_t)cn); have_frozen = 0;
    }
    /* the picture as the lid starts to close: the game turns the screens off once it
     * sees the lid shut, so the halves fold over what was on them, not a blank screen */
    if (starting) { memcpy(frozen, g_canvas, sizeof(u32) * (size_t)cn); have_frozen = 1; }
    if (have_frozen && (g_fold || amt > 0.35f)) memcpy(copy, frozen, sizeof(u32) * (size_t)cn);
    else memcpy(copy, g_canvas, sizeof(u32) * (size_t)cn);
    int cy = g_ch / 2;
    float keep = 1.0f - amt * 0.985f;   /* each half's height, as a share of its own */
    for (int y = 0; y < g_ch; y++) {
        u32 *row = &g_canvas[y * g_cw];
        int top = y < cy;
        float d = top ? (float)(cy - y) : (float)(y - cy);   /* distance from the fold */
        float span = cy * keep;
        if (d >= span) { for (int x = 0; x < g_cw; x++) row[x] = 0xFF000000u; continue; }
        int sy = top ? cy - (int)(d / keep) : cy + (int)(d / keep);
        if (sy < 0) sy = 0;
        if (sy >= g_ch) sy = g_ch - 1;
        /* darker toward the outer edge as the halves tilt in */
        int dark = (int)(255 * amt * (0.35f + 0.65f * d / (span + 1)));
        const u32 *src = &copy[sy * g_cw];
        for (int x = 0; x < g_cw; x++) row[x] = mix(src[x], 0xFF000000u, dark > 255 ? 255 : dark);
    }
}
/* a short message at the top (save states): shown for about two seconds, then fades */
static char g_toast[96]; static double g_toast_at = -10;

/* a small copy of the picture shown (save-state thumbnails): box-filtered; without
 * the single-screen canvas, the two DS screens side by side */
void single_thumbnail(u32 *out, int tw, int th) {
    extern u32 g_screen[2][192 * 256]; extern int g_single;
    const u32 *cv = g_single && g_canvas && g_cw > 0 ? sc_flat() : NULL;   /* (put together once, not per pixel) */
    for (int y = 0; y < th; y++)
        for (int x = 0; x < tw; x++) {
            u32 r = 0, g = 0, b = 0, n = 0;
            if (cv) {
                int x0 = x * g_cw / tw, x1 = (x + 1) * g_cw / tw, y0 = y * g_ch / th, y1 = (y + 1) * g_ch / th;
                for (int yy = y0; yy < y1; yy += 2) for (int xx = x0; xx < x1; xx += 2) {
                    u32 c = cv[yy * g_cw + xx]; r += (c >> 16) & 255; g += (c >> 8) & 255; b += c & 255; n++;
                }
            } else {   /* 512x192 */
                int sx = x * 512 / tw, sy = y * 192 / th, e = sx >= 256;
                u32 c = g_screen[e][sy * 256 + (sx & 255)]; r = (c >> 16) & 255; g = (c >> 8) & 255; b = c & 255; n = 1;
            }
            if (!n) n = 1;
            out[y * tw + x] = 0xFF000000u | (r / n) << 16 | (g / n) << 8 | (b / n);
        }
}
static int g_toast_gen; static double g_toast_len = 2.6;
void single_toast(const char *msg) { snprintf(g_toast, sizeof g_toast, "%s", msg); g_toast_at = host_seconds(); g_toast_gen++; g_toast_len = 2.6; }
void single_toast_long(const char *msg) { single_toast(msg); g_toast_len = 7.0; }
const char *single_toast_text(int *gen) { *gen = g_toast_gen; return g_toast; }
static float g_fps;
void single_set_fps(float fps) { g_fps = fps; }
static float draw_volume(float top);
float g_caption_bottom;
/* THE INSPECTOR (Settings > Developer > Inspector, Spirit Tracks): where the game is and what it holds, live, to find
 * addresses and check a bug's state without the harness: the scene, room, spawn and the game's name for it; Link's
 * place, hearts, rupees and what he holds; the story flags (the adventure's u32[32] at *0x027E09B8 + 0x14), with the
 * ones that changed since this scene began. Facts after Phantom Tracks' read-only inspector (2026-12-19). */
int g_dev_inspect;
void sc_draw_inspector(void) {
    if (!g_dev_inspect || g_game_ph) return;
    char ln[8][120]; int n = 0;
    {   void game_where(char *out, int len); char w[96]; game_where(w, sizeof w); snprintf(ln[n++], sizeof ln[0], "%s", w); }
    u32 ent = rd32(0x027E09A4u);   /* the current EntranceInfo: scene, room +0x0A, spawn +0x0B */
    if (ent >= 0x02000000u && ent < 0x02400000u)
        snprintf(ln[n++], sizeof ln[0], "scene %d  room %d  spawn %d", (int)(s32)rd32(ent), rd8(ent + 0x0A), rd8(ent + 0x0B));
    {   int x = (s32)rd32(0x027E05CCu), y = (s32)rd32(0x027E05D0u), z = (s32)rd32(0x027E05D4u);   /* Link on foot (20.12) */
        snprintf(ln[n++], sizeof ln[0], "Link %.2f %.2f %.2f", x / 4096.0, y / 4096.0, z / 4096.0); }
    u32 ps = rd32(0x027E0CE0u);
    if (ps >= 0x02000000u && ps < 0x02800000u) {
        int hp = rd8(ps), hmax = rd8(ps + 1);
        u32 inv = rd32(ps + 0x28);
        if (inv >= 0x02000000u && inv < 0x02400000u)
            snprintf(ln[n++], sizeof ln[0], "hearts %d/%d (quarters)  rupees %d  holds %d  keys %d", hp, hmax, (int)rd16(inv + 0x10), (int)(s32)rd32(inv), rd8(inv + 0x17));
    }
    static u32 base[32], seen_scene = 0xFFFFFFFFu; static int have;
    u32 adv = rd32(0x027E09B8u), fl[32]; int nf = 0, ok = adv >= 0x02000000u && adv < 0x02400000u;
    if (ok) {
        for (int i = 0; i < 32; i++) { fl[i] = rd32(adv + 0x14 + 4 * i); for (u32 b = fl[i]; b; b &= b - 1) nf++; }
        u32 key = ent ? rd32(ent) << 16 | rd8(ent + 0x0A) : 0;
        if (!have || key != seen_scene) { memcpy(base, fl, sizeof base); have = 1; seen_scene = key; }
        char ch[100]; int k = 0; ch[0] = 0;
        for (int i = 0; i < 32 && k < 80; i++) for (int b = 0; b < 32 && k < 80; b++) {
            u32 m = 1u << b;
            if ((fl[i] ^ base[i]) & m) k += snprintf(ch + k, sizeof ch - (size_t)k, " %c%d", fl[i] & m ? '+' : '-', i * 32 + b);
        }
        snprintf(ln[n++], sizeof ln[0], "story flags set: %d   changed in this scene:%s", nf, k ? ch : " none");
    }
    float px = g_ch * 0.022f / 14.0f * 1.6f, lh = 16 * px, pad = lh * 0.5f, w = 0;
    for (int i = 0; i < n; i++) { float t = sc_text_width(ln[i], px); if (t > w) w = t; }
    float x = g_ch * 0.02f, y = g_ch * 0.30f;
    sc_fill(x, y, w + 2 * pad, n * lh + 2 * pad, 0xFF101218u, 200, pad);
    for (int i = 0; i < n; i++) sc_draw_text(x + pad, y + pad + i * lh, px, ln[i], i ? 0xFFE8E8E8u : 0xFFF0C040u, 255);
}

void sc_draw_toast(void) {
    float top = g_ch * 0.035f;
    if (g_fps > 0) {   /* F10: the frame rate, and where a frame's time goes */
        char t[460]; int k = snprintf(t, sizeof t, "%.0f fps", g_fps);
        if (perf_busy_ms() > 0) { k += snprintf(t + k, sizeof t - (size_t)k, "   "); perf_line(t + k, (int)sizeof t - k); }
        float h = g_ch * 0.045f, px = h * 0.56f / 16.0f, pad = h * 0.4f;
        float w = sc_text_width(t, px) + 2 * pad, x = (g_cw - w) * 0.5f, y = g_ch * 0.008f;
        sc_fill(x, y, w, h, 0xFF1B1D24u, 170, h * 0.3f);
        sc_draw_text(x + pad, y + (h - 14 * px) / 2 - px, px, t, g_fps > 57 ? 0xFFB8E6A8u : 0xFFF0C040u, 255);
        top = y + h + g_ch * 0.008f;
    }
    if (g_caption_bottom > top) top = g_caption_bottom;
    top = draw_volume(top);
    double age = host_seconds() - g_toast_at;
    if (!g_toast[0] || age > g_toast_len || age < 0) return;
    int a = age < 0.15 ? (int)(255 * age / 0.15) : age > g_toast_len - 0.5 ? (int)(255 * (g_toast_len - age) / 0.5) : 255;
    float h = g_ch * 0.062f, px = h * 0.56f / 16.0f, pad = h * 0.45f;
    float w = sc_text_width(g_toast, px) + 2 * pad, x = (g_cw - w) * 0.5f, y = top;
    sc_fill(x, y, w, h, 0xFF1B1D24u, a * 210 / 256, h * 0.3f);
    sc_draw_text(x + pad, y + (h - 14 * px) / 2 - px, px, g_toast, 0xFFF6F1E4u, a);
}
/* the volume slider (the - / = keys, F9 mute): shown at the top for a moment after a change */
static int g_vol_shown, g_vol_muted; static double g_vol_at = -10;
void single_volume_show(int vol, int muted) { g_vol_shown = vol; g_vol_muted = muted; g_vol_at = host_seconds(); }
static void speaker(float x, float y, float s, u32 c, int a, int muted, int vol) {
    /* a loudspeaker: the box, the cone widening to the right, then sound waves or a cross */
    sc_fill(x, y + s * 0.34f, s * 0.22f, s * 0.32f, c, a, s * 0.04f);
    for (int k = 0; k < 6; k++) { float f = k / 5.0f, hh = s * (0.32f + 0.5f * f); sc_fill(x + s * (0.2f + 0.05f * k), y + (s - hh) / 2, s * 0.06f, hh, c, a, 0); }
    if (muted) {
        for (int k = 0; k < 9; k++) {   /* an x */
            float d = s * 0.055f * k;
            sc_fill(x + s * 0.6f + d, y + s * 0.26f + d, s * 0.1f, s * 0.1f, c, a, s * 0.02f);
            sc_fill(x + s * 1.04f - d, y + s * 0.26f + d, s * 0.1f, s * 0.1f, c, a, s * 0.02f);
        }
        return;
    }
    int waves = vol <= 0 ? 0 : vol < 40 ? 1 : vol < 75 ? 2 : 3;
    for (int w = 0; w < waves; w++) {   /* arcs as short bars round the cone's mouth */
        float r = s * (0.18f + 0.14f * w), cx = x + s * 0.5f, cy = y + s * 0.5f;
        for (int k = -3; k <= 3; k++) {
            float ang = k * 0.22f, px = cx + r * cosf(ang), py = cy + r * sinf(ang);
            sc_fill(px, py - s * 0.035f, s * 0.06f, s * 0.07f, c, a, s * 0.02f);
        }
    }
}
static float draw_volume(float top) {   /* returns where a message below it may start */
    double age = host_seconds() - g_vol_at, len = 1.6;
    if (age < 0 || age > len) return top;
    int a = age < 0.1 ? (int)(255 * age / 0.1) : age > len - 0.4 ? (int)(255 * (len - age) / 0.4) : 255;
    float h = g_ch * 0.07f, px = h * 0.5f / 16.0f, pad = h * 0.35f, ic = h * 0.62f, bw = g_ch * 0.34f, bh = h * 0.16f;
    char t[16]; snprintf(t, sizeof t, g_vol_muted ? "Muted" : "%d%%", g_vol_shown);
    float tw = sc_text_width("Muted", px);
    float w = pad + ic * 1.2f + pad * 0.7f + bw + pad * 0.8f + tw + pad, x = (g_cw - w) * 0.5f, y = top;
    sc_fill(x, y, w, h, 0xFF1B1D24u, a * 215 / 256, h * 0.3f);
    speaker(x + pad, y + (h - ic) / 2, ic, 0xFFF6F1E4u, a, g_vol_muted, g_vol_shown);
    float bx = x + pad + ic * 1.2f + pad * 0.7f, by = y + (h - bh) / 2, fw = bw * g_vol_shown / 100.0f;
    sc_fill(bx, by, bw, bh, 0xFF4A4D58u, a, bh / 2);
    if (fw > 0) sc_fill(bx, by, fw, bh, g_vol_muted ? 0xFF8A8D96u : 0xFFF0C46Au, a, bh / 2);
    float kn = h * 0.36f;   /* the knob */
    sc_fill(bx + fw - kn / 2, y + (h - kn) / 2, kn, kn, g_vol_muted ? 0xFFB8BAC2u : 0xFFFFF4D6u, a, kn / 2);
    sc_draw_text(bx + bw + pad * 0.8f, y + (h - 14 * px) / 2 - px, px, t, 0xFFF6F1E4u, a);
    return y + h + g_ch * 0.01f;
}
/* the Temple of the Ocean King's sand timer, under the hearts: the game shows it only
 * on its map screen (here the corner map, small, or gone when that is hidden) */
int g_tok_timer_hud;   /* settings (an enhancement, off by default) */
static float g_tok_bottom;   /* (the sand timer's bottom edge this frame, 0: none) */
static void draw_tok_timer(void) {
    u32 left;
    if (!g_tok_timer_hud || !assist_tok_timer(&left)) return;
    u32 sec = (left + 59) / 60;
    char t[16]; snprintf(t, sizeof t, "%u:%02u", sec / 60, sec % 60);
    float h = g_ch * 0.062f, px = h * 0.62f / 16.0f, pad = h * 0.3f, ih = h * 0.66f, iw = ih * 0.62f;
    float w = pad + iw + pad * 0.8f + sc_text_width(t, px) + pad, x = g_ch * 0.02f, y = g_ch * 0.115f;
    int low = sec <= 60, a = 235;
    if (low && (g_frames / 20) % 2) a = 160;   /* the last minute: it pulses */
    sc_fill(x, y, w, h, 0xFF1B1D24u, a * 200 / 256, h * 0.3f);
    /* an hourglass: two sand triangles in a frame */
    float ix = x + pad, iy = y + (h - ih) / 2;
    u32 frame = 0xFFE8D9A8u, sand = low ? 0xFFF06A50u : 0xFFF0C040u;
    sc_fill(ix, iy, iw, ih * 0.1f, frame, a, 0); sc_fill(ix, iy + ih * 0.9f, iw, ih * 0.1f, frame, a, 0);
    for (int k = 0; k < 8; k++) {   /* each half narrows toward the waist */
        float f = (float)k / 8, ww = iw * 0.8f * (1 - f) + iw * 0.12f, hh = ih * 0.4f / 8;
        sc_fill(ix + (iw - ww) / 2, iy + ih * 0.1f + hh * k, ww, hh + 0.5f, k >= 4 ? sand : 0x40FFFFFFu, a, 0);
        sc_fill(ix + (iw - ww) / 2, iy + ih * 0.9f - hh * (k + 1), ww, hh + 0.5f, sand, a, 0);
    }
    sc_draw_text(ix + iw + pad * 0.8f, y + (h - 14 * px) / 2 - px, px, t, low ? 0xFFFF8A70u : 0xFFF6F1E4u, a);
    g_tok_bottom = y + h;
}
/* a dungeon's small keys under the hearts (the DS shows them on the map screen's
 * corner, here a smudge in the corner map): the game's own small-key icon (a sprite on
 * the map screen, found by assist.c) once per key, at a whole-number scale near the
 * hearts' size; below the hearts' rows (8 hearts a row) and the sand timer */
int g_keys_n, g_keys_obj = -1, g_keys_drawn = -100;
static void draw_keys(int a) {
    if (!g_game_ph || g_keys_n <= 0 || g_keys_obj == -1 || a <= 0) return;
    static u32 img[64 * 64]; static int iw, ih; int w, h;
    int gpu2d_obj_image(int e, int i, u32 *out, int maxw, int maxh, int *pw, int *ph);
    if (g_keys_obj >= 0) { if (!gpu2d_obj_image(gpu_a_on_top() ? 0 : 1, g_keys_obj, img, 64, 64, &iw, &ih)) return; }
    else if (iw <= 0) return;   /* (-2: held through a frame without the sprite: the last picture) */
    w = iw; h = ih;
    int x0 = w, x1 = -1, y0 = h, y1 = -1;   /* its opaque part */
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) if (img[y * w + x] >> 24) { if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; }
    if (x1 < 0) return;
    int kw = x1 - x0 + 1, kh = y1 - y0 + 1;
    float sc = floorf(g_ch / 300.0f + 0.5f); if (sc < 1) sc = 1;
    u32 pm = rd32(0x027E0FBCu); int hearts = pm >= 0x02000000u && pm < 0x02400000u ? rd16(pm) / 4 : 8, rows = hearts > 8 ? 2 : 1;
    float y = (rows * 9 + 4) * (float)g_ch / 192.0f;
    if (g_tok_bottom > 0) y = g_tok_bottom + g_ch * 0.012f;
    float x = g_ch * 0.02f;
    for (int k = 0; k < g_keys_n; k++, x += (kw + 1) * sc)
        ROLE(R2D_HUD, sc_blit(img, w, h, x0, y0, kw, kh, x, y, kw * sc, kh * sc, a, 0, 0, 1));
    g_keys_drawn = (int)g_frames;
}
/* Spirit Tracks: the Tears of Light and small keys in a row under the hearts (assist_st.c finds the game's own sprites on
 * the map screen and hides them there while this draws them); the same whole-number scale as Phantom Hourglass's keys */
extern int g_st_cnt_e, g_st_tears[3], g_st_ntears, g_st_keys[8], g_st_nkeys, g_st_cnt_drawn, g_st_hearts_bottom;
static void draw_st_counters(int a) {
    if (g_game_ph || a <= 0 || g_st_cnt_e < 0 || (!g_st_ntears && !g_st_nkeys)) return;
    int gpu2d_obj_image(int e, int i, u32 *out, int maxw, int maxh, int *pw, int *ph);
    float sc = floorf(g_ch / 300.0f + 0.5f); if (sc < 1) sc = 1;
    float x = g_ch * 0.02f, y = (g_st_hearts_bottom + 3) * (float)g_ch / 192.0f;
    static u32 img[16 * 16];
    for (int k = 0; k < g_st_ntears + g_st_nkeys; k++) {
        int i = k < g_st_ntears ? g_st_tears[k] : g_st_keys[k - g_st_ntears], w, h;
        if (k == g_st_ntears && k) x += 5 * sc;   /* (a gap between the Tears and the keys) */
        if (!gpu2d_obj_image(g_st_cnt_e, i, img, 16, 16, &w, &h)) continue;
        int x0 = w, x1 = -1, y0 = h, y1 = -1;
        for (int yy = 0; yy < h; yy++) for (int xx = 0; xx < w; xx++)
            if (img[yy * w + xx] >> 24) { if (xx < x0) x0 = xx; if (xx > x1) x1 = xx; if (yy < y0) y0 = yy; if (yy > y1) y1 = yy; }
        if (x1 < 0) continue;
        int kw = x1 - x0 + 1, kh = y1 - y0 + 1;
        const u32 *hd = ui2d_object(g_st_cnt_e, i, (int)sc); int n = (int)sc;
        if (hd) {   /* (its smooth edge reaches one DS pixel further) */
            int l = x0 > 0, t = y0 > 0, r = x1 < w - 1, b = y1 < h - 1;
            ROLE(R2D_HUD, sc_blit(hd, w * n, h * n, (x0 - l) * n, (y0 - t) * n, (kw + l + r) * n, (kh + t + b) * n, x - l * sc, y + ((16 - kh) * 0.5f - t) * sc, (kw + l + r) * sc, (kh + t + b) * sc, a, 0, 0, 1));
        } else
        ROLE(R2D_HUD, sc_blit(img, w, h, x0, y0, kw, kh, x, y + (16 - kh) * 0.5f * sc, kw * sc, kh * sc, a, 0, 0, 1));
        x += (kw + 1) * sc;
    }
    g_st_cnt_drawn = (int)g_frames;
}
/* Spirit Tracks' place-name card ("Castle Town" on entering): a row of palette-15 sprites across the touch screen's
 * upper part (DS y ~41..73, x 16..240). The corner map and its Map / Hide labels sit in the same band, so they step
 * aside while it shows (and overlaps them), as a game's own hints give way to its title cards. */
int sc_place_card(int *cx0, int *cy0, int *cx1, int *cy1) {
    if (g_game_ph) return 0;
    int e = gpu_a_on_top() ? 1 : 0, n = 0, x0 = 999, x1 = -999; *cy0 = 999; *cy1 = -999;
    for (int i = 0; i < 128; i++) {
        const u8 *o = &g_oam[(e ? 0x400 : 0) + i * 8];
        if ((o[1] & 3) == 2 || (o[5] >> 4) != 15) continue;
        int y = o[0]; if (y >= 192) y -= 256;
        int x = o[2] | (o[3] & 1) << 8; if (x >= 256) x -= 512;
        if (y < 16 || y > 96) continue;
        n++; if (x < x0) x0 = x; if (x + 64 > x1) x1 = x + 64;
        if (y < *cy0) *cy0 = y;
        if (y + 32 > *cy1) *cy1 = y + 32;
    }
    *cx0 = x0; *cx1 = x1;
    return n >= 4 && x1 - x0 >= 120;
}
/* Item icons from the 3D models (itemicons.c): where assist.c found the DS's picture of an item (now hidden), the
 * model's picture, a little larger than the DS's (the models fill their square less tightly than pixel art); then
 * what the DS drew over the item (counts), again on top. */
#include "itemicons.h"
static void draw_item_icons(int a) {
    if (!g_icon_nhits || !g_touch_ok || a <= 0) return;
    int gpu2d_obj_wide_dx(int e, int i);
    int gpu2d_obj_image(int e, int i, u32 *out, int maxw, int maxh, int *pw, int *ph);
    float s = g_touch_place.s;
    for (int k = 0; k < g_icon_nhits; k++) {
        const IconHit *t = &g_icon_hits[k];
        if (t->engine != g_touch_place.engine) continue;
        int dx = g_touch_place.wide ? gpu2d_obj_wide_dx(t->engine, t->obj) : 0;
        float side = (float)(t->w > t->h ? t->w : t->h) * s * 1.3f;
        float cx = g_touch_place.x + (t->x + dx + t->w * 0.5f) * s, cy = g_touch_place.y + (t->y + t->h * 0.5f) * s;
        const u32 *px = itemicon_get(t->model, (int)ceilf(side), t->yaw, t->pitch, t->roll, t->fit);
        if (!px) continue;
        int n = itemicon_size_of(px);
        ROLE(R2D_NONE, sc_blit(px, n, n, 0, 0, n, n, cx - side * 0.5f, cy - side * 0.5f, side, side, a, 0, 0, 1));
    }
    static u32 img[64 * 64];
    for (int k = 0; k < g_icon_nover; k++) {
        const IconHit *v = &g_icon_over[k];
        int w, h;
        if (v->engine != g_touch_place.engine || !gpu2d_obj_image(v->engine, v->obj, img, 64, 64, &w, &h)) continue;
        int dx = g_touch_place.wide ? gpu2d_obj_wide_dx(v->engine, v->obj) : 0;
        ROLE(R2D_HUD, sc_blit(img, w, h, 0, 0, w, h, g_touch_place.x + (v->x + dx) * s, g_touch_place.y + v->y * s, w * s, h * s, a, 0, 0, 1));
    }
}
/* Cinema bars (Settings > Display, off by default): in a cutscene the game letterboxes (window 0 opened as a band
 * across the screen, the DS's own bars above and below it), black bars ease in across the whole picture down to
 * 2.39:1, so the wide picture is framed like a film; they ease out with the game's. An idea from the Phantom Tracks
 * port (their cutscene bars); drawn over the 3D only (text boxes and the HUD come after). */
int g_cinema_bars;
void sc_cinema_bars(void) {
    static float t; static int env = -2;
    if (env == -2) env = getenv("PH_CINEMA") ? atoi(getenv("PH_CINEMA")) : -1;   /* (tests) */
    if (env >= 0) g_cinema_bars = env;
    u32 dc; memcpy(&dc, &g_io9[0], 4);
    u16 wv; memcpy(&wv, &g_io9[0x44], 2);
    int y0 = wv >> 8, y1 = wv & 0xFF;
    int cine = g_cinema_bars && (dc & 0x2000) && y0 > 8 && y1 > y0 + 40 && y1 <= 184;
    t += ((cine ? 1.0f : 0.0f) - t) * 0.12f;
    if (t < 0.01f) { t = cine ? t : 0; if (!cine) return; }
    float target = g_cw / 2.39f, bar = (g_ch - target) * 0.5f;
    if (bar <= 0) return;
    bar = floorf(bar * t);
    sc_fill(0, 0, (float)g_cw, bar, 0xFF000000u, 256, 0);
    sc_fill(0, (float)g_ch - bar, (float)g_cw, bar + 1, 0xFF000000u, 256, 0);
}
/* a RUB! sword clash (assist.c rub_frame): mash to rub, and how far it is won; drawn whatever the layout (the clash can
 * come in a scene the field HUD isn't drawn in) */
void sc_draw_rub(void) {
    float lv; int k = assist_gimmick(&lv);
    if (single_env.rublog && g_frames % 20 == 0) fprintf(stderr, "[rub] draw k %d lv %.2f ctx %s\n", k, lv, g_ctx_name);
    if (k != 3) return;
    float h = g_ch * 0.07f; const char *w = "Mash to rub!";
    float pw = pill(0, 0, h, -1, G_ACTION, w, 255, 0), x = (g_cw - pw) * 0.5f, y = g_ch * 0.78f;
    pill(x, y, h, -1, G_ACTION, w, 240, 1);
    float bh = h * 0.34f, by = y + h + h * 0.18f;
    sc_fill(x, by, pw, bh, 0xFF1B1D24u, 200, bh * 0.5f);
    if (lv > 0.01f) sc_fill(x, by, pw * lv, bh, lv > 0.7f ? 0xFF6BD36Bu : 0xFFF0C040u, 255, bh * 0.5f);
}
void sc_draw_field_hud(void) {
    draw_gimmicks();
    g_tok_bottom = 0;
    draw_tok_timer();
    if (g_touch_ok) draw_item_icons(256);   /* (with the HUD's own fades: the DS's pictures it replaces have none of the port's) */
    if (g_hud_alpha && g_touch_ok) draw_keys(g_hud_alpha);
    if (g_hud_alpha && g_touch_ok) draw_st_counters(g_hud_alpha);
    if (!g_hud_alpha || !g_touch_ok) return;
    int a = g_hud_alpha;
    float h = g_ch * 0.062f, gap = h * 0.22f;
    /* beside the corner map's top-left corner (where the map is, or was) */
    float mh = sc_mini_h(), mw = mh * 244 / 170, mx = sc_mini_x(mw), my = sc_mini_top();
    const char *mini = g_mini_hidden ? "Show" : "Hide";
    float w1 = pill(0, 0, h, ICON_MAP, G_MAP, "Map", a, 0), w2 = pill(0, 0, h, -1, G_MINI, mini, a, 0);
    float wmax = w1 > w2 ? w1 : w2, x = g_mini_hidden ? g_cw - g_ch * 0.025f - wmax : mx - gap - wmax;   /* hidden: into the corner */
    if (mx < g_cw * 0.5f) x = g_mini_hidden ? g_ch * 0.025f : mx + mw + gap;   /* map on the left (ST trains): buttons to its right */
    int fa = g_mini_hidden ? a : (int)(a * (g_mini_aside ? g_mini_fade : 0.35f + 0.65f * g_mini_fade));
    g_minihint.x = x; g_minihint.y = my; g_minihint.w = wmax; g_minihint.h = 2 * h + gap; g_minihint.at = g_frames;
    pill(x + wmax - w1, my, h, ICON_MAP, G_MAP, "Map", fa, 1); sc_hit(x + wmax - w1, my, w1, h, HUD_MAP);
    pill(x + wmax - w2, my + h + gap, h, -1, G_MINI, mini, fa, 1); sc_hit(x + wmax - w2, my + h + gap, w2, h, HUD_MINI);
    {   /* Goron Temple: the key that taps the game's Link / Gongoron button, beside that button
         * (it is drawn at the top centre: DS pixels 112..143 x 0..31 of the touch screen) */
        int gon;
        if (assist_partner_icon(&gon)) {
            float s = g_ch / 192.0f, cy = 16 * s, ph = h * 0.92f;
            pill(g_cw * 0.5f + 18 * s, cy - ph * 0.5f, ph, -1, G_PARTNER, gon ? "Link" : "Gongoron", a, 1);
        }
    }
    if (!g_game_ph) {   /* Tower of Spirits, Zelda in a Phantom: the Zelda key beside the game's own icons
                         * (bottom left of the touch screen: "Call" when she is away, the view icon under it) */
        int assist_st_zelda(int *, int *, int *, int *, int *, int *, int *, int *);
        int vx0, vy0, vx1, vy1, call, cx1, steer, viewed;
        if (assist_st_zelda(&vx0, &vy0, &vx1, &vy1, &call, &cx1, &steer, &viewed)) {
            float s = g_ch / 192.0f, ph = h * 0.92f;
            /* (steer: 0 Link has the stick, 1 Zelda has it (free move), 2 default move (her path is drawn), 3 drawing) */
            /* (default move: 2 a press arms her path, 3 drawn with the key held, 4 armed: the stick draws, 5 drawing) */
            const char *w = steer == 1 ? "Back to Link" : steer == 2 ? "Draw her path" : steer == 3 ? "Let go: she walks it" :
                            steer == 4 ? "Steer: her path" : steer == 5 ? "Let go: she walks it" : "Control Zelda";
            pill(vx1 * s + gap, (vy0 + vy1) * 0.5f * s - ph * 0.5f, ph, -1, steer >= 4 ? G_STICK : G_PARTNER, w, a, 1);
            if (call >= 0 && !viewed && (steer == 0 || steer == 2)) pill(cx1 * s + gap, call * s - ph * 0.5f, ph, -1, G_PARTNER, "Hold: call", a, 1);
        }
        int assist_st_riding(void);
        int r = assist_st_riding();
        if (r) {   /* Link aboard her shield: the game hides her icons; what the keys do, where they were */
            float ph = h * 0.92f, x = g_ch * 0.03f, y = g_ch - ph - g_ch * 0.04f;
            const char *w = r == 2 ? "Back to Link" : r == 3 ? "Draw her path" : "Move Zelda";
            float w1 = pill(x, y, ph, -1, G_PARTNER, w, a, 1);
            pill(x + w1 + gap, y, ph, -1, G_ROLL, "Hop off", a, 1);
        }
    }
    /* at sea, steering: the sailing controls down the left side */
    if (assist_sea_camera()) {
        static u64 since; static u64 last_seen;
        if (g_frames - last_seen > 30) since = g_frames;
        last_seen = g_frames;
        int words = g_frames - since < 600 || assist_sea_slow();
        static const struct { int ic, g; const char *w; } row[] = {
            {ICON_WHEEL, G_STICK, "Steer"}, {ICON_ANCHOR, G_SLASH, "Stop / Go"}, {ICON_CANNON, G_ACTION, "Cannon"},
            {ICON_JUMP, G_ROLL, "Jump"}, {ICON_CAMERA, G_CAM, "Camera"}, {ICON_CANNON, G_IBAR, "Hold: aim"}},
          aimrow[] = {   /* (the crosshair held: assist.c sea_frame) */
            {ICON_CANNON, G_STICK, "Aim"}, {ICON_CANNON, G_ACTION, "Fire"}, {ICON_JUMP, G_ROLL, "Jump"}, {ICON_CAMERA, G_CAM, "Camera"}};
        float rh = g_ch * 0.058f, y = g_ch * 0.17f;
        int assist_sea_boss(void), boss = assist_sea_boss();   /* (the Massive Eye's fight: the engine is soaked, the cannon is all there is) */
        int assist_sea_aiming(float *x, float *y), aiming = !boss && assist_sea_aiming(NULL, NULL);
        extern int g_sea_aim_mode;
        int nrow = aiming ? 4 : g_sea_aim_mode ? 6 : 5;
        for (int i = 0; i < nrow; i++) {
            int ic = aiming ? aimrow[i].ic : row[i].ic, gl = aiming ? aimrow[i].g : row[i].g;
            const char *w = aiming ? aimrow[i].w : row[i].w;
            if (boss && ic != ICON_CANNON) continue;
            if (boss && i == 5) continue;
            pill(g_ch * 0.02f, y, rh, ic, gl, words || boss || aiming ? (boss ? "Cannon: the nearest eye" : w) : NULL, a * 7 / 8, 1);
            y += rh + rh * 0.22f;
        }
    }
}
/* THE SHOP LEDGER (shops, single-screen): the DS shows the shopkeeper on the upper
 * screen and the wares on a counter below, touched where they stand. Here it is one
 * board: the shopkeeper and what she says on the left, the wares as a list on the
 * right with their names and the game's own prices (assist.c asks each ware), moved
 * through with the stick / D-pad and picked with Action; Buy and Leave (or Put back)
 * as buttons. The game itself still runs the shop: a pick, a Buy, a Quit are its own
 * touches, made by assist.c. */
static const char *const k_ware_name[23] = {
    "?", "Sold out", "Bombs", "Arrows", "Bombchus", "Heart Container", "Bomb Bag", "Quiver",
    "Bombchu Bag", "Ship Part", "Treasure", "Courage Gem", "Power Gem", "Wisdom Gem",
    "Wooden Shield", "Red Potion", "Purple Potion", "Yellow Potion", "Big Bomb Bag",
    "Big Quiver", "Big Bombchu Bag", "Ship", "Ship"};
/* Spirit Tracks: the game's own rupee (the shop's wallet icon at the touch screen's top left, two sprites; assist_st.c
 * copies them once seen: 2026-12-19, "drawing the in-game rupee sprites for the shop now instead of the custom one").
 * Its opaque part, at a whole-number scale near the height asked for. Until it has been seen, the drawn one below. */
extern u32 g_st_rupee_px[16 * 24]; extern int g_st_rupee_ok;
static int st_rupee_box(int *x0, int *y0, int *w, int *h) {
    if (g_game_ph || !g_st_rupee_ok) return 0;
    int a = 16, b = 24, c = -1, d = -1;
    for (int y = 0; y < 24; y++) for (int x = 0; x < 16; x++) if (g_st_rupee_px[y * 16 + x] >> 24) { if (x < a) a = x; if (x > c) c = x; if (y < b) b = y; if (y > d) d = y; }
    if (c < 0) return 0;
    *x0 = a; *y0 = b; *w = c - a + 1; *h = d - b + 1; return 1;
}
static float rupee_scale(float h, int hh) {   /* (as tall as asked; a whole number when near one, so the pixels stay even) */
    float s = h / hh, r = floorf(s + 0.5f);
    if (r >= 1 && fabsf(s - r) < 0.25f) s = r;
    return s < 0.5f ? 0.5f : s;
}
static float rupee_w(float h) {
    int x0, y0, w, hh;
    if (st_rupee_box(&x0, &y0, &w, &hh)) return floorf(w * rupee_scale(h, hh));
    return 8 * floorf(h / 13.0f);
}
/* one text background's pixels over a DS rectangle (0xAARRGGBB, 0 where the layer is see-through): the game's own 2D
 * picture of something, read from VRAM as the engine would draw it (the layer's scroll applied; affine and bitmap layers
 * give nothing). Returns 0 when that layer is off or not a text layer. */
int single_bg_crop(int e, int bg, int x0, int y0, int w, int h, u32 *out) {
    u32 dc; memcpy(&dc, &g_io9[e ? 0x400 : 0], 4);
    if (!(dc & (0x100u << bg))) return 0;
    int mode = dc & 7;
    if (bg == 3 && mode >= 1) return 0;
    if (bg == 2 && (mode == 2 || mode >= 4)) return 0;
    if (bg == 0 && (dc & 8) && !e) return 0;   /* (BG0 is the 3D) */
    u16 cnt; memcpy(&cnt, &g_io9[(e ? 0x400 : 0) + 0x08 + bg * 2], 2);
    u16 hofs, vofs; memcpy(&hofs, &g_io9[(e ? 0x400 : 0) + 0x10 + bg * 4], 2); memcpy(&vofs, &g_io9[(e ? 0x400 : 0) + 0x12 + bg * 4], 2);
    hofs &= 0x1FF; vofs &= 0x1FF;
    u32 charbase = ((cnt >> 2) & 15) * 0x4000 + (e ? 0 : ((dc >> 24) & 7) * 0x10000);
    u32 scrbase = ((cnt >> 8) & 31) * 0x800 + (e ? 0 : ((dc >> 27) & 7) * 0x10000);
    int c256 = cnt & 0x80, size = cnt >> 14, bw = (size & 1) ? 512 : 256, bh = (size & 2) ? 512 : 256;
    #define BGV(o) (e ? vram_bg_b((o) & 0x1FFFF) : vram_bg_a((o) & 0x7FFFF))
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) {
        int xx = (x0 + i + hofs) & (bw - 1), yy = (y0 + j + vofs) & (bh - 1);
        u32 block = (xx >= 256 ? 1 : 0) + (yy >= 256 ? (bw == 512 ? 2 : 1) : 0);
        u32 me = scrbase + block * 0x800 + ((yy & 255) >> 3) * 64 + ((xx & 255) >> 3) * 2;
        u16 ent; memcpy(&ent, BGV(me), 2);
        int tile = ent & 0x3FF, px = xx & 7, py = yy & 7;
        if (ent & 0x400) px = 7 - px;
        if (ent & 0x800) py = 7 - py;
        int ci, idx;
        if (c256) { ci = *BGV(charbase + tile * 64 + py * 8 + px); idx = ci; }   /* (extended palettes not read: 8-bit layers use the plain one here) */
        else { u8 bb = *BGV(charbase + tile * 32 + py * 4 + (px >> 1)); ci = (px & 1) ? bb >> 4 : bb & 15; idx = (ent >> 12) * 16 + ci; }
        u32 c = 0;
        if (ci) { u16 col; memcpy(&col, &g_pal[(e ? 0x400 : 0) + idx * 2], 2);
            u32 r = (col & 31) * 255 / 31, g = ((col >> 5) & 31) * 255 / 31, b2 = ((col >> 10) & 31) * 255 / 31;
            c = 0xFF000000u | r << 16 | g << 8 | b2; }
        out[j * w + i] = c;
    }
    #undef BGV
    return 1;
}
/* The game's own rupee picture: the shop's Rupee counter on the touch screen has it as one sprite (Phantom Hourglass:
 * a 32x32 sprite holding the green gem). It is found by what it looks like (a hash of the sprite's picture, as the
 * item icons are), cut to its drawn pixels and kept for the session; until it has been seen, the board draws its own
 * pixel-art copy. PH_RUPEELOG=1 logs the hashes of the candidates (to add another game's or another picture's). */
#define RUPEE_HASHES 0x5dd280c3383b979full /* PH: the shop's counter (13x20 drawn) */
static u32 g_rupee_px[32 * 32]; static int g_rupee_w, g_rupee_h;
/* The counter's digits: sprites beside the rupee, one per digit (PH: 16x16, 9 px apart). All ten are in VRAM, one
 * after another (tile = first + stride x digit), so once the wallet's own digits tell which tile is which digit, every
 * digit can be read out of VRAM as the engine would draw it. Kept with the rows the ten share (their union). */
static u32 g_dig_px[10][32 * 32]; static int g_dig_ok, g_dig_w, g_dig_h, g_dig_adv, g_dig_x0, g_dig_x1;
static void digits_capture(int e, int rx, int ry, int wallet) {
    char want[16]; if (wallet < 0) return; snprintf(want, sizeof want, "%d", wallet);
    int n = 0, xs[16], ts[16], at[16][3];
    for (int i = 0; i < 128 && n < 16; i++) {   /* the digits: same-size sprites in the counter's row, right of the rupee */
        const u8 *o = &g_oam[(e ? 0x400 : 0) + i * 8];
        int a0 = o[0] | o[1] << 8, a1 = o[2] | o[3] << 8, a2 = o[4] | o[5] << 8;
        if ((a0 & 0x300) == 0x200 || (a0 & 0x100) || ((a0 >> 10) & 3) >= 2) continue;   /* (hidden, affine, window / bitmap) */
        int x = a1 & 0x1FF, y = a0 & 0xFF; if (x >= 256) x -= 512; if (y >= 192) y -= 256;
        if (y < ry - 12 || y > ry + 24 || x <= rx || x > rx + 110) continue;
        int k = n++; xs[k] = x; ts[k] = a2 & 0x3FF; at[k][0] = a0; at[k][1] = a1; at[k][2] = a2;
    }
    for (int i = 1; i < n; i++) for (int j = i; j > 0 && xs[j] < xs[j - 1]; j--) {   /* (by x) */
        int t; t = xs[j]; xs[j] = xs[j - 1]; xs[j - 1] = t; t = ts[j]; ts[j] = ts[j - 1]; ts[j - 1] = t;
        for (int q = 0; q < 3; q++) { t = at[j][q]; at[j][q] = at[j - 1][q]; at[j - 1][q] = t; }
    }
    {   /* the digits are the group of one look (shape, size, colours, row) with as many sprites as the wallet has digits
         * (the counter's plaque behind them is other sprites) */
        int m = 0, len = (int)strlen(want);
        for (int g = 0; g < n && !m; g++) {
            int key0 = at[g][0] & 0xE0FF, key1 = at[g][1] & 0xC000, key2 = at[g][2] & 0xF000, c = 0;
            for (int k = 0; k < n; k++) if ((at[k][0] & 0xE0FF) == key0 && (at[k][1] & 0xC000) == key1 && (at[k][2] & 0xF000) == key2) c++;
            if (c != len) continue;
            for (int k = 0; k < n; k++) if ((at[k][0] & 0xE0FF) == key0 && (at[k][1] & 0xC000) == key1 && (at[k][2] & 0xF000) == key2) {
                xs[m] = xs[k]; ts[m] = ts[k]; at[m][0] = at[k][0]; at[m][1] = at[k][1]; at[m][2] = at[k][2]; m++;
            }
        }
        n = m;
    }
    if (single_env.rupeelog) { fprintf(stderr, "[digits] e%d rupee %d,%d wallet %s:", e, rx, ry, want); for (int k = 0; k < n; k++) fprintf(stderr, " %d,t%d,a0 %04x a1 %04x a2 %04x", xs[k], ts[k], at[k][0], at[k][1], at[k][2]); fprintf(stderr, "\n"); }
    if (n < 1 || n != (int)strlen(want)) return;
    static const u8 k_dim[3][4][2] = {{{8,8},{16,16},{32,32},{64,64}}, {{16,8},{32,8},{32,16},{64,32}}, {{8,16},{8,32},{16,32},{32,64}}};
    int shp = (at[0][0] >> 14) & 3, sz = (at[0][1] >> 14) & 3; if (shp == 3) return;
    int W = k_dim[shp][sz][0], H = k_dim[shp][sz][1], c256 = (at[0][0] >> 13) & 1, pal = (at[0][2] >> 12) & 15;
    if (W > 32 || H > 32) return;
    for (int k = 1; k < n; k++) if (((at[k][0] ^ at[0][0]) & 0xE000) || ((at[k][1] ^ at[0][1]) & 0xC000) || ((at[k][2] ^ at[0][2]) & 0xF000)) return;
    u32 dc; memcpy(&dc, &g_io9[e ? 0x400 : 0], 4);
    if (!(dc & 0x10)) return;   /* (1D sprite mapping only) */
    int bnd = (dc >> 20) & 3, unit = 32 << bnd, bytes = W * H * (c256 ? 8 : 4) / 8;
    if (bytes % unit) return;
    int stride = bytes / unit, d0 = want[0] - '0', t0 = ts[0] - stride * d0;
    if (t0 < 0) return;
    for (int k = 0; k < n; k++) if (ts[k] != t0 + stride * (want[k] - '0')) return;   /* (not the counter's digits) */
    int adv = n > 1 ? xs[1] - xs[0] : W * 9 / 16;
    for (int k = 2; k < n; k++) if (xs[k] - xs[k - 1] != adv) return;
    int ymin = H, ymax = -1, xmin = W, xmax = -1;
    for (int d = 0; d < 10; d++) {
        u32 base = (u32)(t0 + stride * d) * (u32)unit;
        for (int py = 0; py < H; py++) for (int px = 0; px < W; px++) {
            int tile = (py >> 3) * (W >> 3) + (px >> 3), ci;
            u32 off = base + (u32)tile * (c256 ? 64u : 32u) + (u32)((py & 7) * (c256 ? 8 : 4)) + (u32)(c256 ? (px & 7) : ((px & 7) >> 1));
            u8 b = *(e ? vram_obj_b(off & 0x1FFFF) : vram_obj_a(off & 0x3FFFF));
            ci = c256 ? b : ((px & 1) ? b >> 4 : b & 15);
            u32 c = 0;
            if (ci) { u16 col; memcpy(&col, &g_pal[(e ? 0x600 : 0x200) + (c256 ? ci : pal * 16 + ci) * 2], 2);
                c = 0xFF000000u | ((col & 31) * 255 / 31) << 16 | (((col >> 5) & 31) * 255 / 31) << 8 | ((col >> 10) & 31) * 255 / 31;
                if (py < ymin) ymin = py;
                if (py > ymax) ymax = py;
                if (px < xmin) xmin = px;
                if (px > xmax) xmax = px; }
            g_dig_px[d][py * 32 + px] = c;
        }
    }
    if (ymax < 0) return;
    g_dig_w = W; g_dig_h = ymax - ymin + 1; g_dig_adv = adv; g_dig_x0 = xmin; g_dig_x1 = xmax + 1;
    for (int d = 0; d < 10; d++) {   /* the shared rows to the top, rows 32 wide */
        if (ymin) memmove(g_dig_px[d], g_dig_px[d] + ymin * 32, (size_t)g_dig_h * 32 * 4);
    }
    g_dig_ok = 1;
}
static void rupee_find(int wallet) {
    int gpu2d_obj_tight(int e, int i, int *x0, int *y0, int *x1, int *y1);
    static const u64 k_rupee_hash[] = { RUPEE_HASHES };
    int logit = single_env.rupeelog;
    if (g_rupee_w && g_dig_ok && !logit) return;
    int gpu2d_obj_image(int e, int i, u32 *out, int maxw, int maxh, int *pw, int *ph);
    static u32 img[64 * 64];
    int fe = -1, fx = 0, fy = 0;
    for (int e = 0; e < 2; e++) for (int i = 0; i < 128; i++) {
        int x0, y0, x1, y1, w, h;
        if (!gpu2d_obj_tight(e, i, &x0, &y0, &x1, &y1)) continue;
        if (x1 - x0 < 6 || y1 - y0 < 10 || x1 - x0 > 24 || y1 - y0 > 32) continue;
        if (!gpu2d_obj_image(e, i, img, 64, 64, &w, &h) || w > 32 || h > 32) continue;
        u64 hh = 1469598103934665603ull;
        for (int k = 0; k < w * h; k++) { u32 c = img[k] >> 24 ? img[k] : 0; hh = (hh ^ c) * 1099511628211ull; }
        if (logit && g_frames % 60 == 0) fprintf(stderr, "[rupee] 0x%016llxull engine %d obj %d tight %d,%d-%d,%d\n", (unsigned long long)hh, e, i, x0, y0, x1, y1);
        for (size_t k = 0; k < sizeof k_rupee_hash / sizeof k_rupee_hash[0]; k++) {
            if (!k_rupee_hash[k] || k_rupee_hash[k] != hh) continue;
            { const u8 *o = &g_oam[(e ? 0x400 : 0) + i * 8]; fe = e; fx = (o[2] | (o[3] & 1) << 8); if (fx >= 256) fx -= 512; fy = o[0]; if (fy >= 192) fy -= 256; }
            if (g_rupee_w) continue;
            g_rupee_w = x1 - x0; g_rupee_h = y1 - y0;
            for (int yy = 0; yy < g_rupee_h; yy++) for (int xx = 0; xx < g_rupee_w; xx++) {
                u32 c = img[(y0 + yy) * w + x0 + xx]; g_rupee_px[yy * g_rupee_w + xx] = c >> 24 ? c : 0;
            }
        }
    }
    if (fe >= 0 && !g_dig_ok) digits_capture(fe, fx, fy, wallet);
}
/* the scale the rupee is drawn at for a box of height h (see rupee()); the digits use the same, as on the DS */
static float rupee_k(float h) {
    float s0 = floorf(h / 13.0f); if (s0 < 1) s0 = 1;
    if (!g_rupee_w) return s0;
    float k = 13 * s0 / (float)g_rupee_h, kr = roundf(k);
    return kr >= 1 && fabsf(k - kr) < 0.15f * kr ? kr : k;
}
/* a number in the counter's own digits at scale k, its middle at y; returns the width (draw 0: measure only) */
static float digits_draw(float x, float ymid, float k, const char *t, int alpha, int draw) {
    int n = (int)strlen(t); if (!g_dig_ok || !n) return 0;
    float w = ((n - 1) * g_dig_adv + g_dig_x1 - g_dig_x0) * k;
    if (!draw) return w;
    for (int i = 0; i < n; i++) {
        int d = t[i] - '0'; if (d < 0 || d > 9) continue;
        ROLE(R2D_HUD, sc_blit(g_dig_px[d], 32, g_dig_h, g_dig_x0, 0, g_dig_x1 - g_dig_x0, g_dig_h, floorf(x + i * g_dig_adv * k), floorf(ymid - g_dig_h * k * 0.5f),
                           (g_dig_x1 - g_dig_x0) * k, g_dig_h * k, alpha, 0, 0, 1));
    }
    return w;
}
/* the scale for the counter's look on the board: whole steps (crisp), digits about as tall as the board's text */
static float price_k(float u) { float k = roundf(22 * u / 13.0f); return k < 1 ? 1 : k; }
/* rupee + number in the game's counter look (both captured: g_rupee_w && g_dig_ok), its middle at ymid; align 0 from x,
 * 1 ending at x, 2 centred on x; returns the width */
static float price_draw(float x, float ymid, float k, const char *t, int align, int alpha) {
    float gap = 3 * k, rw = g_rupee_w * k, w = rw + gap + digits_draw(0, 0, k, t, alpha, 0);
    if (align == 1) x -= w; else if (align == 2) x -= w * 0.5f;
    ROLE(R2D_HUD, sc_blit(g_rupee_px, g_rupee_w, g_rupee_h, 0, 0, g_rupee_w, g_rupee_h, floorf(x), floorf(ymid - g_rupee_h * k * 0.5f), rw, g_rupee_h * k, alpha, 0, 0, 1));
    digits_draw(x + rw + gap, ymid, k, t, alpha, 1);
    return w;
}
/* a rupee: the game's own picture once seen (rupee_find), else drawn as pixel art like it */
static void rupee(float x, float y, float h, int alpha) {
    if (g_rupee_w) {   /* the same height as the pixel art below, right-aligned in its box (callers put the number after it);
                        * a whole-number scale when one is near (crisp), else smooth */
        float s0 = floorf(h / 13.0f); if (s0 < 1) s0 = 1;
        float k = rupee_k(h), dh = g_rupee_h * k, dw = g_rupee_w * k;
        ROLE(R2D_HUD, sc_blit(g_rupee_px, g_rupee_w, g_rupee_h, 0, 0, g_rupee_w, g_rupee_h, floorf(x + 8 * s0 - dw), floorf(y + (h - dh) * 0.5f),
                           dw, dh, alpha, 0, 0, 1));
        return;
    }
    {   int x0, y0, w, hh;
        if (st_rupee_box(&x0, &y0, &w, &hh)) {
            float s = rupee_scale(h, hh);
            ROLE(R2D_HUD, sc_blit(g_st_rupee_px, 16, 24, x0, y0, w, hh, floorf(x), floorf(y + (h - hh * s) * 0.5f), floorf(w * s), floorf(hh * s), alpha, 0, 0, 1));
            return;
        }
        if (!g_game_ph) return;   /* (Spirit Tracks before the game's own has been seen: none for a moment, not another) */
    }
    static const char *k_rp[13] = {"...KK...", "..KLGK..", ".KLLGGK.", "KLLGGGGK", "KLGGGGGK", "KLGGGGGK", "KLGGGGGK",
                                   "KLGGGGGK", "KLGGGGDK", "KLGGGGDK", ".KGGGDK.", "..KGDK..", "...KK..."};
    static u32 px[13 * 8]; static int made;
    if (!made) {
        for (int j = 0; j < 13; j++) for (int i = 0; i < 8; i++) {
            char c = k_rp[j][i];
            px[j * 8 + i] = c == 'K' ? 0xFF1E5E2Au : c == 'L' ? 0xFFB9F2B5u : c == 'G' ? 0xFF3FB14Fu : c == 'D' ? 0xFF2C8A3Au : 0;
        }
        made = 1;
    }
    float s = floorf(h / 13.0f); if (s < 1) s = 1;
    ROLE(R2D_HUD, sc_blit(px, 8, 13, 0, 0, 8, 13, floorf(x), floorf(y + (h - 13 * s) * 0.5f), 8 * s, 13 * s, alpha, 0, 0, 1));
}
/* a rounded box with a border of its own colour */
static void bordered(float x, float y, float w, float h, float r, float b, u32 edge, u32 in, int alpha) {
    sc_fill(x, y, w, h, edge, alpha, r);
    sc_fill(x + b, y + b, w - 2 * b, h - 2 * b, in, alpha, r - b > 0 ? r - b : 0);
}
/* a brown button: the device's button for it, then a word; returns its width */
static float ledger_button(float x, float y, float h, int g, const char *word, int focus, int draw) {
    float px = h * 0.44f / 14.0f * 1.25f, ih = h * 0.72f, pad = h * 0.16f;
    float w = pad + glyph_w(ih, g) + h * 0.24f + sc_text_width(word, px) + h * 0.42f;
    if (!draw) return w;
    if (focus) sc_fill(x - h * 0.09f, y - h * 0.09f, w + h * 0.18f, h * 1.18f, 0xFFFFC23Cu, 256, h * 0.59f);
    sc_fill(x, y, w, h, 0xFF5A3C22u, 256, h * 0.5f);
    float cx = x + pad;
    cx += glyph(cx, y + (h - ih) * 0.5f, ih, g, 256) + h * 0.24f;
    sc_draw_text(cx, y + (h - 14 * px) * 0.5f - px * 0.5f, px, word, 0xFFF6F1E4u, 256);
    return w;
}
/* ---- the wares' pictures: each ware cut out of the counter view by its polygon ID
 * and scaled once to the size it is drawn at (straight alpha) */
typedef struct { u32 *px; int w, h, ok, id; float bx, by, bw, bh; } WareIcon;   /* id, box: what was cut (DS pixels of the view) */
static WareIcon g_wicon[16];
static int g_wicon_gen;   /* counts every remake (the kept ledger is redrawn then) */
/* B: the counter view (ledger_grab); cx, cy: the ware's middle in it (DS pixels);
 * tw x th: the size wanted (canvas pixels) */
static void ware_icon(WareIcon *ic, const LedgerPic *B, float cx, float cy, int tw, int th) {
    ic->ok = 0;
    int S = B->S, mx = (int)(cx * S), my = (int)(cy * S);
    /* the ID most seen near its middle (farther out for a ware with nothing at its middle: a necklace's ring) */
    int cnt[64] = {0}, id = 0;
    for (int near = 9; near <= 22 && (!id || cnt[id] < 8); near += 13) {
        memset(cnt, 0, sizeof cnt); id = 0;
        for (int y = my - near * S; y <= my + near * S; y += S > 2 ? 2 : 1)
            for (int x = mx - near * S; x <= mx + near * S; x += S > 2 ? 2 : 1) {
                if (x < 0 || y < 0 || x >= B->w || y >= B->h) continue;
                u32 t = B->px[(size_t)y * B->w + x] >> 24;
                if ((t & 0x80) && (t & 63)) cnt[t & 63]++;
            }
        for (int k = 1; k < 64; k++) if (cnt[k] > cnt[id]) id = k;
    }
    if (!id || cnt[id] < 8) return;
    u32 want = 0x80u | (u32)id;
    /* its box (no further than a counter place from the middle) */
    int reach = 46 * S, x0 = B->w, y0 = B->h, x1 = -1, y1 = -1;
    for (int y = my - reach < 0 ? 0 : my - reach; y < B->h && y <= my + reach; y++) {
        const u32 *row = &B->px[(size_t)y * B->w];
        for (int x = mx - reach < 0 ? 0 : mx - reach; x < B->w && x <= mx + reach; x++)
            if (row[x] >> 24 == want) { if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; }
    }
    if (x1 < x0 || y1 < y0) return;
    int bw = x1 - x0 + 1, bh = y1 - y0 + 1;
    {   /* thin gaps in the cut (an opaque edge under a translucent body keeps the ID of what lies under):
         * a pixel with the ware on both sides of it, left-right or up-down within S pixels, is the ware's */
        for (int pass = 0; pass < 2; pass++)
            for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
                u32 *c = (u32 *)&B->px[(size_t)y * B->w + x];
                if (*c >> 24 == want || !(*c >> 24)) continue;
                int l = 0, r = 0;
                for (int k = 1; k <= S && !l; k++) { int q = pass ? y - k : x - k; if (q >= (pass ? y0 : x0)) l = B->px[pass ? (size_t)q * B->w + x : (size_t)y * B->w + q] >> 24 == want; }
                for (int k = 1; k <= S && !r; k++) { int q = pass ? y + k : x + k; if (q <= (pass ? y1 : x1)) r = B->px[pass ? (size_t)q * B->w + x : (size_t)y * B->w + q] >> 24 == want; }
                if (l && r) *c = (*c & 0xFFFFFFu) | 0x40000000u | (want << 24 & 0x3F000000u);   /* marked 0x40 | ID: filled in below */
            }
        for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
            u32 *c = (u32 *)&B->px[(size_t)y * B->w + x];
            if (*c >> 24 == (0x40u | (want & 63u))) *c = (*c & 0xFFFFFFu) | want << 24;
        }
    }
    ic->id = id; ic->bx = (x0 + bw * 0.5f) / S; ic->by = (y0 + bh * 0.5f) / S; ic->bw = (float)bw / S; ic->bh = (float)bh / S;
    if (tw < 4 || th < 4) return;
    if (!ic->px || ic->w != tw || ic->h != th) { free(ic->px); ic->px = malloc((size_t)tw * th * 4); ic->w = tw; ic->h = th; }
    if (!ic->px) return;
    /* fitted with a little room around it, middle on middle */
    float k = (tw * 0.90f) / bw; if ((th * 0.90f) / bh < k) k = (th * 0.90f) / bh;
    float inv = 1.0f / k, ox = x0 + bw * 0.5f - tw * 0.5f * inv, oy = y0 + bh * 0.5f - th * 0.5f * inv;
    for (int y = 0; y < th; y++)
        for (int x = 0; x < tw; x++) {
            /* the source pixels under this one (at least one): colour of the ware's, coverage */
            float fx0 = ox + x * inv, fy0 = oy + y * inv, fx1 = fx0 + inv, fy1 = fy0 + inv;
            int ax = (int)floorf(fx0), ay = (int)floorf(fy0), bx = (int)ceilf(fx1), by = (int)ceilf(fy1);
            if (bx <= ax) bx = ax + 1;
            if (by <= ay) by = ay + 1;
            float r = 0, g = 0, b = 0, a = 0, n = 0;
            for (int yy = ay; yy < by; yy++) {
                float wy = (yy + 1 < fy1 ? yy + 1 : fy1) - (yy > fy0 ? yy : fy0); if (wy <= 0) continue;
                for (int xx = ax; xx < bx; xx++) {
                    float wx = (xx + 1 < fx1 ? xx + 1 : fx1) - (xx > fx0 ? xx : fx0); if (wx <= 0) continue;
                    float wgt = wx * wy; n += wgt;
                    if (xx < x0 || yy < y0 || xx > x1 || yy > y1) continue;
                    u32 c = B->px[(size_t)yy * B->w + xx];
                    if (c >> 24 != want) continue;
                    r += ((c >> 16) & 255) * wgt; g += ((c >> 8) & 255) * wgt; b += (c & 255) * wgt; a += wgt;
                }
            }
            u32 o = 0;
            if (a > 0 && n > 0) {
                int al = (int)(a / n * 255 + 0.5f); if (al > 255) al = 255;
                o = (u32)al << 24 | (u32)(r / a + 0.5f) << 16 | (u32)(g / a + 0.5f) << 8 | (u32)(b / a + 0.5f);
            }
            ic->px[(size_t)y * tw + x] = o;
        }
    ic->ok = 1;
}
/* A ware whose own cut-out can't be had (its ID shared with the counter, or none read back from the graphics card):
 * the counter view round its place instead, a framed picture of it with soft edges (as Spirit Tracks shows a
 * treasure's model) */
static void ware_crop(WareIcon *ic, const LedgerPic *B, float cx, float cy, int tw, int th) {
    ic->ok = 0;
    if (tw < 4 || th < 4 || !B->px) return;
    if (!ic->px || ic->w != tw || ic->h != th) { free(ic->px); ic->px = malloc((size_t)tw * th * 4); ic->w = tw; ic->h = th; }
    if (!ic->px) return;
    int S = B->S;
    float sw = 50.0f * S, sh = sw * th / tw, x0 = cx * S - sw * 0.5f, y0 = cy * S - sh * 0.5f;
    for (int y = 0; y < th; y++)
        for (int x = 0; x < tw; x++) {
            int sx = (int)(x0 + (x + 0.5f) * sw / tw), sy = (int)(y0 + (y + 0.5f) * sh / th);
            u32 c = sx >= 0 && sy >= 0 && sx < B->w && sy < B->h ? B->px[(size_t)sy * B->w + sx] : 0;
            float ex = 1.0f - fabsf((x + 0.5f) / tw * 2 - 1), ey = 1.0f - fabsf((y + 0.5f) / th * 2 - 1);
            float e = (ex < ey ? ex : ey) * 5.0f; if (e > 1) e = 1;   /* (edges fade out) */
            ic->px[(size_t)y * tw + x] = c && (c & 0xFFFFFFu) ? (u32)(e * 255) << 24 | (c & 0xFFFFFFu) : 0;
        }
    ic->id = 0; ic->bx = cx; ic->by = cy; ic->bw = ic->bh = 50;
    ic->ok = 1;
}
/* an icon over the canvas, pixel for pixel, with a soft shadow under it */
static void draw_icon(const WareIcon *ic, int x, int y, int alpha, int shadow) {
    if (!ic->ok) return;
    sc_touched(x, y, x + ic->w + shadow, y + ic->h + shadow);
    for (int pass = shadow ? 0 : 1; pass < 2; pass++)
        for (int yy = 0; yy < ic->h; yy++) {
            int cy = y + yy + (pass ? 0 : shadow); if (cy < 0 || cy >= g_ch) continue;
            u32 *row = &g_canvas[(size_t)cy * g_cw]; const u32 *src = &ic->px[(size_t)yy * ic->w];
            for (int xx = 0; xx < ic->w; xx++) {
                int cx = x + xx + (pass ? 0 : shadow); if (cx < 0 || cx >= g_cw) continue;
                int a = (int)(src[xx] >> 24); if (!a) continue;
                a = (a + (a >> 7)) * alpha >> 8;
                if (pass) row[cx] = mix(row[cx], src[xx] | 0xFF000000u, a);
                else row[cx] = mix(row[cx], 0xFF3A2A16u, a * 70 >> 8);
            }
        }
}

/* The ledger changes little from frame to frame: only the shopkeeper moves and her
 * words appear. Everything else is drawn once into the canvas and kept (g_lkeep);
 * later frames put back what they drew over (canvas_restore) and draw the two moving
 * pieces. It is drawn afresh when anything it shows changes (ledger_key). */
static struct { u32 *px; size_t cap; u32 key; int valid, cw, ch; } g_lkeep;
/* Spirit Tracks' shop board: what the shopkeeper says, from the game's message (assist_st.c), not a copy of its box */
static int st_shop_say(char *out, int max) {
    /* (the latest message the game looked up, whichever file it is in: the shop's own lines, and the item-get pages
     * after a purchase) */
    const char *dialogue_st_recent_file(int k, int max_age);
    const char *f = NULL;
    for (int k = 0; k < 6 && !f; k++) {   /* (the shopkeeper's own file and the item-get pages; not a name looked up for a label) */
        const char *g = dialogue_st_recent_file(k, 1 << 30);
        if (!g) break;
        if (!strcmp(g, "st:shop") || !strcmp(g, "st:maingame")) f = g;
    }
    char t[1024]; int m = f ? dialogue_recent(f, 1 << 30, t, sizeof t) : -1;
    int assist_st_shop_line(const char *file, int msg, char *out, int max);
    if (m < 0 || assist_st_shop_line(f + 3, m, out, max) <= 0) { out[0] = 0; return 0; }
    /* (only what was said since the board opened) */
    u64 dialogue_recent_frame(const char *file); u64 assist_st_shop_open_frame(void);
    if (dialogue_recent_frame(f) < assist_st_shop_open_frame()) { out[0] = 0; return 0; }
    if (!strchr(out, ' ') && strlen(out) < 16) { out[0] = 0; return 0; }   /* (a button's label the game looked up: "Buy") */
    return 1;
}
static u32 str_hash(const char *s) { u32 h = 2166136261u; while (*s) h = (h ^ (u8)*s++) * 16777619u; return h; }
static u32 ledger_key(const ShopView *v, int boxw, int boxh, int portrait) {
    u32 h = 2166136261u;
#define K(x) h = (h ^ (u32)(x)) * 16777619u
    K(g_cw); K(g_ch); K(v->n); K(v->picked); K(v->pick); K(v->focus); K(v->focus_btn); K(v->rupees); K(v->talking);
    for (int i = 0; i < v->n; i++) { K(v->id[i]); K(v->price[i]); }
    K(boxw); K(boxh); K(portrait); K(g_wicon_gen); K(dialogue_scheme()); K(keybind_generation()); K(padbind_generation());
#undef K
    return h;
}
/* ledger layout, shared by the kept part and the moving pieces: canvas pixels */
typedef struct { float u, ox, oy; } LedgerGeo;
static LedgerGeo ledger_geo(void) {
    LedgerGeo g; g.u = g_ch / 720.0f; if (g_cw / 1280.0f < g.u) g.u = g_cw / 1280.0f;
    g.ox = (g_cw - 1280 * g.u) * 0.5f; g.oy = (g_ch - 720 * g.u) * 0.5f;
    return g;
}
/* Phantom Hourglass's treasures: the shop item's ItemId (ActorShopItem +0x164, the decomp's mItemId) 0x30..0x37 */
static const char *const k_treasure_model[8] = {"gd_sango", "gd_perlA", "gd_perlB", "gd_uroko", "gd_mineral", "gd_crown", "gd_wing", "gd_ring"};
static const char *const k_treasure_name[8] = {"Pink Coral", "White Pearl Loop", "Dark Pearl Loop", "Zora Scale", "Goron Amber",
                                               "Ruto Crown", "Helmaroc Plume", "Regal Ring"};
static int ware_treasure(const ShopView *v, int i) {   /* 0..7, or -1 */
    if (!g_game_ph || i < 0 || i >= v->n || v->id[i] != 10 || !v->actor[i]) return -1;
    u32 a = v->actor[i];
    if (a < 0x02000000u || a >= 0x02400000u) return -1;
    u32 item = rd32(a + 0x164);
    return item >= 0x30 && item <= 0x37 ? (int)(item - 0x30) : -1;
}
/* a ware's own item-get 3D model (Player/get/<model>.nsbmd from the player's dump), for its row, the turning highlight and
 * the enlarged pick: Spirit Tracks from the game's ItemId table (assist_st.c); Phantom Hourglass by ware kind (the shop's
 * ware ids, k_ware_name). Ship parts and treasures have no one model: their rows keep the counter's cut-out pictures */
static int ware_model(const ShopView *v, int i, char mdl[16]) {
    if (i < 0 || i >= v->n) return 0;
    if (!g_game_ph) {
        const char *assist_st_ware_model(int id, char out[8]); char m8[8];
        if (v->id[i] >= 0x100 && assist_st_ware_model(v->id[i] - 0x100, m8)) { snprintf(mdl, 16, "%s", m8); return 1; }
        return 0;
    }
    static const char *const k_model[23] = {
        NULL, NULL, "gd_bmset", "gd_arrowset", "gd_bomchu", "gd_heart_utu", "gd_bmbagM", "gd_arrowpod",
        "gd_bcbagM", NULL, NULL, "gd_minaY", "gd_minaP", "gd_minaC",
        "gd_shA", "gd_rev_bin", "gd_rev_binP", "gd_rev_binY", "gd_bmbagL",
        "gd_arrowpodL", "gd_bcbagL", NULL, NULL};
    int id = v->id[i];
    if (single_env.shopcrops) return 0;
    int t = ware_treasure(v, i);
    if (t >= 0) { snprintf(mdl, 16, "%s", k_treasure_model[t]); return 1; }
    if (id < 0 || id > 22 || !k_model[id]) return 0;
    snprintf(mdl, 16, "%s", k_model[id]);
    return 1;
}
static const char *ware_name(const ShopView *v, int i) {
    const char *assist_st_ware_name(int id);
    if (!g_game_ph) return v->id[i] >= 0x100 ? assist_st_ware_name(v->id[i] - 0x100) : "?";
    int t = ware_treasure(v, i);
    if (t >= 0) return k_treasure_name[t];
    return v->id[i] >= 0 && v->id[i] <= 22 ? k_ware_name[v->id[i]] : "?";
}
int sc_ledger_keep_ok(const ShopView *v, u32 *key_out);
static inline int ceil_i(float v) { int i = (int)v; return v > (float)i ? i + 1 : i; }   /* (no ceilf: a new import moves the save states' pinned memory, twin-notes 111) */

static struct { u32 *px; size_t cap; u32 key, gen; int valid, nhit, pending; u64 at; HudHit hit[24]; } g_tkeep;   /* (the kept train board) */

static struct { u32 *px; size_t cap; u32 key; int valid, nhit; HudHit hit[24]; } g_skeep;   /* (the kept shipyard board) */

const u32 *sc_train_canvas(void) { return g_tkeep.px; }
const u32 *sc_ship_canvas(void) { return g_skeep.px; }
const u32 *sc_ledger_canvas(void) { return g_lkeep.px; }
void sc_forget_inactive_boards(int train, int ship, int ledger) {
    if (!train) g_tkeep.valid = 0;
    if (!ship) g_skeep.valid = 0;
    if (!ledger) g_lkeep.valid = 0;
}
void sc_place_ledger(const ShopView *v, int kept) {
    g_ctx_name = "shop";
    extern u64 g_hd_used; g_hd_used = g_frames;   /* (keep the high-resolution views coming) */
    rupee_find(v->rupees);
    LedgerGeo G = ledger_geo(); float u = G.u, ox = G.ox, oy = G.oy;
#define LX(a) (ox + (a) * u)
#define LY(a) (oy + (a) * u)
    const float lw = 380;
    const LedgerPic *P = &g_lpic[0];
    int portrait = P->px && g_frames - P->frame < 30;
    int bw = 0, bh = 0; const u32 *box = NULL;
    static char say[1024]; int st_say = !g_game_ph && v->n > 0 && st_shop_say(say, sizeof say);   /* (none while the wares are still coming) */
    if (g_game_ph) for (int eng = 0; eng < 2 && !box; eng++) box = sc_text_box_of(g_s2d[eng][0], &bw, &bh);
    float said_y = LY(390), bs = box ? lw * u / bw : 0, said_h = box ? bh * bs : 0;
    if (st_say) { bw = (int)str_hash(say); bh = 1; said_h = 190 * u; }
    float top = 132, bottom = 592, rowh = v->n ? (bottom - top) / v->n : 80;
    if (rowh > 92) rowh = 92;
    float rx = 520, rw = 1168 - rx;

    if (!box && !st_say) bw = bh = 0;
    /* the counter behind the board, soft and dark (a layer of its own under the canvas
     * when the window can; else part of the kept canvas) */
    if (g_s3d_w[1] && (!kept || g_split_ok)) sc_backdrop_blur(g_s3d[1], g_s3d_w[1], 192, 150);

    /* the wares' pictures: made while none is picked (a picked one is lifted to the
     * camera, the others hidden behind it), again when the counter view is new
     * (Phantom Hourglass; Spirit Tracks draws each ware's own model, below) */
    if (g_game_ph) {
        const LedgerPic *B = &g_lpic[1];
        static u64 made_from = ~0ull, made_at, tried_at; static int made_n, made_w, made_ids, made_still, made_times, fails;
        float ich = rowh - 22, icw = ich * 1.25f;
        int tw = (int)(icw * u), th = (int)(ich * u), ids = 0;
        for (int i = 0; i < v->n; i++) ids = ids * 31 + v->id[i];
        int have = made_from != ~0ull && made_n == v->n && made_w == tw && made_ids == ids;
        if (!have) made_times = 0;
        /* once more a moment after the first time (the view may still have been settling) */
        int again = have && made_times == 1 && v->still && g_frames - made_at > 40;
        if (B->px && B->frame != made_from && g_frames - B->frame < 4 && (!have || again || (v->still && !made_still))) {
            static WareIcon tmp[16];
            int good = 1, fine[16] = {0};
            for (int i = 0; i < v->n && i < 16; i++) {
                float cx = v->sx[i] - k_lcrop[1][0], cy = v->sy[i] + 3 - k_lcrop[1][1];
                ware_icon(&tmp[i], B, cx, cy, tw, th);
                /* the counter seen from above: every ware found, where it should be, one ID each */
                fine[i] = !(!tmp[i].ok || fabsf(tmp[i].bx - cx) > 14 || fabsf(tmp[i].by - cy) > 16 || tmp[i].bw > 90 || tmp[i].bh > 90);
                for (int k = 0; k < i && fine[i]; k++) if (tmp[k].ok && tmp[k].id == tmp[i].id) fine[i] = fine[k] = 0;
                if (!fine[i]) good = 0;
                if (single_env.ledgerlog) fprintf(stderr, "[ware] %d at %.0f,%.0f ok %d id %d box %.0f,%.0f %.0fx%.0f good %d\n", i, cx, cy, tmp[i].ok, tmp[i].id, tmp[i].bx, tmp[i].by, tmp[i].bw, tmp[i].bh, good);
            }
            made_from = B->frame;
            /* (sometimes no view gives every ware: after a few tries the ones that came out are kept, and the rest are
             * shown as framed pieces of the counter view, rather than the rows staying empty) */
            static int fails_ids, fails_w; if (fails_ids != ids || fails_w != tw) { fails = 0; fails_ids = ids; fails_w = tw; }
            if (!good && ++fails >= 5) {
                if (!have && v->still) {
                    for (int i = 0; i < v->n && i < 16; i++)
                        if (!fine[i]) ware_crop(&tmp[i], B, v->sx[i] - k_lcrop[1][0], v->sy[i] + 3 - k_lcrop[1][1], tw, th);
                    good = 1;
                } else if (have) { made_times = 2; made_still = v->still; fails = 0; }   /* (the good ones there are kept) */
            }
            if (good) {
                fails = 0;
                for (int i = 0; i < v->n && i < 16; i++) { WareIcon t = g_wicon[i]; g_wicon[i] = tmp[i]; tmp[i] = t; }
                made_at = g_frames; made_n = v->n; made_w = tw; made_ids = ids; made_still = v->still; made_times++; g_wicon_gen++;
                have = 1;
            }
        }
        /* the counter view is asked for when there are no pictures for these wares at
         * this size (again every few frames until a good one comes), when the ones there
         * were made while a ware was off its place, and once more after the first */
        again = have && made_times == 1 && v->still && g_frames - made_at > 40;
        if ((!have || again || (v->still && !made_still)) && g_frames - tried_at >= 6) { g_ledger_want_wares = 1; tried_at = g_frames; }
        if (!have) for (int i = 0; i < 16; i++) g_wicon[i].ok = 0;
    }

    if (!kept) {
        /* the board: a leather rim around parchment */
        sc_fill(LX(70), LY(54), 1140 * u, 640 * u, 0xFF000000u, 110, 34 * u);
        sc_fill(LX(70), LY(40), 1140 * u, 640 * u, 0xFF5A3C22u, 256, 30 * u);
        sc_fill(LX(84), LY(54), 1112 * u, 612 * u, 0xFFF1E3C0u, 256, 22 * u);
        /* the shopkeeper's frame */
        bordered(LX(112), LY(82), lw * u, 290 * u, 18 * u, 5 * u, 0xFF8A6A3Au, 0xFFD9C79Au, 256);
        /* the wallet */
        if (v->rupees >= 0) {
            char t[32]; snprintf(t, sizeof t, "%d", v->rupees);
            float rh = 36 * u, px = 30 * u / 14.0f;
            float x;
            if (g_dig_ok && g_rupee_w) x = LX(116) + price_draw(LX(116), LY(606) + rh * 0.5f, price_k(u), t, 0, 256) + 12 * u;
            else {
                rupee(LX(116), LY(606), rh, 256);
                x = LX(116) + rupee_w(rh) + 12 * u;
                x += sc_draw_text(x, LY(606) + (rh - 14 * px) * 0.5f - px * 0.5f, px, t, 0xFF2E2416u, 256) + 12 * u;
            }
            float sp = 19 * u / 14.0f;
            sc_draw_text(x, LY(606) + (rh - 14 * sp) * 0.5f, sp, "in your wallet", 0xFF7A6648u, 256);
        }
        /* the wares */
        { float px = 32 * u / 14.0f; sc_draw_text(LX(rx + 4), LY(76), px, "Wares", 0xFF5A3C22u, 256); }
        for (int i = 0; i < v->n; i++) {
            float y = top + i * rowh, h = rowh - 10;
            int sold = v->id[i] <= 1, focus = v->picked ? i == v->pick : i == v->focus;
            int a = sold ? 150 : v->picked && !focus ? 190 : 256;
            if (focus) {
                sc_fill(LX(rx - 6), LY(y - 6), (rw + 12) * u, (h + 12) * u, 0xFFFFC23Cu, 70, 20 * u);   /* glow */
                bordered(LX(rx), LY(y), rw * u, h * u, 16 * u, 4 * u, 0xFFFFC23Cu, 0xFFFFF8E2u, 256);
            }
            /* the ware itself on a plain tile */
            float ich = rowh - 22, icw = ich * 1.25f;
            sc_fill(LX(rx + 8), LY(y + 6), icw * u, ich * u, focus ? 0xFFF3E6C2u : 0xFFE6D5ABu, a, 12 * u);
            char mdl[16]; int hasm = ware_model(v, i, mdl);
            if (g_game_ph && !hasm && i < 16 && g_wicon[i].ok)
                draw_icon(&g_wicon[i], (int)(LX(rx + 8) + (icw * u - g_wicon[i].w) * 0.5f), (int)(LY(y + 6) + (ich * u - g_wicon[i].h) * 0.5f), a, (int)(3 * u));
            if (hasm && !(!v->picked && i == v->focus)) {   /* (the item's own model from the player's dump; the highlighted
                                                            * one turns, drawn each frame below) */
                float side = (ich < icw ? ich : icw) * u;
                const u32 *px = itemicon_get(mdl, (int)ceilf(side), 0, 0.30f, 0, 0.86f);
                if (px) { int n = itemicon_size_of(px); ROLE(R2D_NONE, sc_blit(px, n, n, 0, 0, n, n, LX(rx + 8) + (icw * u - side) * 0.5f, LY(y + 6) + (ich * u - side) * 0.5f, side, side, a, 0, 0, 1)); }
            }
            const char *name = ware_name(v, i);
            float px = (h > 60 ? 27 : h * 0.45f) * u / 14.0f;
            sc_draw_text(LX(rx + 8 + icw + 20), LY(y) + (h * u - 14 * px) * 0.5f - px * 0.5f, px, name, 0xFF2E2416u, a);
            if (!sold && v->price[i] < 0 && !g_game_ph) {   /* (ST: a price comes from the game's own price call, made while the
                                                          * shopkeeper speaks; right after a save state's load there is none
                                                          * until he does, so a quiet "..." rather than no price) */
                float tw = sc_text_width("...", px);
                sc_draw_text(LX(rx + rw - 20) - tw, LY(y) + (h * u - 14 * px) * 0.5f - px * 0.5f, px, "...", 0xFF8A7A60u, a);
            }
            if (!sold && v->price[i] > 0) {
                char t[16]; snprintf(t, sizeof t, "%d", v->price[i]);
                if (g_dig_ok && g_rupee_w) price_draw(LX(rx + rw - 20), LY(y) + h * u * 0.5f, price_k(u), t, 1, a);   /* (the game's own rupee and digits) */
                else {
                    float tw = sc_text_width(t, px), x = LX(rx + rw - 20) - tw;
                    sc_draw_text(x, LY(y) + (h * u - 14 * px) * 0.5f - px * 0.5f, px, t, 0xFF2E7D32u, a);
                    rupee(x - rupee_w(26 * u) - 8 * u, LY(y) + (h * u - 26 * u) * 0.5f, 26 * u, a);
                }
            }
        }
    }
    /* what a click means (every frame: the hit list starts empty) */
    for (int i = 0; i < v->n; i++) {
        float y = top + i * rowh, h = rowh - 10;
        if (!v->picked && v->id[i] > 1) sc_hit(LX(rx), LY(y), rw * u, h * u, HUD_SHOP + i);
    }
    if ((box || st_say) && v->talking) sc_hit(LX(112), said_y, lw * u, said_h, HUD_SHOP + 102);   /* (a click turns the page) */
    /* the buttons */
    float bth = 52 * u, by = LY(612), gap = 16 * u;
    if (v->talking) {
        float w = ledger_button(0, 0, bth, G_ACTION, "Continue", 0, 0);
        if (!kept) ledger_button(LX(1168) - w, by, bth, G_ACTION, "Continue", 0, 1);
        sc_hit(LX(1168) - w, by, w, bth, HUD_SHOP + 102);
    } else if (v->picked) {
        float w2 = ledger_button(0, 0, bth, G_ROLL, "Put back", 0, 0), w1 = ledger_button(0, 0, bth, G_ACTION, "Buy", 0, 0);
        float x2 = LX(1168) - w2, x1 = x2 - gap - w1;
        if (!kept) { ledger_button(x1, by, bth, G_ACTION, "Buy", v->focus_btn == 0, 1); ledger_button(x2, by, bth, G_ROLL, "Put back", v->focus_btn == 1, 1); }
        sc_hit(x1, by, w1, bth, HUD_SHOP + 100); sc_hit(x2, by, w2, bth, HUD_SHOP + 101);
    } else {
        float w2 = ledger_button(0, 0, bth, G_ROLL, "Leave", 0, 0), w1 = ledger_button(0, 0, bth, G_ACTION, "Pick", 0, 0);
        float x2 = LX(1168) - w2, x1 = x2 - gap - w1;
        if (!kept) { ledger_button(x1, by, bth, G_ACTION, "Pick", 0, 1); ledger_button(x2, by, bth, G_ROLL, "Leave", 0, 1); }
        if (v->focus >= 0) sc_hit(x1, by, w1, bth, HUD_SHOP + v->focus);
        sc_hit(x2, by, w2, bth, HUD_SHOP + 101);
    }
    if (!kept) {   /* this much stays: keep it */
        size_t n = (size_t)g_cw * g_ch;
        if (n > g_lkeep.cap) { free(g_lkeep.px); g_lkeep.px = malloc(n * 4); g_lkeep.cap = g_lkeep.px ? n : 0; }
        g_lkeep.valid = 0;
        if (g_lkeep.px) {
            memcpy(g_lkeep.px, g_canvas, n * 4);
            g_lkeep.key = ledger_key(v, bw, bh, portrait); g_lkeep.cw = g_cw; g_lkeep.ch = g_ch; g_lkeep.valid = 1;
            g_canvas_kept = 1;
        }
    }
    /* the moving pieces: the shopkeeper, and what she says (the game's own message box, at reading size) */
    if (portrait) {
        /* cover the frame: the picture's middle, as wide as the frame's shape allows */
        float fw = (lw - 10) * u, fh = 280 * u;
        int cw = P->w, ch = (int)(P->w * fh / fw);
        if (ch > P->h) { ch = P->h; cw = (int)(P->h * fw / fh); }
        sc_blit(P->px, P->w, P->h, (P->w - cw) / 2, 0, cw, ch, LX(117), LY(87), fw, fh, 256, 13 * u, 0, 0);
    }
    if (box) ROLE(R2D_UI, sc_blit(box, bw, bh, 0, 0, bw, bh, LX(112), said_y, bw * bs, said_h, 256, 0, 0, 1));
    if (st_say) {   /* (Spirit Tracks: the words on a parchment card under the shopkeeper, in the game's font) */
        bordered(LX(112), said_y, lw * u, said_h, 14 * u, 4 * u, 0xFF8A6A3Au, 0xFFFBF3DCu, 256);
        int nl = 0; for (const char *q = say; *q; q++) nl += *q == '\n' && q[1] && q[1] != '\n';
        nl++;
        float lh = 33 * u; if (nl > 4) lh = (said_h - 28 * u) / nl;   /* (two pages of the game's: one card) */
        float px = (lh < 33 * u ? lh / 33.0f * 25.0f : 25.0f) * u / 14.0f, ty = said_y + 14 * u;
        char ln[256]; const char *q = say;
        for (int l = 0; *q && l < 8; l++) {
            int k = 0; while (*q && *q != '\n' && k < 255) ln[k++] = *q++;
            ln[k] = 0; if (*q == '\n') q++;
            if (!k) continue;   /* (a blank line: the game's next page; here the words simply go on) */
            sc_remark_seg(LX(130), ty, px, ln, 1); ty += lh;
        }
    }
    /* Spirit Tracks: the highlighted ware turns in its row; a picked ware comes forward, enlarged and turning, over the list
     * (2026-12-19: "I want the currently selected/hovered over item to spin ... when the player presses to select an
     * item, it focuses the item, enlarging it"). Both turn together (one clock), so a ware keeps its angle as it grows. */
    {
        enum { STEPS = 72 };   /* (one turn in 144 frames: 2.4 s) */
        int step = (int)((g_frames / 2) % STEPS);
        static float zt; static int zrow = -1;   /* (0: in its row .. 1: enlarged; the ware it is) */
        char mdl[16];
        int want = (v->picked || v->going) && ware_model(v, v->pick, mdl) ? v->pick : -1;
        if (want >= 0 && want != zrow) { zrow = want; if (zt > 0.5f) zt = 0.5f; }
        static u64 zlast; float dt = g_frames > zlast && g_frames - zlast < 8 ? (float)(g_frames - zlast) : 1; zlast = g_frames;
        zt += (want >= 0 ? 1 : -1) * dt / 12.0f; if (zt > 1) zt = 1;
        if (zt <= 0) { zt = 0; if (want < 0) zrow = -1; }
        float ich = rowh - 22, icw = ich * 1.25f, side0 = (ich < icw ? ich : icw) * u;
        /* the highlighted ware, turning in its row */
        int hov = !v->picked && ware_model(v, v->focus, mdl) && !(zrow == v->focus && zt > 0) ? v->focus : -1;
        /* (the enlarged pictures: drawn at most 384 px and scaled, on the background thread, from the moment a ware is
         * highlighted, so they are ready, or nearly, when it is picked) */
        float area_h = bottom - top - 104, big = (rw < area_h ? rw : area_h) * u;
        int bigpx = ceil_i(big) < 384 ? ceil_i(big) : 384;
        { int pre = want >= 0 ? want : hov;
          if (pre >= 0 && ware_model(v, pre, mdl)) itemicon_spin_prefetch(mdl, bigpx, STEPS, 0.30f, 0.86f, step + 3); }
        if (hov >= 0 && ware_model(v, hov, mdl)) {
            float x = LX(rx + 8) + (icw * u - side0) * 0.5f, y = LY(top + hov * rowh + 6) + (ich * u - side0) * 0.5f;
            int n = 0; const u32 *px = itemicon_spin(mdl, ceil_i(side0), step, STEPS, 0.30f, 0.86f, &n);
            if (!px) { px = itemicon_get(mdl, ceil_i(side0), 0, 0.30f, 0, 0.86f); n = px ? itemicon_size_of(px) : 0; }
            if (px) ROLE(R2D_NONE, sc_blit(px, n, n, 0, 0, n, n, x, y, side0, side0, 256, 0, 0, 1));
        }
        /* the picked ware, coming forward */
        if (zrow >= 0 && zt > 0 && zrow < v->n && ware_model(v, zrow, mdl)) {
            float e = zt * zt * (3 - 2 * zt);
            float bx = LX(rx + rw * 0.5f) - big * 0.5f, byy = LY(top + 4) + (area_h * u - big) * 0.5f;
            float sx0 = LX(rx + 8) + (icw * u - side0) * 0.5f, sy0 = LY(top + zrow * rowh + 6) + (ich * u - side0) * 0.5f;
            float sd = side0 + (big - side0) * e, x = sx0 + (bx - sx0) * e, y = sy0 + (byy - sy0) * e;
            /* the list behind it fades back */
            sc_fill(LX(rx - 8), LY(top - 8), (rw + 16) * u, (bottom - top + 8) * u, 0xFFF1E3C0u, (int)(250 * e), 18 * u);
            sc_fill(x + sd * 0.12f, y + sd * 0.12f, sd * 0.76f, sd * 0.76f, 0xFFFFF8E2u, (int)(200 * e), sd * 0.38f);   /* (a soft light behind it) */
            /* (only sharp pictures here, never the row's enlarged (playtest 2026-12-19: "a low quality version of the
             * item initially"): the clock's angle when it is drawn, else the next one along from the last shown, else the
             * nearest drawn before the clock (PH: the background draws every 8th angle first), else the last shown again;
             * the very first, drawn now if the background has none yet) */
            static int bstep = -1; static char bmdl[8];
            if (strcmp(bmdl, mdl)) { bstep = -1; snprintf(bmdl, sizeof bmdl, "%.7s", mdl); }
            int n = 0; const u32 *px = itemicon_spin_ready(mdl, bigpx, step, STEPS, 0.30f, 0.86f, &n);
            if (px) bstep = step;
            else if (bstep >= 0 && (px = itemicon_spin_ready(mdl, bigpx, bstep + 1, STEPS, 0.30f, 0.86f, &n))) bstep = (bstep + 1) % STEPS;
            else if ((px = itemicon_spin_near(mdl, bigpx, step, STEPS, 0.30f, 0.86f, &n))) {}
            else if (bstep >= 0) px = itemicon_spin_ready(mdl, bigpx, bstep, STEPS, 0.30f, 0.86f, &n);
            if (!px) { px = itemicon_spin_now(mdl, bigpx, step, STEPS, 0.30f, 0.86f, &n); if (px) bstep = step; }
            if (!px) { px = itemicon_get(mdl, ceil_i(side0), 0, 0.30f, 0, 0.86f); n = px ? itemicon_size_of(px) : 0; }
            if (px) ROLE(R2D_NONE, sc_blit(px, n, n, 0, 0, n, n, x, y, sd, sd, 256, 0, 0, 1));
            if (e > 0.6f) {   /* its name and price under it */
                int a = (int)(256 * (e - 0.6f) / 0.4f);
                const char *name = ware_name(v, zrow);
                float tp = 34 * u / 14.0f, ty = byy + big + 8 * u;
                float tw = sc_text_width(name, tp);
                sc_draw_text(LX(rx + rw * 0.5f) - tw * 0.5f, ty, tp, name, 0xFF2E2416u, a);
                if (v->price[zrow] > 0) {
                    char t[16]; snprintf(t, sizeof t, "%d", v->price[zrow]);
                    float pp = 30 * u / 14.0f, pw = sc_text_width(t, pp), rh = 28 * u, rwid = rupee_w(rh);
                    float px0 = LX(rx + rw * 0.5f) - (rwid + 8 * u + pw) * 0.5f, py = ty + 14 * tp + 10 * u;
                    if (g_dig_ok && g_rupee_w) price_draw(LX(rx + rw * 0.5f), py + 14 * pp * 0.5f, price_k(u), t, 2, a);
                    else {
                        rupee(px0, py + (14 * pp - rh) * 0.5f, rh, a);
                        sc_draw_text(px0 + rwid + 8 * u, py, pp, t, 0xFF2E7D32u, a);
                    }
                }
            }
        }
    }
#undef LX
#undef LY
}
/* may this frame keep the ledger as drawn? (asked before the canvas is begun) */
int sc_ledger_keep_ok(const ShopView *v, u32 *key_out) {
    (void)key_out;
    if (!g_lkeep.valid || !g_lkeep.px || g_lkeep.cw != g_cw || g_lkeep.ch != g_ch) return 0;
    if (strcmp(g_ctx_name ? g_ctx_name : "", "shop")) return 0;   /* (the last frame wasn't the ledger) */
    const LedgerPic *P = &g_lpic[0];
    int portrait = P->px && g_frames - P->frame < 30;
    int bw = 0, bh = 0; const u32 *box = NULL;
    if (g_game_ph) { for (int eng = 0; eng < 2 && !box; eng++) box = sc_text_box_of(g_s2d[eng][0], &bw, &bh); if (!box) bw = bh = 0; }
    else { static char say[1024]; if (st_shop_say(say, sizeof say)) { bw = (int)str_hash(say); bh = 1; } }
    return ledger_key(v, bw, bh, portrait) == g_lkeep.key;
}
/* MARKING A PICTURE (the torch painting on the Isle of Ember, assist.c): the DS
 * shows the painting on the touch screen and the island's map (with the player's
 * notes) above it, to compare. Here they stand side by side at the same size: the
 * map on the left, the painting on the right with the pen cursor on it, and under
 * them what the buttons do and how many of the three marks are made. */
void sc_place_mark(const u32 *top, int made, int marking) {
    g_ctx_name = "mark";
    int w; const u32 *img = sc_touch_picture(0, &w);
    int ext = (w - 256) / 2;
    sc_backdrop_blur(img, w, 192, 165);
    float gap = g_ch * 0.035f, pw = (g_cw - 3 * gap) * 0.5f, ph = pw * 192 / 256;
    if (ph > g_ch * 0.74f) { ph = g_ch * 0.74f; pw = ph * 256 / 192; }
    float y = g_ch * 0.085f, xl = (g_cw - 2 * pw - gap) * 0.5f, xr = xl + pw + gap;
    sc_framed(top, 256, 192, 0, 0, 256, 192, xl, y, pw, ph, 256);
    const u32 *gpu2d_hd_picture(int *w, int *h, int *scale);
    int hw, hh, hs; const u32 *hd = gpu2d_hd_picture(&hw, &hh, &hs);
    if (hd && hw == w * hs) sc_framed(hd, hw, hh, ext * hs, 0, 256 * hs, 192 * hs, xr, y, pw, ph, 256);
    else sc_framed(img, w, 192, ext, 0, 256, 192, xr, y, pw, ph, 256);
    g_touch_place = (Placed){xr, y, pw / 256, 256, 192, 0, 0};
    g_touch_ok = 1;
    /* captions */
    float h = g_ch * 0.062f, px = h * 0.56f / 16.0f, cy = y + ph + g_ch * 0.03f;
    {   const char *t = "Your map";
        float tw = sc_text_width(t, px) + h * 0.8f, x = xl + (pw - tw) * 0.5f;
        sc_fill(x, cy, tw, h, 0xFF1B1D24u, 200, h * 0.3f);
        sc_draw_text(x + h * 0.4f, cy + (h - 14 * px) / 2 - px, px, t, 0xFFF6F1E4u, 256);
    }
    {   /* [stick] Move   [A] Mark a torch   and three pips */
        float g2 = h * 0.25f, pip = h * 0.42f;
        float w1 = pill(0, 0, h, -1, G_STICK, "Move", 255, 0), w2 = pill(0, 0, h, -1, G_ACTION, "Mark a torch", 255, 0);
        float pw3 = h * 0.4f * 2 + 3 * pip + 2 * pip * 0.5f, tot = w1 + g2 + w2 + g2 + pw3, x = xr + (pw - tot) * 0.5f;
        int a = marking ? 245 : 120;
        pill(x, cy, h, -1, G_STICK, "Move", a, 1); x += w1 + g2;
        pill(x, cy, h, -1, G_ACTION, "Mark a torch", a, 1); x += w2 + g2;
        sc_fill(x, cy, pw3, h, 0xFF1B1D24u, 200, h * 0.3f);
        for (int i = 0; i < 3; i++) {
            float cx = x + h * 0.4f + i * pip * 1.5f, py = cy + (h - pip) * 0.5f;
            sc_fill(cx, py, pip, pip, i < made ? 0xFFF0703Au : 0xFF4A4E5Au, 255, pip * 0.5f);
            if (i < made) sc_fill(cx + pip * 0.28f, py + pip * 0.28f, pip * 0.44f, pip * 0.44f, 0xFFFFE070u, 255, pip * 0.22f);
        }
    }
}

/* THE SHIPYARD (Customize, touch-screen mode 21): the DS shows the ship on the top
 * screen (turned to the part being looked at) and the parts panel on the touch
 * screen. The ship is what this is all about, so it is the big picture here, on the
 * left, at the 3D's own resolution; the panel stands beside it at a reading size,
 * with what the buttons do under it. */

u32 single_touch_rgb(int x, int y) {
    if ((unsigned)x >= 256 || (unsigned)y >= 192) return 0;
    return g_job_touch[y * 256 + x];
}
void sc_place_shipyard(const u32 *top) {
    g_ctx_name = "shipyard";
    /* the board: dark wood, a little lighter in the middle */
    sc_fill(0, 0, (float)g_cw, (float)g_ch, 0xFF24190Fu, 256, 0);
    sc_fill(g_cw * 0.015f, g_ch * 0.025f, g_cw * 0.97f, g_ch * 0.95f, 0xFF35261Au, 256, g_ch * 0.03f);
    float m = g_ch * 0.05f;
    /* the panel: right, half the height */
    float ps = g_ch * 0.5f / 192.0f, pw = 256 * ps, ph = 192 * ps;
    float px = g_cw - m * 1.2f - pw, py = (g_ch - ph) * 0.45f;
    /* the ship: the rest, on the left, as large as it fits. The 3D alone (the DS's
     * gilt frame is its own here), at the 3D's high resolution when there is one */
    float aw = px - 2.4f * m, ah = g_ch - 2.4f * m - g_ch * 0.08f;   /* (room under it for the set line) */
    float vs = aw / 256; if (ah / 192 < vs) vs = ah / 192;
    float vw = 256 * vs, vh = 192 * vs, vx = m * 1.2f + (aw - vw) * 0.5f, vy = (g_ch - vh - g_ch * 0.08f) * 0.5f;
    float b = g_ch * 0.012f;
    sc_fill(vx - 2 * b + g_ch * 0.006f, vy - 2 * b + g_ch * 0.01f, vw + 4 * b, vh + 4 * b, 0xFF000000u, 110, b * 2.5f);   /* shadow */
    sc_fill(vx - 2 * b, vy - 2 * b, vw + 4 * b, vh + 4 * b, 0xFFE2BE58u, 256, b * 2.5f);   /* gilt */
    sc_fill(vx - b * 0.9f, vy - b * 0.9f, vw + 1.8f * b, vh + 1.8f * b, 0xFF7A5A22u, 256, b * 1.2f);
    int sw = g_s3d_w[0], ext = (sw - 256) / 2;
    int fresh = g_s3d_frame[0] != ~0ull && g_frames - g_s3d_frame[0] < 6;
    int drawn = 0;
    if (fresh) {
        extern u16 g_3d_hd[2][192 * HD_SMAX][448 * HD_SMAX];
        extern int g_3d_hd_w[2], g_3d_hd_s[2], g_hd_back, g_hd_front; extern u64 g_hd_used;
        g_hd_used = g_frames; gpu3d_hd_need();
        int hb = g_3d_hd_s[g_hd_back] >= 2 ? g_hd_back : g_hd_front, S = g_3d_hd_s[hb];
        if (S >= 2 && g_3d_hd_w[hb] == sw * S) {
            int hw = 256 * S, hh = 192 * S, x0 = ext * S;
            const u32 *pixels = sc_camera_pixels(448 * HD_SMAX, g_3d_hd[hb], x0, hw, hh, 0xFFD0B478u);
            if (pixels) {

                sc_blit(pixels, hw, hh, 0, 0, hw, hh, vx, vy, vw, vh, 256, b, 0, 0);
                drawn = 1;
            }
        }
        if (!drawn && sw >= 256) { sc_blit(g_s3d[0], sw, 192, ext, 0, 256, 192, vx, vy, vw, vh, 256, b, 0, 0); drawn = 1; }
    }
    if (!drawn) sc_blit(top, 256, 192, 0, 0, 256, 192, vx, vy, vw, vh, 256, b, 0, 0);
    {   /* under the ship: how many of its eight parts are of one set (the parts it
         * has on, a pip each, coloured by set; the largest set's count) */
        u32 im = rd32(0x027E0FB4);
        if (im >= 0x02000000u && im < 0x02400000u) {
            int set[8], cnt[9] = {0}, best = 0;
            for (int i = 0; i < 8; i++) { set[i] = (int)rd32(im + 0x28 + 4 * i); if (set[i] < 0 || set[i] > 8) set[i] = 0; cnt[set[i]]++; }
            for (int k = 0; k < 9; k++) if (cnt[k] > best) best = cnt[k];
            static const u32 col[9] = {0xFF9A6A3Cu, 0xFFF2EEE2u, 0xFF7E8C9Au, 0xFFA59E8Eu, 0xFF6E9C5Au, 0xFFB0303Cu, 0xFF2FB0A0u, 0xFF4A62C8u, 0xFFE6BE3Au};
            /* the pips in set order, so a set's pips stand together */
            int ord[8], n = 0;
            for (int k = 0; k < 9; k++) for (int i = 0; i < 8; i++) if (set[i] == k) ord[n++] = k;
            float h = g_ch * 0.05f, tp = h * 0.5f / 14.0f, pip = h * 0.5f, gap = pip * 0.45f;
            const char *t = "Matching parts"; char c[24]; snprintf(c, sizeof c, "%d of 8", best);
            float tw = sc_text_width(t, tp), cw2 = sc_text_width(c, tp), pw8 = 8 * pip + 7 * gap;
            float tot = h * 0.4f + tw + h * 0.4f + pw8 + h * 0.4f + cw2 + h * 0.4f, x = vx + (vw - tot) * 0.5f, y = vy + vh + g_ch * 0.03f;
            sc_fill(x, y, tot, h, 0xFF1B140Cu, 200, h * 0.3f);
            sc_draw_text(x + h * 0.4f, y + (h - 14 * tp) * 0.5f - tp, tp, t, 0xFFD9C79Au, 256);
            float qx = x + h * 0.4f + tw + h * 0.4f, qy = y + (h - pip) * 0.5f;
            for (int i = 0; i < 8; i++) {
                sc_fill(qx + i * (pip + gap), qy, pip, pip, 0xFF000000u, 120, pip * 0.5f);
                sc_fill(qx + i * (pip + gap) + pip * 0.12f, qy + pip * 0.12f, pip * 0.76f, pip * 0.76f, col[ord[i]], 256, pip * 0.38f);
            }
            sc_draw_text(qx + pw8 + h * 0.4f, y + (h - 14 * tp) * 0.5f - tp, tp, c, best == 8 ? 0xFFFFD54Au : 0xFFF1E3C0u, 256);
        }
    }
    ROLE(R2D_UI, sc_framed(g_job_touch, 256, 192, 0, 0, 256, 192, px, py, pw, ph, 256));
    g_touch_place = (Placed){px, py, ps, 256, 192, 1, 0};
    g_touch_ok = 1;
    int list = assist_yard_list();
    {   /* a title over the panel */
        float th = g_ch * 0.06f, tp = th * 0.62f / 14.0f;
        const char *t = list ? "Choose a part" : "Customize your ship";
        sc_draw_text(px + g_ch * 0.008f, py - th - g_ch * 0.01f + (th - 14 * tp) * 0.5f, tp, t, 0xFFF1E3C0u, 256);
    }
    {   /* what the buttons do, under it */
        float h = g_ch * 0.046f, g2 = h * 0.26f, cy = py + ph + g_ch * 0.03f;
        const char *a = list ? "Try on / Attach" : "Open";
        float w1 = pill(0, 0, h, -1, G_STICK, "Choose", 255, 0), w2 = pill(0, 0, h, -1, G_ACTION, a, 255, 0), w3 = pill(0, 0, h, -1, G_ROLL, "Back", 255, 0);
        float tot = w1 + g2 + w2 + g2 + w3, x = px + (pw - tot) * 0.5f;
        if (x + tot > g_cw - m * 0.4f) x = g_cw - m * 0.4f - tot;
        pill(x, cy, h, -1, G_STICK, "Choose", 235, 1); x += w1 + g2;
        pill(x, cy, h, -1, G_ACTION, a, 235, 1); x += w2 + g2;
        pill(x, cy, h, -1, G_ROLL, "Back", 235, 1);
        if (list) {
            float sp = h * 0.42f / 14.0f;
            const char *t = "The first press tries a part on, the second attaches it";
            sc_draw_text(px + (pw - sc_text_width(t, sp)) * 0.5f, cy + h + g_ch * 0.018f, sp, t, 0xFFB9A47Au, 256);
        }
    }
}

/* VIEW SHIP (touch-screen mode 31, at the shipyard or in the Collection): the ship
 * on the touch screen, turned by dragging it, + and - beside it. Here it is the big
 * picture on the left (at the 3D's resolution); the DS's top screen only said to
 * touch the ship, so its place goes to what turns and zooms it here. */
void sc_place_shipview(void) {
    g_ctx_name = "view ship";
    sc_fill(0, 0, (float)g_cw, (float)g_ch, 0xFF24190Fu, 256, 0);
    sc_fill(g_cw * 0.015f, g_ch * 0.025f, g_cw * 0.97f, g_ch * 0.95f, 0xFF35261Au, 256, g_ch * 0.03f);
    int w; const u32 *img = sc_touch_picture(0, &w);
    int ext = (w - 256) / 2;
    const u32 *gpu2d_hd_picture(int *w, int *h, int *scale);
    int hw, hh, hs; const u32 *hd = gpu2d_hd_picture(&hw, &hh, &hs);
    float m = g_ch * 0.05f, side = g_cw * 0.27f;
    float aw = g_cw - side - 3 * m, ah = g_ch - 2 * m;
    /* (the whole widened picture: its Back button stands out in the widening) */
    float s = aw / w; if (ah / 192 < s) s = ah / 192;
    float pw = w * s, ph = 192 * s, x = m + (aw - pw) * 0.5f, y = (g_ch - ph) * 0.5f;
    (void)ext;
    if (hd && hw == w * hs) sc_framed(hd, hw, hh, 0, 0, hw, hh, x, y, pw, ph, 256);
    else sc_framed(img, w, 192, 0, 0, w, 192, x, y, pw, ph, 256);
    g_touch_place = (Placed){x, y, s, w, 192, 0, 1};
    g_touch_ok = 1;
    /* the card: what turns it, what zooms it, the way back */
    float cx = x + pw + m, cw = g_cw - cx - m, h = g_ch * 0.056f, gap = h * 0.55f;
    float ch = h * 5.6f, cy = (g_ch - ch) * 0.5f;
    sc_fill(cx, cy, cw, ch, 0xFF1B140Cu, 210, h * 0.4f);
    float tp = h * 0.62f / 14.0f;
    sc_draw_text(cx + h * 0.5f, cy + h * 0.35f, tp, "Your ship", 0xFFF1E3C0u, 256);
    float ly = cy + h * 1.45f, lx = cx + h * 0.5f, sp = h * 0.48f / 14.0f;
    int kbm = dialogue_scheme() == DLG_KBM;
    struct { int g; const char *t; } row[3] = {{G_STICK, "Turn it (or drag it)"}, {G_CAM, kbm ? "Zoom out / in" : "Zoom (or the D-pad)"}, {G_ROLL, "Back"}};
    for (int i = 0; i < 3; i++) {
        float gw = glyph(lx, ly, h * 0.8f, row[i].g, 240);
        sc_draw_text(lx + gw + h * 0.35f, ly + (h * 0.8f - 14 * sp) * 0.5f - sp, sp, row[i].t, 0xFFD9C79Au, 256);
        ly += h * 0.8f + gap;
    }
}

#include "trainboard.inc"
#include "shipboard.inc"
