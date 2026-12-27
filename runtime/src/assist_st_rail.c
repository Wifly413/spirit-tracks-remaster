#include "assist_st_internal.h"

Rect g_junc[MAX_JUNC];
int g_njunc; /* (the rail map's forks: waypoint targets) */
static float fx;
static int foff;
int g_flute_on;
static int g_fl_sel = 2, g_fl_blow; /* the Spirit Flute's pen */
/* The flute's pipes (measured from the upper screen's sprites, engine A: six 64x64 sprites of tile 0, palettes 2-7 left to
 * right, 37 px apart; the mouthpiece's line is three sprites of tiles 64 / 68 / 72 at x 124, in the palette of the pipe it
 * stands on). With the pen up the row rests with the line on the third pipe's right edge. With it down the row follows
 * the pen: the fourth pipe (orange) sits at the pen's x, easing there, so pipe k's middle is at pen x + 37 (k - 3), and
 * the pipe nearest the line is the one played. So pipe k is under the line with the pen at 239 - 37 k. (The pen used to
 * go to 202 - 37 k, which left the line on a pipe's edge, where the note could slip to its neighbour: playtest) */
int K_FL_X0 = 239; /* (PH_FLX0 for tests) */
/* the pipe the line stands on (0-5), and how far the line is from that pipe's middle; -1 if the flute's row isn't up.
 * *mid3: where pipe 3's middle is (from any pipe on the screen) */
static int flute_on_pipe(int *off, int *mid3) {
    int sel = -1, mid[6] = {-999, -999, -999, -999, -999, -999};
    for (int i = 0; i < 128; i++) {
        const u8 *o = &g_oam[i * 8]; /* (engine A: the upper screen here) */
        if (obj_hidden(o)) continue;
        int tile = obj_tile(o), pal = o[5] >> 4, x = obj_x(o);

        if (tile == 64 && x >= 116 && x <= 132) sel = pal - 2;
        if (tile == 0 && (o[1] >> 6) == 0 && (o[3] >> 6) == 3 && pal >= 2 && pal <= 7) mid[pal - 2] = x + 32;
    }
    for (int k = 0; k < 6; k++)
        if (mid[k] != -999) {
            *mid3 = mid[k] + 37 * (3 - k);
            if (k == 3) break;
        }
    if (sel < 0 || sel > 5 || mid[sel] == -999) return -1;
    *off = 128 - mid[sel];
    return sel;
}
int assist_st_flute(int *sel, int *blowing) {
    if (!g_flute_on) return 0;
    *sel = g_fl_sel;
    *blowing = g_fl_blow;
    return 1;
}
/* ------------------------------------------------------------- the rail map
 * On the DS a route is drawn with the stylus from the train along the tracks; the game then
 * names the destination and offers GO! / CANCEL. Here the stations are focus targets, and
 * Action on one draws the route itself: the shortest way along the tracks from the train,
 * found on the map's own track layer (BG1: the lines alone, no icons over them), dragged in
 * as a stroke from the train. The train is the little Link icon (a 16x16 sprite, tile 51). */
#include <float.h>
int st_rail_train(float *x, float *y) {
    int e = st_touch_engine();
    for (int i = 0; i < 128; i++) {
        const u8 *o = &g_oam[(e ? 0x400 : 0) + i * 8];
        u16 a0 = (u16)(o[0] | o[1] << 8), a1 = (u16)(o[2] | o[3] << 8), a2 = (u16)(o[4] | o[5] << 8);
        if (obj_hidden(o) || (a0 >> 14) != 0 || (a1 >> 14) != 1 || (a2 & 0x3FF) != 51) continue;
        int sx = obj_x(o), sy = obj_y(o);
        *x = sx + 8.0f;
        *y = sy + 8.0f;
        return 1;
    }
    /* Not at tile 51: found by its picture (2026-12-21, playtest: after the Collection a station sometimes couldn't be
     * chosen; a train icon loaded at another place in sprite memory would do that). Any 16x16 square sprite whose
     * drawn shape is the icon's (the colours too, or the shape alone). Logged once a session if even that fails. */
    {
        int gpu2d_obj_image(int e, int i, u32 *out, int maxw, int maxh, int *pw, int *ph);
        static u32 img[64 * 64];
        /* Prefer any exact match over the first silhouette. */
        const u8 *fallback = NULL;
        for (int i = 0; i < 128; i++) {
            const u8 *o = &g_oam[(e ? 0x400 : 0) + i * 8];
            u16 a0 = (u16)(o[0] | o[1] << 8), a1 = (u16)(o[2] | o[3] << 8);
            if (obj_hidden(o) || (a0 >> 14) != 0 || (a1 >> 14) != 1) continue;
            int w, h;
            if (!gpu2d_obj_image(e, i, img, 64, 64, &w, &h)) continue;
            u64 hc = 1469598103934665603ull, hs = 1469598103934665603ull;
            for (int k = 0; k < w * h; k++) {
                u32 c = img[k] >> 24 ? img[k] : 0;
                hc = (hc ^ c) * 1099511628211ull;
                hs = (hs ^ (u32)(c != 0)) * 1099511628211ull;
            }
            if (!fallback && hs == 0x57ce0b05f3930c28ull) fallback = o;
            if (hc != 0x8d3b284baf066673ull) continue;
            int sx = obj_x(o), sy = obj_y(o);
            *x = sx + 8.0f;
            *y = sy + 8.0f;
            return 1;
        }
        if (fallback) {
            *x = obj_x(fallback) + 8.0f;
            *y = obj_y(fallback) + 8.0f;
            return 1;
        }
    }
    {
        static int said;
        if (!said) {
            said = 1;
            fprintf(stderr, "[train-input] f%llu: the rail map's train icon wasn't found (a station is tapped instead of routed)\n",
                    (unsigned long long)g_frames);
        }
    }
    return 0;
}
static float g_rd[192 * 256];
static int g_rprev[192 * 256], g_heap[192 * 256 * 4], g_nheap;
static float hk(int i) {
    return g_rd[i];
}
static void hpush(int v) {
    int i = g_nheap++;
    g_heap[i] = v;
    while (i > 0) {
        int p = (i - 1) / 2;
        if (hk(g_heap[p]) <= hk(g_heap[i])) break;
        int t = g_heap[p];
        g_heap[p] = g_heap[i];
        g_heap[i] = t;
        i = p;
    }
}
static int hpop(void) {
    int r = g_heap[0];
    g_heap[0] = g_heap[--g_nheap];
    for (int i = 0;;) {
        int l = 2 * i + 1, rr = l + 1, m = i;
        if (l < g_nheap && hk(g_heap[l]) < hk(g_heap[m])) m = l;
        if (rr < g_nheap && hk(g_heap[rr]) < hk(g_heap[m])) m = rr;
        if (m == i) break;
        int t = g_heap[m];
        g_heap[m] = g_heap[i];
        g_heap[i] = t;
        i = m;
    }
    return r;
}
/* one leg of a route: the cheapest way along the track layer from (fx, fy) to (tx, ty), appended to path (start
 * first); off the lines costs a lot: the way crosses an icon's gap, never cuts across country */
static u8 g_ron[192 * 256];
static int rail_leg(float fx, float fy, float tx, float ty, int *path, int np, int cap) {
    int s = (int)fy * 256 + (int)fx, t = (int)ty * 256 + (int)tx;
    for (int i = 0; i < 192 * 256; i++)
        g_rd[i] = FLT_MAX; /* Only reached vertices have valid predecessors. */
    g_rprev[s] = g_rprev[t] = -1;
    g_nheap = 0;
    g_rd[s] = 0;
    hpush(s);
    while (g_nheap) {
        int c = hpop();
        if (c == t) break;
        int cx = c & 255, cy = c >> 8;
        for (int d = 0; d < 8; d++) {
            static const int ddx[8] = {1, -1, 0, 0, 1, 1, -1, -1}, ddy[8] = {0, 0, 1, -1, 1, -1, 1, -1};
            int nx = cx + ddx[d], ny = cy + ddy[d];
            if (nx < 0 || nx > 255 || ny < 0 || ny > 191) continue;
            int n = ny * 256 + nx;
            float w = (g_ron[n] ? 1.0f : 25.0f) * (d >= 4 ? 1.414f : 1.0f), nd = g_rd[c] + w;
            if (nd < g_rd[n] && g_nheap < (int)(sizeof g_heap / sizeof g_heap[0]) - 1) {
                g_rd[n] = nd;
                g_rprev[n] = c;
                hpush(n);
            }
        }
    }
    if (s != t && g_rprev[t] < 0) return -1;
    int n0 = np;
    for (int c = t; c >= 0 && np < cap; c = g_rprev[c])
        path[np++] = c;
    for (int i = n0, j = np - 1; i < j; i++, j--) {
        int x = path[i];
        path[i] = path[j];
        path[j] = x;
    }
    return np;
}
/* Junction waypoints (build 23: waypoints, for routes that must go a particular way): the points the
 * route must pass, in the order chosen (junctions by Action, stations by Spin), shown numbered on the map */
#define MAX_VIA 8
static float g_via[MAX_VIA][2];
int g_nvia, g_via_last = -1; /* (last route: how many waypoints it went through) */
void st_via_toggle(float x, float y) {
    for (int i = 0; i < g_nvia; i++)
        if (fabsf(g_via[i][0] - x) < 4 && fabsf(g_via[i][1] - y) < 4) { /* again: off the list */
            for (int j = i + 1; j < g_nvia; j++) {
                g_via[j - 1][0] = g_via[j][0];
                g_via[j - 1][1] = g_via[j][1];
            }
            g_nvia--;
            return;
        }
    if (g_nvia < MAX_VIA) {
        g_via[g_nvia][0] = x;
        g_via[g_nvia][1] = y;
        g_nvia++;
    }
}
int assist_st_rail_vias(float (*xy)[2], int max) { /* (single.c draws them and the legend; -1: not the rail map by buttons) */
    if (gs_mode() != GS_ADVENTURE || gs_ui_mode() != 3 || gs_ui_changing()) return -1;
    if (!g_njunc && !g_nvia) return -1; /* (GO! / CANCEL up, or no map yet) */
    int n = g_nvia < max ? g_nvia : max;
    for (int i = 0; i < n; i++) {
        xy[i][0] = g_via[i][0];
        xy[i][1] = g_via[i][1];
    }
    return n;
}
int st_rail_route(float fx, float fy, float tx, float ty) {
    const u32 *trk = single_bg_layer(1);
    if (!trk) return 0;
    for (int i = 0; i < 192 * 256; i++)
        g_ron[i] = (trk[i] >> 24) != 0;
    static int path[192 * 256];
    int np = 0;
    float px = fx, py = fy;
    for (int v = 0; v <= g_nvia; v++) { /* train -> each waypoint in turn -> the station: one stroke */
        float qx = v < g_nvia ? g_via[v][0] : tx, qy = v < g_nvia ? g_via[v][1] : ty;
        int r = rail_leg(px, py, qx, qy, path, np, 192 * 256);
        if (r < 0) return 0;
        np = r;
        px = qx;
        py = qy;
    }
    g_via_last = g_nvia;
    if (np < 1) return 0;
    st_script_clear();
    st_push(1, fx, fy, 4); /* on the train */
    int steps = (np + 2) / 3, cap = 120 + 60 * g_nvia;
    if (steps > cap) steps = cap; /* (about 3 px a frame: a quick, steady stroke) */
    for (int k = 0; k < steps; k++) {
        int c = path[(int)((long)k * (np - 1) / (steps > 1 ? steps - 1 : 1))];
        st_push(1, c & 255, c >> 8, 1);
    }
    st_push(1, tx, ty, 4);
    st_push(0, tx, ty, 3);
    g_nvia = 0;
    return 1;
}
/* the track's forks: where a ring round a track pixel crosses three or more separate runs of track (computed once per
 * picture of the map; a fork near a station is the station's) */
void st_rail_junctions(void) {
    g_njunc = 0;
    const u32 *trk = single_bg_layer(1);
    if (!trk) return;
    static const int RR = 7;
    int ring[64][2], nr = 0;
    for (int k = 0; k < 56; k++) {
        float a = k * 6.2831853f / 56;
        ring[nr][0] = (int)lrintf(cosf(a) * RR);
        ring[nr][1] = (int)lrintf(sinf(a) * RR);
        nr++;
    }
    float cx[256], cy[256];
    int cn[256], nc = 0;
    for (int y = RR + 1; y < 192 - RR - 1; y += 2)
        for (int x = RR + 1; x < 256 - RR - 1; x += 2) {
            if (!(trk[y * 256 + x] >> 24)) continue;
            int runs = 0, prev = (trk[(y + ring[nr - 1][1]) * 256 + x + ring[nr - 1][0]] >> 24) != 0, first = -1;
            for (int k = 0; k < nr; k++) {
                int on = (trk[(y + ring[k][1]) * 256 + x + ring[k][0]] >> 24) != 0;
                if (on && !prev) runs++;
                prev = on;
                (void)first;
            }
            if (runs < 3) continue;
            int j = 0;
            for (; j < nc; j++)
                if (fabsf(cx[j] / cn[j] - x) < 14 && fabsf(cy[j] / cn[j] - y) < 14) break;
            if (j == nc) {
                if (nc >= 256) continue;
                cx[nc] = cy[nc] = 0;
                cn[nc] = 0;
                nc++;
            }
            cx[j] += x;
            cy[j] += y;
            cn[j]++;
        }
    for (int j = 0; j < nc && g_njunc < MAX_JUNC; j++) {
        if (cn[j] < 3) continue;
        int x = (int)(cx[j] / cn[j]), y = (int)(cy[j] / cn[j]), near_ = 0, bd = 1 << 30, bx = x, by = y;
        for (int yy = y - 6; yy <= y + 6; yy++)
            for (int xx = x - 6; xx <= x + 6; xx++) /* (on the track itself) */
                if (xx >= 0 && xx < 256 && yy >= 0 && yy < 192 && (trk[yy * 256 + xx] >> 24) &&
                    (xx - x) * (xx - x) + (yy - y) * (yy - y) < bd) {
                    bd = (xx - x) * (xx - x) + (yy - y) * (yy - y);
                    bx = xx;
                    by = yy;
                }
        x = bx;
        y = by;
        for (int i = 0; i < g_ntg && !near_; i++)
            if (x >= g_tg[i].x0 - 6 && x <= g_tg[i].x1 + 6 && y >= g_tg[i].y0 - 6 && y <= g_tg[i].y1 + 6) near_ = 1;
        if (!near_) g_junc[g_njunc++] = (Rect){(s16)(x - 5), (s16)(y - 5), (s16)(x + 5), (s16)(y + 5)};
    }
}
int st_junc_at(const Rect *t) {
    for (int i = 0; i < g_njunc; i++)
        if (abs(t->x0 - g_junc[i].x0) <= 1 && abs(t->y0 - g_junc[i].y0) <= 1 && t->x1 - t->x0 <= 12) return i;
    return -1;
}

/* ------------------------------------------------------------- the train
 * Driving is all touch on the DS: a gear lever at the right edge (four notches, top to
 * bottom: fast, slow, stop, reverse), a whistle cord at the top right, the track switch
 * at the bottom when a fork is near, the Route button (bottom left), and a tap on the
 * view fires the cannon. Here: Up / Down shift one notch (the handle dragged as a finger
 * would), Left / Right set the switch, B pulls the whistle for as long as it is held,
 * Action taps ahead (the cannon), the right stick drags the view round. Measured on the
 * touch screen (DS pixels): the handle sprite (palette 8, x 200-215) sits at y 70 / 86 /
 * 103 / 122, the knob 16 px below; the cord hangs at x 237 from the top. */
static const int k_notch_y[4] = {70, 86, 103, 122};
/* The save's hand setting (title screen: a file, Start, Options, Hand Settings). The file screen copies it to
 * data_0204a110 +0 (0x0204a0f0 in Rev 0 and Rev 1; ov026, the train, reads it there): 1 = left hand. A left-handed
 * save mirrors the train's touch screen: the lever, the whistle cord and Menu on the left, Route on the right
 * (Phantom Tracks found it; measured here 2026-12-19: unmirrored, the lever and the cord did nothing, Route opened
 * the menu bar). The points below are the right-handed ones; MX mirrors them. */
int assist_st_left_handed(void) {
    return (rd32(ST_ADDR(0x0204a0f0u, 0x0204a0f0u, 0x0204a110u)) & 0xFF) == 1;
}
static int g_lh;
static float MX(float x) {
    return g_lh ? 255.0f - x : x;
}
int st_train_notch(void) {
    int e = st_touch_engine();
    for (int i = 0; i < 128; i++) {
        const u8 *o = &g_oam[(e ? 0x400 : 0) + i * 8];
        int x = obj_raw_x(o), y = o[0];
        /* (left-handed, the gear box is on the left and the handle's left edge at x 16 / 16 / 16 / 33 for the four notches:
         * not a mirror of the right-handed 211 / 210 / 209 / 209 in reverse, so the mirrored test lost the handle there
         * and every push was ignored. Playtest 2026-12-21 18:57, left-handed: "In the video I try pushing up on the stick
         * numerous times with no success. I also tried using the D pad". The handle is the first palette-8 sprite in the
         * gear box's columns either way) */
        int in_box = g_lh ? x <= 56 : x >= 200 && x <= 215;
        if (obj_hidden(o) || (o[5] >> 4) != 8 || !in_box || y >= 192) continue;
        int best = 0;
        for (int k = 1; k < 4; k++)
            if (abs(y - k_notch_y[k]) < abs(y - k_notch_y[best])) best = k;
        return best;
    }
    return -1;
}
static int train_switch_up(void) { /* the track switch's two arrows (palette 12, bottom centre) */
    int e = st_touch_engine(), n = 0;
    for (int i = 0; i < 128; i++) {
        const u8 *o = &g_oam[(e ? 0x400 : 0) + i * 8];
        int x = obj_raw_x(o), y = o[0];
        if (obj_hidden(o) || (o[5] >> 4) != 12 || x < 70 || x > 180 || y < 160 || y >= 192) continue;
        n++;
    }
    return n >= 4;
}
/* the rail switch's handle (palette 10, above the arrows): its centre in DS pixels; 0 if not shown.
 * The game's own lesson (train_extra 11 / 35): "Slide the handle left or right to switch it". */
static int train_handle(int *hx, int *hy) {
    int e = st_touch_engine(), x0 = 999, x1 = -1, y0 = 999, y1 = -1;

    for (int i = 0; i < 128; i++) {
        const u8 *o = &g_oam[(e ? 0x400 : 0) + i * 8];
        int x = obj_raw_x(o), y = o[0], sh = o[1] >> 6, sz = o[3] >> 6;
        if (obj_hidden(o) || (o[5] >> 4) != 10 || sh > 2 || x < 60 || x > 200 || y < 120 || y >= 192) continue;
        if (x < x0) x0 = x;
        if (y < y0) y0 = y;
        if (x + obj_width(sh, sz) > x1) x1 = x + obj_width(sh, sz);
        if (y + obj_height(sh, sz) > y1) y1 = y + obj_height(sh, sz);
    }
    if (x1 < 0) return 0;
    *hx = (x0 + x1) / 2;
    *hy = (y0 + (y1 > 191 ? 191 : y1)) / 2 + 8;
    return 1;
}
StTrain g_tr;
/* THE CROSSHAIR (Spirit Tracks' train on a controller; asked for 2026-12-22, from a branch's test videos: "left stick to
 * control the pointer and right stick for the camera. Then we can use the dpad for other controls such as the engine box
 * and switching tracks"; he chose a crosshair with light assist and today's buttons). With a controller's prompts the left
 * stick moves a crosshair over the view and Action fires where it is; the D-pad works the gear lever and the track
 * switch. Over a creature the crosshair slows and is drawn onto it (and follows it while the stick rests), and the shot
 * then goes to the creature's own spot (the low spot that hits: train_target). Keyboard and mouse play as before. */
StCrosshair g_xh; /* (at: the last frame it was moved, fired or on a creature) */
u64 g_riding_at;  /* (the last frame the train was ridden: the crosshair is drawn only then) */
int st_riding_now(void) {
    return g_riding_at && g_frames - g_riding_at <= 2;
}
#define XH_R 18.0f /* (DS px: how near the crosshair a creature's body must be to count as under it) */
/* Is (x, y) on one of the touch screen's own sprites (the gear lever, whistle cord, Route, Menu, the track
 * switch, ...), within m px? A tap there presses that button, not the creature drawn behind it: a cannon shot
 * at a boar behind the Route button opened the rail map (2026-12-14, PH lesson 34). On the DS a player taps a
 * part of the creature that shows; the port does the same (train_target). */
int st_touch_sprite_at(float x, float y, int m) {

    int e = st_touch_engine();
    for (int i = 0; i < 128; i++) {
        const u8 *o = &g_oam[(e ? 0x400 : 0) + i * 8];
        int mode = o[1] & 3, sh = o[1] >> 6, sz = o[3] >> 6;
        if (mode == 2 || sh > 2 || ((o[1] >> 2) & 3) == 2) continue; /* (hidden; an OBJ window is no button) */
        int w = obj_width(sh, sz), h = obj_height(sh, sz);
        if (mode == 3) {
            w *= 2;
            h *= 2;
        }
        int sx = obj_x(o), sy = obj_y(o);

        if (x >= sx - m && x < sx + w + m && y >= sy - m && y < sy + h + m) return 1;
    }
    return 0;
}
float K_NET_LEAD =
    32; /* (frames ahead of a hopping rabbit the net is thrown; measured on a Forest Realm rabbit: 30-40 caught it on the move, 0-22 only when it stopped, 55 never) */
void assist_st_net_lead(float f) {
    K_NET_LEAD = f;
}
/* What the cannon (or the rabbit net) is for: on the DS a tap on an enemy fires the cannon at it, and a tap on
 * a rabbit throws the net. Here Action fires at the creature nearest the middle of the view (so turning the
 * view with the right stick is aiming), with a marker over it; nothing in view: straight ahead, as before.
 * Creatures: actors whose profile (+0x90) has kind 2 at +0x16 (boars WDBA / WDRD, birds TBRD, bandits, ...;
 * signals, crossings and scenery are kind 8), except the Spirit Train itself (TRSP) and SPID (never seen, never
 * moves); rabbits (RB1T) always, and first; within 36 units of the camera. Measured on a Forest Realm ride: the cannon's ball (CNBL) flies to the tapped spot. */
static const float TR_NEAR = 6.0f; /* (px of the view a unit of distance counts as) */
static int cannonball_out(void) {  /* a cannonball (CNBL) still flying: the cannon won't fire again until it's gone */
    u32 m = rd32(0x027E0CE4u);
    if (!in_ram(m)) return 0;
    u32 t = rd32(m), e = rd32(m + 4);
    if (!in_ram(t) || e < t || e - t > 4 * 1024) return 0;
    for (u32 q = t; q < e; q += 4) {
        u32 a = rd32(q), pr;
        if (!in_ram(a) || (rd32(a + 0x58) & 1) == 0 || !in_ram(pr = rd32(a + 0x90))) continue;
        if (rd32(pr + 0x20) == FCC('C', 'N', 'B', 'L')) return 1;
    }
    return 0;
}
int st_train_target(void) {
    u32 m = rd32(0x027E0CE4u);
    g_tr.has_tgt = 0;
    if (!in_ram(m)) return 0;
    u32 t = rd32(m), e = rd32(m + 4);
    if (!in_ram(t) || e < t || e - t > 4 * 1024) return 0;
    /* the reach is measured from the camera, which rides just behind the train (the Spirit Train's own actor,
     * TRSP, keeps a fixed spot near the origin: not where the train is) */
    float best = 1e9f, c[12], pj[16];
    if (!st_camera(c, pj)) return 0;
    float hx = -(c[9] * c[0] + c[10] * c[1] + c[11] * c[2]), hz = -(c[9] * c[6] + c[10] * c[7] + c[11] * c[8]);
    for (u32 q = t; q < e; q += 4) {
        u32 a = rd32(q);
        if (!in_ram(a)) continue;
        u32 fl = rd32(a + 0x58), pr = rd32(a + 0x90);
        if ((fl & 3) != 3 || !in_ram(pr)) continue;
        u32 fc = rd32(pr + 0x20);
        int rabbit = fc == FCC('R', 'B', '1', 'T'); /* (a rabbit; RBRT is the realm's rabbit manager, never seen) */
        if (!rabbit && (rd8(pr + 0x16) != 2 || fc == FCC('T', 'R', 'S', 'P') || fc == FCC('S', 'P', 'I', 'D')))
            continue; /* (SPID: unseen, never moves) */
        /* (the Goron Target Range's balloons, PCTG: type 2 (+0x6C) is a Goron's face, which costs points: never aimed at) */
        if (fc == FCC('P', 'C', 'T', 'G') && (rd32(a + 0x6C) & 0xFFFF) == 2) continue;
        /* (its signs, STTG, the same: type 2 is a Goron's face, -30 points; nightly 2 found 10 of a run's 15 penalties
         * there, each after shots at a type-2 sign; types 0 and 1 are the targets) */
        if (fc == FCC('S', 'T', 'T', 'G') && (rd32(a + 0x6C) & 0xFFFF) == 2) continue;
        /* (its standing boards, SPTG, turn round: +0x68 is the turn, 0 showing the target, 0x8000 a Goron's face; aimed at
         * only while the target side is the one turned to the train) */
        if (fc == FCC('S', 'P', 'T', 'G')) {
            s16 tn = (s16)rd16(a + 0x68);
            if (tn > 0x3000 || tn < -0x3000) continue;
        }
        {
            static char skip[64];
            static int enabled = -1;
            if (enabled < 0) {
                const char *sk = getenv("PH_TRSKIP");
                enabled = sk != NULL;
                if (sk) snprintf(skip, sizeof skip, "%s", sk);
            }
            if (enabled) {
                char f4[5] = {(char)(fc >> 24), (char)(fc >> 16), (char)(fc >> 8), (char)fc, 0};
                if (strstr(skip, f4)) continue;
            }
        }
        float x = q12(rd32(a + 4)), y = q12(rd32(a + 8)), z = q12(rd32(a + 12)), sx, sy;
        if (y < -1000 || (x - hx) * (x - hx) + (z - hz) * (z - hz) > 36.0f * 36.0f) continue; /* (in the cannon's reach) */
        /* (the spot tapped: a creature 0.1 above its feet, as PH's sea cannon taps; if a DS button is drawn there, the
         * first other part of its body that is clear of every button; none: it can't be shot from here. The ball flies
         * to where the tap's line meets the ground, so a tap on the body (0.6 up, as before) sent it over the boars:
         * the Forest Realm ride, 7,000 frames, ended with 12 of 32 train quarter-hearts that way and 32 of 32 this way.
         * The Target Range's signs, boards and balloons stand up off their spot and keep 0.6: 1,100 points there
         * against 980) */
        static const float k_low[5] = {0.1f, 0.3f, 0.05f, 0.6f, 1.0f}, k_body[5] = {0.6f, 0.3f, 1.0f, 0.05f, 1.4f};
        int range = fc == FCC('S', 'T', 'T', 'G') || fc == FCC('S', 'P', 'T', 'G') || fc == FCC('P', 'C', 'T', 'G');
        const float *k_up = rabbit || range ? k_body : k_low;
        int ok = 0;
        for (int k = 0; k < 5 && !ok; k++) {
            if (!st_project(x, y + k_up[k], z, &sx, &sy)) continue;
            if (sx < 6 || sx > 250 || sy < 6 || sy > 186) continue;
            ok = !st_touch_sprite_at(sx, sy, 3);
        }
        if (!ok) continue;
        /* (nearest the middle of the view, and near the train: the ones attacking come first, as PH's sea cannon
         * does. Playtest 2026-12-21: "Canon aiming is a bit rough. Phantom Hourglass had a bit more consistency with
         * hitting hostile targets"; the middle alone chose a boar far up the line over one charging alongside) */
        float mx, my, bx = sx, by = sy; /* (the marker stays over its body; the crosshair rests on its middle) */
        float mtop = st_project(x, y + 0.6f, z, &mx, &my) && my < sy ? my : sy;
        if (st_project(x, y + (rabbit ? 0.2f : 0.45f), z, &mx, &my)) {
            bx = mx;
            by = my;
        }
        float d;
        if (g_xh.on) { /* (the crosshair: the creature whose body is nearest it, within reach) */
            float ex = bx - g_xh.x, ey = by - g_xh.y, ey2 = sy - g_xh.y;
            d = ex * ex + (ey * ey < ey2 * ey2 ? ey * ey : ey2 * ey2);
            if (d > XH_R * XH_R) continue;
            if (a == g_tr.tgt) d -= 40;
        } else {
            float dd = sqrtf((x - hx) * (x - hx) + (z - hz) * (z - hz)) * TR_NEAR;
            d = (sx - 128) * (sx - 128) + (sy - 80) * (sy - 80) + dd * dd - (rabbit ? 1e6f : 0);
            if (a == g_tr.tgt) d -= 900; /* (keep the one marked, unless another is clearly nearer the middle) */
        }
        if (d < best) {
            best = d;
            g_tr.tgt = a;
            g_tr.tx = sx;
            g_tr.ty = sy;
            g_tr.rabbit = rabbit;
            g_tr.has_tgt = 1;
            g_tr.my = mtop;
            g_tr.bx = bx;
            g_tr.by = by;
        }
    }
    if (!g_tr.has_tgt) g_tr.tgt = 0;
    return g_tr.has_tgt;
}
void st_train_frame(const AssistInput *in, const AssistInput *prev, u16 *keys, u16 dn, int *touch, int *tx, int *ty) {
    int up = (dn & 0x40) != 0, down = (dn & 0x80) != 0, left = (dn & 0x20) != 0, right = (dn & 0x10) != 0;
    /* the train's own keys and buttons (Settings > Controls > Train keys / Train buttons), when bound */
    up |= in->tr_fast && !prev->tr_fast;
    down |= in->tr_slow && !prev->tr_slow;
    left |= in->tr_left && !prev->tr_left;
    right |= in->tr_right && !prev->tr_right;
    static int sdir;
    int pad = dialogue_scheme() != DLG_KBM; /* (a controller's prompts: the crosshair) */
    if (pad && !g_xh.on) {
        g_xh.on = 1;
        g_xh.x = 128;
        g_xh.y = 80;
    }
    if (!pad) g_xh.on = 0;
    if (g_xh.on) { /* the left stick moves the crosshair (the D-pad is the lever and the switch) */
        extern int g_aim_speed;
        float k = g_aim_speed == 0 ? 0.6f : g_aim_speed == 2 ? 1.6f : 1.0f;
        float m = sqrtf(in->walk_x * in->walk_x + in->walk_y * in->walk_y);
        int over = st_train_target();
        if (over || g_tr.want) g_xh.at = g_frames;
        if (m > 0.15f) {
            float t = (m - 0.15f) / 0.85f;
            if (t > 1) t = 1;
            float v = 4.2f * k * t * t * (over ? 0.5f : 1.0f); /* (eased: fine aim with a light tilt; slower over a creature) */
            g_xh.x += in->walk_x / m * v;
            g_xh.y += in->walk_y / m * v;
            g_xh.at = g_frames;
        }
        if (over && m < 0.5f) { /* (drawn onto the creature, and kept on it as it moves, while the stick rests) */
            float p = m < 0.15f ? 0.25f : 0.10f;
            g_xh.x += (g_tr.bx - g_xh.x) * p;
            g_xh.y += (g_tr.by - g_xh.y) * p;
        }
        if (g_xh.x < 8) g_xh.x = 8;
        if (g_xh.x > 248) g_xh.x = 248;
        if (g_xh.y < 8) g_xh.y = 8;
        if (g_xh.y > 176) g_xh.y = 176;
        sdir = 0;
    } else {
        int sd = in->walk_y < -0.6f ? 1 : in->walk_y > 0.6f ? 2 : in->walk_x < -0.6f ? 3 : in->walk_x > 0.6f ? 4 : 0;
        if (sd && sd != sdir) {
            up |= sd == 1;
            down |= sd == 2;
            left |= sd == 3;
            right |= sd == 4;
        }
        sdir = sd;
    }
    *keys |= 0xF0; /* (the D-pad drives the train here) */
    g_lh = assist_st_left_handed();
    if (g_nscript) return;
    int n = st_train_notch();
    if ((up || down) && n >= 0) { /* the lever: one notch */
        int to = n + (down ? 1 : -1);
        if (to >= 0 && to <= 3) {
            float y0 = k_notch_y[n] + 16.0f, y1 = k_notch_y[to] + 16.0f;
            float lx = MX(242);
            /* (the pen comes up first: looking round holds it down on the view, and a stroke that went on from there
             * was the camera's drag, never the lever. Playtest: "When the train goes into reverse, it gets stuck";
             * the right stick held to look back, even tilted 0.4, kept the lever where it was) */
            g_tr.look = 0;
            st_pen_up_first();
            st_push(1, lx, y0, 3);
            for (int k = 1; k <= 8; k++)
                st_push(1, lx, y0 + (y1 - y0) * k / 8.0f, 1);
            st_push(1, lx, y1, 3);
            st_push(0, lx, y1, 3);
        }
        return;
    }
    int hx, hy;
    if ((left || right) && train_switch_up() && train_handle(&hx, &hy)) { /* the switch: slide its handle that way */
        float d = left ? -44.0f : 44.0f;
        g_tr.look = 0;
        st_pen_up_first();
        st_push(1, (float)hx, (float)hy, 3);
        for (int k = 1; k <= 8; k++)
            st_push(1, hx + d * k / 8.0f, (float)hy, 1);
        st_push(1, hx + d, (float)hy, 3);
        st_push(0, hx + d, (float)hy, 3);
        return;
    }
    if (in->roll || in->tr_whistle) { /* the whistle: the cord pulled down while B (or the train's whistle key) is held */
        /* (pulled to y 100: the cord's pull, _38_58 +0x33C, is 8 of 8 from y 90; the old 66 gave 5, half a whistle) */
        if (!g_tr.whistle) {
            g_tr.whistle = 1;
            g_tr.look = 0;
            st_pen_up_first();
            st_push(1, MX(237), 24, 2);
            for (int k = 1; k <= 6; k++)
                st_push(1, MX(237), 24 + k * 12.7f, 1);
        } else {
            *touch = 1;
            *tx = (int)MX(237);
            *ty = 100;
        }
        return;
    }
    if (g_tr.whistle) {
        g_tr.whistle = 0;
        st_script_clear();
        st_push(0, MX(237), 100, 3);
        return;
    }
    /* (a press while a ball is still flying is kept, up to 50 frames, and fired the moment the cannon is ready: the DS
     * cannon takes no second shot while its ball flies, and every other press was lost) */
    /* (kept until a frame, not counted down here: this runs only while riding, so a count could outlast a station stop
     * or the rail map and fire minutes later; review 2026-12-21. Riding stopping clears it too) */
    if ((in->action && !prev->action) || (in->tr_cannon && !prev->tr_cannon)) g_tr.want = g_frames + 50;
    if (g_tr.want && g_frames > g_tr.want) g_tr.want = 0;
    if (g_tr.want &&
        (!cannonball_out() || (st_train_target() && g_tr.rabbit))) { /* the cannon (or the net): at the marked creature, else ahead */
        g_tr.want = 0;
        float rx, ry;                        /* (a rabbit is small: tapped on its body, not where the marker points above it) */
        if (g_xh.on && !st_train_target()) { /* (the crosshair over no creature: where it is, if that isn't one of the DS's buttons) */
            static const signed char k_off[9][2] = {{0, 0}, {0, -6}, {-6, 0}, {6, 0}, {0, 6}, {0, -12}, {-12, 0}, {12, 0}, {0, 12}};
            for (int k = 0; k < 9; k++) {
                float fx = g_xh.x + k_off[k][0], fy = g_xh.y + k_off[k][1];
                if (fx >= 6 && fx <= 250 && fy >= 6 && fy <= 186 && !st_touch_sprite_at(fx, fy, 3)) {
                    st_tap(fx, fy);
                    break;
                }
            }
            return;
        }
        if (st_train_target()) {
            u32 a = g_tr.tgt;
            if (g_tr.rabbit && st_project(q12(rd32(a + 4)), q12(rd32(a + 8)) + 0.2f, q12(rd32(a + 12)), &rx, &ry) &&
                !st_touch_sprite_at(rx, ry, 3))
                st_tap(rx, ry);
            else
                st_tap(g_tr.tx, g_tr.ty);
        } else
            st_tap(128, 80);
        return;
    }
    if (in->menu && !prev->menu) {
        st_tap(MX(225), 181);
        return;
    } /* the Menu button */
    if ((in->item && !prev->item) || (in->tr_route && !prev->tr_route)) {
        st_tap(MX(15), 181);
        return;
    } /* Route: the rail map, to draw a new route */
    float cm = sqrtf(in->cam_x * in->cam_x + in->cam_y * in->cam_y);
    if (cm > 0.25f) { /* look round: a drag from the middle of the view */
        if (!g_tr.look) {
            g_tr.look = 1;
            g_tr.lx = 128;
            g_tr.ly = 96;
            st_script_clear();
            st_push(1, 128, 96, 2);
            return;
        }
        g_tr.lx += in->cam_x * 3.0f;
        g_tr.ly += in->cam_y * 2.0f;
        {
            float lo = g_lh ? 45 : 40, hi = g_lh ? 215 : 210; /* (clear of the lever's side) */
            if (g_tr.lx < lo) g_tr.lx = lo;
            if (g_tr.lx > hi) g_tr.lx = hi;
        }
        if (g_tr.ly < 30) g_tr.ly = 30;
        if (g_tr.ly > 150) g_tr.ly = 150;
        *touch = 1;
        *tx = (int)g_tr.lx;
        *ty = (int)g_tr.ly;
        return;
    }
    if (g_tr.look) {
        g_tr.look = 0;
        st_script_clear();
        st_push(0, g_tr.lx, g_tr.ly, 2);
    }
}

void st_flute_frame(AssistInput *in, AssistInput *prev, u16 *keys, int *touch, int *tx, int *ty, int dx) {
    /* On the DS the pipes are slid along under the mouthpiece with the stylus HELD (the
             * pipe stays chosen only while the stylus is down) and the player blows into the
             * microphone. Here each pipe has a button, as the ocarina in Ocarina of Time 3D (playtest):
             * left to right LB, X, Y, A, B, RB; holding one slides that pipe under the mouthpiece and
             * blows. The stick / D-pad also slide (37 px a pipe, the pipes' spacing) with Blow to
             * blow, as before. Menu puts the flute away (the back arrow). Pipes 0..5, the third
             * (2) is under the mouthpiece when the flute comes up. */
    /* a message box on the touch screen (the duets' lessons): Action or roll turns its page with a tap on it, the pen
             * lifted first (the pen held for the pipes is no tap); the pipes wait while it is up */
    {
        int mb[4];
        static int mb_wait;
        if (assist_st_touch_msgbox(mb)) {
            if (((in->action && !prev->action) || (in->roll && !prev->roll)) && !mb_wait) {
                int cx = (mb[0] + mb[2]) / 2, cy = (mb[1] + mb[3]) / 2;
                st_script_clear();
                st_push(0, 0, 0, 6);
                st_push(1, cx, cy, 4);
                st_push(0, 0, 0, 6);
                mb_wait = 16;
            }
            if (mb_wait > 0) mb_wait--;
            *keys |= 0x200 | 0x100 | 3;
            in->action = prev->action = in->roll = prev->roll = 0;
            g_focus = -1;
            g_focus_ok = 0;
            goto flute_done;
        }
        mb_wait = 0;
    }
    int note = -1;
    if (*keys & 0x200 ? 0 : 1) note = 0; /* LB (DS L) */
    if (in->slash) note = 1;
    if (in->spin) note = 2;
    if (in->action) note = 3;
    if (in->roll) note = 4;
    if (in->item) note = 5;
    /* A tap plays its whole note (nightly 11): the game counts a note once the pipe stands under the mouthpiece (the row
             * slides there in about 4 frames) and it has heard about 6 frames of blowing, so a tap shorter than about 10 frames
             * was lost and the duets went "Don't get distracted" for a player who tapped in time. A new press is kept for
             * FL_TAP frames of blowing (or FL_TAP_MAX frames in all); a longer hold plays on as before. */
    enum { FL_TAP = 10, FL_TAP_MAX = 30 };
    static int lat_note = -1, lat_left, lat_blown, last_held = -1;
    if (note >= 0 && note != last_held) {
        lat_note = note;
        lat_left = FL_TAP_MAX;
        lat_blown = 0;
    }
    last_held = note;
    if (note < 0 && lat_note >= 0 && lat_left > 0 && lat_blown < FL_TAP) note = lat_note;
    if (lat_left > 0)
        lat_left--;
    else
        lat_note = -1;
    *keys |= 0x200 | 0x100 | 3; /* (the note buttons are notes here) */
    /* The pen stays down while the flute is up (a pen put down later, for a note, wasn't always taken: the row stayed
             * at rest), and the row follows its moves. Where the row is held from the pen is measured from the upper
             * screen's sprites (pipe 3's middle less the pen's x: 19 px off when the pen went down while the row still slid
             * in), and the pen is put where the chosen pipe's middle is under the line. It was put 37 px a pipe from where it
             * went down, which left the line on a pipe's edge, where a note could slip to its neighbour (playtest) */
    static int grab = 4, last_m3 = -9999, same, ok_seen, pen_still;
    if (!g_flute_on) {
        g_flute_on = 1;
        foff = 0;
        fx = 128;
        g_fl_sel = 2;
        grab = 4;
        last_m3 = -9999;
        same = 0;
        ok_seen = 0;
        pen_still = 0;
        lat_note = -1;
        lat_left = 0;
    }
    if (note >= 0)
        g_fl_sel = note;
    else {
        if (dx < 0 && g_fl_sel > 0) g_fl_sel--;
        if (dx > 0 && g_fl_sel < 5) g_fl_sel++;
    }
    int play = note >= 0 || in->blow;
    float want = (float)(K_FL_X0 - 37 * g_fl_sel - grab);
    if (want < 2) want = 2;
    if (want > 253) want = 253;
    foff = (int)want - 128;
    {
        float step = note >= 0 ? 64.0f : 8.0f, was = fx;
        fx += (want - fx) > step ? step : (want - fx) < -step ? -step : (want - fx);
        pen_still = fx == was ? pen_still + 1 : 0;
    }
    g_fl_blow = play;
    /* the row as the upper screen's sprites show it (with 3D on both screens engine A shows them every other frame) */
    int fo = 99, m3 = -9999, on = flute_on_pipe(&fo, &m3);
    if (m3 != -9999) {
        same = m3 == last_m3 ? same + 1 : 0;
        last_m3 = m3;
        /* (the row eases to the pen and swings past it before it settles, moving every other frame: only a row that has
                 * stood for a while, under a pen that has stood longer, is measured) */
        if (same >= 6 && pen_still >= 24) {
            int g = m3 - (int)lrintf(fx);
            if (abs(g) < 60) grab = g;
        }
    }
    if (on >= 0) ok_seen = on == g_fl_sel && abs(fo) <= 8;
    {
        static int lg = -1;
        if (lg < 0) lg = getenv("PH_FLLOG") != NULL;
        if (lg)
            fprintf(stderr, "[flute] f%llu note %d sel %d fx %.0f want %.0f m3 %d same %d grab %d on %d fo %d\n",
                    (unsigned long long)g_frames, note, g_fl_sel, fx, want, m3, same, grab, on, fo);
    }
    /* blown only once the row stands with the line on that pipe (the row trails the pen; blown on the way, the pipes
             * it passed sounded first) */
    if (note >= 0 && fabsf(want - fx) < 1 && ok_seen) {
        extern int g_assist_mic;
        g_assist_mic = 1;
        if (note == lat_note) lat_blown++;
    }
    static int leaving;
    if (in->menu && !prev->menu) { /* put it away: lift the pen (the back arrow only shows with the
                                            * pen up, sliding in), then tap the arrow */
        leaving = 90;
        st_script_clear();
        st_push(0, 0, 0, 24);
        st_push(1, 16, 176, 6);
        st_push(0, 16, 176, 3);
    } else if (leaving > 0)
        leaving--;
    else if (g_nscript == 0 && !*touch) {
        *touch = 1;
        *tx = (int)lrintf(fx);
        *ty = 120;
    }
    in->action = prev->action = in->roll = prev->roll = 0;
    g_focus = -1;
    g_focus_ok = 0; /* (no ring: the pipes are the thing) */
flute_done:;
}
