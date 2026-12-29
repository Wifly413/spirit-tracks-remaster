#include "assist_st_internal.h"

/* ------------------------------------------------------------- menu focus */

Rect g_tg[MAX_TG];
int g_ntg, g_focus = -1, g_nav;
Rect g_focus_rect;
int g_focus_ok;
static int g_touch_e_force = -1; /* (find_targets: the engine whose buttons are read, when the other shows a captured picture) */
int st_touch_engine(void) {
    return g_touch_e_force >= 0 ? g_touch_e_force : gpu_a_on_top() ? 1 : 0;
} /* the engine drawing the touch screen */
/* A message box on the touch screen (the Lokomo duets' lessons; nightly 7): the game's message window in sprites, as its
 * top-screen bubbles (item 53): the box palette 14, the words palette 15 (and the page arrow palette 13 below). Measured
 * in the Forest Sanctuary's lesson: box and words at y 109..173, x 20..228 of the touch screen. r: x0 y0 x1 y1 */
int assist_st_touch_msgbox(int r[4]) {
    if (gs_mode() != GS_ADVENTURE) return 0;
    int e = st_touch_engine(), nw = 0, x0 = 999, y0 = 999, x1 = -999, y1 = -999;

    int bx[128], by[128], bw_[128], bh_[128], nb = 0;
    for (int i = 0; i < 128; i++) {
        const u8 *o = &g_oam[(e ? 0x400 : 0) + i * 8];
        if (obj_hidden(o)) continue;
        int pal = o[5] >> 4, sh = o[1] >> 6, sz = o[3] >> 6;
        if ((pal != 14 && pal != 15) || sh > 2 || ((o[1] >> 2) & 3) == 3) continue;
        int x = obj_x(o), y = obj_y(o);

        if (pal == 14) {
            bx[nb] = x;
            by[nb] = y;
            bw_[nb] = obj_width(sh, sz);
            bh_[nb] = obj_height(sh, sz);
            nb++;
            continue;
        }
        nw++; /* (the words: palette 15; the pipes' sprites use palette 14 too, so the box is found from its words) */
        if (x < x0) x0 = x;
        if (y < y0) y0 = y;
        if (x + obj_width(sh, sz) > x1) x1 = x + obj_width(sh, sz);
        if (y + obj_height(sh, sz) > y1) y1 = y + obj_height(sh, sz);
    }
    int over = 0;
    for (int i = 0; i < nb; i++)
        if (bx[i] < x1 && bx[i] + bw_[i] > x0 && by[i] < y1 && by[i] + bh_[i] > y0) over++;
    {
        static int lg = -1;
        if (lg < 0) lg = getenv("PH_MBLOG") != NULL;
        if (lg && g_frames % 20 == 0)
            fprintf(stderr, "[msgbox] f%llu e %d over %d nw %d %d,%d-%d,%d\n", (unsigned long long)g_frames, e, over, nw, x0, y0, x1,
                    y1);
    }
    if (over < 2 || nw < 1 || x1 - x0 < 120 || y1 - y0 < 16 || y1 - y0 > 100) return 0;
    x0 -= 8;
    y0 -= 6;
    x1 += 8;
    y1 += 6;
    r[0] = x0 < 0 ? 0 : x0;
    r[1] = y0 < 0 ? 0 : y0;
    r[2] = x1 > 256 ? 256 : x1;
    r[3] = y1 > 192 ? 192 : y1;
    return 1;
}
/* A screen shown as a captured picture: with 3D on both screens the game draws its 3D on engine A, which trades screens
 * every frame, and engine B shows the last frame's capture as a sheet of bitmap sprites (twelve 64x64 in the Castle
 * Town shop). On such a frame the touch screen's own buttons (Quit, Buy) are in engine A's sprites, not B's */
static int capture_sheet(int e) {
    int n = 0;
    for (int i = 0; i < 128; i++) {
        const u8 *o = &g_oam[(e ? 0x400 : 0) + i * 8];
        if (obj_hidden(o)) continue;
        if (((o[1] >> 2) & 3) == 3 && (o[3] >> 6) == 3) n++; /* (a bitmap sprite, 64 wide) */
    }
    return n >= 6;
}

u32 st_dcnt(void) {
    u32 d;
    memcpy(&d, &g_io9[st_touch_engine() ? 0x400 : 0], 4);
    return d;
}
static void add_target(Rect r) {
    if (r.x0 < 0) r.x0 = 0;
    if (r.y0 < 0) r.y0 = 0;
    if (r.x1 > 256) r.x1 = 256;
    if (r.y1 > 192) r.y1 = 192;
    int w = r.x1 - r.x0, h = r.y1 - r.y0;
    if (w < 8 || h < 8 || w * h > 256 * 192 * 2 / 5 || g_ntg >= MAX_TG) return;
    for (int i = 0; i < g_ntg; i++) { /* one already covering most of it: the same button */
        int ix = (r.x1 < g_tg[i].x1 ? r.x1 : g_tg[i].x1) - (r.x0 > g_tg[i].x0 ? r.x0 : g_tg[i].x0);
        int iy = (r.y1 < g_tg[i].y1 ? r.y1 : g_tg[i].y1) - (r.y0 > g_tg[i].y0 ? r.y0 : g_tg[i].y0);
        int ai = (g_tg[i].x1 - g_tg[i].x0) * (g_tg[i].y1 - g_tg[i].y0), mn = w * h < ai ? w * h : ai, mx = w * h > ai ? w * h : ai;
        if (ix > 0 && iy > 0 && ix * iy * 2 > mn && mx < mn * 5 / 2) { /* the same button found twice */
            if (w * h > ai) g_tg[i] = r;                               /* (keep the bigger) */
            return;
        }
    }
    g_tg[g_ntg++] = r;
}
/* the touch screen's sprites as drawn: connected opaque pixels (on a 2 px grid) are one
 * thing, so two buttons side by side stay two however their sprites are cut */
/* a pixel's colour family: 0 none / dark / grey; else 1 + 12 hue buckets (saturated colours:
 * a button's face is one family, its outline, text and icons others) */
static int hue_of(u32 c) {
    if (!(c >> 24)) return 0;
    int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
    int mx = r > g ? (r > b ? r : b) : (g > b ? g : b), mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
    if (mx < 70 || (mx - mn) * 100 < mx * 14) return 0;
    float h;
    if (mx == r)
        h = (float)(g - b) / (mx - mn);
    else if (mx == g)
        h = 2.0f + (float)(b - r) / (mx - mn);
    else
        h = 4.0f + (float)(r - g) / (mx - mn);
    h *= 60.0f;
    if (h < 0) h += 360.0f;
    return 1 + ((int)(h / 30.0f) % 12);
}
static int touching(Rect a, Rect b, int gap);
static u8 g_cell[96][128];
static u16 g_lab[96 * 128], g_stk[96 * 128];
/* connected cells of one family (or neighbouring hues) inside box q: each a button's face */
static void split_by_colour(const u32 *img, Rect q) {
    static u8 hc[96][128], owner[96][128], dist[96][128];
    /* Labeling is complete before the BFS starts. Both use indices below 128 * 96. */
    u16 *bq = g_stk;
    int cx0 = q.x0 / 2, cy0 = q.y0 / 2, cx1 = (q.x1 + 1) / 2, cy1 = (q.y1 + 1) / 2;
    if (cx1 > 128) cx1 = 128;
    if (cy1 > 96) cy1 = 96;
    for (int cy = cy0; cy < cy1; cy++)
        for (int cx = cx0; cx < cx1; cx++) {
            hc[cy][cx] = (u8)hue_of(img[(cy * 2) * 256 + cx * 2]);
            g_lab[cy * 128 + cx] = 0;
            owner[cy][cx] = 0;
        }
    int nl = 0;
    Rect faces[16];
    int face_lab[16], face_x0[16], face_y0[16], face_x1[16], face_y1[16], nfaces = 0;
    for (int cy = cy0; cy < cy1; cy++)
        for (int cx = cx0; cx < cx1; cx++) {
            int h = hc[cy][cx];
            if (!h || g_lab[cy * 128 + cx]) continue;
            int sp = 0, x0 = 128, y0 = 96, x1 = -1, y1 = -1, n = 0;
            g_lab[cy * 128 + cx] = ++nl;
            g_stk[sp++] = cy * 128 + cx;
            while (sp) {
                int j = g_stk[--sp], x = j % 128, y = j / 128;
                n++;
                if (x < x0) x0 = x;
                if (x > x1) x1 = x;
                if (y < y0) y0 = y;
                if (y > y1) y1 = y;
                static const int d4[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
                for (int k = 0; k < 4; k++) {
                    int X = x + d4[k][0], Y = y + d4[k][1];
                    if (X < cx0 || X >= cx1 || Y < cy0 || Y >= cy1 || g_lab[Y * 128 + X]) continue;
                    int hh = hc[Y][X], dh = abs(hh - h);
                    if (dh > 6) dh = 12 - dh;
                    if (!hh || dh > 0) continue;
                    g_lab[Y * 128 + X] = nl;
                    g_stk[sp++] = Y * 128 + X;
                }
            }
            int w = (x1 - x0 + 1) * 2, hgt = (y1 - y0 + 1) * 2;
            if (n < 40 || w < 20 || hgt < 10 || n * 4 * 3 < w * hgt) continue; /* (a face: big, and mostly filled) */
            if (nfaces < 16) {
                face_lab[nfaces] = nl;
                face_x0[nfaces] = x0;
                face_y0[nfaces] = y0;
                face_x1[nfaces] = x1;
                face_y1[nfaces] = y1;
                faces[nfaces++] = (Rect){(s16)(x0 * 2 - 1), (s16)(y0 * 2 - 1), (s16)((x1 + 1) * 2 + 1), (s16)((y1 + 1) * 2 + 1)};
            }
        }
    /* A wide standalone button (Start, etc.) has one main coloured face occupying most of the component:
     * keep the whole tight sprite bounds only when it doesn't include large transparent/shadow padding. */
    int fs = gs_mode() == GS_FILESELECT;
    int qw = q.x1 - q.x0, qh = q.y1 - q.y0;
    if (nfaces == 1 && qw <= 242 && qh <= 76 && !(gs_mode() == GS_ADVENTURE && gs_ui_mode() == 6)) {
        int fa = (faces[0].x1 - faces[0].x0) * (faces[0].y1 - faces[0].y0);
        if (fa * 10 >= qw * qh * (fs ? 6 : 3)) {
            add_target(q);
            return;
        }
    }
    if (!nfaces) return;
    /* Expand each coloured face into its own tight neutral bevel/outline via bounded multi-source BFS
     * over the component's opaque cells. Staying within neutral bevel pixels (!hc) and tight margins
     * keeps File Select cards (Slot 1/2, Start, Story/Battle) cleanly framed without slicing through
     * protruding 1/2 diamond badges or bleeding into neighbouring buttons' icons. */
    int maxd = fs ? 4 : 3;
    int head = 0, tail = 0;
    int fx0[16], fy0[16], fx1[16], fy1[16];
    for (int f = 0; f < nfaces; f++) {
        fx0[f] = 128;
        fy0[f] = 96;
        fx1[f] = -1;
        fy1[f] = -1;
    }
    for (int cy = cy0; cy < cy1; cy++)
        for (int cx = cx0; cx < cx1; cx++) {
            int lb = g_lab[cy * 128 + cx];
            if (!lb) continue;
            for (int f = 0; f < nfaces; f++)
                if (face_lab[f] == lb) {
                    owner[cy][cx] = (u8)(f + 1);
                    dist[cy][cx] = 0;
                    bq[tail++] = cy * 128 + cx;
                    if (cx < fx0[f]) fx0[f] = cx;
                    if (cx > fx1[f]) fx1[f] = cx;
                    if (cy < fy0[f]) fy0[f] = cy;
                    if (cy > fy1[f]) fy1[f] = cy;
                    break;
                }
        }
    while (head < tail) {
        int j = bq[head++], x = j % 128, y = j / 128;
        int f = owner[y][x] - 1, d = dist[y][x];
        if (d >= maxd) continue;
        static const int d4[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
        for (int k = 0; k < 4; k++) {
            int X = x + d4[k][0], Y = y + d4[k][1];
            if (X < cx0 || X >= cx1 || Y < cy0 || Y >= cy1 || owner[Y][X] || !g_cell[Y][X]) continue;
            if (hc[Y][X]) {
                if (!fs) continue;
                /* On File Select, include a card's tan/brown wooden bevel (r~168..190, g~123..152, b~71..94)
                 * without crossing into bright green/orange 1/2 diamond badges, white digits, or swords. */
                u32 c = img[(Y * 2) * 256 + X * 2];
                int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
                if (!(r >= 40 && r <= 198 && g >= 30 && g <= 158 && b <= 105 && r > g + 15 && g > b + 15)) continue;
            }
            if (fs) {
                if (Y < face_y0[f] - 2 || Y > face_y1[f] + 2) continue;
                if (X < face_x0[f] - 5 || X > face_x1[f] + 4) continue;
                if (face_y0[f] >= 14 && Y < 13) continue; /* keep file select top title banner separate */
            }
            owner[Y][X] = (u8)(f + 1);
            dist[Y][X] = (u8)(d + 1);
            bq[tail++] = Y * 128 + X;
            if (X < fx0[f]) fx0[f] = X;
            if (X > fx1[f]) fx1[f] = X;
            if (Y < fy0[f]) fy0[f] = Y;
            if (Y > fy1[f]) fy1[f] = Y;
        }
    }
    for (int f = 0; f < nfaces; f++) {
        int px0 = (fx1[f] + 1) * 2, py0 = (fy1[f] + 1) * 2, px1 = fx0[f] * 2 - 1, py1 = fy0[f] * 2 - 1;
        for (int cy = fy0[f]; cy <= fy1[f]; cy++)
            for (int cx = fx0[f]; cx <= fx1[f]; cx++) {
                if (owner[cy][cx] != f + 1) continue;
                for (int dy = 0; dy < 2; dy++)
                    for (int dx = 0; dx < 2; dx++) {
                        int px = cx * 2 + dx, py = cy * 2 + dy;
                        if (!(img[py * 256 + px] >> 24)) continue;
                        if (px < px0) px0 = px;
                        if (px > px1) px1 = px;
                        if (py < py0) py0 = py;
                        if (py > py1) py1 = py;
                    }
            }
        if (px1 >= px0 && py1 >= py0)
            add_target((Rect){(s16)px0, (s16)py0, (s16)(px1 + 1), (s16)(py1 + 1)});
        else
            add_target(faces[f]);
    }
}
/* the touch screen's sprites as drawn: connected opaque pixels (on a 2 px grid) are one
 * thing, so two buttons side by side stay two however their sprites are cut; a piece too
 * big for one button (buttons touching, a panel with buttons on it) is split by colour */
/* Writing drawn as sprites: the Collection's letters are pages of 64-pixel sprites (a row of them per band of
 * text) and its lists' rows carry their names the same way. Split by colour, the ink became one target per word
 * (playtest: the ring picked "'re" in a letter, and the page arrow beside the letter was lost in the sheet). In the
 * Collection, three or more 64-wide sprites of one palette side by side on one line are writing, not buttons: they
 * are left out of the button finder. */
static int g_sheet_pal = -1; /* a letter's page is up (its 64x64 sheet's palette), else -1 */
static void text_sheets_out(void) {
    g_sheet_pal = -1;
    if (gs_mode() != GS_ADVENTURE || gs_ui_mode() != 5) return;

    int e = st_touch_engine();
    Rect r[128];
    int pal[128], n = 0;
    for (int i = 0; i < 128; i++) {
        const u8 *o = &g_oam[(e ? 0x400 : 0) + i * 8];
        if (obj_hidden(o)) continue; /* (hidden) */
        int sh = o[1] >> 6, sz = o[3] >> 6;
        if (sh > 2) continue;
        int w = obj_width(sh, sz), h = obj_height(sh, sz);
        if (w != 64) continue;
        if (o[1] & 2) {
            w *= 2;
            h *= 2;
        } /* (double size) */
        int x = obj_x(o);
        int y = obj_y(o);
        r[n] = (Rect){(s16)x, (s16)y, (s16)(x + w), (s16)(y + h)};
        pal[n] = o[5] >> 4;
        n++;
    }
    for (int i = 0; i < n; i++) {
        int row = 0;
        for (int j = 0; j < n; j++)
            if (pal[j] == pal[i] && r[j].y0 == r[i].y0 && r[j].y1 == r[i].y1) row++;
        if (row < 3) continue;
        if (r[i].x1 - r[i].x0 == 64 && r[i].y1 - r[i].y0 == 64)
            g_sheet_pal = pal[i]; /* (a page: squares) */
        else {                    /* a list's row (a strip of 64x32 pieces, its end piece narrower): one target, the whole row */
            Rect u = r[i];
            for (int j = 0; j < 128; j++) {
                const u8 *o = &g_oam[(e ? 0x400 : 0) + j * 8];
                if (obj_hidden(o) || (o[5] >> 4) != pal[i] || (o[1] >> 6) > 2) continue;
                int x = obj_x(o);
                int y = obj_y(o);
                if (y != u.y0) continue;
                int w = obj_width(o[1] >> 6, o[3] >> 6);
                if (x < u.x0) u.x0 = (s16)x;
                if (x + w > u.x1) u.x1 = (s16)(x + w);
            }
            /* (a row scrolled under the list's frame: a background in front of the sprites covers it) */
            int prio = 0, hidden = 0;
            {
                const u8 *o0 = NULL;
                for (int j = 0; j < 128 && !o0; j++) {
                    const u8 *o = &g_oam[(e ? 0x400 : 0) + j * 8];
                    int y = obj_y(o);
                    if ((o[5] >> 4) == pal[i] && y == u.y0) o0 = o;
                }
                prio = o0 ? (o0[5] >> 2) & 3 : 0;
            }
            u32 dc;
            memcpy(&dc, &g_io9[e ? 0x400 : 0], 4);
            int cy = (u.y0 + u.y1) / 2, cx = (u.x0 + u.x1) / 2;
            for (int bg = 0; bg < 4 && !hidden; bg++) {
                u16 cnt;
                memcpy(&cnt, &g_io9[(e ? 0x400 : 0) + 8 + bg * 2], 2);
                if (!(dc & (0x100u << bg)) || (int)(cnt & 3) >= prio) continue;
                const u32 *img = single_bg_layer(bg);
                if (img && cy >= 0 && cy < 192 && cx >= 0 && cx < 256 && (img[cy * 256 + cx] >> 24)) hidden = 1;
            }
            if (!hidden)
                add_target(u);
            else
                for (int j = 0; j < 128; j++) { /* (a hidden row: its icon and words are hidden too; not the buttons in front) */
                    const u8 *o = &g_oam[(e ? 0x400 : 0) + j * 8];
                    if (obj_hidden(o) || (o[1] >> 6) > 2 || ((o[5] >> 2) & 3) == 0) continue;
                    int x = obj_x(o);
                    int y = obj_y(o);
                    int w = obj_width(o[1] >> 6, o[3] >> 6), h = obj_height(o[1] >> 6, o[3] >> 6);
                    if (y < u.y0 - 8 || y + h > u.y1 + 8 || x < u.x0 - 8 || x + w > u.x1 + 8) continue;
                    for (int yy = y / 2; yy < (y + h) / 2; yy++)
                        for (int xx = x / 2; xx < (x + w) / 2; xx++)
                            if (yy >= 0 && yy < 96 && xx >= 0 && xx < 128) g_cell[yy][xx] = 0;
                }
        }
        for (int y = r[i].y0 / 2; y < r[i].y1 / 2; y++)
            for (int x = r[i].x0 / 2; x < r[i].x1 / 2; x++)
                if (y >= 0 && y < 96 && x >= 0 && x < 128) g_cell[y][x] = 0;
    }
}
static int sprite_targets_drawn(void) {
    const u32 *img = single_obj_layer();
    if (!img) return 0;
    int any = 0;
    /* the rail map seen from the menu bar (UI 8): the places, the dashed tracks between them and the back arrow are
     * all sprites, so the tracks join the places into one piece; split by colour, a stretch of track came out as a
     * target and a small place was lost. The tracks' two purples (blue at full) are left out there, so each place
     * (its icon on its base) and the arrow are pieces of their own; a tap on a place shows its map, as on the DS */
    int rail8 = gs_mode() == GS_ADVENTURE && gs_ui_mode() == 8;
    for (int cy = 0; cy < 96; cy++)
        for (int cx = 0; cx < 128; cx++) {
            const u32 *p = &img[(cy * 2) * 256 + cx * 2];
            int on = 0;
            for (int k = 0; k < 4; k++) {
                u32 c = p[(k >> 1) * 256 + (k & 1)];
                if (!(c >> 24)) continue;
                if (rail8) {
                    int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
                    if (b >= 240 && r >= 130 && r <= 200 && g >= 105 && g <= 175 && r > g) continue;
                }
                on = 1;
            }
            g_cell[cy][cx] = (u8)on;
            any |= g_cell[cy][cx];
        }
    text_sheets_out();
    if (!any) return 1;
    memset(g_lab, 0, sizeof g_lab);
    int nl = 0;
    Rect big[16];
    int nbig = 0;
    for (int i = 0; i < 96 * 128; i++) {
        if (!g_cell[i / 128][i % 128] || g_lab[i]) continue;
        int sp = 0, x0 = 128, y0 = 96, x1 = -1, y1 = -1;
        g_lab[i] = ++nl;
        g_stk[sp++] = i;
        while (sp) {
            int j = g_stk[--sp], x = j % 128, y = j / 128;
            if (x < x0) x0 = x;
            if (x > x1) x1 = x;
            if (y < y0) y0 = y;
            if (y > y1) y1 = y;
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++) {
                    int X = x + dx, Y = y + dy;
                    if (X < 0 || X >= 128 || Y < 0 || Y >= 96 || !g_cell[Y][X] || g_lab[Y * 128 + X]) continue;
                    g_lab[Y * 128 + X] = nl;
                    g_stk[sp++] = Y * 128 + X;
                }
        }
        /* Tighten 2x2 cell bounds to exact 1-pixel opaque bounds inside the component. */
        int px0 = (x1 + 1) * 2, py0 = (y1 + 1) * 2, px1 = x0 * 2 - 1, py1 = y0 * 2 - 1;
        for (int cy = y0; cy <= y1; cy++)
            for (int cx = x0; cx <= x1; cx++) {
                if (g_lab[cy * 128 + cx] != nl) continue;
                for (int dy = 0; dy < 2; dy++)
                    for (int dx = 0; dx < 2; dx++) {
                        int px = cx * 2 + dx, py = cy * 2 + dy;
                        u32 c = img[py * 256 + px];
                        if (!(c >> 24)) continue;
                        if (rail8) {
                            int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
                            if (b >= 240 && r >= 130 && r <= 200 && g >= 105 && g <= 175 && r > g) continue;
                        }
                        if (px < px0) px0 = px;
                        if (px > px1) px1 = px;
                        if (py < py0) py0 = py;
                        if (py > py1) py1 = py;
                    }
            }
        Rect q = px1 >= px0 ? (Rect){(s16)px0, (s16)py0, (s16)(px1 + 1), (s16)(py1 + 1)}
                            : (Rect){(s16)(x0 * 2), (s16)(y0 * 2), (s16)((x1 + 1) * 2), (s16)((y1 + 1) * 2)};
        int w = q.x1 - q.x0, h = q.y1 - q.y0;
        if (w > 150 || h > 60) {
            if (nbig < 16) big[nbig++] = q;
            continue;
        }
        add_target(q);
    }
    for (int k = 0; k < nbig; k++)
        split_by_colour(img, big[k]);
    /* icons on a strip (the menu bar's items): touching sprites of one palette, of an icon's size,
     * within a big piece (in play; the file screens' big pieces are rows and bars) */
    if (nbig && gs_mode() == GS_ADVENTURE) {
        int e = st_touch_engine();
        Rect r[128];
        int pal[128], n = 0;
        for (int i = 0; i < 128; i++) {
            const u8 *o = &g_oam[(e ? 0x400 : 0) + i * 8];
            int x0, y0, x1, y1;
            if (!gpu2d_obj_tight(e, i, &x0, &y0, &x1, &y1)) continue;
            int x = obj_x(o);
            int y = obj_y(o);
            Rect q = {(s16)(x + x0), (s16)(y + y0), (s16)(x + x1), (s16)(y + y1)};
            if (q.x1 - q.x0 > 34 || q.y1 - q.y0 > 34) continue;
            r[n] = q;
            pal[n] = o[5] >> 4;
            n++;
        }
        int par[128];
        for (int i = 0; i < n; i++)
            par[i] = i;
        for (int i = 0; i < n; i++)
            for (int j = i + 1; j < n; j++) {
                if (pal[i] != pal[j] || !touching(r[i], r[j], 1)) continue;
                int a2 = i, b2 = j;
                while (par[a2] != a2)
                    a2 = par[a2];
                while (par[b2] != b2)
                    b2 = par[b2];
                if (a2 != b2) par[b2] = a2;
            }
        for (int i = 0; i < n; i++) {
            if (par[i] != i) continue;
            Rect u = r[i];
            for (int j = 0; j < n; j++) {
                int b2 = j;
                while (par[b2] != b2)
                    b2 = par[b2];
                if (b2 != i) continue;
                if (r[j].x0 < u.x0) u.x0 = r[j].x0;
                if (r[j].y0 < u.y0) u.y0 = r[j].y0;
                if (r[j].x1 > u.x1) u.x1 = r[j].x1;
                if (r[j].y1 > u.y1) u.y1 = r[j].y1;
            }
            int w = u.x1 - u.x0, h = u.y1 - u.y0;
            if (w < 12 || h < 12 || w > 34 || h > 34) continue;
            for (int k = 0; k < nbig; k++)
                if (u.x0 >= big[k].x0 && u.x1 <= big[k].x1 && u.y0 >= big[k].y0 && u.y1 <= big[k].y1) {
                    add_target(u);
                    break;
                }
        }
    }
    return 1;
}
/* (before the first render: touching pieces of one palette are one thing) */
static void sprite_targets(void) {
    if (g_touch_e_force < 0 && sprite_targets_drawn()) return;
    int e = st_touch_engine();
    u32 dc;
    memcpy(&dc, &g_io9[e ? 0x400 : 0], 4);
    if (!(dc & 0x1000)) return;
    Rect r[128];
    int pal[128], n = 0;
    for (int i = 0; i < 128; i++) {
        const u8 *o = &g_oam[(e ? 0x400 : 0) + i * 8];
        int x0, y0, x1, y1;
        if (((o[1] >> 2) & 3) == 3) continue; /* (a bitmap sprite: a captured picture) */
        if (!gpu2d_obj_tight(e, i, &x0, &y0, &x1, &y1)) continue;
        int x = obj_x(o);
        int y = obj_y(o);
        Rect q = {(s16)(x + x0), (s16)(y + y0), (s16)(x + x1), (s16)(y + y1)};
        if (q.x1 <= 0 || q.y1 <= 0 || q.x0 >= 256 || q.y0 >= 192) continue;
        if (q.x1 - q.x0 >= 128 && q.y1 - q.y0 >= 64) continue; /* (a panel, a backdrop) */
        r[n] = q;
        pal[n] = o[5] >> 4;
        n++;
    }
    int par[128];
    for (int i = 0; i < n; i++)
        par[i] = i;
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++) {
            if (pal[i] != pal[j]) continue;
            if (r[i].x0 > r[j].x1 + 2 || r[j].x0 > r[i].x1 + 2 || r[i].y0 > r[j].y1 + 2 || r[j].y0 > r[i].y1 + 2) continue;
            int a = i, b = j;
            while (par[a] != a)
                a = par[a];
            while (par[b] != b)
                b = par[b];
            if (a != b) par[b] = a;
        }
    for (int i = 0; i < n; i++) {
        int a = i;
        while (par[a] != a)
            a = par[a];
        if (a != i) continue;
        Rect u = r[i];
        for (int j = 0; j < n; j++) {
            int b = j;
            while (par[b] != b)
                b = par[b];
            if (b != i) continue;
            if (r[j].x0 < u.x0) u.x0 = r[j].x0;
            if (r[j].y0 < u.y0) u.y0 = r[j].y0;
            if (r[j].x1 > u.x1) u.x1 = r[j].x1;
            if (r[j].y1 > u.y1) u.y1 = r[j].y1;
        }
        add_target(u);
    }
}
/* buttons drawn as background tiles (on each background above the lowest one, solid
 * regions of a button's size on a 4x4 grid; needs the compositor's layer renders) */
char g_bgdbg[256];
static void bg_targets(void) {
    int dl = 0;
    g_bgdbg[0] = 0;
    int e = st_touch_engine();
    u32 dc;
    memcpy(&dc, &g_io9[e ? 0x400 : 0], 4);
    int lowest = -1, lp = -1;
    for (int bg = 0; bg < 4; bg++) {
        if (!(dc & (0x100u << bg)) || (e == 0 && bg == 0 && (dc & 8))) continue;
        u16 cnt;
        memcpy(&cnt, &g_io9[(e ? 0x400 : 0) + 8 + bg * 2], 2);
        if ((int)(cnt & 3) >= lp) {
            lp = cnt & 3;
            lowest = bg;
        }
    }
    static u8 cell[48][64];
    static int lab[48 * 64], stk[48 * 64];
    for (int bg = 0; bg < 4; bg++) {
        if (bg == lowest || !(dc & (0x100u << bg))) continue;
        const u32 *img = single_bg_layer(bg);
        if (!img) {
            dl += snprintf(g_bgdbg + dl, sizeof g_bgdbg - dl, " bg%d:none", bg);
            continue;
        }
        int filled = 0;
        for (int cy = 0; cy < 48; cy++)
            for (int cx = 0; cx < 64; cx++) {
                int k = 0;
                for (int y = 0; y < 4; y += 2)
                    for (int x = 0; x < 4; x += 2)
                        k += (img[(cy * 4 + y + 1) * 256 + cx * 4 + x + 1] >> 24) != 0;
                cell[cy][cx] = k >= 3;
                filled += cell[cy][cx];
            }
        dl += snprintf(g_bgdbg + dl, sizeof g_bgdbg - dl, " bg%d:%d", bg, filled);
        if (filled > 64 * 48 * 6 / 10) continue; /* a panel, not buttons */
        memset(lab, 0, sizeof lab);
        int nl = 0;
        for (int i = 0; i < 48 * 64; i++) {
            if (!cell[i / 64][i % 64] || lab[i]) continue;
            int sp = 0, x0 = 64, y0 = 48, x1 = -1, y1 = -1, cnt = 0;
            lab[i] = ++nl;
            stk[sp++] = i;
            while (sp) {
                int j = stk[--sp], x = j % 64, y = j / 64;
                cnt++;
                if (x < x0) x0 = x;
                if (x > x1) x1 = x;
                if (y < y0) y0 = y;
                if (y > y1) y1 = y;
                static const int d[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
                for (int k = 0; k < 4; k++) {
                    int X = x + d[k][0], Y = y + d[k][1];
                    if (X < 0 || X >= 64 || Y < 0 || Y >= 48 || !cell[Y][X] || lab[Y * 64 + X]) continue;
                    lab[Y * 64 + X] = nl;
                    stk[sp++] = Y * 64 + X;
                }
            }
            int w = (x1 - x0 + 1) * 4, h = (y1 - y0 + 1) * 4;
            if (w < 16 || h < 12 || (w > 220 && h > 72) || cnt * 16 < w * h / 2) continue;
            /* Refine 4x4 grid bounds to exact 1-pixel opaque bounds inside the component. */
            int px0 = (x1 + 1) * 4, py0 = (y1 + 1) * 4, px1 = x0 * 4 - 1, py1 = y0 * 4 - 1;
            for (int cy = y0; cy <= y1; cy++)
                for (int cx = x0; cx <= x1; cx++) {
                    if (lab[cy * 64 + cx] != nl) continue;
                    for (int dy = 0; dy < 4; dy++)
                        for (int dx = 0; dx < 4; dx++) {
                            int px = cx * 4 + dx, py = cy * 4 + dy;
                            if (!(img[py * 256 + px] >> 24)) continue;
                            if (px < px0) px0 = px;
                            if (px > px1) px1 = px;
                            if (py < py0) py0 = py;
                            if (py > py1) py1 = py;
                        }
                }
            if (px1 >= px0 && py1 >= py0)
                add_target((Rect){(s16)px0, (s16)py0, (s16)(px1 + 1), (s16)(py1 + 1)});
            else
                add_target((Rect){(s16)(x0 * 4), (s16)(y0 * 4), (s16)((x1 + 1) * 4), (s16)((y1 + 1) * 4)});
        }
    }
}
static int touching(Rect a, Rect b, int gap) {
    return !(a.x0 > b.x1 + gap || b.x0 > a.x1 + gap || a.y0 > b.y1 + gap || b.y0 > a.y1 + gap);
}
static int area(Rect r) {
    return (r.x1 - r.x0) * (r.y1 - r.y0);
}
static int inside(Rect in, Rect out) {
    return in.x0 >= out.x0 - 1 && in.y0 >= out.y0 - 1 && in.x1 <= out.x1 + 1 && in.y1 <= out.y1 + 1;
}
static void item_row(void);
static void bar_buttons(void);
static void tidy_targets(int ui) {
    /* a panel holding buttons is not one: drop anything with two others inside it, and strips */
    for (int i = 0; i < g_ntg; i++) {
        int n = 0; /* (buttons inside it; the hearts and icons on a file's row are not) */
        for (int j = 0; j < g_ntg; j++)
            if (j != i && inside(g_tg[j], g_tg[i]) && area(g_tg[j]) >= 300) n++;
        if (n >= 2 || g_tg[i].y1 - g_tg[i].y0 > 120 || g_tg[i].x1 - g_tg[i].x0 > 244) {
            g_tg[i--] = g_tg[--g_ntg];
        }
    }
    /* a small piece laid over the end of a bigger one (a file's number on its row, a sword icon on a mode button)
     * belongs to the bigger target it overlaps most (and not one whose edge it merely grazes by a few pixels) */
    for (int i = 0; i < g_ntg; i++) {
        Rect a = g_tg[i];
        int ah = a.y1 - a.y0, best = -1, best_ov = 0;
        for (int j = 0; j < g_ntg; j++) {
            if (i == j) continue;
            Rect b = g_tg[j];
            int ix = (a.x1 < b.x1 ? a.x1 : b.x1) - (a.x0 > b.x0 ? a.x0 : b.x0);
            int iy = (a.y1 < b.y1 ? a.y1 : b.y1) - (a.y0 > b.y0 ? a.y0 : b.y0);
            if (ix <= 2 || iy <= 2 || iy * 3 < ah || area(a) * 10 > area(b) * 4 || inside(a, b)) continue;
            if (ix * iy > best_ov) {
                best_ov = ix * iy;
                best = j;
            }
        }
        if (best >= 0) {
            Rect b = g_tg[best];
            g_tg[best] =
                (Rect){a.x0 < b.x0 ? a.x0 : b.x0, a.y0 < b.y0 ? a.y0 : b.y0, a.x1 > b.x1 ? a.x1 : b.x1, a.y1 > b.y1 ? a.y1 : b.y1};
            g_tg[i] = g_tg[--g_ntg];
            i = -1;
        }
    }
    /* a label and its icon (or an item and its count) are one button: touching pieces whose
     * bounds hardly exceed the two */
    for (int again = 1; again;) {
        again = 0;
        for (int i = 0; i < g_ntg && !again; i++)
            for (int j = i + 1; j < g_ntg && !again; j++) {
                Rect a = g_tg[i], b = g_tg[j];
                if (inside(b, a)) {
                    g_tg[j] = g_tg[--g_ntg];
                    again = 1;
                    break;
                }
                if (inside(a, b)) {
                    g_tg[i] = b;
                    g_tg[j] = g_tg[--g_ntg];
                    again = 1;
                    break;
                }
                if (!touching(a, b, 2)) continue;
                Rect u = {a.x0 < b.x0 ? a.x0 : b.x0, a.y0 < b.y0 ? a.y0 : b.y0, a.x1 > b.x1 ? a.x1 : b.x1, a.y1 > b.y1 ? a.y1 : b.y1};
                if ((area(a) < area(b) ? area(a) : area(b)) >= 320 || area(u) * 4 > (area(a) + area(b)) * 5 || u.x1 - u.x0 > 64 ||
                    u.y1 - u.y0 > 64)
                    continue;
                g_tg[i] = u;
                g_tg[j] = g_tg[--g_ntg];
                again = 1;
            }
    }
    /* a pointer beside a wide button (the Game Over screen's arrows either side of the one chosen) points at it:
     * it is part of that button, not a button of its own (the focus sat on the arrow by "Continue") */
    for (int i = 0; i < g_ntg; i++)
        for (int j = 0; j < g_ntg; j++) {
            if (i == j) continue;
            Rect a = g_tg[i], b = g_tg[j];
            int aw = a.x1 - a.x0, bw = b.x1 - b.x0;
            if (aw > 32 || bw < 4 * aw || a.y0 < b.y0 - 2 || a.y1 > b.y1 + 2 || (a.x0 <= 8 && a.y1 >= 176)) continue;
            if (!((a.x1 <= b.x0 && b.x0 - a.x1 <= 8) || (a.x0 >= b.x1 && a.x0 - b.x1 <= 8))) continue;
            Rect u = {a.x0 < b.x0 ? a.x0 : b.x0, b.y0, a.x1 > b.x1 ? a.x1 : b.x1, b.y1};
            g_tg[j] = u;
            g_tg[i] = g_tg[--g_ntg];
            i = -1;
            break;
        }
    /* a title bar along the top edge (Select File, ...) names the screen; it isn't a button */
    for (int i = 0; i < g_ntg; i++)
        if (g_tg[i].y0 <= 8 && g_tg[i].x1 - g_tg[i].x0 >= 160 && g_tg[i].y1 - g_tg[i].y0 <= 28) {
            g_tg[i--] = g_tg[--g_ntg];
        }
    /* the menu bar's item row: the icons stand on one orange strip, so they are found by columns:
     * across the row, columns holding pixels of other colours than the strip's are icons */
    if (ui == 6) item_row();
    if (ui == 6) bar_buttons();
    /* over the field (the menu bar): the hearts and the rupee count are shown, not touched */
    if (ui == 6)
        for (int i = 0; i < g_ntg; i++)
            if (g_tg[i].y1 <= 60) {
                g_tg[i--] = g_tg[--g_ntg];
            }
}

/* the menu bar's lower row (UI 6): Save, Collection, Map, Rail Map and the arrow that folds the bar away are sprites
 * of their own, laid on a green panel and a brown frame that are one tile each, repeated along the row, and all of it
 * touches, so the drawn sprites are one piece and were split by colour: the panel's green cut across the buttons
 * (Collection and Map came out as two targets each), and with an early save (no Rail Map yet: an empty stretch of
 * panel) Map, the empty panel and the arrow were one target whose middle was bare panel, so neither Map nor the arrow
 * could be chosen (PH lesson 103: test a screen on an early save too). Now the row's targets are the game's own
 * button sprites: those whose tile isn't repeated in the row, joined by palette where they touch (an icon and its
 * label). Kept as before if that finds fewer than two. */
static void bar_buttons(void) {
    int e = st_touch_engine();
    Rect r[64];
    int pal[64], tile[64], n = 0;
    for (int i = 0; i < 128 && n < 64; i++) {
        const u8 *o = &g_oam[(e ? 0x400 : 0) + i * 8];
        if (obj_hidden(o)) continue; /* (hidden) */
        int y = obj_y(o);
        if (y < 155 || y >= 186) continue; /* (the row's sprites start at 159-175; the item strip's end at 150) */
        int x0, y0, x1, y1;
        if (!gpu2d_obj_tight(e, i, &x0, &y0, &x1, &y1)) continue;
        int x = obj_x(o);
        r[n] = (Rect){(s16)(x + x0), (s16)(y + y0), (s16)(x + x1), (s16)(y + y1)};
        pal[n] = o[5] >> 4;
        tile[n] = obj_tile(o);
        n++;
    }
    int keep[64], par[64];
    for (int i = 0; i < n; i++) {
        keep[i] = 1;
        par[i] = i;
        for (int j = 0; j < n; j++)
            if (j != i && tile[j] == tile[i] && pal[j] == pal[i]) keep[i] = 0; /* (panel, frame) */
    }
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++) {
            if (!keep[i] || !keep[j] || pal[i] != pal[j] || !touching(r[i], r[j], 2)) continue;
            int a = i, b = j;
            while (par[a] != a)
                a = par[a];
            while (par[b] != b)
                b = par[b];
            if (a != b) par[b] = a;
        }
    Rect g[16];
    int ng = 0;
    for (int i = 0; i < n && ng < 16; i++) {
        if (!keep[i] || par[i] != i) continue;
        Rect u = r[i];
        for (int j = 0; j < n; j++) {
            if (!keep[j]) continue;
            int b = j;
            while (par[b] != b)
                b = par[b];
            if (b != i) continue;
            if (r[j].x0 < u.x0) u.x0 = r[j].x0;
            if (r[j].y0 < u.y0) u.y0 = r[j].y0;
            if (r[j].x1 > u.x1) u.x1 = r[j].x1;
            if (r[j].y1 > u.y1) u.y1 = r[j].y1;
        }
        int w = u.x1 - u.x0, h = u.y1 - u.y0;
        if (w < 12 || h < 12 || w > 64 || h > 40 || u.x1 <= 0 || u.x0 >= 256) continue;
        if (u.y1 > 192) u.y1 = 192;
        g[ng++] = u;
    }
    /* a piece lying mostly on another is part of that button (a save in Aboda has a 16x16 sprite of its own palette
     * over Map, behind the bar: it came out as a sixth button) */
    for (int i = 0; i < ng; i++)
        for (int j = 0; j < ng; j++) {
            if (i == j || area(g[i]) > area(g[j])) continue;
            int ix = (g[i].x1 < g[j].x1 ? g[i].x1 : g[j].x1) - (g[i].x0 > g[j].x0 ? g[i].x0 : g[j].x0);
            int iy = (g[i].y1 < g[j].y1 ? g[i].y1 : g[j].y1) - (g[i].y0 > g[j].y0 ? g[i].y0 : g[j].y0);
            if (ix <= 0 || iy <= 0 || ix * iy * 2 <= area(g[i])) continue;
            if (g[i].x0 < g[j].x0) g[j].x0 = g[i].x0;
            if (g[i].y0 < g[j].y0) g[j].y0 = g[i].y0;
            if (g[i].x1 > g[j].x1) g[j].x1 = g[i].x1;
            if (g[i].y1 > g[j].y1) g[j].y1 = g[i].y1;
            g[i] = g[--ng];
            i = -1;
            break;
        }
    if (ng < 2) return;
    for (int i = 0; i < g_ntg; i++)
        if (g_tg[i].y0 >= 152) {
            g_tg[i--] = g_tg[--g_ntg];
        }
    for (int k = 0; k < ng && g_ntg < MAX_TG; k++)
        g_tg[g_ntg++] = g[k];
}

/* the menu bar's item row (UI 6): the band the strip pieces cover; within it, per column, the
 * pixels that are not the strip's own hue; runs of such columns are the icons */
static void item_row(void) {
    const u32 *img = single_obj_layer();
    if (!img) return;
    int y0 = 999, y1 = -1;
    for (int i = 0; i < g_ntg; i++) {
        int h = g_tg[i].y1 - g_tg[i].y0;
        if (g_tg[i].y0 >= 118 && g_tg[i].y0 <= 148 && h <= 36 && g_tg[i].y1 <= 166) {
            if (g_tg[i].y0 < y0) y0 = g_tg[i].y0;
            if (g_tg[i].y1 > y1) y1 = g_tg[i].y1;
        }
    }
    /* (nightly 13: on a later save, htw 10-1 with nine items held, nothing small was found in the band: the row came as one
     * 248 x 59 target over the strip and the buttons under it, so neither the stick nor Action could pick an item and the
     * Spirit Flute at the row's end was out of reach. Then the band is that target's top 30 rows, the strip's icon height
     * on the saves where the row splits: 131-161) */
    int wide = -1;
    if (y1 < 0)
        for (int i = 0; i < g_ntg; i++)
            if (g_tg[i].y0 >= 118 && g_tg[i].y0 <= 148 && g_tg[i].x1 - g_tg[i].x0 >= 150 && g_tg[i].y1 - g_tg[i].y0 > 36) {
                wide = i;
                y0 = g_tg[i].y0;
                y1 = y0 + 30;
                break;
            }
    if (y1 < 0 || y1 - y0 < 14) return;
    if (wide >= 0) g_tg[wide] = g_tg[--g_ntg]; /* (dropped: the band's items replace it, the buttons below are their own) */
    /* the strip's hue: the commonest family in the band */
    int hist[13] = {0};
    for (int y = y0; y < y1; y += 2)
        for (int x = 0; x < 256; x += 2)
            hist[hue_of(img[y * 256 + x])]++;
    int sh = 1;
    for (int k = 2; k < 13; k++)
        if (hist[k] > hist[sh]) sh = k;
    int col[256];
    for (int x = 0; x < 256; x++) {
        int n = 0;
        for (int y = y0 + 2; y < y1 - 2; y++) {
            u32 c = img[y * 256 + x];
            if (!(c >> 24)) continue;
            int h = hue_of(c), d = abs(h - sh);
            if (d > 6) d = 12 - d;
            if (h == 0 || d > 1) n++; /* (outlines, white, other colours) */
        }
        col[x] = n;
    }
    /* drop what was found in the band; keep the rest (tab, buttons below) */
    for (int i = 0; i < g_ntg; i++)
        if (g_tg[i].y0 >= y0 - 2 && g_tg[i].y1 <= y1 + 2) {
            g_tg[i--] = g_tg[--g_ntg];
        }
    int thr = (y1 - y0) / 4;
    for (int x = 0; x < 256;) {
        if (col[x] < thr) {
            x++;
            continue;
        }
        int x0 = x;
        while (x < 256 && col[x] >= thr / 2)
            x++;
        /* (nightly 13: the chosen item's white ring can touch its neighbours, htw 20-1: bombs, Sand Wand and flute came as one
         * 85 px item. An item is at most ~32 px, so a longer run is cut at its thinnest column, again until each piece fits) */
        int cut[16], nc = 0, a0 = x0;
        while (x - a0 > 38 && nc < 15) {
            int best = -1;
            for (int k = a0 + 12; k <= a0 + 36 && k < x - 12; k++)
                if (best < 0 || col[k] < col[best]) best = k;
            if (best < 0) break;
            cut[nc++] = best;
            a0 = best + 1;
        }
        cut[nc] = x;
        for (int c = 0, s0 = x0; c <= nc; s0 = cut[c] + 1, c++)
            if (cut[c] - s0 >= 8 && g_ntg < MAX_TG) g_tg[g_ntg++] = (Rect){(s16)(s0 - 1), (s16)y0, (s16)(cut[c] + 1), (s16)y1};
    }
}

/* A letter open in the Collection: its page is a sheet of sprites, and the list it came from stays behind it
 * (its rows, scroll arrows and bar, all at a lower priority). What can be touched are the page's own buttons,
 * drawn in front: the page arrows, the arrow that puts the letter's map or picture on the upper screen, the
 * map icon, Back. Those are the targets then: the front sprites (priority 0) apart from the sheet, joined by
 * palette where they touch (playtest: the page arrow couldn't be chosen, so a letter's second page was
 * out of reach). */
static int letter_targets(void) {
    if (g_sheet_pal < 0) return 0;
    int e = st_touch_engine();
    Rect r[128];
    int pal[128], n = 0;
    for (int i = 0; i < 128; i++) {
        const u8 *o = &g_oam[(e ? 0x400 : 0) + i * 8];
        int x0, y0, x1, y1;
        if (((o[5] >> 2) & 3) != 0 || (o[5] >> 4) == g_sheet_pal) continue;
        if (!gpu2d_obj_tight(e, i, &x0, &y0, &x1, &y1)) continue;
        int x = obj_x(o);
        int y = obj_y(o);
        Rect q = {(s16)(x + x0), (s16)(y + y0), (s16)(x + x1), (s16)(y + y1)};
        if (q.x1 <= 0 || q.y1 <= 0 || q.x0 >= 256 || q.y0 >= 192) continue;
        r[n] = q;
        pal[n] = o[5] >> 4;
        n++;
    }
    int par[128];
    for (int i = 0; i < n; i++)
        par[i] = i;
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++) {
            if (pal[i] != pal[j] || !touching(r[i], r[j], 2)) continue;
            int a = i, b = j;
            while (par[a] != a)
                a = par[a];
            while (par[b] != b)
                b = par[b];
            if (a != b) par[b] = a;
        }
    g_ntg = 0;
    for (int i = 0; i < n; i++) {
        int a = i;
        while (par[a] != a)
            a = par[a];
        if (a != i) continue;
        Rect u = r[i];
        for (int j = 0; j < n; j++) {
            int b = j;
            while (par[b] != b)
                b = par[b];
            if (b != i) continue;
            if (r[j].x0 < u.x0) u.x0 = r[j].x0;
            if (r[j].y0 < u.y0) u.y0 = r[j].y0;
            if (r[j].x1 > u.x1) u.x1 = r[j].x1;
            if (r[j].y1 > u.y1) u.y1 = r[j].y1;
        }
        if (u.x1 - u.x0 >= 12 && u.y1 - u.y0 >= 12) add_target(u);
    }
    return 1;
}
int g_msg_box;     /* a message box across the bottom (waiting for a press: A turns the page) */
u64 g_rail_lesson; /* (the frame a rail map lesson was last up) */
int assist_st_rail_lesson(void) {
    return g_rail_lesson && g_frames - g_rail_lesson <= 2;
}
/* the train screens (UI 14 the workshop, 19 Linebeck's shop, 13 the Collection's train): their drawings run together (the tabs became one button,
 * the strip under the list another whose middle does nothing, the treasures of a price looked like buttons, and the
 * list behind a question could still be reached), so the buttons are given by what the page is */

static int train_tg(int x0lo, int x0hi, int y0lo, int y0hi, int wlo, int whi, int hhi) {
    for (int i = 0; i < g_ntg; i++) {
        int w = g_tg[i].x1 - g_tg[i].x0, h = g_tg[i].y1 - g_tg[i].y0;
        if (g_tg[i].x0 >= x0lo && g_tg[i].x0 <= x0hi && g_tg[i].y0 >= y0lo && g_tg[i].y0 <= y0hi && w >= wlo && w <= whi && h <= hhi)
            return i;
    }
    return -1;
}
static int g_train_first; /* (where the ring starts on the page; -1: the first button) */
static void train_targets(int ui) {
    Rect t[MAX_TG];
    int n = 0, a, b, sty[3];
    g_train_first = -1;
    a = train_tg(0, 10, 76, 92, 100, 140, 40);
    b = train_tg(120, 140, 76, 92, 100, 140, 40); /* a question: its two answers */
    if (a >= 0 && b >= 0) {
        t[0] = g_tg[a];
        t[1] = g_tg[b];
        memcpy(g_tg, t, sizeof(Rect) * 2);
        g_ntg = 2;
        g_train_first = 0;
        return;
    }
    st_tb_find_rows();
    if (!st_tb_shown(sty)) {
        a = train_tg(0, 4, 150, 191, 100, 140, 42);
        b = train_tg(118, 140, 150, 191, 100, 140, 42); /* a price: Quit and Buy */
        if (ui == 19 && a >= 0 && b >= 0) {
            t[0] = g_tg[a];
            t[1] = g_tg[b];
            memcpy(g_tg, t, sizeof(Rect) * 2);
            g_ntg = 2;
            g_train_first = 1;
        }
        return; /* (the kinds: as they are drawn) */
    }
    a = train_tg(150, 255, 0, 40, 20, 106, 48); /* see it all (the workshop) */
    if (ui == 14 && a >= 0) t[n++] = g_tg[a];
    b = train_tg(60, 80, 150, 191, 100, 130, 42); /* choose, once a row is */
    if (b >= 0) t[n++] = g_tg[b];
    const u32 *img = single_obj_layer();
    static const s16 tab[4] = {28, 64, 101, 135};
    for (int k = 0; k < 4 && img; k++) {
        int c = 0;
        for (int y = 14; y < 30; y += 2)
            for (int x = tab[k] - 8; x < tab[k] + 8; x += 2)
                c += (img[y * 256 + x] >> 24) != 0;
        if (c >= 32) t[n++] = (Rect){(s16)(tab[k] - 17), 6, (s16)(tab[k] + 17), 38};
    }
    for (int r = 0; r < 3; r++)
        if (sty[r] >= 0) t[n++] = (Rect){20, (s16)(50 + 36 * r), 216, (s16)(80 + 36 * r)};
    t[n++] = (Rect){225, 40, 248, 63};
    t[n++] = (Rect){225, 139, 248, 162};
    t[n++] = (Rect){2, 160, 32, 190};
    memcpy(g_tg, t, sizeof(Rect) * (size_t)n);
    g_ntg = n;
}
static int g_target_eng;
static void find_targets(void) {
    g_ntg = 0;
    g_sheet_pal = -1;
    /* (3D on both screens with one screen shown as a captured picture, the Castle Town shop: engine A draws the 3D and
     * trades screens every frame; on the frame it shows the top screen, its sprites are the top screen's (the
     * shopkeeper's words) and the touch screen is engine B's capture of the frame before, bitmap sprites only. The
     * button finder read whichever engine it guessed and found nothing (or the words' box), so Quit could only be
     * clicked: buttons were stuck in the shop. Now the touch screen's own frame is read from its engine's sprites
     * (the layer render may be of the other engine), and the captured frame keeps those targets) */
    if (gs_mode() == GS_ADVENTURE && (gs_ui_mode() == 16 || gs_ui_mode() == -1))
        st_shop_wares_track(); /* (-1: the counter coming, below) */
    {
        void st_rupee_icon(void);
        if (gs_mode() == GS_ADVENTURE && (gs_ui_mode() == 16 || gs_ui_mode() == 6)) st_rupee_icon();
    } /* (the shop, and the Menu bar's wallet if it is the same) */
    int e = st_touch_engine();
    static Rect kept[MAX_TG];
    static int nkept, kept_frame = -100, kept_eng;
    if (capture_sheet(e) && !capture_sheet(1 - e)) { /* the captured frame: last frame's buttons stand */
        if (g_frames - kept_frame <= 2) {
            memcpy(g_tg, kept, sizeof(Rect) * (size_t)nkept);
            g_ntg = nkept;
            g_target_eng = kept_eng;
        }
        return;
    }
    g_target_eng = e;
    int live =
        capture_sheet(1 - e); /* the live frame of such a scene: this engine's own sprites (the layer render may be the other's) */
    if (live) g_touch_e_force = e;
    sprite_targets();
    if (!letter_targets()) {
        if (g_touch_e_force < 0) bg_targets();
        tidy_targets(gs_mode() == GS_ADVENTURE ? gs_ui_mode() : -1);
        if (gs_mode() == GS_ADVENTURE && (gs_ui_mode() == 13 || gs_ui_mode() == 14 || gs_ui_mode() == 19)) train_targets(gs_ui_mode());
    }
    g_touch_e_force = -1;
    /* the shop (UI 16): the Rupee count at the top left is shown, not touched */
    if (gs_mode() == GS_ADVENTURE && gs_ui_mode() == 16)
        for (int i = 0; i < g_ntg; i++)
            if (g_tg[i].y1 <= 44) {
                g_tg[i--] = g_tg[--g_ntg];
            }
    if (gs_mode() == GS_ADVENTURE && gs_ui_mode() == 16) st_shop_wares();
    g_njunc = 0;
    if (gs_mode() == GS_ADVENTURE &&
        gs_ui_mode() == 3) { /* the rail map: its forks are targets too (waypoints), unless GO! / CANCEL are up */
        int popup = 0;
        for (int i = 0; i < g_ntg; i++) {
            int w = g_tg[i].x1 - g_tg[i].x0, h = g_tg[i].y1 - g_tg[i].y0;
            if (w >= 50 && w <= 90 && h >= 24 && h <= 50 && g_tg[i].y0 >= 80 && g_tg[i].y0 <= 130) popup = 1;
        }
        if (!popup) {
            st_rail_junctions();
            for (int i = 0; i < g_njunc && g_ntg < MAX_TG; i++)
                g_tg[g_ntg++] = g_junc[i];
        }
    }
    g_msg_box = 0;
    if (gs_mode() == GS_FILESELECT)
        for (int i = 0; i < g_ntg; i++) /* (the file screens' messages; in play text is its own thing) */
            if (g_tg[i].x1 - g_tg[i].x0 >= 180 && g_tg[i].y1 - g_tg[i].y0 >= 40 && g_tg[i].y1 >= 180) {
                g_msg_box = 1;
                g_tg[i--] = g_tg[--g_ntg];
            }
    /* reading order: top to bottom, left to right */
    for (int i = 1; i < g_ntg; i++)
        for (int j = i; j > 0; j--) {
            Rect a = g_tg[j - 1], b = g_tg[j];
            int ay = (a.y0 + a.y1) / 2, by = (b.y0 + b.y1) / 2;
            if (ay > by + 8 || (abs(ay - by) <= 8 && a.x0 > b.x0)) {
                g_tg[j - 1] = b;
                g_tg[j] = a;
            } else
                break;
        }
    if (g_njunc) { /* (the rail map: stations first, so the ring starts on a station, never a fork) */
        Rect t[MAX_TG];
        int n = 0;
        for (int i = 0; i < g_ntg; i++)
            if (st_junc_at(&g_tg[i]) < 0) t[n++] = g_tg[i];
        for (int i = 0; i < g_ntg; i++)
            if (st_junc_at(&g_tg[i]) >= 0) t[n++] = g_tg[i];
        memcpy(g_tg, t, sizeof(Rect) * (size_t)n);
    }
    /* (kept for the captured frame in reading order, as the live one: the shop's list changed order every other frame) */
    if (live) {
        memcpy(kept, g_tg, sizeof(Rect) * (size_t)g_ntg);
        nkept = g_ntg;
        kept_frame = (int)g_frames;
        kept_eng = e;
    }
}

/* Answers to a question are speech bubbles on the touch screen, each with a small tail
 * sprite (8x8, the same tile) at its left end, stacked one under another as in Phantom
 * Hourglass; the bubble's body is the larger sprites of the tail's palette to its right.
 * A lone bubble (Link's single reply) counts too. */
int g_nchoice;
static Rect g_choice[4];
static void st_find_choices(void) {
    int e = st_touch_engine();
    const u8 *oam = &g_oam[e ? 0x400 : 0];
    g_nchoice = 0;
    for (int i = 0; i < 128 && !g_nchoice; i++) {
        const u8 *o = oam + i * 8;
        u16 a0 = (u16)(o[0] | o[1] << 8), a1 = (u16)(o[2] | o[3] << 8), a2 = (u16)(o[4] | o[5] << 8);
        if (obj_hidden(o) || (a0 >> 14) || (a1 >> 14)) continue; /* hidden, or not 8x8 */
        int x = a1 & 0x1FF, y = a0 & 0xFF;
        if (x >= 240 || y >= 150) continue;
        { /* a bubble's tail sticks out at its left end: nothing else drawn just left of it */
            int clear = 1;
            for (int k = 0; k < 128 && clear; k++) {
                const u8 *r = oam + k * 8;
                u16 c2 = (u16)(r[4] | r[5] << 8);
                if (k == i || obj_hidden(r) || c2 == a2) continue;
                int x0r, y0r, x1r, y1r;
                if (!gpu2d_obj_tight(e, k, &x0r, &y0r, &x1r, &y1r)) continue;
                int cx = obj_x(r), cy = obj_y(r);
                if (cx + x0r <= x - 3 && cx + x1r >= x - 1 && cy + y0r <= y + 4 && cy + y1r >= y + 4) clear = 0;
            }
            if (!clear) continue;
        }
        int n = 0;
        for (int j = 0; j < 128 && n < 4; j++) {
            const u8 *q = oam + j * 8;
            u16 b0 = (u16)(q[0] | q[1] << 8), b1 = (u16)(q[2] | q[3] << 8), b2 = (u16)(q[4] | q[5] << 8);
            if (obj_hidden(q) || (b0 >> 14) || (b1 >> 14) || b2 != a2 || (int)(b1 & 0x1FF) != x) continue;
            int yy = b0 & 0xFF;
            if (yy >= 150) continue;
            /* its bubble: bigger sprites of the same palette just right of it, at its height */
            int x1 = -1, y0 = 999, y1 = -1, adj = 0, over = 0;
            for (int k = 0; k < 128; k++) {
                const u8 *r = oam + k * 8;
                u16 c0 = (u16)(r[0] | r[1] << 8), c1 = (u16)(r[2] | r[3] << 8), c2 = (u16)(r[4] | r[5] << 8);
                if (obj_hidden(r) || (c2 >> 12) != (a2 >> 12) || (c2 & 0x3FF) == (a2 & 0x3FF)) continue;
                if (!(c0 >> 14) && !(c1 >> 14)) continue; /* (another 8x8) */
                int cx = obj_x(r), cy = obj_y(r);

                int x0r, y0r, x1r, y1r;
                if (cy < yy - 14 || cy > yy + 2 || !gpu2d_obj_tight(e, k, &x0r, &y0r, &x1r, &y1r)) continue;
                if (cx + x0r < x && cx + x1r > x + 2) over = 1; /* (something of its palette under it: not a tail) */
                if (cx < x || cx > x + 160) continue;
                if (cx + x0r <= x + 10) adj = 1; /* the body starts right beside the tail */
                if (cx + x1r > x1) x1 = cx + x1r;
                if (cy + y0r < y0) y0 = cy + y0r;
                if (cy + y1r > y1) y1 = cy + y1r;
            }
            if (x1 < x + 40 || y1 - y0 < 14 || !adj || over) continue; /* (a bubble, not two small pieces of something else) */
            if (y1 > yy + 22) y1 = yy + 22;                            /* (the next bubble overlaps this one's pieces) */
            g_choice[n++] = (Rect){(s16)x, (s16)(y0 < yy - 10 ? yy - 10 : y0), (s16)(x1 > 256 ? 256 : x1), (s16)y1};
        }
        if (!n) continue;
        for (int a = 0; a < n; a++)
            for (int b = a + 1; b < n; b++)
                if (g_choice[b].y0 < g_choice[a].y0) {
                    Rect t = g_choice[a];
                    g_choice[a] = g_choice[b];
                    g_choice[b] = t;
                }
        int ok = 1;
        for (int k = 1; k < n; k++) {
            int d = g_choice[k].y0 - g_choice[k - 1].y0;
            if (d < 16 || d > 40) ok = 0;
        }
        if (ok) g_nchoice = n;
    }
}

/* the back arrow (bottom-left corner of many screens) */
int st_back_target(void) {
    for (int i = 0; i < g_ntg; i++)
        if (g_tg[i].x0 <= 2 && g_tg[i].y1 >= 176 && g_tg[i].x1 <= 48 && g_tg[i].y1 - g_tg[i].y0 <= 42) return i;
    /* (the arrow run together with the panel beside it, the Collection's lists: its own square at the corner) */
    for (int i = 0; i < g_ntg; i++)
        if (g_tg[i].x0 <= 2 && g_tg[i].y1 >= 176 && g_tg[i].y1 - g_tg[i].y0 <= 42) {
            g_tg[i].x1 = (s16)(g_tg[i].x0 + (g_tg[i].y1 - g_tg[i].y0));
            return i;
        }
    if (gs_mode() == GS_ADVENTURE &&
        gs_ui_mode() == 16) { /* the shop: Quit, the button at the bottom left (Buy beside it once a ware is chosen) */
        int b = -1;
        for (int i = 0; i < g_ntg; i++)
            if (g_tg[i].y0 >= 140 && g_tg[i].x1 - g_tg[i].x0 >= 40 && (b < 0 || g_tg[i].x0 < g_tg[b].x0)) b = i;
        if (b >= 0) return b;
    }
    if (gs_mode() == GS_ADVENTURE && gs_ui_mode() == 6) /* the menu bar: its Menu tab (above the right end of the bar) folds it away */
        for (int i = 0; i < g_ntg; i++)
            if (g_tg[i].x0 >= 196 && g_tg[i].y0 >= 90 && g_tg[i].y1 <= 168 && g_tg[i].y1 - g_tg[i].y0 <= 30 &&
                g_tg[i].x1 - g_tg[i].x0 >= 26)
                return i;
    return -1;
}
static int st_step_focus_rect(Rect src, int exclude, int dx, int dy) {
    if (!g_ntg) return -1;
    if (dx && dy) dy = 0; /* keep cardinal direction clean */
    float fx = (src.x0 + src.x1) * 0.5f, fy = (src.y0 + src.y1) * 0.5f;
    int scattered = gs_mode() == GS_ADVENTURE && (gs_ui_mode() == 3 || gs_ui_mode() == 8 || gs_ui_mode() == 16);
    /* Pass 0: targets overlapping along the perpendicular axis (direct rows/columns, narrow<->wide keys like SPACE).
     * Pass 1: targets inside a tight directional cone (staggered rows/columns, without jumping sideways to another row).
     * Pass 2: broad fallback for vertical moves or scattered 2D layouts (rail map, shop counters). */
    int max_pass = (dy || scattered) ? 3 : 2;
    for (int pass = 0; pass < max_pass; pass++) {
        int best = -1;
        float bs = 1e9f;
        for (int i = 0; i < g_ntg; i++) {
            if (i == exclude) continue;
            const Rect *t = &g_tg[i];
            float cx = (t->x0 + t->x1) * 0.5f, cy = (t->y0 + t->y1) * 0.5f;
            float x = cx - fx, y = cy - fy;
            float along = x * dx + y * dy, across = fabsf(x * dy - y * dx);
            if (along <= (pass == 2 ? 8.0f : 2.0f)) continue;
            float perp_gap = dx ? (t->y1 <= src.y0 ? (float)(src.y0 - t->y1) : (t->y0 >= src.y1 ? (float)(t->y0 - src.y1) : 0.0f))
                                : (t->x1 <= src.x0 ? (float)(src.x0 - t->x1) : (t->x0 >= src.x1 ? (float)(t->x0 - src.x1) : 0.0f));
            float edge_along = dx > 0   ? (float)(t->x0 - src.x1)
                               : dx < 0 ? (float)(src.x0 - t->x1)
                               : dy > 0 ? (float)(t->y0 - src.y1)
                                        : (float)(src.y0 - t->y1);
            if (edge_along < 0.0f) edge_along = 0.0f;
            if (pass == 0) {
                if (perp_gap > 3.0f) continue;
                float s = edge_along * 2.0f + along + across * 0.5f;
                if (s < bs) {
                    bs = s;
                    best = i;
                }
            } else if (pass == 1) {
                if (across > along * 0.78f + 4.0f) continue;
                float s = along + across * 2.2f;
                if (s < bs) {
                    bs = s;
                    best = i;
                }
            } else {
                float s = along + across * 2.5f;
                if (s < bs) {
                    bs = s;
                    best = i;
                }
            }
        }
        if (best >= 0) return best;
    }
    return exclude;
}
static int st_step_focus(int from, int dx, int dy) {
    if (from < 0 || from >= g_ntg) return g_ntg ? 0 : -1;
    return st_step_focus_rect(g_tg[from], from, dx, dy);
}

/* ------------------------------------------------------------- the name keyboard
 * The file screen's keyboard (touch-screen UI 15) is the same as Phantom Hourglass's: a
 * background, its keys listed in assist.c (k_name_keys, DS touch-screen centres). Typed
 * characters are tapped on it (Shift first for a capital, Caps and Shift tracked from every
 * tap on them); the keys join the focus targets for pads; B deletes, Start is OK. */

typedef struct {
    char c;
    s16 x, y, w;
} NameKey;
#define NK_CAPS 1
#define NK_SHIFT 2

extern const NameKey k_name_keys[];
extern const int k_n_name_keys;

int g_name_on;
static int g_caps, g_shift;
static int g_name_steady;
static char g_typeq[64];
static int g_typen;
int assist_st_name_entry(void) {
    return g_name_on;
}
void assist_st_type(int c) {
    if (g_name_on && g_typen < (int)sizeof g_typeq) g_typeq[g_typen++] = (char)c;
}
static const NameKey *name_key(char c) {
    for (int i = 0; i < k_n_name_keys; i++)
        if (k_name_keys[i].c == c) return &k_name_keys[i];
    return NULL;
}
static const NameKey *st_name_key_at(int x, int y) {
    for (int i = 0; i < k_n_name_keys; i++) {
        const NameKey *k = &k_name_keys[i];
        if (k->w && abs(x - k->x) <= k->w / 2 && abs(y - k->y) <= 9) return k;
    }
    return NULL;
}
static void key_push(const NameKey *k) {
    st_push(1, k->x, k->y, 4);
    st_push(0, k->x, k->y, 4);
} /* (quicker taps are sometimes missed) */
static void name_type(char c) {
    if (c == '\b' || c == '\n') {
        const NameKey *k = name_key(c);
        if (k) key_push(k);
        return;
    }
    int upper = c >= 'A' && c <= 'Z';
    char lc = upper ? (char)(c - 'A' + 'a') : c;
    const NameKey *k = name_key(lc);
    if (!k) return; /* not on this keyboard */
    int letter = lc >= 'a' && lc <= 'z';
    if ((letter && upper != (g_caps ^ g_shift)) || (!letter && g_shift)) {
        key_push(name_key(NK_SHIFT));
        g_shift ^= 1;
    }
    key_push(k);
    if (g_shift) g_shift = 0; /* (Shift lasts one letter) */
}
static int name_screen(void) { /* UI 15 with its keys up (BG1; the name question keeps UI 15 without them) */
    if (gs_mode() != GS_FILESELECT || gs_ui_mode() != 15) return 0;
    const u32 *k = single_bg_layer(1);
    if (!k) return 0;
    int on = 0, n = 0;
    for (int y = 56; y < 150; y += 4)
        for (int x = 12; x < 244; x += 4) {
            n++;
            on += (k[y * 256 + x] >> 24) != 0;
        }
    return on * 2 > n;
}
static void name_targets(void) {
    for (int i = 0; i < k_n_name_keys && g_ntg < MAX_TG; i++) {
        const NameKey *k = &k_name_keys[i];
        if (!k->w) continue;
        g_tg[g_ntg++] = (Rect){(s16)(k->x - k->w / 2), (s16)(k->y - 9), (s16)(k->x + k->w / 2), (s16)(k->y + 9)};
    }
}

/* (assist.c hands these over for Spirit Tracks) */
int assist_st_nav_active(void) {
    return g_nav;
}
int assist_st_answers_up(void) {
    return g_nchoice;
}
/* where the widescreen layout drew a target: the shift of the sprites at its middle (HUD pieces
 * move out to the screen's edges; the rest stay) */
static int target_dx(Rect t) {
    extern int g_screen_wide_ext;
    int e = g_target_eng, cx = (t.x0 + t.x1) / 2, cy = (t.y0 + t.y1) / 2;
    int best = g_screen_wide_ext, best_mid_area = 1 << 30, best_ov = 0;
    for (int i = 0; i < 128; i++) {
        const u8 *o = &g_oam[(e ? 0x400 : 0) + i * 8];
        if (((o[1] >> 2) & 3) == 3) continue; /* skip capture bitmap sheets */
        int x0, y0, x1, y1;
        if (!gpu2d_obj_tight(e, i, &x0, &y0, &x1, &y1)) continue;
        int x = obj_x(o);
        int y = obj_y(o);
        int sx0 = x + x0, sy0 = y + y0, sx1 = x + x1, sy1 = y + y1;
        if (sx0 <= cx && cx < sx1 && sy0 <= cy && cy < sy1) {
            int sa = (sx1 - sx0) * (sy1 - sy0);
            if (sa < best_mid_area) {
                best_mid_area = sa;
                best = gpu2d_obj_wide_dx(e, i);
            }
        } else if (best_mid_area == (1 << 30)) {
            int ix = (sx1 < t.x1 ? sx1 : t.x1) - (sx0 > t.x0 ? sx0 : t.x0);
            int iy = (sy1 < t.y1 ? sy1 : t.y1) - (sy0 > t.y0 ? sy0 : t.y0);
            if (ix > 0 && iy > 0 && ix * iy > best_ov) {
                best_ov = ix * iy;
                best = gpu2d_obj_wide_dx(e, i);
            }
        }
    }
    return best;
}
/* the soft shadow under File Select's cards and buttons (their outline is a dark brown, 49,41,0) */
static int fs_shadow(u32 c) {
    int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
    return r <= 36 && g <= 56 && b <= 40 && g > r + 8 && g > b + 8;
}
/* a File Select button's own body: the rows and columns it fills, without the icon that sticks out of it
 * (Story's sword, Battle's gun) or its shadow */
static Rect fs_body(const u32 *img, Rect q) {
#define FS_ON(x, y) ((img[(y) * 256 + (x)] >> 24) && !fs_shadow(img[(y) * 256 + (x)]))
    Rect r = q;
    if (r.x0 < 0) r.x0 = 0;
    if (r.y0 < 0) r.y0 = 0;
    if (r.x1 > 256) r.x1 = 256;
    if (r.y1 > 192) r.y1 = 192;
    Rect all = r;
    for (int side = 0; side < 2; side++)
        while (r.y1 - r.y0 > 12) {
            int y = side ? r.y1 - 1 : r.y0, n = 0;
            for (int x = r.x0; x < r.x1; x++) n += FS_ON(x, y);
            if (n * 2 >= r.x1 - r.x0) break;
            if (side) r.y1--; else r.y0++;
        }
    for (int side = 0; side < 2; side++)
        while (r.x1 - r.x0 > 24) {
            int x = side ? r.x1 - 1 : r.x0, n = 0;
            for (int y = r.y0; y < r.y1; y++) n += FS_ON(x, y);
            if (n * 2 >= r.y1 - r.y0) break;
            if (side) r.x1--; else r.x0++;
        }
    return r.y1 - r.y0 > 12 && r.x1 - r.x0 > 24 ? r : all;
}
/* ... and outwards, while the next row or column is still mostly button (inside `in`) */
static Rect fs_grow(const u32 *img, Rect r, Rect in) {
    if (in.x0 < 0) in.x0 = 0;
    if (in.y0 < 0) in.y0 = 0;
    if (in.x1 > 256) in.x1 = 256;
    if (in.y1 > 192) in.y1 = 192;
    for (int side = 0; side < 4; side++)
        for (int k = 0; k < (side < 2 ? 14 : 32); k++) {
            int n = 0;
            if (side < 2) {
                int x = side ? r.x1 : r.x0 - 1;
                if (x < in.x0 || x >= in.x1) break;
                for (int y = r.y0; y < r.y1; y++) n += y >= 0 && y < 192 && FS_ON(x, y);
                if (n * 2 < r.y1 - r.y0) break;
                if (side) r.x1++; else r.x0--;
            } else {
                int y = side == 3 ? r.y1 : r.y0 - 1;
                if (y < in.y0 || y >= in.y1) break;
                for (int x = r.x0; x < r.x1; x++) n += x >= 0 && x < 256 && FS_ON(x, y);
                if (n * 2 < r.x1 - r.x0) break;
                if (side == 3) r.y1++; else r.y0--;
            }
        }
    return r;
}
#undef FS_ON
/* File Select: the ring drawn on the button's own edge. Only the ring: the targets stay as they were found, the
 * keys go from one to the next by them. */
static Rect fs_ring(Rect r) {
    const u32 *img = gs_mode() == GS_FILESELECT ? single_obj_layer() : NULL;
    if (!img) return r;
    Rect in = {0, 0, 256, 192};
    for (int g = 0; g < g_ntg; g++) {   /* (not over the button beside it) */
        Rect o = g_tg[g];
        if (o.y1 <= r.y0 + 4 || o.y0 >= r.y1 - 4) continue;
        if (o.x0 >= r.x1 - 4 && o.x0 < in.x1) in.x1 = o.x0;
        if (o.x1 <= r.x0 + 4 && o.x1 > in.x0) in.x0 = o.x1;
    }
    int q = (r.y1 - r.y0) / 4;   /* (from its middle: Battle's gun reaches up to Story's edge, and so did its target) */
    r.y0 = (s16)(r.y0 + q);
    r.y1 = (s16)(r.y1 - q);
    return fs_body(img, fs_grow(img, r, in));
}
/* The pen (or the mouse) and the ring: once it is lifted the ring comes back on what was touched, not on the screen's
 * first button ("No" touched, and the ring went to "Yes"), and after a moment: most touches change the screen, and it
 * flashed on the old one for two frames (2026-12-29) */
static struct { int x, y, ui, mode; u64 at, answered; } g_pen;
void st_ui_pen(int x, int y, int mode, int ui) {
    g_pen.x = x; g_pen.y = y; g_pen.ui = ui; g_pen.mode = mode; g_pen.at = g_frames;
    /* (an answer given with the pen: it lights up and the question goes; no ring on the other one meanwhile) */
    for (int i = 0; i < g_nchoice; i++)
        if (x >= g_choice[i].x0 && x < g_choice[i].x1 && y >= g_choice[i].y0 && y < g_choice[i].y1) g_pen.answered = g_frames;
}
void st_ui_answered(void) { if (g_nchoice) g_pen.answered = g_frames; }   /* (the same by the action or the roll button) */
/* something is still drawn where that answer was, by either 2D engine */
static int answer_drawn(const Rect *r) {
    for (int i = 0; i < 256; i++) {
        u16 a0, a1; memcpy(&a0, &g_oam[i * 8], 2); memcpy(&a1, &g_oam[i * 8 + 2], 2);
        int y = a0 & 255, x = a1 & 511; if (y >= 192) y -= 256; if (x >= 256) x -= 512;
        if ((a0 >> 8 & 3) != 2 && x >= r->x0 - 8 && x < r->x1 && y >= r->y0 - 8 && y < r->y1) return 1;
    }
    return 0;
}
static int pen_lately(u64 n) { return g_pen.at && g_frames >= g_pen.at && g_frames - g_pen.at < n; }
int assist_st_focus(int *x0, int *y0, int *x1, int *y1, int *dx) {
    if (!g_nav || !g_focus_ok || pen_lately(16)) return 0;
    if (g_nchoice && g_pen.answered && g_frames >= g_pen.answered && g_frames - g_pen.answered < 90) return 0;
    Rect r = fs_ring(g_focus_rect);
    *x0 = r.x0;
    *y0 = r.y0;
    *x1 = r.x1;
    *y1 = r.y1;
    *dx = target_dx(g_focus_rect);
    return 1;
}
void st_ui_prepare(int mode, int ui) {
    if (g_nchoice) { /* answers: just them (B picks the last, as in Phantom Hourglass) */
        g_ntg = g_nchoice;
        memcpy(g_tg, g_choice, sizeof(Rect) * (size_t)g_nchoice);
    } else {
        find_targets();
        int on = name_screen();
        if (on && !g_name_on) {
            g_caps = g_shift = 0;
            g_typen = 0;
            g_focus = -1;
        }
        g_name_on = on;
        g_name_steady = on ? g_name_steady + 1 : 0;
        if (on) { /* the keys, in reading order with the rest */
            name_targets();
            for (int i = 1; i < g_ntg; i++)
                for (int j = i; j > 0; j--) {
                    Rect a = g_tg[j - 1], b = g_tg[j];
                    int ay = (a.y0 + a.y1) / 2, by = (b.y0 + b.y1) / 2;
                    if (ay > by + 6 || (abs(ay - by) <= 6 && a.x0 > b.x0)) {
                        g_tg[j - 1] = b;
                        g_tg[j] = a;
                    } else
                        break;
                }
        } else
            g_typen = 0;
    }
    g_frames_nav++;
    /* The focus follows the thing, not its place in the list: buttons animate, flash and
         * are briefly missing (a pressed GO! is redrawn), so a focused button that vanishes is
         * remembered for a moment. A new screen (another UI, answers coming or going) starts on
         * its first button; a pop-up that appears over a settled screen (the rail map's GO! /
         * CANCEL) takes the focus. */
    {
        static Rect last[MAX_TG];
        static int nlast, lost, lui = -99, lmode = -1, lch = -1, popped = -1000;
        int same = -1, newbtn = -1;
        for (int i = 0; i < g_ntg; i++) {
            if (g_focus_ok && abs(g_tg[i].x0 - g_focus_rect.x0) <= 4 && abs(g_tg[i].y0 - g_focus_rect.y0) <= 4 &&
                abs(g_tg[i].x1 - g_focus_rect.x1) <= 6)
                same = i;
            int seen = 0;
            for (int j = 0; j < nlast && !seen; j++)
                seen = abs(g_tg[i].x0 - last[j].x0) <= 4 && abs(g_tg[i].y0 - last[j].y0) <= 4 && abs(g_tg[i].x1 - last[j].x1) <= 4;
            int back = g_tg[i].x0 <= 8 && g_tg[i].y1 >= 176 && g_tg[i].x1 <= 48; /* (the back arrow sliding in is no pop-up) */
            if (!seen && !back && newbtn < 0 && nlast && g_frames_nav > 20 && ui == 3 && g_tg[i].x1 - g_tg[i].x0 >= 40 &&
                g_tg[i].x1 - g_tg[i].x0 <= 120 && g_tg[i].y1 - g_tg[i].y0 >= 20 && g_tg[i].y1 - g_tg[i].y0 <= 48)
                newbtn = i; /* (a button: the place's name above them is no button) */
        }
        /* (or most of the buttons replaced, for a few frames running: the file screens keep one UI) */
        static Rect settled[MAX_TG];
        static int nsettled, changed;
        int fresh = 0;
        for (int i = 0; i < g_ntg; i++) {
            int seen = 0;
            for (int j = 0; j < nsettled && !seen; j++)
                seen = abs(g_tg[i].x0 - settled[j].x0) <= 4 && abs(g_tg[i].y0 - settled[j].y0) <= 4;
            fresh += !seen;
        }
        changed = g_ntg >= 2 && fresh * 2 > g_ntg ? changed + 1 : 0;
        int newscreen = g_frames_nav <= 1 || !g_focus_ok || ui != lui || mode != lmode || g_nchoice != lch || changed >= 6;
        if (newscreen || !nsettled) {
            nsettled = g_ntg;
            memcpy(settled, g_tg, sizeof(Rect) * (size_t)g_ntg);
            changed = 0;
        }
        lui = ui;
        lmode = mode;
        lch = g_nchoice;
        if (newscreen) {
            g_focus = g_ntg ? 0 : -1;
            /* (a file screen's own file row at the top, with buttons under it: tapping it goes back) */
            if (mode == GS_FILESELECT && !g_nchoice && g_ntg > 1 && g_tg[0].x1 - g_tg[0].x0 >= 180 && g_tg[0].y0 < 40 &&
                g_tg[1].y0 > g_tg[0].y0 + 20 && g_tg[1].x1 - g_tg[1].x0 < 200)
                g_focus = 1;
            if (mode == GS_ADVENTURE &&
                ui == 6) { /* the menu bar: start on its first item (if any), else leftmost bottom button (Save) */
                int best_item = -1, best_btn = -1, bk = st_back_target();
                for (int i = 0; i < g_ntg; i++) {
                    if (i == bk) continue;
                    if (g_tg[i].y0 < 150 && g_tg[i].y1 - g_tg[i].y0 <= 40 && g_tg[i].x1 - g_tg[i].x0 <= 44) {
                        if (best_item < 0 || g_tg[i].x0 < g_tg[best_item].x0) best_item = i;
                    } else if (g_tg[i].y0 >= 150) {
                        if (best_btn < 0 || g_tg[i].x0 < g_tg[best_btn].x0) best_btn = i;
                    }
                }
                if (best_item >= 0)
                    g_focus = best_item;
                else if (best_btn >= 0)
                    g_focus = best_btn;
            }
            if (mode == GS_ADVENTURE && ui == 16) { /* the shop with a ware chosen (Buy beside Quit): start on Buy */
                int nb = 0, right = -1;
                for (int i = 0; i < g_ntg; i++)
                    if (g_tg[i].y0 >= 140 && g_tg[i].x1 - g_tg[i].x0 >= 40) {
                        nb++;
                        if (right < 0 || g_tg[i].x0 > g_tg[right].x0) right = i;
                    }
                if (nb == 2) g_focus = right;
            }
            if (mode == GS_ADVENTURE &&
                (ui == 13 || ui == 14 || ui == 19)) { /* the train screens: Buy, the list's first row, or the first kind of car */
                if (g_train_first >= 0)
                    g_focus = g_train_first;
                else
                    for (int i = 0; i < g_ntg; i++)
                        if (g_tg[i].y0 >= 44 && g_tg[i].x1 < 224) {
                            g_focus = i;
                            break;
                        }
            }
            if (mode == GS_ADVENTURE && ui == 5) /* a list (letters, ...): start on its first row, not the scroll arrow */
                for (int i = 0; i < g_ntg; i++)
                    if (g_tg[i].x1 - g_tg[i].x0 >= 150 && g_tg[i].y1 - g_tg[i].y0 <= 40) {
                        g_focus = i;
                        break;
                    }
            if (mode == GS_ADVENTURE && ui == 5 && g_sheet_pal >= 0) /* a letter: start on its page arrow (beside the page) */
                for (int i = 0; i < g_ntg; i++) {
                    int cy = (g_tg[i].y0 + g_tg[i].y1) / 2;
                    if (cy > 50 && cy < 130 && (g_tg[i].x0 >= 200 || g_tg[i].x1 <= 56)) {
                        g_focus = i;
                        break;
                    }
                }
            if (pen_lately(40) && ui == g_pen.ui && mode == g_pen.mode)
                for (int i = 0; i < g_ntg; i++)
                    if (g_pen.x >= g_tg[i].x0 && g_pen.x < g_tg[i].x1 && g_pen.y >= g_tg[i].y0 && g_pen.y < g_tg[i].y1) g_focus = i;
            lost = 0;
        } else if (newbtn >= 0 && (g_frames_nav - popped >
                                       40 || /* (once per pop-up; its buttons come in a frame apart: the first in reading order) */
                                   (g_focus_ok && abs(g_tg[newbtn].y0 - g_focus_rect.y0) <= 8 && g_tg[newbtn].x0 < g_focus_rect.x0))) {
            g_focus = newbtn;
            lost = 0;
            popped = g_frames_nav;
        } else if (same >= 0) {
            g_focus = same;
            lost = 0;
        } else if (g_focus_ok && ++lost < 6)
            g_focus = -2; /* (remembered briefly: g_focus_rect) */
        else {
            g_focus = g_ntg ? 0 : -1;
            lost = 0;
        }
        if (g_ntg) {
            nlast = g_ntg;
            memcpy(last, g_tg, sizeof(Rect) * (size_t)g_ntg);
        }
    }
    if (g_focus >= g_ntg) g_focus = -1;
}
void st_ui_keys(AssistInput *in, AssistInput *prev, u16 dn, u16 *keys, u16 *ext, int mode, int ui) {
    if (g_name_on && g_nscript == 0) { /* the keyboard: typed letters, B deletes, Start is OK */
        if (g_typen && g_name_steady >= 30) {
            char c = g_typeq[0];
            memmove(g_typeq, g_typeq + 1, (size_t)--g_typen);
            st_script_clear();
            name_type(c);
        } else if (in->roll && !prev->roll) {
            st_script_clear();
            name_type('\b');
            in->roll = 0;
        } else if (dn & 8) {
            st_script_clear();
            name_type('\n');
            *keys |= 8;
        }
    }
    if (in->roll && !prev->roll && g_nscript == 0 && g_nchoice) {
        const Rect *t = &g_tg[g_nchoice - 1];
        st_ui_answered();
        st_tap((t->x0 + t->x1) * 0.5f, (t->y0 + t->y1) * 0.5f);
    } else if (in->roll && !prev->roll && g_nscript == 0) {
        int b = st_back_target();
        if (b >= 0)
            st_tap((g_tg[b].x0 + g_tg[b].x1) * 0.5f, (g_tg[b].y0 + g_tg[b].y1) * 0.5f);
        else if (mode == GS_ADVENTURE && ui == 6)
            *ext &= (u16)~2u; /* (the menu bar: the DS's Y folds it, as it opened it; B would open the map) */
        else
            *keys &= (u16)~2u; /* no arrow: the DS's B */
    }
    /* the menu bar: Menu folds it away again, as it opened it (a PC menu key toggles) */
    else if (in->menu && !prev->menu && g_nscript == 0 && mode == GS_ADVENTURE && ui == 6) {
        int b = st_back_target();
        if (b >= 0)
            st_tap((g_tg[b].x0 + g_tg[b].x1) * 0.5f, (g_tg[b].y0 + g_tg[b].y1) * 0.5f);
        else
            *ext &= (u16)~2u;
    }
    if (g_focus >= 0) {
        g_focus_rect = g_tg[g_focus];
        g_focus_ok = 1;
    } else if (g_focus == -1)
        g_focus_ok = 0;
    /* nothing to choose (a message waiting for a press: "File created.", a warning): the DS's A / B */
    if (!g_ntg && !g_name_on && !g_msg_box) {
        if (in->action) *keys &= (u16)~1u;
        if (in->roll) *keys &= (u16)~2u;
    }
}

void st_ui_choices(int mode, int ui, const int *touch) {
    /* (not on the rail map: no answers are asked there, and a station's 8x8 marker with the flags of its row of
     * stations beside it once passed for an answer's tail and bubble, hiding GO! / CANCEL after a route to
     * Rabbitland Rescue; nor on the rail map seen from the menu bar, UI 8: three places there passed for an answer, so
     * the ring held that one box and roll "picked" it, opening a place's map, and roll there came back: no way out) */
    if ((mode == GS_ADVENTURE && !gs_ui_changing() && ui != 3 && ui != 8) || mode == GS_FILESELECT)
        st_find_choices();
    else
        g_nchoice = 0;
    { /* (with 3D on both screens the game's two 2D engines trade screens every frame, and the touch screen's sprites are
         * read from the other engine on every second one: Tower of Spirits' lobby, "Do you want to go back to the
         * entrance?" lost its answers every other frame, so the focus came and went and the ring was drawn in the wrong
         * place. Answers just seen are kept through such a frame, as item 42's banner test does) */
        static Rect keep[4];
        static int nkeep;
        static u64 kept_at;
        if (g_nchoice) {
            memcpy(keep, g_choice, sizeof keep);
            nkeep = g_nchoice;
            kept_at = g_frames;
        } else if (nkeep && g_frames - kept_at <= 2 && mode == GS_ADVENTURE && !gs_ui_changing() && ui != 3 && ui != 8 && !*touch && answer_drawn(&keep[0])) {
            memcpy(g_choice, keep, sizeof keep);
            g_nchoice = nkeep;
        } else
            nkeep = 0;
    }
    if (!g_nchoice) g_pen.answered = 0;
}

void st_ui_move(int dx, int dy) {
    g_focus = g_focus >= 0 ? st_step_focus(g_focus, dx, dy)
                           : (g_focus == -2 && g_focus_ok ? st_step_focus_rect(g_focus_rect, -1, dx, dy) : 0);
}

void st_ui_key_pressed(int x, int y) {
    const NameKey *k = st_name_key_at(x, y);
    if (k && k->c == NK_CAPS)
        g_caps ^= 1;
    else if (k && k->c == NK_SHIFT && g_nscript == 0)
        g_shift ^= 1;
}

void st_ui_reset(void) {
    g_focus = -1;
    g_focus_ok = g_ntg = g_nav = g_msg_box = g_nchoice = g_typen = 0;
    g_sheet_pal = -1;
}
