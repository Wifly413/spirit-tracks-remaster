/* Screen classification, file selection and menu boards. */
#include "single_internal.h"
#include "padbind.h"
#include "texpack.h"
#include "menuart.h"
#include "settings.h"

u32 *g_fs_board;
static int g_fs_board_w, g_fs_board_h, g_fs_board_bw, g_fs_board_bh, g_fs_board_ds, g_fs_board_split;
static u32 g_fs_raw[768 * 192];
static int g_fs_raw_ok, g_fs_raw_ds, g_fs_raw_w, g_fs_raw_h, g_fs_raw_hd, g_fs_raw_fading, g_fs_raw_split;
static float g_fs_raw_bs, g_fs_cached_step;
static int g_fs_cached_width, g_fs_cached_pad, g_fs_cached_bch;
static u32 g_fs_board_ver;
u32 bg2d_gen(void);
void sc_st_file_board(int fs_bgw, float bs, u16 mb) {
    /* (the whole board in the middle, its mirror image at either side: its shading goes on without a step) */
    const u32 *bp = g_job_fs_bg; int bw = fs_bgw, bx = 0, by = 0, bcw = fs_bgw, bch = 192;
    float side = (g_cw - fs_bgw * bs) * 0.5f;
    /* Every brightness step invalidates the enlarged background. Keep the
     * moving buttons and letters in HD and resample only the fading ground
     * directly. The settled board keeps its full 2D filter. */
    int split = g_split_ok && !sc_main_layer_active();
    int fading = split && (mb & 31) && ((mb >> 14) == 1 || (mb >> 14) == 2);
    int hd_key = (int)(bg2d_gen() << 8) + g_compare_ds * 64 + g_hd2d * 4 + g_hd2d_style;
    if (g_fs_board && g_fs_raw_ok && g_fs_raw_split && split &&
        g_fs_raw_ds == fs_bgw && g_fs_raw_w == g_cw && g_fs_raw_h == g_ch &&
        g_fs_raw_hd == hd_key && g_fs_raw_fading == fading && fabsf(g_fs_raw_bs - bs) < 1e-4f &&
        fs_bgw <= 768 && !memcmp(g_fs_raw, g_job_fs_bg, (size_t)fs_bgw * 192 * sizeof(u32))) {
        u32 *board = g_fs_board + g_fs_board_bw * g_fs_board_bh;
        sc_main_layer(board, g_fs_cached_width, g_fs_cached_bch, side - g_fs_cached_pad * g_fs_cached_step, 0, g_fs_cached_width * g_fs_cached_step, 192 * bs);
        sc_main_layer_ver(g_fs_board_ver);
        if (fading) sc_g_mainl_soft_ok(board);
        return;
    }
    if (!fading && g_hd2d && !g_compare_ds && bs >= 1.15f)
        sc_hd2d_swap(&bp, &bw, &bx, &by, &bcw, &bch, fs_bgw * bs, 1);
    float step = fs_bgw * bs / bw;
    int pad = side > 0 ? (int)ceilf(side / step) : 0;
    int width = bw + 2 * pad;
    if (pad > bw || width > 4096) split = 0;
    /* Keep the board alone, before the moving relief, cursor and buttons.
     * Compare the actual pixels so fades, F3 and late pack loads all work.
     * Both the original board and hd2d_swap's result are tightly packed. */
    size_t src_bytes = (size_t)bw * bch * sizeof(u32);
    size_t dst_bytes = (split ? (size_t)width * bch : (size_t)g_cw * g_ch) * sizeof(u32);
    int same_size = g_fs_board && g_fs_board_w == g_cw && g_fs_board_h == g_ch &&
                    g_fs_board_bw == bw && g_fs_board_bh == bch && g_fs_board_ds == fs_bgw &&
                    g_fs_board_split == split;
    if (!same_size) {
        free(g_fs_board);
        g_fs_board = malloc(src_bytes + dst_bytes);
        g_fs_board_w = g_cw; g_fs_board_h = g_ch; g_fs_board_bw = bw; g_fs_board_bh = bch;
        g_fs_board_ds = fs_bgw; g_fs_board_split = split;
    }
    int hit = same_size && !memcmp(g_fs_board, bp, src_bytes);
    if (split && g_fs_board) {
        /* Mirror and shade at source resolution. The GPU can scale the
         * completed board without a second full-size canvas upload. */
        u32 *board = g_fs_board + bw * bch;
        if (!hit) {
            if (!++g_fs_board_ver) g_fs_board_ver = 1;
            memcpy(g_fs_board, bp, src_bytes);
            int ew = width / 10;
            for (int y = 0; y < bch; y++) {
                u32 *row = board + y * width;
                memcpy(row + pad, bp + y * bw, (size_t)bw * sizeof *row);
                for (int i = 0; i < pad; i++) {
                    row[pad-1-i] = row[pad+i];
                    row[pad+bw+i] = row[pad+bw-1-i];
                }
                for (int i = 0; i < ew; i++) {
                    float t = 1.0f - (float)i / ew;
                    int a = (int)(64.0f * t * t);
                    row[i] = mix(row[i], 0xFF0E2A10u, a);
                    row[width-1-i] = mix(row[width-1-i], 0xFF0E2A10u, a);
                }
            }
        }
        if (fs_bgw <= 768) {
            memcpy(g_fs_raw, g_job_fs_bg, (size_t)fs_bgw * 192 * sizeof(u32));
            g_fs_raw_ok = 1; g_fs_raw_ds = fs_bgw; g_fs_raw_w = g_cw; g_fs_raw_h = g_ch;
            g_fs_raw_hd = hd_key; g_fs_raw_fading = fading; g_fs_raw_split = 1; g_fs_raw_bs = bs;
            g_fs_cached_width = width; g_fs_cached_pad = pad; g_fs_cached_bch = bch; g_fs_cached_step = step;
        }
        sc_main_layer(board, width, bch, side - pad * step, 0, width * step, 192 * bs);
        sc_main_layer_ver(g_fs_board_ver);
        if (fading) sc_g_mainl_soft_ok(board);
        return;
    }
    g_fs_raw_ok = 0;
    if (hit) {
        memcpy(g_canvas, g_fs_board + bw * bch, dst_bytes);
        sc_touched_all();
        return;
    }
    int role = g_blit_role; g_blit_role = R2D_NONE;
    if (side > 0) {
        static u32 *mir; static size_t mcap;
        float ps = fs_bgw * bs / bcw; int n = (int)ceilf(side / ps) + 1; if (n > bcw) n = bcw;
        if ((size_t)n * bch > mcap) { free(mir); mir = malloc((size_t)n * bch * 4); mcap = mir ? (size_t)n * bch : 0; }
        sc_fill(0, 0, (float)g_cw, (float)g_ch, 0xFF6C9048u, 256, 0);
        for (int s = 0; s < 2 && mir; s++) {
            for (int y = 0; y < bch; y++) { const u32 *r = &bp[(size_t)(by + y) * bw + bx + (s ? bcw - 1 : n - 1)]; u32 *d = &mir[(size_t)y * n]; for (int i = 0; i < n; i++) d[i] = r[-i]; }
            sc_blit(mir, n, bch, 0, 0, n, bch, s ? g_cw - side : side - n * ps, 0, n * ps, 192 * bs, 256, 0, 0, 0);
        }
    }
    sc_blit(bp, bw, bch, bx, by, bcw, bch, side, 0, fs_bgw * bs, 192 * bs, 256, 0, 0, 0);
    g_blit_role = role;
    /* Shade both edges row by row. One full-height fill per column
     * repeatedly evicted the same rows during the file screen transition. */
    int ew = g_cw / 10;
    for (int y = 0; y < g_ch; y++) {
        u32 *row = g_canvas + y * g_cw;
        for (int k = 0; k < ew; k++) {
            float t = 1.0f - (float)k / ew; int a = (int)(64.0f * t * t);
            if (!a) break;
            row[k] = mix(row[k], 0xFF0E2A10u, a);
            row[g_cw-1-k] = mix(row[g_cw-1-k], 0xFF0E2A10u, a);
        }
    }
    if (!g_fs_board) return;
    memcpy(g_fs_board, bp, src_bytes);
    memcpy(g_fs_board + bw * bch, g_canvas, dst_bytes);
}

/* ------------------------------------------------------------- analysis */

/* Classify a DS-width picture of the non-touch screen. */

int sc_classify_top(const u32 *img, int *bx0, int *by0, int *bx1, int *by1) {
    int dark = 0, x0 = 256, y0 = 192, x1 = 0, y1 = 0;
    for (int y = 0; y < 192; y += 2) {
        int row_dark = 0;
        for (int x = 0; x < 256; x += 2) {
            u32 c = img[y * 256 + x];
            if (sc_is_dark(c)) { row_dark++; continue; }
            if (x < x0) x0 = x;
            if (x > x1) x1 = x;
        }
        dark += row_dark;
        if (row_dark < 128) {
            if (y < y0) y0 = y;
            y1 = y;
        }
    }
    int total = 128 * 96;
    *bx0 = x0; *by0 = y0; *bx1 = x1 + 2; *by1 = y1 + 2;
    if (dark > total * 97 / 100) return TOP_EMPTY;
    /* a message box: mostly black, the rest one light rectangle low on the screen */
    if (dark > total * 55 / 100 && y0 > 60 && x1 - x0 > 120) return TOP_TEXT;
    return TOP_PICTURE;
}

int sc_black_share(const u32 *img) {   /* how much of a screen is black, in hundredths (100: all of it) */
    int n = 0; for (int i = 0; i < 256 * 192; i++) n += ((img[i] >> 16) & 255) + ((img[i] >> 8) & 255) + (img[i] & 255) < 24;
    return n * 100 / (256 * 192);
}
/* The message box of the other screen as a whole box. The game puts it at the
 * bottom of the top screen with its lower edge hidden by the DS's screen gap; over
 * the picture it needs that edge, so the box is completed by mirroring its own top
 * border (and the padding above the first line of text) below the last line.
 * img: a transparent 2D-only job of that screen. Returns a 256-wide buffer. */
static u32 g_box[256 * 256];
const u32 *sc_message_box(const u32 *img, int *bw, int *bh) {
    int x0 = 256, y0 = 192, x1 = -1, y1 = -1, cropped = 0;
    for (int y = 0; y < 192; y++) for (int x = 0; x < 256; x++)
        if (img[y * 256 + x] >> 24) { if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; }
    if (x1 < 0) return NULL;
    {   /* the box is the biggest lit, connected patch: other things the screen still
         * shows (a black backdrop, a chart's markers in Bellumbeck's fight) stay out */
        static u8 lab[256 * 192]; static int stack[256 * 192];
        memset(lab, 0, sizeof lab);
        int bn = 0, bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
        for (int i = 0; i < 256 * 192; i++) {
            u32 c = img[i];
            if (lab[i] || !(c >> 24) || ((c >> 16) & 255) + ((c >> 8) & 255) + (c & 255) < 120) continue;
            int sp = 0, n = 0, cx0 = 256, cy0 = 192, cx1 = -1, cy1 = -1;
            lab[i] = 1; stack[sp++] = i;
            while (sp) {
                int k = stack[--sp], x = k & 255, y = k >> 8; n++;
                if (x < cx0) cx0 = x;
                if (x > cx1) cx1 = x;
                if (y < cy0) cy0 = y;
                if (y > cy1) cy1 = y;
                static const int dx[4] = {1, -1, 0, 0}, dy[4] = {0, 0, 1, -1};
                for (int d = 0; d < 4; d++) {
                    int xx = x + dx[d], yy = y + dy[d];
                    if (xx < 0 || xx >= 256 || yy < 0 || yy >= 192) continue;
                    int j = yy * 256 + xx; u32 cc = img[j];
                    if (lab[j] || !(cc >> 24) || ((cc >> 16) & 255) + ((cc >> 8) & 255) + (cc & 255) < 120) continue;
                    lab[j] = 1; stack[sp++] = j;
                }
            }
            if (n > bn) { bn = n; bx0 = cx0; by0 = cy0; bx1 = cx1; by1 = cy1; }
        }

        if (bn >= 2000 && (bx0 - x0 > 6 || x1 - bx1 > 6 || by0 - y0 > 6 || y1 - by1 > 6)) {   /* (only when something else was there) */
            /* grow by the box's dark rim, a pixel or two */
            x0 = bx0 > 2 ? bx0 - 2 : 0; y0 = by0 > 2 ? by0 - 2 : 0; x1 = bx1 + 2 < 255 ? bx1 + 2 : 255; y1 = by1 + 2 < 191 ? by1 + 2 : 191;
            cropped = 1;
        }
    }
    x1++; y1++;
    int w = x1 - x0, h = y1 - y0;
    /* rows of the box that hold text: pixels much darker than the box at its middle */
    int extra = 0;
    if (y1 >= 190 && w > 8) {
        u32 ref = img[((y0 + y1) / 2) * 256 + x0 + 3];
        int lref = ((ref >> 16) & 255) + ((ref >> 8) & 255) + (ref & 255);
        int first = -1, last = -1;
        for (int y = y0; y < y1; y++)
            for (int x = x0 + 4; x < x1 - 4; x++) {
                u32 c = img[y * 256 + x];
                int l = ((c >> 16) & 255) + ((c >> 8) & 255) + (c & 255);
                if ((c >> 24) && l < lref - 200) { if (first < 0) first = y; last = y; break; }
            }
        if (first >= 0) {
            int top_pad = first - y0, bot_pad = y1 - 1 - last;
            extra = top_pad - bot_pad;
            if (extra < 0) extra = 0;
            if (h + extra > 256) extra = 256 - h;
        }
    }
    for (int y = 0; y < h + extra; y++) {
        int sy = y < h ? y0 + y : y0 + (h + extra - 1 - y);   /* mirrored top rows */
        memcpy(&g_box[y * w], &img[sy * 256 + x0], (size_t)w * 4);
    }
    if (cropped)   /* what was behind the box's rounded corners (black) goes */
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            if (x > 3 && x < w - 4 && y > 3 && y < h - 4) continue;
            u32 c = g_box[y * w + x];
            if (((c >> 16) & 255) + ((c >> 8) & 255) + (c & 255) < 40) g_box[y * w + x] = 0;
        }
    *bw = w; *bh = h + extra;
    return g_box;
}
/* A menu board: the two screens' backdrops were one tall panel on the DS (the top
 * screen has its upper frame, the bottom screen its lower one). Put back together
 * and stretched by repeating the inside (9-slice, mirrored so nothing seams), it
 * becomes one panel the size of the canvas. Out: W x H in DS pixels. */
u32 g_board[768 * 400];
void sc_build_board(const u32 *top, const u32 *bot, int W, int H) {
    enum { BX = 24, BY = 36 };   /* frame sizes; the inside starts below the panel's inner frame line */
    const int nx = 256 - 2 * BX, ny = 192 - 2 * BY;
    for (int Y = 0; Y < H; Y++) {
        int ys;
        if (Y < BY) ys = Y;
        else if (Y >= H - BY) ys = 192 - (H - Y);
        else { int t = (Y - BY) % (2 * ny); ys = BY + (t < ny ? t : 2 * ny - 1 - t); }
        /* upper frame from the top screen, everything else from the touch screen's
         * panel (the two panels' inner edges don't match) */
        const u32 *src = Y < BY ? &top[ys * 256] : &bot[ys * 256];
        for (int X = 0; X < W; X++) {
            int xs;
            if (X < BX) xs = X;
            else if (X >= W - BX) xs = 256 - (W - X);
            else { int t = (X - BX) % (2 * nx); xs = BX + (t < nx ? t : 2 * nx - 1 - t); }
            g_board[Y * W + X] = src[xs] | 0xFF000000u;
        }
    }
}
/* A button on its own in a bottom corner of a transparent 256x192 sprite layer:
 * the sprite pixels connected to the corner, if they form a small separate piece. */
u32 g_btn[2][256 * 192];   /* the buttons found, alone */
int sc_corner_button(const u32 *img, int right, int *x0, int *x1, int *y0) {
    static u8 seen[256 * 192];
    u32 *out = g_btn[right];
    static int stack[256 * 192];
    memset(seen, 0, sizeof seen);
    int n = 0, lo = 256, hi = -1, top = 192;
    for (int y = 164; y < 192; y++)
        for (int k = 0; k < 6; k++) {
            int x = right ? 255 - k : k, i = y * 256 + x;
            if ((img[i] >> 24) && !seen[i]) { seen[i] = 1; stack[n++] = i; }
        }
    int count = 0;
    while (n) {
        int i = stack[--n], x = i & 255, y = i >> 8;
        if (++count > 4000) return 0;   /* too big to be a button */
        if (x < lo) lo = x;
        if (x > hi) hi = x;
        if (y < top) top = y;
        for (int dy = -2; dy <= 2; dy++) for (int dx = -2; dx <= 2; dx++) {   /* gaps of a pixel join */
            int X = x + dx, Y = y + dy;
            if (X < 0 || X > 255 || Y < 0 || Y > 191) continue;
            int j = Y * 256 + X;
            if (!seen[j] && (img[j] >> 24)) { seen[j] = 1; stack[n++] = j; }
        }
    }
    if (hi < 0 || hi - lo > 48 || top < 140) return 0;
    for (int i = 0; i < 256 * 192; i++) out[i] = seen[i] ? img[i] : 0;
    *x0 = lo; *x1 = hi + 1; *y0 = top;
    return 1;
}
int sc_coverage(const u32 *img) {
    int n = 0;
    for (int y = 0; y < 192; y += 4) for (int x = 0; x < 256; x += 4) n += (img[y * 256 + x] >> 24) != 0;
    return n * 100 / (64 * 48);
}
MenuBox g_menu_board;   /* where the board was drawn (a click outside it closes the menu) */
static float menu_chip(float x, float y, float h, const char *t, int draw) {
    float px = h * 0.5f / 16.0f * 1.6f, w = sc_text_width(t, px) + h * 0.7f;
    if (w < h) w = h;
    if (draw) {
        sc_fill(x, y + h * 0.08f, w, h, 0xFF15130Fu, 160, h * 0.22f);
        sc_fill(x, y, w, h * 0.92f, 0xFFF7F0DCu, 256, h * 0.22f);
        sc_draw_text(x + (w - sc_text_width(t, px)) * 0.5f, y + (h * 0.92f - 16 * px) * 0.5f + px, px, t, 0xFF3A2A18u, 256);
    }
    return w;
}
/* one hint: a button (an Xbox / PlayStation / Nintendo face button, or a key chip) and a word */
static float menu_hint(float x, float y, float h, int face, const char *keys, const char *word, int draw) {
    float w;
    int sch = dialogue_scheme();
    if (face >= 0 && sch != DLG_KBM) {   /* the menu's own buttons: A selects, B goes back (not remapped) */
        w = h;
        if (draw) {
            int b = face == 3 ? PS_B : PS_A, style = dlg_pad_style(sch);
            static const u32 xcol[2] = {0xFF3F9B3Au, 0xFFC8392Eu}, pcol[2] = {0xFF9CC2F5u, 0xFFF08A8Au};
            u32 one[1] = {style == 1 ? 0xFF262A33u : style == 2 ? 0xFFE6E8ECu : xcol[b]};
            sc_blit(one, 1, 1, 0, 0, 1, 1, x, y, h, h, 256, 0, 1, 0);
            if (style == 2) sc_ring(x + h / 2, y + h / 2, h * 0.47f, h * 0.05f, 0xFF7A808Cu, 256);
            const char *lab = padbind_button_name(b, style); float px = h * 0.62f / 16.0f;
            sc_draw_text(x + (h - sc_text_width(lab, px)) * 0.5f, y + (h - 14 * px) * 0.5f - px, px, lab, style == 1 ? pcol[b] : style == 2 ? 0xFF22252Bu : 0xFFFFFFFFu, 256);
        }
    }
    else w = menu_chip(x, y, h, keys, draw);
    float px = h * 0.62f / 16.0f;
    if (draw) sc_draw_text(x + w + h * 0.3f, y + (h - 14 * px) * 0.5f - px, px, word, 0xFF4A3622u, 256);
    return w + h * 0.3f + sc_text_width(word, px) + h * 0.9f;
}
MenuBox g_menu_slider[MENU_MAX_ITEMS];   /* each row's slider track as last drawn (frontend_menu.inc: the mouse) */
MenuBox g_menu_larrow[MENU_MAX_ITEMS];   /* each row's left arrow where the game's look draws one (w 0: the plain menu's rule) */
/* ---- the settings menu in the game's own look (Settings > Game > Menu look; menuart.c reads the pieces from the
 * player's ROM). One layout for both games, after Spirit Tracks' mockup of a board from its file screen's Options art
 * (2026-12-20): a patterned backdrop; the pages as buttons stacked on the left (the open one in another colour, stuck
 * out) with Back under them; a header bar with "Settings" over a board; each row a name and a value strip between
 * arrows (the chosen row's arrows stronger), a pointer at the chosen row, a scroll bar at the board's right; the help
 * on a plaque along the bottom. The pieces and colours are each game's (menuart.c); any piece missing: the plain menu. */

int g_menu_look = 1;   /* 0 the game's art (when found), 1 plain */
/* a piece stretched to w x h: its borders kept (k screen pixels a piece pixel, less if the box is too small), the
 * edges and the middle filled from its plain part (MenuPic) */
static void art_nine(const MenuPic *p, float x, float y, float w, float h, float k, int a) {
    float kx = k, ky = k;
    if ((p->l + p->r) * kx > w) kx = w / (float)(p->l + p->r + 1);
    if ((p->t + p->b) * ky > h) ky = h / (float)(p->t + p->b + 1);
    float bl = p->l * kx, br = p->r * kx, bt = p->t * ky, bb = p->b * ky;
    int mw = p->mx1 - p->mx0, mh = p->my1 - p->my0;
    float xs[3] = {x, x + bl, x + w - br}, ws[3] = {bl, w - bl - br, br};
    float ys[3] = {y, y + bt, y + h - bb}, hs[3] = {bt, h - bt - bb, bb};
    int sx[3] = {0, p->mx0, p->w - p->r}, sw[3] = {p->l, mw, p->r};
    int sy[3] = {0, p->my0, p->h - p->b}, sh[3] = {p->t, mh, p->b};
    for (int j = 0; j < 3; j++) for (int i = 0; i < 3; i++) {
        if (ws[i] <= 0 || hs[j] <= 0 || sw[i] <= 0 || sh[j] <= 0) continue;
        float ox = i == 1 ? 0.5f : 0, oy = j == 1 ? 0.5f : 0;   /* (the middle overlaps by half a pixel: no seams) */
        sc_blit(p->px, p->w, p->h, sx[i], sy[j], sw[i], sh[j], xs[i] - ox, ys[j] - oy, ws[i] + 2 * ox, hs[j] + 2 * oy, a, 0, 0, 1);
    }
}
static void art_pic(const MenuPic *p, float x, float y, float h, int a) {
    sc_blit(p->px, p->w, p->h, 0, 0, p->w, p->h, x, y, h * p->w / p->h, h, a, 0, 0, 1);
}
/* the backdrop's pattern repeated at k whole screen pixels a pixel (one bigger sheet made once, so few blits);
 * mirrored: every other copy flipped, so a pattern with a gradient meets itself without a seam */
static void art_tile(const MenuPic *p, float x, float y, float w, float h, int k, int a, int mirror) {
    static u32 *sheet; static int sw, shh; static const MenuPic *src;
    if (src != p) {
        free(sheet); src = p;
        int nx = 128 / p->w > 1 ? 128 / p->w : 1, ny = 128 / p->h > 1 ? 128 / p->h : 1;
        if (mirror) { nx += nx & 1; ny += ny & 1; }
        sw = p->w * nx; shh = p->h * ny; sheet = malloc((size_t)sw * shh * 4);
        if (!sheet) { src = NULL; return; }
        for (int yy = 0; yy < shh; yy++) for (int xx = 0; xx < sw; xx++) {
            int sx = xx % p->w, sy = yy % p->h;
            if (mirror && (xx / p->w) & 1) sx = p->w - 1 - sx;
            if (mirror && (yy / p->h) & 1) sy = p->h - 1 - sy;
            sheet[yy * sw + xx] = p->px[sy * p->w + sx];
        }
    }
    if (k < 1) k = 1;
    float tw = (float)sw * k, th = (float)shh * k;
    for (float ty = y; ty < y + h; ty += th) for (float tx = x; tx < x + w; tx += tw) {
        float cw = tx + tw > x + w ? x + w - tx : tw, ch = ty + th > y + h ? y + h - ty : th;
        int scw = (int)ceilf(cw / k), sch = (int)ceilf(ch / k);
        sc_blit(sheet, sw, shh, 0, 0, scw, sch, tx, ty, (float)scw * k, (float)sch * k, a, 0, 0, 1);
    }
}
/* text with a dark rim, as the game's own labels */
float sc_text_rim(float x, float y, float px, const char *t, u32 fg, u32 rim, int a) {
    float o = px * 0.82f; if (o < 1) o = 1;
    static const signed char d[8][2] = {{-1,0},{1,0},{0,-1},{0,1},{-1,-1},{1,-1},{-1,1},{1,1}};
    for (int k = 0; k < 8; k++) sc_draw_text(x + d[k][0] * o, y + d[k][1] * o, px, t, rim, a);
    return sc_draw_text(x, y, px, t, fg, a);
}
/* text centred (vertically) in a box of height h, shrunk to fit maxw */
void sc_text_in(float x, float y, float maxw, float h, float px, const char *t, u32 fg, u32 rim, int centre, int a) {
    float tw = sc_text_width(t, px);
    if (tw > maxw && tw > 0) { px *= maxw / tw; tw = sc_text_width(t, px); }
    float tx = centre ? x + (maxw - tw) * 0.5f : x, ty = y + (h - 14 * px) * 0.5f - px * 0.5f;
    if (rim >> 24) {   /* (a thinner rim than text_rim's: these are on the game's own plain pieces) */
        float o = px * 0.55f; if (o < 1) o = 1;
        static const signed char d[8][2] = {{-1,0},{1,0},{0,-1},{0,1},{-1,-1},{1,-1},{-1,1},{1,1}};
        for (int k = 0; k < 8; k++) sc_draw_text(tx + d[k][0] * o, ty + d[k][1] * o, px, t, rim, a);
    }
    sc_draw_text(tx, ty, px, t, fg, a);
}
/* the help text wrapped to width maxw: up to maxl lines */
int sc_wrap_lines(const char *t, float px, float maxw, char ln[][200], int maxl) {
    int nl = 0; const char *q = t;
    while (*q && nl < maxl) {
        int n = (int)strlen(q), best = n; char tmp[200];
        snprintf(tmp, sizeof tmp, "%.*s", n, q);
        if (n >= (int)sizeof tmp || sc_text_width(tmp, px) > maxw) {
            best = 0;
            for (int k = 1; k < n && k < (int)sizeof tmp - 1; k++) {
                if (q[k] != ' ') continue;
                snprintf(tmp, sizeof tmp, "%.*s", k, q);
                if (sc_text_width(tmp, px) <= maxw) best = k; else break;
            }
            if (!best) { best = n < (int)sizeof tmp - 1 ? n : (int)sizeof tmp - 1; }
        }
        snprintf(ln[nl++], 200, "%.*s", best, q);
        q += best; while (*q == ' ') q++;
    }
    return *q ? -nl : nl;   /* (negative: it didn't all fit) */
}
/* a key hint: a round button (the device's letter) or a key chip, then its word; returns its width */
static float skin_hint(float x, float y, float h, int face, const char *keys, const char *word, int draw, int A) {
    const MenuStyle *st = menuart_style();
    float w; int sch = dialogue_scheme();
    if (face >= 0 && sch != DLG_KBM) {
        w = h;
        if (draw) {
            int b = face == 3 ? PS_B : PS_A, style = dlg_pad_style(sch);
            sc_fill(x, y, h, h, 0xFF2A1A0Au, A, h * 0.5f);
            sc_fill(x + h * 0.08f, y + h * 0.08f, h * 0.84f, h * 0.84f, 0xFF5C3A1Au, A, h * 0.42f);
            const char *lab = padbind_button_name(b, style); float px = h * 0.6f / 16.0f;
            sc_draw_text(x + (h - sc_text_width(lab, px)) * 0.5f, y + (h - 14 * px) * 0.5f - px, px, lab, 0xFFF8E6B0u, A);
        }
    } else w = menu_chip(x, y, h, keys, draw);
    float px = h * 0.62f / 16.0f;
    if (draw) sc_text_rim(x + w + h * 0.3f, y + (h - 14 * px) * 0.5f - px, px, word, st->hint, st->hint_rim, A);
    return w + h * 0.3f + sc_text_width(word, px);
}
static int skin_draw(int w, int h_full, const u32 *backdrop, int bw, int bh, const MenuView *v,
                     MenuBox *tab_boxes, MenuBox *row_boxes, MenuBox *close_box) {
    (void)backdrop; (void)bw; (void)bh;
    const MenuPic *pc[MA_N];
    for (int i = 0; i < MA_N; i++) if (!(pc[i] = menuart(i))) return 0;
    const MenuStyle *st = menuart_style();
    float ap = v->appear < 0 ? 0 : v->appear > 1 ? 1 : v->appear;
    ap = 1 - (1-ap)*(1-ap)*(1-ap);
    int A = (int)(256 * ap);
    /* the design is 640 x 360 units (one unit = one pixel of the game's art at 1280 x 720 / 2); fitted and centred */
    float u = h_full / 360.0f; if (640 * u > w) u = w / 640.0f;
    float X0 = (w - 640 * u) * 0.5f, Y0 = (h_full - 360 * u) * 0.5f + (1 - ap) * u * 8;
#define UX(a) (X0 + (a) * u)
#define UY(a) (Y0 + (a) * u)
    int k = (int)floorf(u + 0.25f); if (k < 1) k = 1;   /* whole pixels for the pattern */
    for (int i = 0; i < w * h_full; i++) g_canvas[i] = 0xFF101014u;
    art_tile(pc[MA_BACKDROP], 0, 0, (float)w, (float)h_full, k, A, st->backdrop_mirror);
    g_menu_board = (MenuBox){0, 0, (float)w, (float)h_full};   /* (the whole window: a click on the pattern doesn't close) */
    /* the pages, stacked on the left; Back under them */
    float tx = 12, tw = 158, th = v->ntabs > 5 ? 27 : 30, tstep = v->ntabs > 5 ? 32 : 37, ty0 = 26;   /* (six with Developer) */
    for (int i = 0; i < v->ntabs; i++) {
        int sel = i == v->tab;
        float bx = UX(tx + (sel ? 7 : 0)), by = UY(ty0 + i * tstep);
        art_nine(sel ? pc[MA_TAB_SEL] : pc[MA_TAB], bx, by, tw * u, th * u, u, A);
        sc_text_in(bx + u * 8, by - u * 1, (tw - 16) * u, th * u, u * 13.5f / 14.0f, v->tabs[i], sel ? st->tab_sel : st->tab,
                sel ? st->tab_sel_rim : st->tab_rim, 1, A);
        if (tab_boxes) tab_boxes[i] = (MenuBox){bx, by, tw * u, th * u};
    }
    {   float bx = UX(tx), by = UY(316), bww = tw * u, bh2 = 30 * u;
        art_nine(pc[MA_BACKBAR], bx, by, bww, bh2, u, A);
        /* "Back" with the key that does it */
        float hh = 16 * u, ww = skin_hint(0, 0, hh, 3, "Esc", "Back", 0, A);
        float hx = bx + (bww - ww) * 0.5f, hy = by + (bh2 - hh) * 0.5f - u;
        int sch = dialogue_scheme();
        if (sch != DLG_KBM) {
            int b = PS_B, style = dlg_pad_style(sch);
            sc_fill(hx, hy, hh, hh, 0xFF1C1E52u, A, hh * 0.5f);
            sc_fill(hx + hh * 0.08f, hy + hh * 0.08f, hh * 0.84f, hh * 0.84f, 0xFF3A3E9Au, A, hh * 0.42f);
            const char *lab = padbind_button_name(b, style); float px = hh * 0.6f / 16.0f;
            sc_draw_text(hx + (hh - sc_text_width(lab, px)) * 0.5f, hy + (hh - 14 * px) * 0.5f - px, px, lab, 0xFFFFFFFFu, A);
            hx += hh + hh * 0.3f;
        } else hx += menu_chip(hx, hy, hh, "Esc", 1) + hh * 0.3f;
        float px = u * 13.5f / 14.0f;
        sc_text_rim(hx, by + (bh2 - 14 * px) * 0.5f - px * 1.5f, px, "Back", st->back, st->back_rim, A);
        if (close_box) *close_box = (MenuBox){bx, by, bww, bh2};
    }
    /* the left's free room: a save state's picture on the Game page, else the key hints */
    if (v->pic_caption) {
        float pw = tw - 8, ph2 = v->pic ? pw * v->ph / v->pw : pw * 9 / 16, px0 = UX(tx + 4), py0 = UY(ty0 + v->ntabs * tstep + 4);
        float room = 312 - 18 - (ty0 + v->ntabs * tstep + 4), lim = room < 72 ? room : 72;   /* (clear of Back, caption under it) */
        if (lim < 20) lim = 20;
        if (ph2 > lim) { pw *= lim / ph2; ph2 = lim; px0 = UX(tx + (tw - pw) * 0.5f); }
        sc_fill(px0 - u * 2, py0 - u * 2, (pw + 4) * u, (ph2 + 4) * u, 0xFF3A2406u, A, u * 2);
        if (v->pic) sc_blit(v->pic, v->pw, v->ph, 0, 0, v->pw, v->ph, px0, py0, pw * u, ph2 * u, A, 0, 0, 0);
        else {
            sc_fill(px0, py0, pw * u, ph2 * u, 0xFFE9C97Au, A, 0);
            sc_text_in(px0, py0, pw * u, ph2 * u, u * 11 / 14.0f, "Empty", 0xFF8A5A14u, 0, 1, A);
        }
        sc_text_in(px0, py0 + ph2 * u + u * 2, pw * u, 14 * u, u * 10 / 14.0f, v->pic_caption, st->hint, st->hint_rim, 1, A);
    } else {
        int kbm = dialogue_scheme() == DLG_KBM, ps = dialogue_scheme() == DLG_PS;
        const char *tabs = kbm ? "Q / E" : ps ? "L1 / R1" : dialogue_scheme() == DLG_NS ? "L / R" : "LB / RB";
        float hh = 15 * u, hx = UX(tx + 6), hy = UY(ty0 + v->ntabs * tstep + 8);
        skin_hint(hx, hy, hh, -1, kbm ? "Arrows" : "D-pad", "Choose", 1, A); hy += hh + 6 * u;
        skin_hint(hx, hy, hh, -1, tabs, "Page", 1, A); hy += hh + 6 * u;
        skin_hint(hx, hy, hh, 0, "Enter", "Select", 1, A);
    }
    /* the board and its header */
    float BX = 188, BY = 24, BW = 438, BH = 260;
    art_nine(pc[MA_BOARD], UX(BX), UY(BY), BW * u, BH * u, u, A);
    {   float hw = 140, hh = 32, hx = BX + (BW - hw) * 0.5f, hy = 4;
        art_nine(pc[MA_HEADER], UX(hx), UY(hy), hw * u, hh * u, u, A);
        sc_text_in(UX(hx + 16), UY(hy - 1), (hw - 32) * u, hh * u, u * 17 / 14.0f, "Settings", st->title, st->title_rim, 1, A);
    }
    /* the rows */
    float rx = BX + 16, nw = 186, ax = rx + nw + 6, aw = 13, vx = ax + aw + 3, vw = 150, ax2 = vx + vw + 3, sx = ax2 + aw + 10;
    float ry = BY + 22, rh = 22, rstep = 26, room = BH - 40;
    int nshow = (int)((room + (rstep - rh)) / rstep), first = 0;
    if (nshow > v->nrows) nshow = v->nrows;
    {   static int s_first, s_tab = -1;
        if (v->tab != s_tab) { s_tab = v->tab; s_first = 0; }
        if (nshow < v->nrows) {
            int c = v->cursor >= 0 && v->cursor < v->nrows ? v->cursor : s_first;
            if (c < s_first) s_first = c;
            if (c > s_first + nshow - 1) s_first = c - nshow + 1;
            if (s_first > v->nrows - nshow) s_first = v->nrows - nshow;
            if (s_first < 0) s_first = 0;
            first = s_first;
        } else s_first = 0;
    }
    float rp = u * 12.5f / 14.0f;
    memset(g_menu_slider, 0, sizeof g_menu_slider);
    if (row_boxes) for (int i = 0; i < v->nrows; i++) row_boxes[i] = (MenuBox){0, 0, 0, 0};
    for (int i = first; i < first + nshow && i < v->nrows; i++) {
        const MenuRow *row = &v->rows[i];
        float y = ry + (i - first) * rstep;
        int sel = i == v->cursor;
        u32 band = sel ? st->band_sel : st->band;
        if (band >> 24) sc_fill(UX(rx - 4), UY(y - 2), (ax2 + aw - rx + 8) * u, (rh + 4) * u, band | 0xFF000000u, A * (int)(band >> 24) / 255, u * 3);
        u32 lf = sel ? st->label_sel : st->label, lr = sel ? st->label_sel_rim : st->label_rim;
        if (!row->value[0]) {   /* a button: one strip across */
            art_nine(pc[MA_STRIP], UX(ax), UY(y), (ax2 + aw - ax) * u, rh * u, u * 0.8f, A);
            sc_text_in(UX(ax + 8), UY(y), (ax2 + aw - ax - 16) * u, rh * u, rp, row->label, st->value, st->value_rim, 1, A);
        } else {
            sc_text_in(UX(rx + 6), UY(y), (nw - 8) * u, rh * u, rp, row->label, lf, lr, 0, A);
            art_nine(pc[MA_STRIP], UX(vx), UY(y), vw * u, rh * u, u * 0.8f, A);
            if (row->slider >= 0) {
                float valw = 34, tx0 = vx + 10, tw2 = vw - valw - 24, cyy = y + rh * 0.5f, f = row->slider / 100.0f;
                float th2 = 5, kr = 6;
                sc_fill(UX(tx0), UY(cyy - th2 * 0.5f), tw2 * u, th2 * u, 0xFF4A2A06u, A, th2 * u * 0.5f);
                if (f > 0) sc_fill(UX(tx0), UY(cyy - th2 * 0.5f), tw2 * f * u, th2 * u, 0xFF8FD03Cu, A, th2 * u * 0.5f);
                float kx = tx0 + tw2 * f;
                sc_fill(UX(kx - kr), UY(cyy - kr), kr * 2 * u, kr * 2 * u, 0xFF3A2406u, A, kr * u);
                sc_fill(UX(kx - kr * 0.7f), UY(cyy - kr * 0.7f), kr * 1.4f * u, kr * 1.4f * u, 0xFFFFF070u, A, kr * 0.7f * u);
                sc_text_in(UX(vx + vw - valw - 6), UY(y), valw * u, rh * u, rp, row->value, st->value, st->value_rim, 1, A);
                g_menu_slider[i] = (MenuBox){UX(tx0), UY(y), tw2 * u, rh * u};
            } else sc_text_in(UX(vx + 6), UY(y), (vw - 12) * u, rh * u, rp, row->value, st->value, st->value_rim, 1, A);
            if (row->arrows || row->slider >= 0) {
                const MenuPic *l = sel ? pc[MA_ARROW_LS] : pc[MA_ARROW_L], *r = sel ? pc[MA_ARROW_RS] : pc[MA_ARROW_R];
                float ah = rh * 0.86f;
                art_pic(l, UX(ax), UY(y + (rh - ah) * 0.5f), ah * u, A);
                g_menu_larrow[i] = (MenuBox){UX(ax - 2), UY(y), (aw + 4) * u, rh * u};
                art_pic(r, UX(ax2), UY(y + (rh - ah) * 0.5f), ah * u, A);
            }
        }
        if (sel) {   /* the pointer, bobbing at the row's left */
            const MenuPic *p = pc[MA_POINTER];
            float ph = rh * st->pointer_h, pw = ph * p->w / p->h, bob = sinf((float)g_frames * 0.12f) * 1.5f;
            art_pic(p, UX(rx - pw - 2 + bob), UY(y + (rh - ph) * 0.5f), ph * u, A);
        }
        if (row_boxes) row_boxes[i] = (MenuBox){UX(rx), UY(y), (ax2 + aw - rx) * u, rh * u};
    }
    /* the scroll bar */
    {   float bt = ry, bb = ry + nshow * rstep - (rstep - rh), bsz = 15;
        int can = nshow < v->nrows, Ag = can ? A : A * 2 / 5;
        const MenuPic *up = pc[MA_SCROLL_UP], *dn = pc[MA_SCROLL_DN];
        art_pic(up, UX(sx), UY(bt), bsz * u, Ag);
        art_pic(dn, UX(sx), UY(bb - bsz), bsz * u, Ag);
        float cx = sx + bsz * up->w / up->h * 0.5f, t0 = bt + bsz + 3, t1 = bb - bsz - 3;
        sc_fill(UX(cx - 1), UY(t0), 2 * u, (t1 - t0) * u, st->track, Ag, u);
        if (t1 - t0 > 10) {
            float frac = can ? (float)nshow / v->nrows : 1, tl = (t1 - t0) * frac; if (tl < 12) tl = 12;
            float pos = can ? (float)first / (v->nrows - nshow) : 0, tyy = t0 + (t1 - t0 - tl) * pos;
            art_nine(pc[MA_THUMB], UX(cx - 6), UY(tyy), 12 * u, tl * u, u * 0.6f, Ag);
        }
    }
    /* the help plaque along the bottom */
    {   float hx = 186, hy = 292, hw = 442, hh = 62;
        art_nine(pc[MA_HELP], UX(hx), UY(hy), hw * u, hh * u, u, A);
        const MenuPic *ic = pc[MA_HELPICON];
        float ih = 18, iw = ih * ic->w / ic->h, bob = sinf((float)g_frames * 0.08f) * 1.2f;
        art_pic(ic, UX(hx + 12), UY(hy + 8 + bob), ih * u, A);
        if (v->cursor >= 0 && v->cursor < v->nrows) {
            const MenuRow *row = &v->rows[v->cursor];
            float tx2 = hx + 12 + iw + 10, maxw = (hx + hw - 12 - tx2) * u, np = u * 12 / 14.0f, hp = u * 10.5f / 14.0f;
            sc_text_in(UX(tx2), UY(hy + 5), maxw, 16 * u, np, row->label, st->help_title, 0, 0, A);
            if (row->help) {
                char ln[4][200]; int nl = 0;
                for (int pass = 0; pass < 6; pass++) {
                    int maxl = pass < 2 ? 2 : 3;
                    nl = sc_wrap_lines(tr(row->help), hp, maxw, ln, maxl);
                    if (nl > 0) break;
                    hp *= 0.9f;
                }
                if (nl < 0) nl = -nl;
                float step = nl > 2 ? 1.15f : 1.35f;
                for (int q = 0; q < nl; q++) sc_draw_text(UX(tx2), UY(hy + 21) + q * hp * 14 * step, hp, ln[q], st->help, A);
            }
        }
    }
#undef UX
#undef UY
    return 1;
}
void single_menu_draw(u32 *buf, int w, int h_full, const u32 *backdrop, int bw, int bh, const MenuView *v,
                      MenuBox *tab_boxes, MenuBox *row_boxes, MenuBox *close_box) {
    u32 *sc = g_canvas; int sw = g_cw, sh = g_ch;
    g_canvas = buf; g_cw = w; g_ch = h_full;
    memset(g_menu_larrow, 0, sizeof g_menu_larrow);
    {   static int env = -2; if (env == -2) { const char *e = getenv("PH_MENULOOK"); env = e ? atoi(e) : -1; }   /* (tests: 0 game, 1 plain) */
        if (env >= 0) g_menu_look = env;
        if (!g_menu_look && !v->peek && v->preview_mix == 0 && menuart_load() && skin_draw(w, h_full, backdrop, bw, bh, v, tab_boxes, row_boxes, close_box)) {
            g_canvas = sc; g_cw = sw; g_ch = sh; return; } }
    float ap = v->appear < 0 ? 0 : v->appear > 1 ? 1 : v->appear;
    ap = 1 - (1-ap)*(1-ap)*(1-ap);
    /* PREVIEW (v->peek: the corner map's size is being chosen): the board shrinks to the left
     * and the picture behind it is shown sharp, with the corner map where and as big as it
     * will be (the frontend redraws that picture at each size) */
    float pk = backdrop ? v->preview_mix : 0;
    float mh = sc_mini_h(), mw = mh * 244 / 170, mx = sc_mini_x(mw), my = sc_mini_top(), t = h_full * 0.004f;
    /* the board's scale while previewing: 85%, smaller (to 70%) when the map leaves less room; it goes to
     * the side away from the map (the right on Spirit Tracks' train, where the map sits on the left) */
    float room_l = mx - h_full * 0.06f, room_r = w - (mx + mw) - h_full * 0.06f;
    int board_right = room_r > room_l;
    float bs = (board_right ? room_r : room_l) / (h_full * 0.86f * 1.32f);
    if (bs > 0.85f) bs = 0.85f;
    if (bs < 0.70f) bs = 0.70f;
    if (backdrop && pk > 0.5f) {
        sc_blit(backdrop, bw, bh, 0, 0, bw, bh, 0, 0, (float)w, (float)h_full, 256, 0, 0, 0);
        sc_fill(0, 0, (float)w, (float)h_full, 0xFF000000u, 60, 0);
        if (!g_mini_drawn && g_mini_copy_ok) ROLE(R2D_HUD, sc_framed(g_mini_copy, 244, 170, 0, 0, 244, 170, mx, my, mw, mh, 235));
        sc_outline(mx - 3 * t, my - 3 * t, mw + 6 * t, mh + 6 * t, t, 0xFFF0C46Au, (int)(256 * pk));
    } else if (backdrop) { g_backdrop_direct = 1; sc_backdrop_blur(backdrop, bw, bh, (int)(120 * ap) + 40); g_backdrop_direct = 0; }
    else for (int i = 0; i < w * h_full; i++) buf[i] = 0xFF101014u;
    /* the board (all its sizes follow h: smaller while previewing) */
    const float h = h_full * (1.0f - (1.0f - bs) * pk);
    float H = h * 0.86f, W = H * 1.32f;
    if (W > w * 0.94f) W = w * 0.94f;
    float X = (w - W) * 0.5f, Y = (h_full - H) * 0.5f + (1 - ap) * h * 0.04f;
    X += ((board_right ? w - W - h_full * 0.03f : h_full * 0.03f) - X) * pk;   /* (out of the corner map's way) */
    int A = (int)(256 * ap);
    float r = h * 0.03f;
    sc_fill(X + h * 0.008f, Y + h * 0.014f, W, H, 0xFF000000u, A / 2, r);       /* shadow */
    sc_fill(X, Y, W, H, 0xFF5A3C22u, A, r);                                     /* leather rim */
    sc_fill(X + h * 0.012f, Y + h * 0.012f, W - h * 0.024f, H - h * 0.024f, 0xFFF1E3C0u, A, r * 0.7f);   /* parchment */
    sc_fill(X + h * 0.012f, Y + H * 0.55f, W - h * 0.024f, H * 0.45f - h * 0.012f, 0xFFE9D7AEu, A / 2, r * 0.7f);   /* aged lower half */
    sc_outline(X + h * 0.03f, Y + h * 0.03f, W - h * 0.06f, H - h * 0.06f, h * 0.003f, 0xFFB8925Au, A);
    /* the title */
    float tpx = h * 0.052f / 14.0f;
    const char *title = "Settings";
    sc_draw_text(X + (W - sc_text_width(title, tpx)) * 0.5f, Y + h * 0.045f, tpx, title, 0xFF4A3220u, A);
    /* close button (top right) */
    float cb = h * 0.05f, cx = X + W - cb - h * 0.045f, cy = Y + h * 0.045f;
    sc_fill(cx, cy, cb, cb, 0xFFB8925Au, A, cb * 0.5f);
    { float px = cb * 0.7f / 14.0f; sc_draw_text(cx + (cb - sc_text_width("x", px)) * 0.5f, cy + (cb - 14 * px) * 0.5f - px * 2, px, "x", 0xFFF7F0DCu, A); }
    if (close_box) *close_box = (MenuBox){cx, cy, cb, cb};
    g_menu_board = (MenuBox){X, Y, W, H};
    /* tabs */
    float ty = Y + h * 0.13f, th = h * 0.058f, tp = th * 0.6f / 14.0f, tx = 0, gap = h * 0.012f, tpad = th * 0.9f;
    for (int i = 0; i < v->ntabs; i++) tx += sc_text_width(v->tabs[i], tp) + tpad + (i ? gap : 0);
    if (tx > W * 0.9f) {   /* many tabs (the Developer page): smaller text and padding */
        float k = W * 0.9f / tx; tp *= k; tpad *= k; gap *= k; tx = 0;
        for (int i = 0; i < v->ntabs; i++) tx += sc_text_width(v->tabs[i], tp) + tpad + (i ? gap : 0);
    }
    tx = X + (W - tx) * 0.5f;
    for (int i = 0; i < v->ntabs; i++) {
        float tw = sc_text_width(v->tabs[i], tp) + tpad;
        int sel = i == v->tab;
        sc_fill(tx, ty, tw, th, sel ? 0xFF7A5230u : 0xFFE2CFA2u, A, th * 0.5f);
        sc_draw_text(tx + tpad * 0.5f, ty + (th - 14 * tp) * 0.5f - tp, tp, v->tabs[i], sel ? 0xFFF9EED2u : 0xFF5A3C22u, A);
        if (tab_boxes) tab_boxes[i] = (MenuBox){tx, ty, tw, th};
        tx += tw + gap;
    }
    /* the rows */
    float rx = X + W * 0.07f, rw = W * 0.86f, ry = ty + th + h * 0.035f, rh = h * 0.068f, rgap = h * 0.008f;
    if (v->pic_caption) {   /* a picture column on the right (save states): the rows make room */
        float pw = W * 0.30f, ph = v->pic ? pw * v->ph / v->pw : pw * 9 / 16, px = X + W * 0.93f - pw, py = ry;
        rw = W * 0.86f - pw - W * 0.03f;
        sc_fill(px - h * 0.006f, py - h * 0.006f, pw + h * 0.012f, ph + h * 0.012f, 0xFF5A3C22u, A, h * 0.008f);
        if (v->pic) sc_blit(v->pic, v->pw, v->ph, 0, 0, v->pw, v->ph, px, py, pw, ph, A, 0, 0, 0);
        else {
            sc_fill(px, py, pw, ph, 0xFFD9C79Cu, A, 0);
            float ep = h * 0.03f / 14.0f;
            sc_draw_text(px + (pw - sc_text_width("Empty", ep)) * 0.5f, py + (ph - 14 * ep) * 0.5f - ep, ep, "Empty", 0xFF8A7048u, A);
        }
        float cp = h * 0.026f / 14.0f;
        sc_draw_text(px + (pw - sc_text_width(v->pic_caption, cp)) * 0.5f, py + ph + h * 0.018f, cp, v->pic_caption, 0xFF6E5638u, A);
    }
    /* many rows: smaller, so they end above the help line, but not below a size that reads on a TV at 720p; past that the
     * list scrolls (with the selection, the arrows or the mouse wheel), with marks above and below where more rows are.
     * (The Display page shrank to text a few pixels high: 2026-12-19) */
    int first = 0, nshow = v->nrows;
    {   static int s_first, s_tab = -1;
        float room = (Y + H - h * 0.19f) - ry, rmin = h * 0.044f;   /* (eight rows fit: the Controls page doesn't scroll) */
        if (v->nrows > 0 && v->nrows * (rh + rgap) > room) {
            rh = room / v->nrows - rgap;
            if (rh < rmin) {
                rh = rmin; nshow = (int)((room + rgap) / (rh + rgap)); if (nshow < 3) nshow = 3;
                if (v->tab != s_tab) { s_tab = v->tab; s_first = 0; }
                int c = v->cursor >= 0 && v->cursor < v->nrows ? v->cursor : s_first;
                if (c < s_first) s_first = c;                    /* (just enough to show the selection: a mouse resting on */
                if (c > s_first + nshow - 1) s_first = c - nshow + 1;   /* the last row shown mustn't keep the list moving) */
                if (s_first > v->nrows - nshow) s_first = v->nrows - nshow;
                if (s_first < 0) s_first = 0;
                first = s_first;
            }
        }
    }
    float rp = (rh < h * 0.068f ? h * 0.068f * 0.52f + (rh - h * 0.068f) * 0.4f : rh * 0.52f) / 14.0f;
    memset(g_menu_slider, 0, sizeof g_menu_slider);
    if (row_boxes) for (int i = 0; i < v->nrows; i++) row_boxes[i] = (MenuBox){0, 0, 0, 0};   /* (rows scrolled away: no box) */
    if (nshow < v->nrows) {   /* the marks: a small arrow above and below where the list goes on */
        float aw = rh * 0.22f, cx = rx + rw * 0.5f;
        for (int up = 0; up < 2; up++) {
            int more = up ? first > 0 : first + nshow < v->nrows;
            if (!more) continue;
            float yy = up ? ry - rgap - aw * 0.9f : ry + nshow * (rh + rgap) + aw * 0.15f;
            for (int k = 0; k < 4; k++) {   /* a triangle from four bars */
                float bw = aw * (up ? 0.5f + k : 4 - k) * 0.5f, by = yy + k * aw * 0.22f;
                sc_fill(cx - bw * 0.5f, by, bw, aw * 0.22f, 0xFF7A5230u, A, 0);
            }
        }
    }
    for (int i = first; i < first + nshow && i < v->nrows; i++) {
        const MenuRow *row = &v->rows[i];
        float y = ry + (i - first) * (rh + rgap);
        int sel = i == v->cursor;
        if (sel) { sc_fill(rx, y, rw, rh, 0xFFE6CF96u, A, rh * 0.25f); sc_focus_ring(rx, y, rw, rh, h * 0.004f); }
        else if (i & 1) sc_fill(rx, y, rw, rh, 0xFFEADAB2u, A / 2, rh * 0.25f);
        float ly = y + (rh - 14 * rp) * 0.5f - rp;
        if (!row->value[0]) {   /* a button row: centred */
            sc_draw_text(rx + (rw - sc_text_width(row->label, rp)) * 0.5f, ly, rp, row->label, 0xFF3A2814u, A);
        } else if (row->slider >= 0) {   /* a slider: < [bar with a knob] 70% > */
            sc_draw_text(rx + rh * 0.4f, ly, rp, row->label, 0xFF3A2814u, A);
            float aw = sc_text_width(">", rp), gap = rh * 0.3f, valw = sc_text_width("100%", rp);
            float gx = rx + rw - rh * 0.5f - aw, valx = gx - gap - valw;
            float tw = rw * 0.30f, tx1 = valx - gap * 1.6f, tx0 = tx1 - tw, cy = y + rh * 0.5f;
            float f = row->slider / 100.0f, th = rh * 0.18f, kr = rh * 0.26f;
            u32 dim = sel ? 0xFF7A5230u : 0xFFB8A27Au;
            sc_draw_text(tx0 - gap * 1.6f - aw, ly, rp, "<", dim, A);
            sc_draw_text(gx, ly, rp, ">", dim, A);
            sc_fill(tx0, cy - th * 0.5f, tw, th, 0xFFCDB78Cu, A, th * 0.5f);                    /* the track */
            if (f > 0) sc_fill(tx0, cy - th * 0.5f, tw * f, th, 0xFFA8642Au, A, th * 0.5f);     /* the part turned up */
            float kx = tx0 + tw * f;
            sc_fill(kx - kr, cy - kr, kr * 2, kr * 2, sel ? 0xFF7A3E12u : 0xFF8E5C34u, A, kr);    /* the knob */
            sc_fill(kx - kr * 0.55f, cy - kr * 0.55f, kr * 1.1f, kr * 1.1f, 0xFFF3E2B8u, A, kr * 0.55f);
            sc_draw_text(valx + valw - sc_text_width(row->value, rp), ly, rp, row->value, 0xFF7A3E12u, A);
            g_menu_slider[i] = (MenuBox){tx0, y, tw, rh};
        } else {
            sc_draw_text(rx + rh * 0.4f, ly, rp, row->label, 0xFF3A2814u, A);
            float vw = sc_text_width(row->value, rp), vx = rx + rw - rh * 0.5f - vw;
            if (row->arrows) {
                float aw = sc_text_width(">", rp);
                vx -= aw + rh * 0.3f;
                sc_draw_text(vx - aw - rh * 0.3f, ly, rp, "<", sel ? 0xFF7A5230u : 0xFFB8A27Au, A);
                sc_draw_text(vx + vw + rh * 0.3f, ly, rp, ">", sel ? 0xFF7A5230u : 0xFFB8A27Au, A);
            }
            sc_draw_text(vx, ly, rp, row->value, 0xFF7A3E12u, A);
        }
        if (row_boxes) row_boxes[i] = (MenuBox){rx, y, rw, rh};
    }
    /* the help line for the selected row: two lines; a longer text gets a smaller size and
     * three lines rather than running off the board (it did: "Two-screen scenes") */
    if (v->cursor >= 0 && v->cursor < v->nrows && v->rows[v->cursor].help) {
        const char *t = tr(v->rows[v->cursor].help);
        float maxw = W * 0.84f, hp = 0, step = 0, ly0 = 0;
        char ln[3][200]; int nl = 0;
        for (int pass = 0; pass < 3; pass++) {
            hp = h * (pass == 0 ? 0.028f : pass == 1 ? 0.023f : 0.020f) / 14.0f;
            int maxl = pass == 0 ? 2 : 3;
            const char *q = t; nl = 0;
            while (*q && nl < maxl) {   /* the longest run of words that fits */
                int n = (int)strlen(q), best = n;
                char tmp[200];
                snprintf(tmp, sizeof tmp, "%.*s", n, q);
                if (sc_text_width(tmp, hp) > maxw) {
                    best = 0;
                    for (int k = 1; k < n && k < (int)sizeof tmp; k++) {
                        if (q[k] != ' ') continue;
                        snprintf(tmp, sizeof tmp, "%.*s", k, q);
                        if (sc_text_width(tmp, hp) <= maxw) best = k; else break;
                    }
                    if (!best) best = n;   /* (one word longer than the line) */
                }
                snprintf(ln[nl++], sizeof ln[0], "%.*s", best, q);
                q += best; while (*q == ' ') q++;
            }
            if (!*q) break;
        }
        step = hp * 14.0f * 1.28f;
        ly0 = Y + H - h * 0.098f - step * nl;
        for (int k = 0; k < nl; k++) sc_draw_text(X + (W - sc_text_width(ln[k], hp)) * 0.5f, ly0 + step * k, hp, ln[k], 0xFF6E5638u, A);
    }
    /* buttons for this device */
    float hh = h * 0.042f, hy = Y + H - h * 0.08f, hx = 0;
    int kbm = dialogue_scheme() == DLG_KBM, ps = dialogue_scheme() == DLG_PS;
    const char *tabs = kbm ? "Q / E" : ps ? "L1 / R1" : dialogue_scheme() == DLG_NS ? "L / R" : "LB / RB";
    hx += menu_hint(0, 0, hh, -1, kbm ? "Arrows" : ps ? "D-pad" : "D-pad", "Choose", 0);
    hx += menu_hint(0, 0, hh, -1, tabs, "Page", 0);
    hx += menu_hint(0, 0, hh, 0, "Enter", "Select", 0);
    hx += menu_hint(0, 0, hh, 3, "Esc", "Back to the game", 0);
    hx = X + (W - hx) * 0.5f;
    hx += menu_hint(hx, hy, hh, -1, kbm ? "Arrows" : ps ? "D-pad" : "D-pad", "Choose", 1);
    hx += menu_hint(hx, hy, hh, -1, tabs, "Page", 1);
    hx += menu_hint(hx, hy, hh, 0, "Enter", "Select", 1);
    menu_hint(hx, hy, hh, 3, "Esc", "Back to the game", 1);
    g_canvas = sc; g_cw = sw; g_ch = sh;
}
