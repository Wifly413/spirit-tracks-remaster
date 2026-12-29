/* Single-screen presentation (docs/single-screen-design.md).
 *
 * Every frame the two DS screens are turned into one picture (the canvas) by
 * looking at what the game is doing: the touch screen is the main view; the other
 * screen becomes a minimap, a text box, a picture-in-picture, half of a stitched
 * tall view, and so on. single_touch() maps a point on the canvas back to the DS
 * touch screen.
 */

#include "single_internal.h"
#include "menuart.h"
#include "gamestate.h"
#include "gpu3d_poly.h"
#include "perf.h"
int assist_st_shop_early(void);   /* (assist_st.c: the counter coming) */
int assist_ship_view(void);
extern int g_3d_wide_ext;
extern u16 g_3d_wide[192][S3W];
int gpu2d_wide_to_ds(int e, int X, int Y);
extern u64 g_last_capture_frame;
extern u32 g_screen_wide[2][192 * WIDE_WMAX];
extern int g_3d_ext_override;
enum { NEED_TOUCH = 1, NEED_A2D = 2, NEED_B2D = 4, NEED_HUD = 8, NEED_TOP = 16, NEED_FLUTE = 32 };
typedef struct { int x0, y0, x1, y1; float dx, dy, s; } Moved;

SingleEnv single_env;
static void load_environment(void) {
    single_env.visionlog = getenv("PH_VISIONLOG") != NULL;
    single_env.noedgecover = getenv("PH_NOEDGECOVER") != NULL;
    single_env.viewlog = getenv("PH_VIEWLOG") != NULL;
    single_env.remarklog = getenv("PH_REMARKLOG") != NULL;
    single_env.ledgerlog = getenv("PH_LEDGERLOG") != NULL;
    single_env.notrainboard = getenv("PH_NOTRAINBOARD") != NULL;
    single_env.noshipboard = getenv("PH_NOSHIPBOARD") != NULL;
    single_env.ledgerfull = getenv("PH_LEDGERFULL") != NULL;
    single_env.titlestitch = getenv("PH_TITLESTITCH") != NULL;
    single_env.fishunion = getenv("PH_FISHUNION") != NULL;
    single_env.salvunion = getenv("PH_SALVUNION") != NULL;
    const char *value = getenv("PH_SEAMK");
    single_env.seam_override = value != NULL;
    single_env.seamk = value ? atoi(value) : 0;
    value = getenv("PH_TITLEVIEW");
    single_env.titleview = value ? (float)atof(value) : 2.2f;
    value = getenv("PH_OPZOOM");
    single_env.opzoom = value ? (float)atof(value) : 1.35f;
    value = getenv("PH_TITLEZOOM");
    single_env.titlezoom = value ? (float)atof(value) : 1.5f;
    single_env.noskip3d = getenv("PH_NOSKIP3D") != NULL;
    free(single_env.fsbgdump);
    value = getenv("ST_FSBGDUMP");
    single_env.fsbgdump = value ? strdup(value) : NULL;
    single_env.noyard = getenv("PH_NOYARD") != NULL;
    single_env.povearly = getenv("PH_POVEARLY") != NULL;
    free(single_env.ledgerdump);
    value = getenv("PH_LEDGERDUMP");
    single_env.ledgerdump = value ? strdup(value) : NULL;
    single_env.toplook = getenv("PH_TOPLOOK") != NULL;
    single_env.rublog = getenv("PH_RUBLOG") != NULL;
    single_env.rupeelog = getenv("PH_RUPEELOG") != NULL;
    single_env.shopcrops = getenv("PH_SHOPCROPS") != NULL;
}

int g_single = 0;                 /* single-screen mode on */
int g_wide_touch_off;             /* the touch screen's widescreen picture isn't used (gpu2d) */
int g_cw, g_ch;            /* canvas size */
u32 *g_canvas;
int g_peek;                /* map peek shown (M / R3 held a moment) */
static int g_peek_key; static u64 g_peek_since;   /* the key itself */
int g_mini_hidden;          /* corner map switched off (a tap of M / R3) */
float g_mini_fade = 1;      /* 1 shown .. 0.2: faded while Link is under it */
const char *g_ctx_name = "-";

/* what the last composed frame put where (for input) */

Placed g_touch_place;      /* the touch screen picture */
int g_touch_ok;
/* pieces of the touch screen drawn somewhere else (menu corner buttons): DS rect -> canvas */

static Moved g_moved[4]; static int g_nmoved;

/* ------------------------------------------------------------- layer jobs */
static u32 g_job_top[512 * 192];        /* the non-touch screen at DS width, opaque */
u32 g_job_touch[512 * 192];      /* the touch screen at DS width, opaque */
static u32 g_job_a2d[512 * 192];        /* engine A's 2D layers only (no 3D), transparent */
static u32 g_job_b2d[512 * 192];        /* engine B's layers without capture bitmaps, transparent */
static u32 g_job_hud[768 * 192];        /* engine A's 2D layers at the widescreen width (HUD at the edges) */
static u32 g_job_dbg[512 * 192];
static u32 g_job_bgl[4][256 * 192];   /* the touch screen's backgrounds one by one (menu focus) */
static u32 g_job_objl[256 * 192];     /* ... and its sprites alone (Spirit Tracks' menu focus) */
/* file select: the shared background (touch engine BG2, widescreen) and each screen's content */
u32 g_job_fs_bg[768 * 192], g_job_fs_top[512 * 192];
static u32 g_job_fs_touch[512 * 192];
static int g_want_fs;
/* two-screen menus: each screen's backdrop layer and its content */
static u32 g_job_mb[2][256 * 192], g_job_mc[2][256 * 192];   /* [0] other screen, [1] touch screen */
static u32 g_job_mobj[256 * 192];                              /* the touch screen's sprites */
static int g_want_menu, g_menu_bg[2] = {-1, -1};
/* The backdrop of a 2D screen: its lowest-priority background (the DS draws it below
 * everything else); -1 if none. */
static int bg_layer(int e) {
    u32 dc; memcpy(&dc, &g_io9[e ? 0x400 : 0], 4);
    int best = -1, bp = -1;
    for (int bg = 0; bg < 4; bg++) {
        if (!(dc & (0x100u << bg)) || (e == 0 && bg == 0 && (dc & 8))) continue;
        u16 cnt; memcpy(&cnt, &g_io9[(e ? 0x400 : 0) + 8 + bg * 2], 2);
        if ((cnt & 3) >= bp) { bp = cnt & 3; best = bg; }
    }
    return best;
}
static int g_dbg_e = -1, g_dbg_mask;
void single_debug_job(int e, int mask) { g_dbg_e = e; g_dbg_mask = mask; }
const u32 *single_debug_out(void) { return g_job_dbg; }
/* which layer renders the next frame needs (each is a full extra 2D render) */

static u32 g_job_flute[512 * 192];   /* Spirit Tracks' flute: engine A's 2D (the pipes) at the widescreen width, transparent */
static int g_need = ~0;
/* the layer jobs gpu2d.c renders (layers.h): defined here, outside the save states' memory (they point at this
 * file's pictures, which a later build may move; asked for again every frame) */
LayerJob g_ljobs[MAX_LAYER_JOBS];
int g_nljobs;
static void request_jobs(int top_engine) {
    g_nljobs = 0;
    if (g_dbg_e >= 0) g_ljobs[g_nljobs++] = (LayerJob){g_dbg_e, g_dbg_mask, 0, 0, 0, g_job_dbg, 0, 0, 0};
    if (g_need & NEED_TOP) g_ljobs[g_nljobs++] = (LayerJob){top_engine, 0x1F, 0, 1, 0, g_job_top, 0, 0, 0};
    if (g_need & NEED_TOUCH) g_ljobs[g_nljobs++] = (LayerJob){1 - top_engine, 0x1F, 0, 1, 0, g_job_touch, 0, 0, 0};
    if (g_need & NEED_A2D) g_ljobs[g_nljobs++] = (LayerJob){0, 0x1E, 0, 0, 0, g_job_a2d, 0, 0, 0};
    if (g_need & NEED_B2D) g_ljobs[g_nljobs++] = (LayerJob){1, 0x1F, 0, 0, 1, g_job_b2d, 0, 0, 0};
    if (g_need & NEED_HUD) g_ljobs[g_nljobs++] = (LayerJob){0, 0x1E, 1, 0, 1, g_job_hud, 0, 0, 0};
    if (g_need & NEED_FLUTE) g_ljobs[g_nljobs++] = (LayerJob){0, 0x1E, 1, 0, 0, g_job_flute, 0, 0, 0};
    if (g_want_menu && g_nljobs + 5 <= MAX_LAYER_JOBS) {
        for (int k = 0; k < 2; k++) {
            int e = k ? 1 - top_engine : top_engine, bg = g_menu_bg[k] = bg_layer(e);
            if (bg < 0) continue;
            int content = 0x1F & ~(1 << bg);
            u32 dc; memcpy(&dc, &g_io9[e ? 0x400 : 0], 4);
            if (e == 0 && (dc & 8)) content &= ~1;
            g_ljobs[g_nljobs++] = (LayerJob){e, 1 << bg, 0, 0, 0, g_job_mb[k], 0, 0, 0};
            g_ljobs[g_nljobs++] = (LayerJob){e, content, 0, 0, 1, g_job_mc[k], 0, 0, 0};
        }
        g_ljobs[g_nljobs++] = (LayerJob){1 - top_engine, 0x10, 0, 0, 1, g_job_mobj, 0, 0, 0};
    }
    if (g_want_fs && g_nljobs + 3 <= MAX_LAYER_JOBS) {
        /* the board: Phantom Hourglass's wood is the touch screen's BG2; Spirit Tracks' green
         * triangle pattern (zigzag edges) its BG3, with the file panels as sprites on top */
        int board = g_game_ph ? 0x04 : 0x08;
        g_ljobs[g_nljobs++] = (LayerJob){1 - top_engine, board, 0, 1, 0, g_job_fs_bg, 0, 0, 0};
        /* the top screen's picture: Phantom Hourglass's logo; Spirit Tracks' carved stone frieze,
         * scrolling past over a green ornament, shown whole in a fixed frame (a window onto it) */
        /* (Spirit Tracks: all four backgrounds. The frieze is two layers, BG2 and BG1, the second carrying the part that
         * has come round; without BG2 the window showed one piece sliding off into the ornament behind, playtest
         * 2026-12-21: "cuts off partway rather than wrapping like how it does on the DS") */
        g_ljobs[g_nljobs++] = (LayerJob){top_engine, g_game_ph ? 0x1B : 0x1F, 0, 0, 0, g_job_fs_top, 0, 0, 0};
        g_ljobs[g_nljobs++] = (LayerJob){1 - top_engine, 0x1F & ~board & ~(g_game_ph ? 0 : 0x04), 0, 0, 0, g_job_fs_touch, 0, 0, 0};
    }
    if (assist_nav_active() && g_nljobs + 4 <= MAX_LAYER_JOBS) {   /* menu buttons drawn as backgrounds */
        u32 dc; memcpy(&dc, &g_io9[(1 - top_engine) ? 0x400 : 0], 4);
        for (int bg = 0; bg < 4; bg++)
            if ((dc & (0x100u << bg)) && !(bg == 0 && (1 - top_engine) == 0 && (dc & 8)))
                g_ljobs[g_nljobs++] = (LayerJob){1 - top_engine, 1 << bg, 0, 0, 1, g_job_bgl[bg], 0, 0, 0};
        if (!g_game_ph && g_nljobs < MAX_LAYER_JOBS) g_ljobs[g_nljobs++] = (LayerJob){1 - top_engine, 0x10, 0, 0, 1, g_job_objl, 0, 0, 0};
    }
}
/* the touch screen's backgrounds as last rendered: read by the button finder during
 * the game's frame, after the compositor has already asked for the next renders */
static int g_bgl_ok[4], g_objl_ok;
const u32 *single_bg_layer(int bg) { return g_bgl_ok[bg & 3] ? g_job_bgl[bg & 3] : NULL; }
const u32 *single_obj_layer(void) { return g_objl_ok ? g_job_objl : NULL; }
static void note_bg_layers(void) {
    g_objl_ok = 0;
    for (int k = 0; k < g_nljobs; k++) if (g_ljobs[k].out == g_job_objl) g_objl_ok = g_ljobs[k].done;
    for (int bg = 0; bg < 4; bg++) {
        g_bgl_ok[bg] = 0;
        for (int k = 0; k < g_nljobs; k++) if (g_ljobs[k].out == g_job_bgl[bg]) g_bgl_ok[bg] = g_ljobs[k].done;
    }
}
const u32 *single_debug_menu(int k) { return k < 2 ? g_job_mb[k] : k < 4 ? g_job_mc[k - 2] : g_job_mobj; }
const u32 *single_debug_fsbg(int *w) { int job_width(const u32 *); *w = job_width(g_job_fs_bg); return g_job_fs_bg; }
int job_width(const u32 *out) {
    for (int k = 0; k < g_nljobs; k++) if (g_ljobs[k].out == out) return g_ljobs[k].done ? g_ljobs[k].w : 0;
    return 0;
}
/* bounding box of the visible pixels of a transparent 256x192 job; 0 if empty */
static int content_box(const u32 *img, int *x0, int *y0, int *x1, int *y1) {
    int a = 256, b = 192, c = -1, d = -1;
    for (int y = 0; y < 192; y++) for (int x = 0; x < 256; x++)
        if (img[y * 256 + x] >> 24) { if (x < a) a = x; if (x > c) c = x; if (y < b) b = y; if (y > d) d = y; }
    if (c < 0) return 0;
    *x0 = a; *y0 = b; *x1 = c + 1; *y1 = d + 1; return 1;
}

/* Fraction (0..100) of engine A's screen its 2D layers cover: a menu panel covers
 * nearly all of it, the game view only has the HUD. */
static int a_2d_coverage(void) {
    int n = 0;
    for (int y = 0; y < 192; y += 2) for (int x = 0; x < 256; x += 2) n += (g_job_a2d[y * 256 + x] >> 24) != 0;
    return n * 100 / (128 * 96);
}

/* ------------------------------------------------------------- 3D per screen */
/* In scenes with 3D on both screens the game renders the top and the bottom view
 * on alternate frames. Each 3D frame is kept for the screen it is shown on, so the
 * two views can be put back together. */

u32 g_s3d[2][192 * S3W];   /* [0] top screen, [1] bottom screen; ARGB */
u32 g_s2d[2][2][256 * 192];   /* [engine][screen]: 2D layers (no 3D, no capture bitmaps) the
                                        engine last showed on that screen */
int g_s3d_w[2];
u64 g_s3d_frame[2] = {~0ull, ~0ull};
static u64 g_s3d_seen[2] = {~0ull, ~0ull};   /* last frame each screen showed 3D, fresh or not */

/* Called at the start of each frame's 2D render: g_3d_wide is what engine A shows now. */
void single_pre(void) {
    u32 dc_a; memcpy(&dc_a, &g_io9[0], 4);
    if (!((dc_a & 8) && (dc_a & 0x100))) return;
    int scr = gpu_a_on_top() ? 0 : 1;
    { void gpu3d_note_half(int); extern int g_3d_union; if (g_3d_union) gpu3d_note_half(scr); }   /* which half that list draws */
    /* a render that was skipped leaves the last picture in place: keep it for its own screen */
    extern u32 g_3d_serial; extern int g_3d_skip_parity; static u32 last = ~0u; static int last_scr = -1;
    if (g_3d_skip_parity >= 0 && g_3d_serial == last) { g_s3d_seen[scr] = g_frames; return; }
    /* no new picture since the last one, and the screens have changed places: what engine A shows is still the
     * other screen's picture. With 3D on both screens in turn, a frame the game ran late (the Salvage Arm's dive)
     * swapped the screens without a new list, and that picture was filed under the wrong screen: each screen's view
     * flashed the other's every few frames ("flickering textures", reported) */
    if (g_3d_serial == last && last_scr >= 0 && scr != last_scr) { g_s3d_seen[scr] = g_frames; return; }
    last = g_3d_serial; last_scr = scr;
    g_s3d_seen[scr] = g_frames;
    int w = 256 + 2 * g_3d_wide_ext;
    if (w > S3W) w = S3W;
    int gpu3d_skipped_1x(void);
    if (g_ledger_on || !gpu3d_skipped_1x()) {
        for (int y = 0; y < 192; y++) {
            u32 *o = &g_s3d[scr][y * w];
            for (int x = 0; x < w; x++) { u16 c = g_3d_wide[y][x]; o[x] = (c & 0x8000) ? rgb555(c) : 0xFF000000u; }
        }
    }
    g_s3d_w[scr] = w; g_s3d_frame[scr] = g_frames;
    if (g_ledger_on) sc_ledger_grab(scr);
}

/* game state (gamestate.c): per game */
int sc_course_is(const char *name) { return gs_course_is(name); }
/* Tetra's call at the start of the game ("Save me... Link...", demo messages 40 and 41, on Mercay before Link wakes
 * on the beach): a swirl that fills the DS's screen and no more. Widened, its edges showed (lines down the sides, grey
 * pieces in the top corners), so the picture is enlarged to the width instead. On from either message until the
 * beach scene's own (42) or the fade to black after 41; from Mercay's loading right after the opening (the swirl
 * fades in before the first words) */
static int tetra_vision(void) {
    static int on, after41; static char last[24];
    const char *c = g_game_ph ? gs_course() : NULL;
    if (c && !(c[0] >= 'a' && c[0] <= 'z')) c = NULL;   /* (no name, or a blank one while Mercay loads) */
    if (c && strcmp(c, last)) {   /* (it starts as Mercay loads after the opening's last scene, before its words) */
        if (!strcmp(c, "isle_main") && !strcmp(last, "demo_op")) on = 1;
        if (single_env.visionlog) fprintf(stderr, "[vision] f%llu course %s -> %s on %d\n", (unsigned long long)g_frames, last, c, on);
        snprintf(last, sizeof last, "%s", c);
    }
    if (!g_game_ph || !c) return 0;   /* (between courses: kept) */
    if (strcmp(c, "isle_main")) { on = after41 = 0; return 0; }
    u32 mp = rd32(0x027E0C68u + 0x40); const char *f = NULL;
    int m = mp >= 0x02000000u && mp < 0x02400000u ? dialogue_message_at(rd32(mp + 0x12C), &f) : -1;
    int demo = m >= 0 && f && !strcmp(f, "demo");
    if (demo && (m == 40 || m == 41)) on = 1;
    if (demo && m == 41) after41 = 1;
    if (on && ((demo && m >= 42) || (after41 && m < 0 && (s32)rd32(0x027E0618u + 0xCC + 8) <= -16))) on = after41 = 0;
    return on;
}
static int game_mode(void) { return gs_mode(); }

u32 g_hudw[768 * 192]; int g_hudw_w = 256;   /* bottom-screen HUD, widescreen */
/* a second touch mapping for stitched scenes: the HUD drawn full size over them */
Placed g_hud_place; int g_hud_ok; const u32 *g_hud_img;

/* soften the line where two halves of a stitched picture meet */
void sc_merge_main(void);
static void feather_seam(int ys, int h) {
    sc_touched(0, ys - h - 2, g_cw, ys + h + 2);
    sc_merge_main();
    for (int x = 0; x < g_cw; x++) {
        u32 a = g_canvas[(ys - h - 1) * g_cw + x], b = g_canvas[(ys + h) * g_cw + x];
        for (int k = -h; k < h; k++) {
            int y = ys + k; u32 *p = &g_canvas[y * g_cw + x];
            int t = (k + h) * 256 / (2 * h);
            u32 g = lerp_px(a, b, t);
            int w = 256 - abs(k * 2 + 1) * 256 / (2 * h);   /* strongest at the seam */
            *p = mix(*p, g, w);
        }
    }
}

/* ------------------------------------------------------------- compose */
const u32 *sc_touch_picture(int e, int *w) {
    if (g_screen_wide_ext > 0) { *w = g_screen_wide_w; return g_screen_wide[e]; }
    *w = 256; return g_screen[e];
}

/* PH_COMPPROF=1: where the composition's time goes */
double g_cp[8]; static const char *g_cpn[8] = {"clear", "main", "hdpic", "minimap", "fieldhud", "rest", "", ""};
int sc_cp_on(void) { static int on = -1; if (on < 0) on = getenv("PH_COMPPROF") != NULL; return on; }
/* The main picture as a layer of its own: when the presentation can (g_split_ok),
 * it scales it on the graphics card under the canvas, which then holds only what
 * the port draws over it (premultiplied). Whoever needs the whole picture
 * (screenshots, thumbnails, the lid, the harness) gets it from flat(). */
int g_split_ok;
static struct { const u32 *px; int w, h; float x, y, dw, dh; int on, gl, soft; u32 ver; } g_mainl;   /* soft: always scaled smoothly (a blurred backdrop) */   /* gl: the picture is on the card (glshow_hd_*) */
int sc_main_layer_active(void) { return g_mainl.on; }
static u32 *g_flat; static size_t g_flatn;
void sc_main_layer(const u32 *px, int w, int h, float x, float y, float dw, float dh) {
    if (g_split_ok && !g_mainl.on) { g_mainl.px = px; g_mainl.w = w; g_mainl.h = h; g_mainl.x = x; g_mainl.y = y; g_mainl.dw = dw; g_mainl.dh = dh; g_mainl.on = 1; g_mainl.gl = 0; g_mainl.soft = 0; g_mainl.ver = 0; }
    else sc_blit(px, w, h, 0, 0, w, h, x, y, dw, dh, 256, 0, 0, 0);
}
void sc_main_layer_ver(u32 ver) { if (g_mainl.on) g_mainl.ver = ver; }
u32 single_main_ver(void) { return g_mainl.on ? g_mainl.ver : 0; }
int sc_g_mainl_soft_ok(const u32 *px) { if (g_mainl.on && g_mainl.px == px) { g_mainl.soft = 1; return 1; } return 0; }
/* the canvas over the main layer, in g_flat (or the canvas itself when there is none) */
const u32 *sc_flat(void) {
    if (!g_mainl.on) return g_canvas;
    if (g_mainl.gl) {   /* fetched from the card for this (screenshots, thumbnails, the lid) */
        int w, h; const u32 *px = glshow_hd_pixels(&w, &h);
        if (!px) return g_canvas;
        g_mainl.px = px; g_mainl.w = w; g_mainl.h = h;
    }
    size_t n = (size_t)g_cw * g_ch;
    if (n > g_flatn) { free(g_flat); g_flat = malloc(n * 4); g_flatn = g_flat ? n : 0; if (!g_flat) return g_canvas; }
    u32 *sc = g_canvas; g_canvas = g_flat;
    int trk = g_dtrack; g_dtrack = 0;
    for (size_t i = 0; i < n; i++) g_flat[i] = 0xFF000000u;
    sc_blit(g_mainl.px, g_mainl.w, g_mainl.h, 0, 0, g_mainl.w, g_mainl.h, g_mainl.x, g_mainl.y, g_mainl.dw, g_mainl.dh, 256, 0, 0, 0);
    sc_mini_flatten();
    g_canvas = sc; g_dtrack = trk;
    for (size_t i = 0; i < n; i++) {
        u32 o = g_canvas[i], a = o >> 24;
        if (a == 255) g_flat[i] = o;
        else if (a) { u32 k = 256 - (a + (a >> 7)), f = g_flat[i];
            g_flat[i] = 0xFF000000u | ((((f & 0xFF00FF) * k) >> 8 & 0xFF00FF) + (o & 0xFF00FF)) | ((((f & 0xFF00) * k) >> 8 & 0xFF00) + (o & 0xFF00)); }
    }
    return g_flat;
}
/* draw the main layer into the canvas (before something that rewrites the whole canvas) */
void sc_merge_main(void) {
    if (!g_mainl.on) return;
    const u32 *f = sc_flat();
    if (f != g_canvas) memcpy(g_canvas, f, (size_t)g_cw * g_ch * 4);
    sc_touched_all();
    g_mainl.on = 0;
}
int single_main_layer(const u32 **px, int *w, int *h, float *x, float *y, float *dw, float *dh) {
    if (!g_mainl.on) return 0;
    *px = g_mainl.px; *w = g_mainl.w; *h = g_mainl.h; *x = g_mainl.x; *y = g_mainl.y; *dw = g_mainl.dw; *dh = g_mainl.dh;
    return g_mainl.gl ? 2 : g_mainl.soft ? 3 : 1;   /* 2: on the card (glshow_hd_draw); 3: in memory, always scaled smoothly */
}
/* EDGES FOR EFFECTS MADE FOR 4:3: some cutscenes put a model in front of the camera
 * that covers the DS's view and a little more (the flashback's swirl, ...); widened,
 * the world behind it shows in strips down the sides. In a letterboxed scene, a sharp
 * break at one column on most rows of a side (a continuing scene has none there) is
 * that model's edge: the strip beyond it gets the model's own edge colours, softened,
 * until the break is gone. */
static inline u32 px_avg(const u32 *img, int w, int y, int x0, int x1) {
    int r = 0, g = 0, b = 0, n = 0;
    for (int x = x0; x < x1; x++) { if (x < 0 || x >= w) continue; u32 c = img[y * w + x]; r += (c >> 16) & 255; g += (c >> 8) & 255; b += c & 255; n++; }
    if (!n) return 0;
    return (u32)(r / n) << 16 | (u32)(g / n) << 8 | (u32)(b / n);
}
static inline int px_dist(u32 a, u32 b) { return abs((int)((a >> 16) & 255) - (int)((b >> 16) & 255)) + abs((int)((a >> 8) & 255) - (int)((b >> 8) & 255)) + abs((int)(a & 255) - (int)(b & 255)); }
static inline int px_lum(u32 a) { return (int)((a >> 16) & 255) + (int)((a >> 8) & 255) + (int)(a & 255); }

/* the column (outer edge of the model) on one side, or -1: dir +1 scans the left side
 * from its outer edge inward, -1 the right side */
static int edge_break(const u32 *img, int w, int ext, int side, int y0, int y1) {
    int best = -1, bestn = 0, rows = 0;
    for (int y = y0; y < y1; y += 2) if (px_lum(img[y * w + (side ? w - 1 : 0)]) + px_lum(img[y * w + w / 2]) > 30) rows++;
    if (rows < 16) return -1;
    for (int k = 2; k < ext + 6 && k < w / 2 - 4; k++) {
        int c = side ? w - k : k, n = 0;
        for (int y = y0; y < y1; y += 2) {
            u32 o = side ? px_avg(img, w, y, c, c + 2) : px_avg(img, w, y, c - 2, c);
            u32 i = side ? px_avg(img, w, y, c - 3, c - 1) : px_avg(img, w, y, c + 1, c + 3);
            if (px_dist(o, i) > 100) n++;
        }
        if (n > bestn) { bestn = n; best = k; }
    }
    return bestn * 10 >= rows * 7 ? best : -1;
}
int g_mini_aside;   /* this frame: the corner map is stepping aside for the player (aiming, answers); its buttons go too */
static int g_iris;   /* this frame: a closing / opening iris is on (the corner map steps aside) */
/* the iris's hole (a circle, in picture pixels) from the rows where both its edges lie
 * inside the DS screen: the chord on row y is c, so c² + y² = 2·y·cy + (r² − cy²),
 * a line fitted over those rows (rows where the scene itself is dark at the edge give a
 * shorter chord and are dropped) */
static int iris_fit(const u32 *img, int w, int ext, float *cx, float *cy, float *r) {
    float ys[192], cs[192], ms[192]; int n = 0;
    for (int y = 0; y < 192; y++) {
        const u32 *row = img + (size_t)y * w;
        int xl = -1, xr = -1;
        for (int x = ext; x < ext + 255; x++) if (px_lum(row[x]) > 45 && px_lum(row[x + 1]) > 45) { xl = x; break; }
        if (xl < 0) continue;
        for (int x = ext + 255; x > ext; x--) if (px_lum(row[x]) > 45 && px_lum(row[x - 1]) > 45) { xr = x; break; }
        if (xl <= ext + 1 || xr >= ext + 254 || xr - xl < 6) continue;
        ys[n] = (float)y + 0.5f; cs[n] = (xr - xl + 1) * 0.5f; ms[n] = (xl + xr + 1) * 0.5f; n++;
    }
    if (n < 6) return 0;
    float srt[192]; memcpy(srt, ms, sizeof(float) * n);
    for (int i = 1; i < n; i++) for (int j = i; j > 0 && srt[j - 1] > srt[j]; j--) { float t = srt[j]; srt[j] = srt[j - 1]; srt[j - 1] = t; }
    float mx = srt[n / 2];
    int keep[192];
    for (int i = 0; i < n; i++) keep[i] = fabsf(ms[i] - mx) < 4;
    float fcy = 0, fK = 0; int ok = 0;
    for (int pass = 0; pass < 3; pass++) {
        double sy = 0, syy = 0, sv = 0, syv = 0; int m = 0; float lo = 1e9f, hi = -1e9f;
        for (int i = 0; i < n; i++) if (keep[i]) {
            double v = (double)cs[i] * cs[i] + (double)ys[i] * ys[i];
            sy += ys[i]; syy += (double)ys[i] * ys[i]; sv += v; syv += ys[i] * v; m++;
            if (ys[i] < lo) lo = ys[i];
            if (ys[i] > hi) hi = ys[i];
        }
        if (m < 6 || hi - lo < 10) return ok;
        double det = m * syy - sy * sy;
        if (fabs(det) < 1e-6) return ok;
        double a = (m * syv - sy * sv) / det, b = (sv - a * sy) / m;   /* v = a·y + b */
        fcy = (float)(a * 0.5); fK = (float)b; ok = fK + fcy * fcy > 4;
        if (!ok) return 0;
        float rr = sqrtf(fK + fcy * fcy);
        for (int i = 0; i < n; i++) if (keep[i]) {
            float q = rr * rr - (ys[i] - fcy) * (ys[i] - fcy), pc = q > 0 ? sqrtf(q) : 0;
            if (pc - cs[i] > 3) keep[i] = 0;
        }
    }
    *cx = mx; *cy = fcy; *r = sqrtf(fK + fcy * fcy);
    return ok;
}
/* the hole's circle from the whole wide picture: on each row, from each side inward, where a run of the model's
 * black (3+ pixels) gives way to the lit scene; x^2 + y^2 + D x + E y + F = 0 by least squares, points far from
 * the circle dropped (the scene's own dark parts), twice */
static int iris_fit_wide(const u32 *img, int w, int ext, float *cx, float *cy, float *r, float min_band) {
    static float px[384], py[384]; static u8 keep[384]; int n = 0;
    for (int y = 0; y < 192; y++) {
        const u32 *row = img + (size_t)y * w;
        for (int side = 0; side < 2; side++) {
            int run = 0, hit = -1;
            for (int k = 0; k < w - 2; k++) {
                int x = side ? w - 1 - k : k, x2 = side ? x - 1 : x + 1;
                int lum = px_lum(row[x]);
                if (lum < 24) { run++; continue; }
                if (run >= 3 && lum > 45 && px_lum(row[x2]) > 45) { hit = x; break; }
                run = 0;
            }
            if (hit < 0) continue;
            px[n] = (float)hit + (side ? 1.0f : 0.0f); py[n] = (float)y + 0.5f; keep[n] = 1; n++;
        }
    }
    if (n < 24) return 0;
    double X0 = 0, Y0 = 0, rr = 0;
    for (int pass = 0; pass < 3; pass++) {
        double S[3][3] = {{0}}, T[3] = {0}; int m = 0; float lo = 1e9f, hi = -1e9f;
        for (int i = 0; i < n; i++) if (keep[i]) {
            double v[3] = {px[i], py[i], 1}, b = -((double)px[i] * px[i] + (double)py[i] * py[i]);
            for (int a = 0; a < 3; a++) { for (int c = 0; c < 3; c++) S[a][c] += v[a] * v[c]; T[a] += v[a] * b; }
            m++;
            if (py[i] < lo) lo = py[i];
            if (py[i] > hi) hi = py[i];
        }
        if (m < 24 || hi - lo < 48) return 0;
        double det = S[0][0] * (S[1][1] * S[2][2] - S[1][2] * S[2][1]) - S[0][1] * (S[1][0] * S[2][2] - S[1][2] * S[2][0])
                   + S[0][2] * (S[1][0] * S[2][1] - S[1][1] * S[2][0]);
        if (fabs(det) < 1e-6) return 0;
        double sol[3];
        for (int c = 0; c < 3; c++) {
            double M[3][3]; memcpy(M, S, sizeof M);
            for (int a = 0; a < 3; a++) M[a][c] = T[a];
            sol[c] = (M[0][0] * (M[1][1] * M[2][2] - M[1][2] * M[2][1]) - M[0][1] * (M[1][0] * M[2][2] - M[1][2] * M[2][0])
                    + M[0][2] * (M[1][0] * M[2][1] - M[1][1] * M[2][0])) / det;
        }
        X0 = -sol[0] * 0.5; Y0 = -sol[1] * 0.5;
        double r2 = X0 * X0 + Y0 * Y0 - sol[2];
        if (r2 <= 900) return 0;
        rr = sqrt(r2);
        if (pass < 2) for (int i = 0; i < n; i++) if (keep[i]) {
            double d = sqrt((px[i] - X0) * (px[i] - X0) + (py[i] - Y0) * (py[i] - Y0)) - rr;
            if (fabs(d) > 3) keep[i] = 0;
        }
    }
    int m = 0; double err = 0; float lo = 1e9f, hi = -1e9f;
    for (int i = 0; i < n; i++) if (keep[i]) {
        double d = sqrt((px[i] - X0) * (px[i] - X0) + (py[i] - Y0) * (py[i] - Y0)) - rr; err += d * d; m++;
        if (py[i] < lo) lo = py[i];
        if (py[i] > hi) hi = py[i];
    }
    /* (a third of the edges or more on one circle over most of the rows: a dungeon's own black (the void past a
     * room's floor) gives the other edges) */
    if (m < 40 || m * 3 < n || hi - lo < 96 || err / m > 2.0) return 0;
    if (X0 < ext + 32 || X0 > ext + 224 || Y0 < 16 || Y0 > 176 || rr > 400) return 0;
    /* a hole in the model's black: just outside the circle (3 px) the picture is mostly black all round (early on
     * the circle runs past the model's own edge); inside (6 px) mostly lit. Dark scenery (a house's void round its
     * floor, the Temple of Courage, the Temple of the Ocean King) gave circles without this. */
    int band = 0, bblack = 0, in = 0, ilit = 0;
    for (int a = 0; a < 120; a++) {
        double ca = cos(a * (6.283185307 / 120)), sa = sin(a * (6.283185307 / 120));
        for (int k = 0; k < 2; k++) {
            double rad = k == 0 ? rr - 6 : rr + 3;
            int x = (int)(X0 + rad * ca), y = (int)(Y0 + rad * sa);
            if (x < 0 || x >= w || y < 0 || y >= 192) continue;
            int lum = px_lum(img[(size_t)y * w + x]);
            if (k == 0) { in++; ilit += lum > 45; } else { band++; bblack += lum < 24; }
        }
    }
    if (band < 24 || bblack < band * min_band || in < 12 || ilit * 2 < in) return 0;   /* (60% to follow one; the first frames run past the model's own edge) */
    *cx = (float)X0; *cy = (float)Y0; *r = (float)rr;
    return 1;
}
static int g_iris_grow, g_iris_shut;   /* the iris's hole grew at its last fit (opening); closing near r=0 */
static u64 g_iris_trial, g_iris_rest;   /* an early start on trial (since), the early rule resting (since) */
static float g_iris_trial_r;
int single_iris_near_shut(void) { return g_iris_shut; }
static void edge_cover(void) {
    int gl3d_iris_sides(float *x0, float *x1, int *near_shut);
    g_iris = 0; g_iris_shut = 0;
    int w; const u32 *img = sc_touch_picture(0, &w);
    int ext = (w - 256) / 2;
    static int on, run_on, run_off;
    static u64 gpu_iris_open = ~0ull;   /* when the GPU's iris was last seen with its hole open */
    {
        float ix0, ix1; int shut = 0;
        if (!g_game_ph && ext >= 6 && !single_env.noedgecover && gl3d_iris_sides(&ix0, &ix1, &shut)) {
            g_iris = 1; g_iris_shut = shut;
            /* (the rules below, for the picture read back, let go: held since the iris shut, they closed the
             * sides to a 4:3 frame for a dozen frames once it had opened) */
            on = run_on = 0; g_iris_trial = 0; gpu_iris_open = shut ? ~0ull : g_frames;
            float s = (float)g_ch / 192.0f, dw = w * s, dx = (g_cw - dw) * 0.5f;
            float lx = dx + ix0 * s, rx = dx + ix1 * s;
            if (lx > 0.5f) sc_fill(0, 0, lx + 1.5f, (float)g_ch, 0xFF000000u, 256, 0);
            if (rx < (float)g_cw - 0.5f) sc_fill(rx - 1.5f, 0, (float)g_cw - rx + 2.0f, (float)g_ch, 0xFF000000u, 256, 0);
            return;
        }
        if (gpu_iris_open != ~0ull && g_frames - gpu_iris_open < 24) { on = run_on = 0; return; }   /* (it has just opened wide) */
    }
    u32 dc; memcpy(&dc, &g_io9[0], 4);
    u16 wv; memcpy(&wv, &g_io9[0x44], 2);
    int y0 = wv >> 8, y1 = wv & 0xFF;
    int cine = (dc & 0x2000) && y0 > 8 && y1 > y0 + 40 && y1 <= 192;
    if (ext < 6 || !img || single_env.noedgecover) { on = run_on = 0; return; }
    { int gpu3d_skipped_1x(void); if (!cine && !on && gpu3d_skipped_1x()) { run_on = 0; run_off++; return; } }
    if (!cine) { y0 = 0; y1 = 192; }
    int kl = edge_break(img, w, ext, 0, y0 + 2, y1 - 2), kr = edge_break(img, w, ext, 1, y0 + 2, y1 - 2);
    /* letterboxed: a break on either side; otherwise (a house's closing iris is a black
     * model with a round hole, as big as the DS screen) a break right at the DS
     * screen's edge on both sides */
    /* (on both sides, mirrored: the model sits square in front of the camera; a break
     * on one side only is the scene's own, a wall's edge or a pillar, and covering the
     * sides for it made letterboxed scenes flick to 4:3 now and then) */
    int brk = cine ? (kl >= 0 && kr >= 0 && abs(kl - kr) <= 4) : 0;
    static int lastk;
    if (brk) lastk = kl > kr ? kl : kr;
    if (!cine) {   /* black just inside the iris model's outer vertical edge, lit picture just outside */
        /* The iris model scales down as it closes: on its first frames its outer black boundary sits at
         * column k in [4 .. ext] (outside the 4:3 DS edge) and moves inward toward ext as it shrinks.
         * Scanning symmetric columns k on both sides catches both outdoor and dark-indoor transitions
         * from the very first frame without waiting for the model to reach ext. */
        int best_full = 0, best_corner = 0;
        for (int k = 4; k <= ext + 2; k++) {
            int lit[2] = {0, 0}, hit[2] = {0, 0}, chit[2] = {0, 0};
            for (int y = 0; y < 192; y += 2) {
                u32 lo = px_avg(img, w, y, k - 4, k), li = px_avg(img, w, y, k + 1, k + 5);
                u32 ro = px_avg(img, w, y, w - k, w - k + 4), ri = px_avg(img, w, y, w - k - 5, w - k - 1);
                int llo = px_lum(lo), lli = px_lum(li), lro = px_lum(ro), lri = px_lum(ri);
                if (llo > 28) {
                    lit[0]++;
                    int h = lli < 18 && llo - lli >= 20;
                    hit[0] += h;
                    if (h && (y < 52 || y >= 140)) chit[0]++;
                }
                if (lro > 28) {
                    lit[1]++;
                    int h = lri < 18 && lro - lri >= 20;
                    hit[1] += h;
                    if (h && (y < 52 || y >= 140)) chit[1]++;
                }
            }
            if (lit[0] >= 12 && lit[1] >= 12 && hit[0] * 10 >= lit[0] * 8 && hit[1] * 10 >= lit[1] * 8) {
                best_full = 1;
                break;
            }
            if (chit[0] >= 6 && chit[1] >= 6) best_corner = 1;
        }
        brk = best_full;
        if (!brk && ((kl >= 0 || kr >= 0) || best_corner) && g_frames - g_iris_rest > 120) {
            float fx, fy, fr;
            if (iris_fit_wide(img, w, ext, &fx, &fy, &fr, 0.28f) && fr > 68 && fabsf(fx - (ext + 128)) < 56 && fabsf(fy - 96) < 56) {
                brk = 1;
                if (!g_iris_trial) { g_iris_trial = g_frames; g_iris_trial_r = fr; }
            }
        }
    }
    if (brk) { run_on++; run_off = 0; } else { run_off++; run_on = 0; }
    { static int lg = -1, was; if (lg < 0) lg = getenv("PH_EDGELOG") != NULL;
      if (lg && brk != was) fprintf(stderr, "[edge] f%llu break %d (cine %d, %d %d)\n", (unsigned long long)g_frames, brk, cine, kl, kr);
      was = brk; }
    if (!on && run_on >= (cine ? 3 : 1)) on = 1;
    if (on && run_off >= (cine ? 20 : 12)) on = 0;
    if (!on) g_iris_trial = 0;
    g_iris = 0;
    if (!on) return;
    float s = (float)g_ch / 192.0f, dw = w * s, dx = (g_cw - dw) * 0.5f;
    float cw = dx + ext * s;
    if (!cine) {
        /* the iris: its hole is a circle, so it is carried on across the sides (black
         * outside the circle, the world inside it), not cut off at the DS screen's
         * edges as a 4:3 frame. The circle is measured on the rows where both of its
         * edges are inside the DS screen; while none are, the last one is kept. */
        static float icx, icy, ir; static int iok;
        float cx, cy, r;
        /* (the game moves the hole every other frame: the rate is taken from one change of its size to the next) */
        static float irate; static u64 ichg;
        if (iris_fit(img, w, ext, &cx, &cy, &r) || iris_fit_wide(img, w, ext, &cx, &cy, &r, 0.6f)) {
            if (iok <= 0 || g_frames - ichg > 8) { irate = 0; ichg = g_frames; }
            else if (fabsf(r - ir) > 0.5f) { irate = (r - ir) / (float)(g_frames - ichg); ichg = g_frames; }
            g_iris_grow = irate > 0.5f; icx = cx; icy = cy; ir = r; iok = 6;
            if (g_iris_trial && r < g_iris_trial_r - 6) g_iris_trial = 0;   /* (it shrinks: an iris) */
        } else if (iok > 0 && !(g_iris_grow && g_frames - ichg < 30)) iok--;   /* (an opening one is carried until it passes the corners) */
        if (g_iris_trial && g_frames - g_iris_trial > 8) {   /* (an early start whose circle didn't shrink: not an iris) */
            g_iris_trial = 0; g_iris_rest = g_frames; on = 0; iok = 0; g_iris = 0; return;
        }
        float ir_now = ir + (g_iris_grow ? irate * (float)(g_frames - ichg) : 0);   /* (an opening hole runs on past the picture's corners) */
        { static int lg = -1; if (lg < 0) lg = getenv("PH_EDGELOG") != NULL;
          if (lg) fprintf(stderr, "[iris] f%llu brk %d iok %d c %.1f,%.1f r %.1f now %.1f rate %.2f grow %d\n", (unsigned long long)g_frames, brk, iok, icx, icy, ir, ir_now, irate, g_iris_grow); }
        if (iok > 0 && g_iris_grow) {
            float fx = icx > w * 0.5f ? icx : w - icx, fy = icy > 96 ? icy : 192 - icy;
            if (ir_now * ir_now > fx * fx + fy * fy) { on = 0; iok = 0; g_iris_grow = 0; g_iris_shut = 0; return; }   /* the whole picture is in the hole */
        }
        g_iris = 1;
        g_iris_shut = !g_iris_grow && (iok <= 0 || ir < 38.0f);
        if (iok > 0) {
            float band = s * 0.5f;   /* half a DS row */
            for (float Y = 0; Y < g_ch; Y += band) {
                float y = (Y + band * 0.5f) / s, q = ir_now * ir_now - (y - icy) * (y - icy);
                float l = 1e9f, rr = -1e9f;   /* the hole on this row, canvas x */
                if (q > 0) { float c = sqrtf(q); l = dx + (icx - c) * s; rr = dx + (icx + c) * s; }
                float sl = cw + s * 1.5f, sr = g_cw - cw - s * 1.5f;   /* the side strips: [0, sl) and [sr, g_cw) (and the model's soft edge) */
                if (l >= sl || rr <= 0 || q <= 0) sc_fill(0, Y, sl, band, 0xFF000000u, 256, 0);
                else { if (l > 0) sc_fill(0, Y, l, band, 0xFF000000u, 256, 0); if (rr < sl) sc_fill(rr, Y, sl - rr, band, 0xFF000000u, 256, 0); }
                if (rr <= sr || l >= g_cw || q <= 0) sc_fill(sr, Y, g_cw - sr, band, 0xFF000000u, 256, 0);
                else { if (l > sr) sc_fill(sr, Y, l - sr, band, 0xFF000000u, 256, 0); if (rr < g_cw) sc_fill(rr, Y, g_cw - rr, band, 0xFF000000u, 256, 0); }
            }
            return;
        }
    }
    if (cine && lastk <= ext / 2) {
        /* a model that already fills nearly the whole wide picture (the flashback's
         * swirl ends ~3 px short of its edges): only that last strip is filled, with the
         * model's own colour on each row, not the sides closed to a 4:3 frame */
        int k = lastk + 2;
        for (int y = 0; y < 192; y++) {
            u32 cl = px_avg(img, w, y, k, k + 2) | 0xFF000000u, cr = px_avg(img, w, y, w - k - 2, w - k) | 0xFF000000u;
            sc_fill(0, y * s, dx + k * s, s + 0.5f, cl, 256, 0);
            sc_fill(g_cw - dx - k * s, y * s, dx + k * s, s + 0.5f, cr, 256, 0);
        }
        return;
    }
    /* the scene as the DS frames it: the letterbox's black closes the sides too */
    sc_fill(0, 0, cw, (float)g_ch, 0xFF000000u, 256, 0);
    sc_fill(g_cw - cw, 0, cw, (float)g_ch, 0xFF000000u, 256, 0);
}
/* Spirit Tracks' menu bar (UI 6) at the bottom of the touch screen: on the DS its wooden frame runs from edge to
 * edge of the screen (its bottom corners rounded at the screen's edges), and the Menu tab sits at the right
 * edge. In a wide picture the frame stopped at the DS screen's edges, its top outline cut off, the field showing
 * beside it, and the tab (kept at the window's right edge) hung past the frame's end. As a single-screen game
 * would draw it: the frame runs on to the window's edges. Each row's outer run (the frame's wood, its outline,
 * the rounded corner) is found at the DS screen's edge; the corner pieces go to the window's edges, as the DS
 * has them at its screen's edges, and between them each row carries on in its wood, so the bar is one dock
 * across the bottom and the tab stands on its right end. */
static int g_bar_linger;   /* (the next frames want engine A's 2D layers alone) */
static int bar_wood(u32 c) {   /* the frame's wood, its highlight and its outline */
    int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;   /* (0xAARRGGBB) */
    if (!(c >> 24)) return 0;
    if (r < 40 && g < 40 && b < 40) return 2;   /* outline */
    return r >= 90 && r <= 200 && g < r - 30 && g >= 30 && b < g + 10 && b < 70;
}
static int g_bar_top = 192;   /* the row the menu bar starts at this frame (192: no bar) */
static void st_bar_sides(void) {
    g_bar_top = 192;
    int linger = g_bar_linger;
    static u64 last; if (g_frames - last > 3) linger = 0; last = g_frames;   /* (back from the inventory, a screen of its own: the bar went with the field, and its two ends came back alone) */
    if (g_game_ph || !g_touch_ok || !g_touch_place.wide || g_screen_wide_ext <= 0) { g_bar_linger = 0; return; }
    int gs_ui_mode(void);
    u16 mb; memcpy(&mb, &g_io9[0x6C], 2);
    int mm = (mb >> 14) & 3, mf = (mm == 1 || mm == 2) ? ((mb & 31) > 16 ? 16 : (mb & 31)) : 0;
    /* (and while it slides in, from the moment the field gives way to it: its layer takes a frame to come, and asked for
     * only once the bar stood, the bar rose as narrow as the DS's and its ends jumped to the window's edges; and while it
     * slides away, or as long as the picture takes to go black over it) */
    static int last_ui; int ui = gs_ui_mode(), opens = ui == -1 && last_ui == 1; last_ui = ui;
    if (ui == 6 || opens) linger = 24; else if (linger > 0 && !(mm == 2 && mf > 0 && mf < 16)) linger--;
    if (mm == 2 && mf >= 16 && ui != 6) linger = 0;   /* (gone black: what comes up again has no bar) */
    g_bar_linger = linger;
    if (!linger || job_width(g_job_a2d) != 256) return;
    if (mm == 2 && mf >= 16) return;   /* fully faded to black */
    const u32 *a = g_job_a2d;
    static int s_y0 = 192;
    static u32 s_wood[192][2];
    static int s_n[192][2];
    static int s_in[2];
    int fading = mm == 2 && mf > 0;
    int y0 = 192;
    if (!fading) {
        while (y0 > 100 && bar_wood(a[(y0 - 1) * 256]) && bar_wood(a[(y0 - 1) * 256 + 255])) y0--;
        /* (its top goes all the way across; on the train the corner buttons are pieces of wood for some frames) */
        if (y0 < 192) { const u32 *q = a + (y0 < 191 ? y0 + 1 : y0) * 256; if (!(bar_wood(q[64]) && bar_wood(q[128]) && bar_wood(q[176]))) y0 = 192; }
        s_y0 = y0;
    } else {
        y0 = s_y0;
    }
    g_bar_top = y0;
    if (y0 > 191) return;
    const Placed *p = &g_touch_place;
    float s = p->s, L = p->x + g_screen_wide_ext * s, Rx = p->x + (g_screen_wide_ext + 256) * s;
    if (L <= 0.5f && Rx >= g_cw - 0.5f) return;
    int round = g_hd2d && !g_compare_ds, in[2] = {0};   /* (the 2D filter: the bottom corners are drawn round) */
    int fade_k = fading ? (16 - mf) : 16;
    for (int y = y0; y < 192; y++) {
        const u32 *row = a + y * 256;
        float Y = p->y + y * s, H = s + 0.5f;
        for (int side = 0; side < 2; side++) {
            u32 wood; int n;
            if (!fading) {
                /* the outer run: wood or outline from the DS screen's edge inward */
                n = 0; while (n < 8 && bar_wood(row[side ? 255 - n : n])) n++;
                /* this row's wood: the commonest wood colour of the run (the outline where there is none) */
                u32 c[8]; int cnt[8], nc = 0, best = -1;
                for (int k = 0; k < n; k++) {
                    u32 v = row[side ? 255 - k : k];
                    if (bar_wood(v) != 1) continue;
                    int f = 0; while (f < nc && c[f] != v) f++;
                    if (f == nc) { c[nc] = v; cnt[nc++] = 0; }
                    cnt[f]++;
                }
                for (int f = 0; f < nc; f++) if (best < 0 || cnt[f] > cnt[best]) best = f;
                static u32 last_wood[2] = {0xFF733118u, 0xFF733118u};
                wood = best >= 0 ? c[best] : 0xFF000000u;
                if (best < 0 && bar_wood(row[128]) != 2) wood = last_wood[side];   /* (black only where the outline runs across) */
                if (best >= 0) last_wood[side] = wood;
                s_wood[y][side] = wood;
                s_n[y][side] = n;
            } else {
                wood = s_wood[y][side];
                n = s_n[y][side];
                int rr = (((wood >> 16) & 255) * fade_k) >> 4;
                int gg = (((wood >> 8) & 255) * fade_k) >> 4;
                int bb = ((wood & 255) * fade_k) >> 4;
                wood = 0xFF000000u | ((u32)rr << 16) | ((u32)gg << 8) | (u32)bb;
            }
            /* the window's edge to the run's inner end: the corner piece at the edge, wood after */
            int m = round && y < 184 ? n > 0 : n;   /* (enlarged smooth, the picture's own wood stays: the run's end would cut what is beside it in steps) */
            float x0 = side ? Rx - m * s : 0, x1 = side ? (float)g_cw : L + m * s;
            sc_fill(x0, Y, x1 - x0, H, wood | 0xFF000000u, 256, 0);
            if (!fading) {
                for (int k = 0; k < n && y >= 184; k++) {   /* (the rounded bottom corners: their outline) */
                    u32 v = row[side ? 255 - k : k];
                    if (v == wood || bar_wood(v) != 2) continue;
                    if (round) { in[side]++; continue; }
                    float X = side ? g_cw - (k + 1) * s : k * s;
                    sc_fill(X, Y, s + 0.5f, H, v | 0xFF000000u, 256, 0);
                }
            }
        }
    }
    if (!fading) { s_in[0] = in[0]; s_in[1] = in[1]; }
    else { in[0] = s_in[0]; in[1] = s_in[1]; }
    for (int side = 0; side < 2 && round; side++) {
        if (!in[side]) continue;
        float rad = 8 * s, y0f = p->y + 191 * s - rad;   /* (a quarter of a circle down to the lowest row, which is outline) */
        for (int Y = 0; Y < (int)ceilf(rad); Y++) {
            float d = Y + 0.5f < rad ? Y + 0.5f : rad, w = rad - sqrtf(rad * rad - d * d);
            if (w > 0.25f) sc_fill(side ? g_cw - w : 0, y0f + Y, w, 1, 0xFF000000u, 256, 0);
        }
    }
}
static void place_main_rect(int e, float cx, float top, float height);
static void place_main(int e) { place_main_rect(e, g_cw * 0.5f, 0, (float)g_ch); }
/* the touch screen's picture (3D at high resolution when there is one) at a given height,
 * centred on cx, its top at top */
static void place_main_rect(int e, float cx, float top, float height) {
    double t0 = sc_cp_on() ? host_seconds() : 0;
    int w; const u32 *img = sc_touch_picture(e, &w);
    float s = height / 192.0f;
    float dw = w * s, dx = cx - dw * 0.5f;
    const u32 *gpu2d_hd_picture(int *w, int *h, int *scale);
    int hw, hh, hs;
    int gpu2d_hd_gl(int *w, int *h, int *scale);
    if (e == 0 && g_split_ok && !g_mainl.on && gpu2d_hd_gl(&hw, &hh, &hs) && hw == w * hs) {
        /* the high-resolution picture never leaves the graphics card */
        g_mainl.px = NULL; g_mainl.w = hw; g_mainl.h = hh; g_mainl.x = dx; g_mainl.y = top; g_mainl.dw = dw; g_mainl.dh = height; g_mainl.on = 1; g_mainl.gl = 1; g_mainl.soft = 0;
        g_touch_place = (Placed){dx, top, s, w, 192, e, g_screen_wide_ext > 0};
        g_touch_ok = 1;
        return;
    }
    double th = host_seconds();
    const u32 *hd = e == 0 ? gpu2d_hd_picture(&hw, &hh, &hs) : NULL;
    perf_add(PF_HDPIC, host_seconds() - th);
    double t1 = sc_cp_on() ? host_seconds() : 0; g_cp[2] += t1 - t0;
    if (hd && hw == w * hs) sc_main_layer(hd, hw, hh, dx, top, dw, height);   /* the 3D at high resolution */
    else sc_main_layer(img, w, 192, dx, top, dw, height);
    g_touch_place = (Placed){dx, top, s, w, 192, e, g_screen_wide_ext > 0};
    g_touch_ok = 1;
    if (sc_cp_on()) g_cp[1] += host_seconds() - t1;
}

/* a click on the port's HUD (canvas pixels): done here, not passed to the game */
int single_click(float cx, float cy) {
    for (int i = 0; i < g_nhit; i++) {
        const HudHit *t = &g_hit[i];
        if (cx < t->x || cx >= t->x + t->w || cy < t->y || cy >= t->y + t->h) continue;
        if (t->what == HUD_MINI) g_mini_hidden ^= 1;
        else if (t->what == HUD_MAP) g_hud_press = 8;
        else if (t->what == HUD_SETTINGS) g_settings_req = 1;
        else if (t->what >= HUD_SHIP) assist_yard_click(t->what - HUD_SHIP);
        else if (t->what >= HUD_TRAIN) assist_train_click(t->what - HUD_TRAIN);
        else if (t->what >= HUD_SHOP) assist_shop_click(t->what - HUD_SHOP);
        else if (t->what >= HUD_FROG && t->what < HUD_FROG + 8) assist_frog_click(t->what - HUD_FROG);
        else if (t->what == HUD_FROG + 9) assist_frog_click(-1);
        return 1;
    }
    return 0;
}
int single_hud_keys(void) { return g_hud_press > 0 ? 1 << 7 : 0; }
void single_hud_map(void) { g_hud_press = 8; }   /* as a click on the Map button (selftest.c) */   /* D-pad down: the map, on foot and at sea */

/* ONE CAMERA: the whole scene from one camera (gpu3d.c), the newest picture (each
 * frame's render is the whole view now), at high resolution when there is one; the
 * game's text boxes from either screen at reading size, and the HUD as in play */
int g_one_camera = 1;   /* 0 two halves, 1 one camera, 2 seam camera; the frontend sets it from settings (PH 1, ST 2) */
int g_seam_cam;   /* this frame: the seam camera */
static int g_seam_k = 0;   /* the screen whose list it draws (0 upper: view moved down; 1 lower: moved up). The upper:
                            * Spirit Tracks poses a big boss per screen (Stagnox), and the upper screen's pose is the one
                            * that reads right from further away */
static float g_union_params[3] = {2, 2, 1};
/* the seam camera's framing outside the opening: scale 2 centred on the seam takes in exactly what both screens
 * showed (the opening's flight keeps 1.5); the harness's "seam S CY K" sets it (K -1: the scene's own choice) */
float g_seam_scale = 2.0f, g_seam_cy = 1.0f; int g_seam_force_k = -1;
static u32 *g_ocbuf; static size_t g_ocn;

static void camera_reserve(size_t n) {
    if (n <= g_ocn) return;
    free(g_ocbuf);
    g_ocbuf = malloc(n * sizeof *g_ocbuf);
    g_ocn = g_ocbuf ? n : 0;
}

/* Shared scratch survives until the next camera conversion. */
const u32 *sc_camera_pixels(int stride, const u16 src[][stride], int x0, int w, int h, u32 background) {
    camera_reserve((size_t)w * h);
    if (!g_ocbuf) return NULL;
    for (int y = 0; y < h; y++) {
        const u16 *row = src[y] + x0;
        u32 *out = g_ocbuf + (size_t)y * w;
        for (int x = 0; x < w; x++)
            out[x] = (row[x] & 0x8000) ? rgb555(row[x]) : background;
    }
    return g_ocbuf;
}

const u32 *sc_text_box_of(const u32 *img, int *w, int *h) {
    int x0 = 256, y0 = 192, x1 = -1, y1 = -1;
    for (int y = 0; y < 192; y += 2) for (int x = 0; x < 256; x += 2)
        if (img[y * 256 + x] >> 24) { if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; }
    if (x1 < 0 || x1 - x0 < 120 || y1 - y0 < 24 || y1 - y0 > 110) return NULL;
    return sc_message_box(img, w, h);
}
/* one screen's 3D shot as the whole picture (the opening at sea, the title): the
 * high-resolution render when the latest render was that screen's, else the DS-size one */
/* THE SPIRIT FLUTE (Spirit Tracks): the upper screen is the picture here (engine A's: the 3D of Link playing and the row of
 * pipes in 2D), shown as the field is, at the canvas's height and as wide as the 3D was drawn (widescreen), the 3D at the
 * high resolution chosen. The single-screen pass doesn't draw a wide picture of the upper screen, so it is put together
 * here: the 3D engine's latest picture, then engine A's 2D layers (a layer job at the wide width) over it. */
enum { POV_LIVE = -1 };
static int pov_card(int k, int pov, float ox, float oy, float dw, float dh);
static void place_flute(int touch) {
    extern u16 g_3d_hd[2][192 * HD_SMAX][448 * HD_SMAX]; extern u16 g_3d_wide[192][WIDE_WMAX];
    extern int g_3d_hd_w[2], g_3d_hd_s[2], g_hd_back, g_hd_front, g_3d_wide_ext; extern u64 g_hd_used;
    g_hd_used = g_frames;   /* (keep the high-resolution 3D rendered) */
    float s = (float)g_ch / 192.0f;
    int w = g_s3d_w[0];
    if (w < 256 || w > WIDE_WMAX) { w = 256 + 2 * g_3d_wide_ext; if (w > WIDE_WMAX) w = WIDE_WMAX; }
    if (!pov_card(0, 1, (g_cw - w * s) * 0.5f, 0, w * s, (float)g_ch)) {
        gpu3d_hd_need();
        int hb = g_3d_hd_s[g_hd_back] >= 2 ? g_hd_back : g_hd_front, S = g_3d_hd_s[hb];
        if (S >= 2 && g_3d_hd_w[hb] >= 256 * S) {
            int hw = g_3d_hd_w[hb], hh = 192 * S; w = hw / S;
            const u32 *pixels = sc_camera_pixels(448 * HD_SMAX, g_3d_hd[hb], 0, hw, hh, 0xFF000000u);
            if (!pixels) return;

            sc_main_layer(pixels, hw, hh, (g_cw - w * s) * 0.5f, 0, w * s, (float)g_ch);
        } else {   /* (no high-resolution 3D: the DS-sized one, as wide as it was drawn) */
            w = 256 + 2 * g_3d_wide_ext; if (w > WIDE_WMAX) w = WIDE_WMAX;
            const u32 *pixels = sc_camera_pixels(WIDE_WMAX, g_3d_wide, 0, w, 192, 0xFF000000u);
            if (!pixels) return;

            sc_main_layer(pixels, w, 192, (g_cw - w * s) * 0.5f, 0, w * s, (float)g_ch);
        }
    }
    int jw = job_width(g_job_flute);
    if (jw >= 256) ROLE(R2D_UI, sc_blit(g_job_flute, jw, 192, 0, 0, jw, 192, (g_cw - jw * s) * 0.5f, 0, jw * s, (float)g_ch, 256, 0, 0, 1));
    g_touch_place = (Placed){(g_cw - w * s) * 0.5f, 0, s, w, 192, touch, w > 256};   /* (the pointer slides the pipes: the touch screen's touches) */
    g_touch_ok = 1;
    /* The touch screen's text box (nightly 7, the Lokomo duets: "I'm going to start by teaching you how to play the
     * Spirit Flute" and the rest of the lesson are on the touch screen, which this view leaves out: the lesson wasn't
     * shown at all). Drawn at the foot of the picture as other views draw that screen's box, from the box's own sprites
     * (assist_st_touch_msgbox; Action taps it there to turn the page) */
    {   int r[4]; int assist_st_touch_msgbox(int r[4]);
        if (!g_game_ph && assist_st_touch_msgbox(r)) {
            static u32 tmp[256 * 192];
            for (int eng = 0; eng < 2; eng++) {
                const u32 *im = g_s2d[eng][1]; int lit = 0;
                memset(tmp, 0, sizeof tmp);
                for (int y = r[1]; y < r[3]; y++) for (int x = r[0]; x < r[2]; x++) { tmp[y * 256 + x] = im[y * 256 + x]; lit += (im[y * 256 + x] >> 24) != 0; }
                if (lit < (r[2] - r[0]) * (r[3] - r[1]) / 2) continue;
                int bw, bh; const u32 *box = sc_message_box(tmp, &bw, &bh);
                if (!box) continue;
                float bs = (float)g_ch / 192.0f * 0.8f;
                if (bw * bs > g_cw * 0.62f) bs = g_cw * 0.62f / bw;
                ROLE(R2D_UI, sc_blit(box, bw, bh, 0, 0, bw, bh, (g_cw - bw * bs) * 0.5f, g_ch * 0.96f - bh * bs, bw * bs, bh * bs, 250, 0, 0, 1));
                break;
            }
        }
    }
}
/* Screen k's high-resolution 3D as the main picture without leaving the graphics card (Crayk's fight: both
 * screens 3D in turn). The same buffer place_view picks, put through the card's composition with every pixel
 * marked "3D, nothing over it" (kind 1), so it shows the 3D alone, as place_view does. place_view read the
 * picture back from the card, converted it and sent it back every frame: at 8x, 25 ms a frame (reported as
 * lag). 0: not on the card (the software renderer, no window on the card): place_view then. */
static int pov_card(int k, int pov, float ox, float oy, float dw, float dh) {
    int glshow_active(void);
    int glshow_hd_compose(int slot, const u32 *lo, int W, int ext, const u8 *mk, const u8 *bl, int *w, int *h, int *scale);
    extern int g_3d_hd_card[2], g_3d_hd_w[2], g_3d_hd_s[2], g_hd_back, g_hd_front; extern u64 g_hd_used;
    if (!g_split_ok || g_mainl.on || !glshow_active()) return 0;
    g_hd_used = g_frames;   /* (keep it rendered) */
    /* A negative screen selects the live engine A view on the map. Unlike
     * the two-camera scenes this one never alternates between screens. */
    int live = k == POV_LIVE;
    if (live) k = 0;
    int w = live ? 256 + 2 * g_3d_wide_ext : g_s3d_w[k], other = k ^ 1;
    if (w < 256 || w > 448) return 0;
    int latest = live || g_s3d_frame[other] == ~0ull || g_s3d_frame[k] >= g_s3d_frame[other];
    /* pov == 1: latest in g_hd_front, prev in g_hd_back (Crayk, Malladus, one-camera, flute).
     * pov == 0: latest in g_hd_back (fallback front), prev in g_hd_front (salvage, fishing, title). */
    int prev_slot = pov ? g_hd_back : g_hd_front;
    int prev = !latest && g_s3d_frame[k] != ~0ull && g_s3d_frame[other] - g_s3d_frame[k] <= 2 && g_3d_hd_card[prev_slot];
    if (!latest && !prev) return 0;
    int hb = prev ? prev_slot : (pov ? g_hd_front : (g_3d_hd_card[g_hd_back] ? g_hd_back : g_hd_front));
    if (!g_3d_hd_card[hb]) return 0;
    (void)g_3d_hd_w; (void)g_3d_hd_s;
    static u8 mk[448 * 192 * 4], bl[448 * 192 * 4]; static int made;
    if (!made) { for (int i = 0; i < 448 * 192; i++) mk[i * 4] = 1; made = 1; }
    int pw, ph, ps, slot = hb;
    {   /* the seam camera draws this screen's list alone: its pictures are smoothed as the field's are (interp3d.c) */
        extern int g_frame_rate, g_3d_skip_parity; int interp3d_show(double frac); double frontend_present_frac(void);
        if (g_frame_rate && !live && latest && g_seam_cam && !g_game_ph && g_3d_skip_parity >= 0 && g_frames - g_s3d_frame[other] > 8) {
            int i = interp3d_show(frontend_present_frac());
            if (i == 2) slot = 2; else if (i == 1 && g_3d_hd_card[g_hd_back]) slot = g_hd_back;
        }
    }
    if (!glshow_hd_compose(slot, NULL, w, (w - 256) / 2, mk, bl, &pw, &ph, &ps) &&
        (slot == hb || !glshow_hd_compose(hb, NULL, w, (w - 256) / 2, mk, bl, &pw, &ph, &ps))) return 0;
    g_mainl.px = NULL; g_mainl.w = pw; g_mainl.h = ph; g_mainl.x = ox; g_mainl.y = oy; g_mainl.dw = dw; g_mainl.dh = dh;
    g_mainl.on = 1; g_mainl.gl = 1; g_mainl.soft = 0;
    return 1;
}
/* ONE SCREEN AFTER ANOTHER (Spirit Tracks). On the DS the map slides over the touch screen while the other one goes on
 * showing the field; on one screen it came down over black, after a cut to black, and went the same way. While it slides,
 * the field stays behind it: on its way in, the last picture of the field as it was (the frontend keeps it); on its way
 * out, the field itself, live. The column beside it comes and goes with it. The other screens the game swaps at once
 * melt into each other in a few frames (those it fades itself are left alone: there is only black to melt). */
extern float g_mini_cut;   /* (how much of the map is drawn: gl3d_show.c) */
static u64 g_map_gone, g_bar_gone;
static int g_map_bare, g_map_out;   /* the map's rows still to come, of 192; it is going away */
static struct { int kind, phase, t, seen, dark; float side; u64 at; int n; float r[4][5]; } g_veil = {.n = -1};
enum { V_NONE, V_OPEN, V_MELT, V_CLOSE };
static void map_slide(void) {
    int gs_ui_mode(void);
    static int whole; static u64 last;
    if (g_frames - last > 3) whole = 0;
    last = g_frames;
    u16 v; memcpy(&v, &g_io9[0x412], 2);   /* (the touch screen's backgrounds go down with it; the map of the rails too, over a
                                            * band of nothing and its own places wrapped round) */
    int moving = gs_ui_mode() == -1;
    g_map_bare = moving && v <= 192 ? v : 0;
    if (moving && g_map_gone && g_frames - g_map_gone < 16) { g_map_bare = 192; g_map_out = 1; return; }   /* (the rails' map: the
                            * field has its screen back already, and the two take turns for some frames) */
    if (!g_map_bare) whole = 1;
    g_map_out = whole && g_map_bare;
}
static void veil_rect(float x, float y, float w, float h, float k) {
    if (w <= 0 || h <= 0 || k <= 0) return;
    float *r = g_veil.r[g_veil.n++]; r[0] = x; r[1] = y; r[2] = w; r[3] = h; r[4] = k > 1 ? 1 : k;
}
u64 g_menu_at;   /* the last frame the menu's bar or a map was up */
/* THE CORNER BUTTONS AS THE MENU OPENS. The game loads the bar's pictures over the buttons' own while it still shows them
 * (from the card that took longer than they last; here it is done at once): on the train "Menu" and "Ruta" were pieces of
 * wood for ten frames. The world stands still by then, so the last picture stays over those corners until the buttons'
 * pieces give way to the bar's. */
static void veil_corners(int ui) {
    static u8 was[128 * 8]; static u64 at, since; static int last;
    u16 pw; memcpy(&pw, &g_io9[0x304], 2);
    const u8 *oam = &g_oam[pw & 0x8000 ? 0x400 : 0];
    if (ui == 1) { memcpy(was, oam, sizeof was); at = g_frames; }
    if (ui == -1 && last == 1) since = g_frames;
    last = ui;
    if (ui != -1 || g_frames - since > 16 || since - at > 2 || !g_touch_ok || !g_touch_place.wide) return;
    static const u8 W[3][4] = {{8, 16, 32, 64}, {16, 32, 32, 64}, {8, 8, 16, 32}}, HH[3][4] = {{8, 16, 32, 64}, {8, 8, 16, 32}, {16, 32, 32, 64}};
    int box[2][3] = {{0, 192, 0}, {0, 192, 0}};   /* how far in from its side, its top, how many pieces */
    for (int i = 0; i < 128; i++) {
        u16 a[3]; memcpy(a, oam + i * 8, 6);
        if ((a[0] & 0x300) == 0x200 || (a[0] >> 14) == 3) continue;
        int y = a[0] & 255, x = a[1] & 511, sh = a[0] >> 14, sz = a[1] >> 14, w = W[sh][sz];
        if (x >= 256) x -= 512;
        if (y < 160 || y >= 192 || y + HH[sh][sz] < 184) continue;
        int side = x >= 192 ? 1 : x + w <= 64 ? 0 : -1;
        if (side < 0) continue;
        int old = 0;
        for (int j = 0; j < 128 && !old; j++) {
            u16 b[3]; memcpy(b, was + j * 8, 6);
            old = a[1] == b[1] && (a[2] & 0x3FF) == (b[2] & 0x3FF) && abs(y - (b[0] & 255)) <= 4;
        }
        if (!old) continue;   /* (the bar's: its own pieces) */
        int in = side ? 256 - x : x + w;
        if (in > box[side][0]) box[side][0] = in;
        if (y < box[side][1]) box[side][1] = y;
        box[side][2]++;
    }
    float s = g_touch_place.s;
    for (int k = 0; k < 2; k++) if (box[k][2]) {
        float w = box[k][0] * s, y = (box[k][1] - 1) * s;
        veil_rect(k ? g_cw - w : 0, y, w, g_ch - y, 1);
    }
}
static u64 g_bar_gone;   /* when the bar went at once (Save: it doesn't slide) */
static void veil_step(const u32 *top) {
    { static u64 clock; if (g_frames < clock) g_menu_at = g_map_gone = g_bar_gone = 0; clock = g_frames; }   /* (a save state) */
    { int ui = game_ui_mode(); if (ui == 2 || ui == 6 || ui == 8) g_menu_at = g_frames; }
    const char *c = g_ctx_name ? g_ctx_name : "";
    int kind = g_game_ph || g_compare_ds || game_mode() != 2 ? 0 : !strncmp(c, "field", 5) || !strcmp(c, "panel") ? 1 : !strcmp(c, "map") ? 2 : !strcmp(c, "menu") ? 3 : 0;
    u16 ma, mb; memcpy(&ma, &g_io9[0x6C], 2); memcpy(&mb, &g_io9[0x46C], 2);
    int fade = ((ma >> 14) == 2 && (ma & 31) > 13) && ((mb >> 14) == 2 && (mb & 31) > 13);
    int dark = fade || (kind > 1 && sc_black_share(top) >= 99 && sc_black_share(g_job_touch) >= 99);
    float H = (float)g_ch, W = (float)g_cw, mw = 256 * H / 192.0f;
    int cont = g_frames - g_veil.at <= 2;
    g_veil.at = g_frames; g_veil.n = 0;
    if (!kind) { g_veil.phase = V_NONE; g_veil.kind = 0; g_veil.dark = 1; g_veil.n = -1; return; }
    if (!cont || !g_veil.kind) g_veil.phase = V_NONE;
    else if (kind != g_veil.kind && g_map_gone && g_frames - g_map_gone < 16) {}
    else if (kind != g_veil.kind && g_veil.phase != V_OPEN) {
        if (kind == 1 && g_veil.kind == 2 && g_map_out) g_map_gone = g_frames;
        g_veil.phase = g_veil.dark ? V_NONE : g_veil.kind == 1 ? V_OPEN : V_MELT; g_veil.t = g_veil.seen = 0;
    } else if (kind == 1 && g_veil.phase == V_OPEN) { g_veil.phase = V_MELT; g_veil.t = 0; }
    if (kind == 2 && g_map_out && g_veil.phase == V_NONE && g_veil.kind == 2 && g_veil.side <= 0) { g_veil.phase = V_CLOSE; g_veil.t = 0; }
    g_veil.kind = kind;
    if (!g_map_out) g_veil.side = 0;
    int t = g_veil.t++;
    if (g_veil.phase == V_OPEN) {
        if (kind == 2 && g_map_bare && g_map_bare < 192) g_veil.seen = 1;
        if (!g_veil.seen && (kind == 2 ? g_map_bare >= 192 : dark) && t < 20) veil_rect(0, 0, W, H, 1);   /* (nothing there yet) */
        else if (!g_veil.seen) { g_veil.phase = V_MELT; t = 0; g_veil.t = 1; }
        else if (kind != 2 || !g_map_bare) g_veil.phase = V_NONE;
        else {
            float k = g_map_bare / 192.0f, y = (192 - g_map_bare) * H / 192.0f;
            veil_rect(0, y, mw, H - y, 1);
            veil_rect(mw, 0, W - mw, H, k * k * (3 - 2 * k));
        }
    }
    if (g_veil.phase == V_CLOSE) {   /* (the column alone: the map is drawn over the field) */
        float k = 1 - (t + 1) / 14.0f;
        if (k > 0) veil_rect(mw, 0, W - mw, H, k * k * (3 - 2 * k)); else { g_veil.phase = V_NONE; g_veil.side = 1; }
    }
    if (g_veil.phase == V_MELT) {
        float k = 1 - (t + 1) / 11.0f;
        if (k > 0) veil_rect(0, 0, W, H, k * k * (3 - 2 * k)); else g_veil.phase = V_NONE;
    }
    {
        static int bar = 192;
        if (kind == 1 && cont && bar <= 176 && g_bar_top >= 190 && !dark && g_veil.phase == V_NONE && !g_veil.dark) {
            g_bar_gone = g_frames; g_veil.phase = V_MELT; g_veil.t = 1; veil_rect(0, 0, W, H, 0.97f);
        }
        bar = kind == 1 ? g_bar_top : 192;
    }
    if (kind == 1 && g_veil.phase == V_NONE) veil_corners(game_ui_mode());
    if (g_veil.phase == V_NONE) g_veil.dark = dark;   /* (of the picture kept) */
}
/* what of the picture kept goes over this one: n parts (x, y, w, h, strength), 0: keep this picture; -1: neither */
int single_veil(float r[4][5]) {
    if (g_frames - g_veil.at > 2) return -1;
    if (g_veil.n > 0) memcpy(r, g_veil.r, sizeof g_veil.r);
    return g_veil.n;
}
/* The map pauses movement but the game still submits the upper camera.
 * Centre its HD image behind the rounded aperture of the side panel. */
static void map_panel(const u32 *top, float mw) {
    float col = g_cw - mw, pw = col - g_ch * 0.05f;
    float ph = fminf(pw * 0.85f, g_ch * 0.54f);
    float x = mw + (col - pw) * 0.5f, y = g_ch * 0.04f;
    int panel = col > g_ch * 0.2f;
    int hd = 0;
    if (!g_game_ph && g_map_out) {   /* (going away: the field behind it) */
        float s = g_ch / 192.0f, w = (256 + 2 * g_3d_wide_ext) * s;
        if (pov_card(POV_LIVE, 1, (g_cw - w) * 0.5f, 0, w, (float)g_ch)) { g_mini_cut = (192 - g_map_bare) / 192.0f; return; }
    }
    if (panel && !g_game_ph && !g_compare_ds && (game_ui_mode() == 2 || game_ui_mode() == 8 || game_ui_mode() == -1)) {
        float s = fmaxf(pw / 212.0f, ph / 160.0f);
        float w = (256 + 2 * g_3d_wide_ext) * s;
        hd = pov_card(POV_LIVE, 1, x + (pw - w) * 0.5f, y + ph * 0.5f - 96 * s, w, 192 * s);
    }
    if (hd) {
        /* Only the right column is uncovered. Avoid an opaque full-screen
         * backdrop over the live view, including on ultrawide canvases. */
        float b = g_ch * 0.006f, r = g_ch * 0.02f;
        sc_fill(mw, 0, col, (float)g_ch, 0xFF28261Du, 256, 0);
        sc_fill(x-b, y-b, pw+2*b, ph+2*b, 0xFFAA9156u, 256, r+b);
        for (int j = (int)ceilf(y); j < (int)(y+ph); j++) {
            float dy = fmaxf(0, r - fminf(j+0.5f-y, y+ph-j-0.5f));
            float inset = r - sqrtf(fmaxf(0, r*r - dy*dy));
            int l = (int)ceilf(x+inset), right = (int)(x+pw-inset);
            if (right > l) memset(g_canvas + j*g_cw + l, 0, (size_t)(right-l)*4);
        }
    } else {
        sc_backdrop_blur(top, 256, 192, 150);
        if (panel) sc_framed(top, 256, 192, 0, 0, 256, 192, x, y, pw, pw * 0.75f, 256);
    }
}
static void place_view_at(int k, int pov, float ox, float oy, float dw, float dh);
static void place_view(int k, float ox, float oy, float dw, float dh) { place_view_at(k, 0, ox, oy, dw, dh); }
/* pov: the buffers as Crayk's fight has them (the picture this frame shows in the front buffer, the one
 * before in the back one: the other way round showed each screen's picture in the other's place) */
static void place_view_at(int k, int pov, float ox, float oy, float dw, float dh) {
    if (pov_card(k, pov, ox, oy, dw, dh)) return;
    int w = g_s3d_w[k];
    extern u16 g_3d_hd[2][192 * HD_SMAX][448 * HD_SMAX];
    extern int g_3d_hd_w[2], g_3d_hd_s[2], g_hd_back, g_hd_front; extern u64 g_hd_used;
    g_hd_used = g_frames;   /* (keep it rendered) */
    int other = k ^ 1, latest = g_s3d_frame[other] == ~0ull || g_s3d_frame[k] >= g_s3d_frame[other];
    /* with 3D on both screens the game draws them in turn: on the other screen's frames this screen's high-resolution
     * picture is the one before (the front buffer), not the DS-sized one. Fishing showed the DS-sized picture on every
     * other frame, which read as a lower resolution than the rest of the game (reported) */
    int prev = !latest && g_s3d_frame[k] != ~0ull && g_s3d_frame[other] - g_s3d_frame[k] <= 2 && g_3d_hd_s[pov ? g_hd_back : g_hd_front] >= 2;
    if (latest || prev) {
        gpu3d_hd_need();   /* (... and brought back to memory) */
        int hb = prev ? g_hd_front : g_3d_hd_s[g_hd_back] >= 2 ? g_hd_back : g_hd_front;
        if (pov) hb = prev ? g_hd_back : g_hd_front;
        int S = g_3d_hd_s[hb];
        if (single_env.viewlog) fprintf(stderr, "[view] f%llu k %d S %d hw %d w %d\n", (unsigned long long)g_frames, k, S, g_3d_hd_w[hb], w);
        if (S >= 2 && g_3d_hd_w[hb] == w * S) {
            int hw = w * S, hh = 192 * S;
            const u32 *pixels = sc_camera_pixels(448 * HD_SMAX, g_3d_hd[hb], 0, hw, hh, 0xFF000000u);
            if (pixels) {

                sc_main_layer(pixels, hw, hh, ox, oy, dw, dh);
                return;
            }
        }
    }
    sc_main_layer(g_s3d[k], w, 192, ox, oy, dw, dh);
}
/* THE SALVAGE ARM (sea_salvage): the game draws the dive on both screens in turn from one camera, and parts of the
 * scene (the lit water above the arm) only on every other picture: on the DS's two screens the eye mixes the two
 * into a half-lit sea. One camera, or one screen's pictures, showed them one after the other: the sea flashed light
 * and dark every frame (reported, "flickering textures"). Here the two latest pictures (high resolution when they
 * are, the same size) are mixed half and half, which is what the DS shows to the eye. */
static void place_blend_view(float ox, float oy, float dw, float dh) {
    extern u16 g_3d_hd[2][192 * HD_SMAX][448 * HD_SMAX];
    extern int g_3d_hd_w[2], g_3d_hd_s[2], g_hd_back, g_hd_front; extern u64 g_hd_used;
    g_hd_used = g_frames;
    gpu3d_hd_need();
    int a = g_hd_back, b = g_hd_front, S = g_3d_hd_s[a];
    if (S >= 2 && g_3d_hd_s[b] == S && g_3d_hd_w[a] == g_3d_hd_w[b]) {
        int hw = g_3d_hd_w[a], hh = 192 * S;
        size_t n = (size_t)hw * hh;
        camera_reserve(n);
        if (g_ocbuf) {
            for (int y = 0; y < hh; y++) {
                const u16 *r = g_3d_hd[a][y], *q = g_3d_hd[b][y]; u32 *o = g_ocbuf + (size_t)y * hw;
                for (int x = 0; x < hw; x++) {
                    u32 c1 = (r[x] & 0x8000) ? rgb555(r[x]) : 0xFF000000u, c2 = (q[x] & 0x8000) ? rgb555(q[x]) : 0xFF000000u;
                    o[x] = 0xFF000000u | (((c1 & 0xFEFEFEu) >> 1) + ((c2 & 0xFEFEFEu) >> 1));
                }
            }
            sc_main_layer(g_ocbuf, hw, hh, ox, oy, dw, dh);
            return;
        }
    }
    int w = g_s3d_w[1];
    if (g_s3d_w[0] == w) {   /* (DS-sized pictures: the two screens' own) */
        size_t n = (size_t)w * 192;
        camera_reserve(n);
        if (g_ocbuf) {
            for (size_t i = 0; i < n; i++) g_ocbuf[i] = 0xFF000000u | (((g_s3d[0][i] & 0xFEFEFEu) >> 1) + ((g_s3d[1][i] & 0xFEFEFEu) >> 1));
            sc_main_layer(g_ocbuf, w, 192, ox, oy, dw, dh);
            return;
        }
    }
    sc_main_layer(g_s3d[1], w, 192, ox, oy, dw, dh);
}
/* Remarks over the map (Spirit Tracks: Zelda on the train, "Watch out!", "Oof!"; Phantom
 * Hourglass: Linebeck at sea, "Course set! Let's go!", "Enemy sighted!"): on the DS a pale,
 * see-through box across the bottom of the upper screen, over the map. In the corner map it
 * would be a smudge, so while it is up it is shown on its own, readable: ST at the top of the
 * view under the hearts, PH at the bottom centre (playtest: more room there at sea; the top
 * has the hearts, the sailing panel and the chart). Found by colour: the box's rows are
 * near-white, the map's never are. */
static u32 g_remark[256 * 56];
int g_remark_shown;   /* (test: the frame a remark was last drawn) */
int g_remark_text;    /* (test: 1 when it was drawn from the game's text, 0 when cut from the picture) */
int g_remark_sprites; /* ST: still readable from the text sprites even when hidden on the map */
/* PH: the remark drawn again from its text, in the game's dialogue font at the port's size,
 * crisp at any window size. The line is the one the game last looked up in sea.bmg
 * (dialogue_recent; Linebeck's remarks are messages 136-164), checked against the words on
 * the DS screen by their width so a stale lookup is never shown. Colour codes: 0 the ink,
 * any other red (the DS shows "Leap" in "Hazard ahead! Leap it!" red). */
int sc_remark_seg(float x, float y, float px, const char *line, int draw) {
    char buf[256]; int n = 0; u32 col = 0xFF2A241Au; float pen = 0;
    for (const char *q = line;; q++) {
        if (*q == 1 || !*q || *q == '\n' || n == (int)sizeof buf - 1) {
            buf[n] = 0;
            if (n) pen += draw ? sc_draw_text(x + pen, y, px, buf, col, 256) : sc_text_width(buf, px);
            n = 0;
            if (*q == 1 && q[1]) { col = q[1] == '0' ? 0xFF2A241Au : 0xFFC8281Eu; q++; continue; }
            if (!*q || *q == '\n') break;
        }
        buf[n++] = *q;
    }
    return (int)ceilf(pen);
}
/* once a remark is drawn from its text, the DS's own box (sprites on the top screen) is
 * hidden from the corner map while it stays up (assist.c): g_remark_latch holds the
 * lookup it was matched to; a new lookup lets one frame through to be checked again */
int g_remark_latch; u64 g_remark_latch_at;
/* the file the remark comes from: PH sea.bmg; ST any file (Zelda on the train, a call from off screen in a
 * village: "Heeeeeey! Link! Over here!"), tried from the latest lookup back, matched by the words' width */
const char *g_remark_fname = "sea";
const char *g_remark_force_file;   /* (test: remarkforce FILE N) */
static const char *remark_file(void) { return g_remark_fname; }
/* A message's pages: a blank line starts a page, and a page holds at most three lines (the
 * game's own paging, tools/dialogue/bmg.py pages()). The remark shows one page at a time, the
 * one the DS's bubble holds now. */
typedef struct { const char *ln[3]; int nl, w; } RPage;
static int remark_pages(const char *t, RPage *pg, int max) {
    int np = 0;
    const char *q = t;
    while (*q && np < max) {
        RPage *p = &pg[np]; p->nl = 0; p->w = 0;
        while (*q && p->nl < 3) {
            if (*q == '\n') { q++; if (p->nl) break; continue; }   /* (a blank line: the page ends) */
            p->ln[p->nl++] = q;
            const char *e = strchr(q, '\n');
            int w = sc_remark_seg(0, 0, 1.0f, q, 0); if (w > p->w) p->w = w;
            q = e ? e + 1 : q + strlen(q);
            if (e && e[1] == '\n') break;
        }
        if (p->nl) np++;
    }
    return np;
}
/* the DS bubble's words as the game draws them now (its sprites, hidden or not: palette 15,
 * priority 0, on the top screen's lower part): their width in DS pixels and number of lines */
/* The DS bubble's words (palette 15, priority 0 sprites on the upper screen): their ink's width and
 * line count, read from the sprites even while the port hides them. Phantom Hourglass's bubbles sit in
 * the screen's lower third; Spirit Tracks puts a bubble wherever its speaker is on the map (the castle's
 * guards, a call from across the village), so there it is looked for over the whole screen. */
static int remark_scan(int *w, int *lines, int *bounds) {
    int gpu2d_obj_image(int e, int i, u32 *out, int maxw, int maxh, int *pw, int *ph);
    static u8 rows[80]; static u32 img[64 * 64];
    int e = gpu_a_on_top() ? 0 : 1, x0 = 999, x1 = -1, ytop = 999, miny = g_game_ph ? 120 : -64;
    memset(rows, 0, sizeof rows);
    if (bounds) memset(g_remark, 0, sizeof g_remark);
    for (int pass = 0; pass < 2; pass++)
    for (int i = 0; i < 128; i++) {
        const u8 *o = &g_oam[(e ? 0x400 : 0) + i * 8];
        int a0 = o[0] | o[1] << 8, a1 = o[2] | o[3] << 8, a2 = o[4] | o[5] << 8;
        if (!(a0 & 0x100) && (a0 & 0x200)) continue;
        int y = a0 & 0xFF; if (y >= 192) y -= 256;
        if ((a2 >> 12) != 15 || ((a2 >> 10) & 3) != 0 || y < miny) continue;
        if (!pass) { if (y < ytop) ytop = y; continue; }   /* (first the words' top) */
        int sw, sh;
        if (!gpu2d_obj_image(e, i, img, 64, 64, &sw, &sh)) continue;
        int x = a1 & 0x1FF; if (x >= 256) x -= 512;
        int base = g_game_ph ? 120 : ytop;
        for (int yy = 0; yy < sh; yy++) for (int xx = 0; xx < sw; xx++) {
            if (!(img[yy * sw + xx] >> 24)) continue;
            int X = x + xx, Y = y + yy - base;
            if (X < (g_game_ph ? 14 : 0) || X > (g_game_ph ? 241 : 255) || Y < 0 || Y >= 80) continue;
            if (bounds) {
                if (Y >= 56) return 0;
                g_remark[Y * 256 + X] = img[yy * sw + xx];
            }
            rows[Y] = 1; if (X < x0) x0 = X; if (X > x1) x1 = X;
        }
    }
    if (x1 < 0) return 0;
    int n = 0;
    for (int y = 0; y < 80; ) {
        if (!rows[y]) { y++; continue; }
        int a = y; while (y < 80 && (rows[y] || (y + 1 < 80 && rows[y + 1]) || (y + 2 < 80 && rows[y + 2]))) y++;   /* (gaps of 2 inside a line) */
        if (y - a >= 4) n++;
    }
    *w = x1 - x0 + 1; *lines = n;
    if (bounds) {
        int first = 0, last = 55;
        while (first < last && !rows[first]) first++;
        while (last > first && !rows[last]) last--;
        bounds[0] = x0; bounds[1] = first; bounds[2] = x1; bounds[3] = last;
    }
    return 1;
}
static int remark_box_words(int *w, int *lines) { return remark_scan(w, lines, NULL); }
/* Spirit Tracks: the bubble's box (palette 14 sprites at priority 0-1 around the words), for cutting the
 * words from the picture when no message text matches them */
static int remark_box_rect(int *bx0, int *by0, int *bx1, int *by1) {
    int gpu2d_obj_tight(int e, int i, int *x0, int *y0, int *x1, int *y1);
    int e = gpu_a_on_top() ? 0 : 1, n = 0; *bx0 = *by0 = 999; *bx1 = *by1 = -999;
    for (int i = 0; i < 128; i++) {
        const u8 *o = &g_oam[(e ? 0x400 : 0) + i * 8];
        int a0 = o[0] | o[1] << 8, a1 = o[2] | o[3] << 8, a2 = o[4] | o[5] << 8;
        if (!(a0 & 0x100) && (a0 & 0x200)) continue;
        if ((a2 >> 12) != 14 || ((a2 >> 10) & 3) > 1) continue;
        int tx0, ty0, tx1, ty1;
        if (!gpu2d_obj_tight(e, i, &tx0, &ty0, &tx1, &ty1)) continue;
        int x = a1 & 0x1FF; if (x >= 256) x -= 512;
        int y = a0 & 0xFF; if (y >= 192) y -= 256;
        if (x + tx0 < *bx0) *bx0 = x + tx0;
        if (y + ty0 < *by0) *by0 = y + ty0;
        if (x + tx1 > *bx1) *bx1 = x + tx1;
        if (y + ty1 > *by1) *by1 = y + ty1;
        n++;
    }
    if (*by0 < 0) *by0 = 0;
    if (*by1 > 192) *by1 = 192;
    return n && *by1 - *by0 >= 14 && *bx1 - *bx0 >= 24;
}
static int remark_page_match(const RPage *pg, int np, int ink_w, int lines, int cur) {
    int best = -1, bd = 1 << 30;
    for (int i = 0; i < np; i++) {
        int d = abs(ink_w - pg[i].w);
        if (d > 6 + pg[i].w / 6) continue;
        if (lines > 0 && lines != pg[i].nl) d += 40;
        if (i == cur) d -= 1;   /* (a tie keeps the page shown) */
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}
static int remark_text(int ink_w) {
    static char t[512];
    static int page;   /* the page shown (latched) */
    extern int g_recent_force;
    RPage pg[12]; int np = 0, m = -1, sel = -1;
    /* (both games: the message may come from any file, tried from the latest lookup back; PH's
     * remarks were sea.bmg 136-164 only, so longer lines of Linebeck's and calls on islands, such
     * as Romanos's, stayed in the corner map or were cut from the picture, three lines at most) */
    for (int k = 0; k < (ink_w < 0 ? 1 : 6); k++) {
        if (ink_w >= 0) {
            const char *dialogue_st_recent_file(int k, int max_age), *dialogue_ph_recent_file(int k, int max_age);
            extern const char *g_remark_force_file;
            const char *f = g_recent_force >= 0 ? (g_remark_force_file ? g_remark_force_file : g_game_ph ? "sea" : "st:train")
                          : g_game_ph ? dialogue_ph_recent_file(k, 600) : dialogue_st_recent_file(k, 600);
            if (!f) return 0;
            g_remark_fname = f;
        }
        m = dialogue_recent(remark_file(), 600, t, sizeof t);
        if (m < 0) { if (ink_w < 0) return 0; continue; }
        if (!t[0]) continue;
        np = remark_pages(t, pg, 12);
        if (!np) continue;
        if (g_recent_force >= 0) { sel = page < np ? page : 0; break; }
        if (ink_w < 0) {   /* latched: the page the bubble holds now (it is hidden, its sprites are still there) */
            int bw, bl;
            sel = page < np ? page : 0;
            if (np > 1 && remark_box_words(&bw, &bl)) { int s2 = remark_page_match(pg, np, bw, bl, sel); if (s2 >= 0) sel = s2; }
            break;
        }
        int bw = -1, bl = 0;
        remark_box_words(&bw, &bl);
        sel = remark_page_match(pg, np, ink_w, bl, -1);
        if (sel >= 0) break;
    }
    if (sel < 0 || sel >= np) return 0;
    page = sel;
    const char **ln = pg[sel].ln; int nl = pg[sel].nl;
    if (single_env.remarklog) { int bw = -1, bl = -1; remark_box_words(&bw, &bl);
        fprintf(stderr, "[remark] f%llu msg %d ink %d page %d/%d w %d lines %d | box words %d x %d lines\n", (unsigned long long)g_frames, m, ink_w, sel, np, pg[sel].w, nl, bw, bl); }
    float px = g_ch * 2.6f / 900.0f; if (px < 1) px = 1;
    float lh = 16.0f * sc_snap_px(px), pad = 0.55f * lh, w = 0;
    for (int i = 0; i < nl; i++) { float lw = (float)sc_remark_seg(0, 0, px, ln[i], 0); if (lw > w) w = lw; }
    w += 2 * pad; float hh = nl * lh + 1.1f * pad;
    /* PH at the bottom centre (more room there at sea); ST at the top centre, in the sky over the line
     * (the bottom holds the train's nose, cannon and Route / Menu) */
    float x = (g_cw - w) * 0.5f, y = g_game_ph ? g_ch * 0.965f - hh : g_ch * 0.035f;
    sc_fill(x + px, y + px * 2, w, hh, 0xFF10140Cu, 90, hh * 0.3f > lh * 0.6f ? lh * 0.6f : hh * 0.3f);   /* (its shadow) */
    sc_fill(x, y, w, hh, 0xFFF3F0E2u, 240, hh * 0.3f > lh * 0.6f ? lh * 0.6f : hh * 0.3f);
    for (int i = 0; i < nl; i++) {
        float lw = (float)sc_remark_seg(0, 0, px, ln[i], 0);
        sc_remark_seg(x + (w - lw) * 0.5f, y + pad * 0.55f + i * lh, px, ln[i], 1);
    }
    g_remark_shown = (int)g_frames; g_remark_text = 1;
    if (!g_game_ph) g_caption_bottom = y + hh + g_ch * 0.015f;
    if (ink_w >= 0 && g_recent_force < 0) { g_remark_latch = 1; g_remark_latch_at = dialogue_recent_frame(remark_file()); }
    return 1;
}
static void draw_remark_ink(int tx0, int ty0, int tx1, int ty1) {
    int st = (int)lroundf(g_ch / 320.0f); if (st < 1) st = 1;
    float pad = 7.0f * st, w = (tx1 - tx0 + 1) * st + 2 * pad, hh = (ty1 - ty0 + 1) * st + 2 * pad * 0.8f;
    float x = (g_cw - w) * 0.5f, y = g_game_ph ? g_ch * 0.965f - hh : g_ch * 0.035f;
    g_remark_shown = (int)g_frames; g_remark_text = 0;
    if (!g_game_ph) g_caption_bottom = y + hh + g_ch * 0.015f;
    sc_fill(x + st, y + st * 2, w, hh, 0xFF10140Cu, 90, hh * 0.3f);
    sc_fill(x, y, w, hh, 0xFFF3F0E2u, 240, hh * 0.3f);
    ROLE(R2D_UI, sc_blit(g_remark, 256, 56, tx0, ty0, tx1 - tx0 + 1, ty1 - ty0 + 1, x + pad, y + pad * 0.8f, (tx1 - tx0 + 1) * st, (ty1 - ty0 + 1) * st, 256, 0, 0, 1));
}
static void top_remark(const u32 *top) {
    g_remark_sprites = 0;
    { extern int g_recent_force;   /* (test: remarkforce FILE N draws that message as the caption) */
      if (g_recent_force >= 0 && !g_game_ph && g_remark_force_file) { g_remark_fname = g_remark_force_file; remark_text(-1); return; } }
    if (g_game_ph && !sc_course_is("sea") && !sc_course_is("boss_last2")) {   /* PH on islands: only with the DS bubble's words up (its sprites) */
        int bw, bl;
        if (!remark_box_words(&bw, &bl)) { g_remark_latch = 0; return; }
    }
    if (g_remark_latch && remark_text(-1)) return;   /* (its box is hidden: drawn from the text it was matched to) */
    int y0 = -1, y1 = -1;
    if (!g_game_ph) {   /* ST: a bubble anywhere on the upper screen, measured from its sprites */
        int bw, bl, bx0, by0, bx1, by1, bounds[4];
        int box = remark_box_rect(&bx0, &by0, &bx1, &by1);
        /* Loading a state in mid-sentence loses the message lookup. Read
         * the train's glyphs before map blending so thin strokes survive. */
        int sprites = box && gs_is_train();
        if (remark_scan(&bw, &bl, sprites ? bounds : NULL)) {
            if (remark_text(bw)) return;
            if (sprites && bl >= 1 && bl <= 3 && bw >= 5) {
                g_remark_sprites = 1;
                draw_remark_ink(bounds[0], bounds[1], bounds[2], bounds[3]);
                return;
            }
        }
        if (box && (by0 < 140 || by1 > 192)) { y0 = by0 + 2; y1 = by1 - 3; }
        if (!box) return;   /* (no bubble: a pale map, snow or sand, passed for its box, and Link's face on it for the words) */
    }
    if (y0 < 0) for (int y = 140; y < 192; y++) {
        int wht = 0;
        for (int x = 8; x < 248; x += 2) {
            u32 c = top[y * 256 + x]; int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
            if (r > 185 && g > 185 && b > 170) wht++;
        }
        if (wht * 100 >= 120 * 55) { if (y0 < 0) y0 = y; y1 = y; }
    }
    if (y0 < 0 || y1 - y0 < 14) return;
    /* the words alone (dark on the pale box; the map shows through the box only pale) */
    int h = y1 - y0 + 1; if (h > 56) h = 56;
    int tx0 = 256, tx1 = -1, ty0 = 56, ty1 = -1;
    for (int y = 0; y < h; y++) for (int x = 0; x < 256; x++) {
        u32 c = top[(y0 + y) * 256 + x]; int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255, l = r + g + b;
        int mx = r > g ? (r > b ? r : b) : (g > b ? g : b), mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
        int red = r > 150 && g < 110 && b < 110 && r - g > 70;   /* a word in red (PH: "Hazard ahead! Leap it!") */
        int inside = x > (g_game_ph ? 19 : 14) && x < 242 && y > 2 && y < h - 3;   /* (PH's lines start at x 24, the chart's marks show through left of it) */
        int ink = ((l < 210 && mx - mn < 48) || red) && inside;   /* (dark and grey: the letters, not the box's edge or the map) */
        g_remark[y * 256 + x] = ink ? (c | 0xFF000000u) : 0;
        if (g_game_ph && !ink && !red && inside && l < 560 && mx - mn < 40) {   /* PH: the letters' grey edges too, as ink
                                                                                   * with partial cover (dropping them thinned the letters) */
            int a = (690 - l) * 255 / 480; if (a > 255) a = 255;
            g_remark[y * 256 + x] = (u32)a << 24 | 0x2A241Au;
            continue;   /* (the edges don't widen the line's extent) */
        }
        if (ink) { if (x < tx0) tx0 = x; if (x > tx1) tx1 = x; if (y < ty0) ty0 = y; if (y > ty1) ty1 = y; }
    }
    if (tx1 < 0 || tx1 - tx0 < 4) return;
    {   /* the words only: the widest run of ink columns whose gaps stay under 12 pixels (word spaces are narrower)
         * (a map icon showing through the box at its edge is not part of the line) */
        int col[256] = {0};
        for (int y = 0; y < h; y++) for (int x = tx0; x <= tx1; x++) if (g_remark[y * 256 + x]) col[x]++;
        int best0 = tx0, best1 = tx0, run0 = -1, last = -100, bestn = -1, n = 0;
        for (int x = tx0; x <= tx1 + 1; x++) {
            int ink = x <= tx1 && col[x];
            if (ink && x - last > 12) { run0 = x; n = 0; }
            if (ink) { last = x; n += col[x]; if (n > bestn) { bestn = n; best0 = run0; best1 = x; } }
        }
        for (int y = 0; y < h; y++) for (int x = tx0; x <= tx1; x++) if (x < best0 || x > best1) g_remark[y * 256 + x] = 0;
        tx0 = best0; tx1 = best1; ty0 = 56; ty1 = -1;
        for (int y = 0; y < h; y++) for (int x = tx0; x <= tx1; x++) if (g_remark[y * 256 + x]) { if (y < ty0) ty0 = y; if (y > ty1) ty1 = y; }
        if (ty1 < 0) return;
    }
    if (remark_text(tx1 - tx0 + 1)) return;
    if (g_game_ph && !sc_course_is("sea") && !sc_course_is("boss_last2")) return;   /* (PH on islands: only a line matched to its text) */
    draw_remark_ink(tx0, ty0, tx1, ty1);
}

/* THE STORYBOOK (Spirit Tracks' stained-glass narration: the intro, ...): on the DS the
 * picture is 3D on the touch screen and the narration is white text alone on the black
 * upper screen. Here it reads like a picture book: the window large at the top, the words
 * under it in a caption band of their own, at a whole-number scale so the letters stay
 * sharp, never over the art. The DS centres the lines around y 100, so a fixed band of
 * the upper screen (rows 64..144) keeps them steady as they type out. */
static u32 g_cap[256 * 80];
static u64 g_sts_plate;   /* the last frame the storybook's framed plate showed */
static int st_story(int a_top) {
    if (g_game_ph || game_mode() != 2) { g_sts_plate = 0; return 0; }
    {   /* (a small room with black round it, the menu's bar or a map just gone: the view shrank for a few frames) */
        extern u64 g_menu_at;
        if (g_menu_at && g_frames - g_menu_at < 120) { g_sts_plate = 0; return 0; }
    }
    /* no HUD on the touch screen (in play there is always the Menu button) */
    int e = a_top ? 1 : 0, vis = 0;
    u32 dc; memcpy(&dc, &g_io9[e ? 0x400 : 0], 4);
    if (dc & 0x1000) for (int i = 0; i < 128; i++) {
        const u8 *o = &g_oam[(e ? 0x400 : 0) + i * 8];
        if ((o[1] & 3) == 2) continue;   /* hidden */
        int y = o[0]; if (y >= 192 && y < 224) continue;
        vis++;
    }
    if (vis) { g_sts_plate = 0; return 0; }
    /* ... and the picture is a framed plate on black: a cutscene between lines of talk has no
     * sprites either, but its 3D runs to the screen's edges (taking it for the storybook made
     * the view shrink and grow with every line) */
    int w; const u32 *img = sc_touch_picture(0, &w);
    if (!img || w < 64) return 0;
    int lit = 0, n = 0;
    for (int y = 8; y < 184; y += 8)
        for (int k = 0; k < 2; k++) {
            int x0 = k ? w - w / 12 : 0, x1 = k ? w : w / 12;
            for (int x = x0; x < x1; x += 3) {
                u32 c = img[y * w + x]; n++;
                if ((int)((c >> 16) & 255) + (int)((c >> 8) & 255) + (int)(c & 255) > 36) lit++;
            }
        }
    if (lit * 50 < n) { g_sts_plate = g_frames; return 1; }   /* (under 2% lit: the black round the plate) */
    /* Between pages the camera pans along the stained glass to the next picture, and for
     * about 70 frames the glass fills the touch screen. That is still the storybook: the pan
     * plays in the picture's window (taken for a cutscene, the picture filled the whole screen
     * for a moment and went back). It ends when the camera pulls back from the window into
     * the room, a letterboxed cutscene. */
    u32 dc_a; memcpy(&dc_a, &g_io9[0], 4);
    u16 wv; memcpy(&wv, &g_io9[0x44], 2);
    int cine = (dc_a & 0x2000) && ((wv >> 8) > 8 || ((wv & 0xFF) < 184 && (wv & 0xFF) > (wv >> 8)));
    if (cine) g_sts_plate = 0;
    return g_sts_plate && g_frames - g_sts_plate < 150;
}
/* Phantom Hourglass's opening (Niko's picture story): the pictures on the touch screen, the
 * narration typing out in white on the black upper screen (rows 77..126). Over the picture
 * the words came and went with the length of the line (a short one didn't read as a text
 * box) and sat on the art in thin letters, and the picture's widescreen sides showed the
 * room the picture board is set up in. So it reads as Spirit Tracks' storybook does: the
 * picture alone, the words in their own band under it. Only plain words on black (a
 * talk box is a solid panel), and through the short pauses between pages. */
static u64 g_phs_text;
static int ph_story(const u32 *img) {
    if (!sc_course_is("demo_op")) { g_phs_text = 0; return 0; }
    int n = 0, x0 = 256, y0 = 192, x1 = -1, y1 = -1;
    for (int y = 0; y < 192; y++) for (int x = 0; x < 256; x++) {
        if (sc_is_dark(img[y * 256 + x])) continue;
        n++; if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y;
    }
    if (!n) {   /* between pages (about 90 frames, the next picture sliding in): still the story while the
                 * picture fills the screen; when the camera pulls back from it, the scene after it begins */
        if (!g_phs_text || g_frames - g_phs_text >= 150) return 0;
        int w; const u32 *pic = sc_touch_picture(0, &w);
        if (!pic || w < 256) return 0;
        int x0p = (w - 256) / 2, dark = 0, tot = 0;
        for (int y = 2; y < 192; y += 187) for (int x = x0p; x < x0p + 256; x += 4) { tot++; dark += sc_is_dark(pic[y * w + x]); }
        return dark * 4 < tot;   /* (top and bottom rows under a quarter dark) */
    }
    int area = (x1 - x0 + 1) * (y1 - y0 + 1);   /* (a box is large and solid; the first letter of a page is small and solid) */
    if (y0 < 56 || y1 > 150 || (area >= 3000 && n * 100 > area * 45)) { g_phs_text = 0; return 0; }
    g_phs_text = g_frames;
    return 1;
}
static void place_story(const u32 *top2d) {
    g_ctx_name = "storybook";
    int st = (int)lroundf(g_ch * 0.22f / 80.0f); if (st < 1) st = 1;
    float band = 80.0f * st, m = g_ch * 0.025f;
    float ph = g_ch - band - 2.5f * m;
    place_main_rect(0, g_cw * 0.5f, m, ph);
    {   /* the picture's own 256 columns: the widescreen sides are the room around it (PH), or
         * the glass beside the page while the camera pans to the next one (ST) */
        int w; sc_touch_picture(0, &w);
        float s = ph / 192.0f, ext = (w - 256) * 0.5f * s, dx = g_cw * 0.5f - w * 0.5f * s;
        if (ext > 0.5f) { sc_fill(dx - 2, m - 1, ext + 3, ph + 2, 0xFF000000u, 256, 0); sc_fill(dx + w * s - ext - 1, m - 1, ext + 3, ph + 2, 0xFF000000u, 256, 0); }
    }
    if (!top2d) return;
    for (int y = 0; y < 80; y++) for (int x = 0; x < 256; x++) {   /* the words alone: the black stays the canvas's */
        u32 c = top2d[(64 + y) * 256 + x];
        int l = (int)((c >> 16) & 255) + (int)((c >> 8) & 255) + (int)(c & 255);
        g_cap[y * 256 + x] = (c >> 24) && l >= 90 ? c : 0;
    }
    ROLE(R2D_UI, sc_blit(g_cap, 256, 80, 0, 0, 256, 80, g_cw * 0.5f - 128.0f * st, m + ph + 0.5f * m, 256.0f * st, band, 256, 0, 0, 1));
}

/* Spirit Tracks' credits (story scenes 37 to 39, one for each answer given to Zelda): a drawn picture on the touch screen,
 * the names going up the other one. As a field the names were in the corner map, over the picture, with the map's
 * buttons, and the room the pictures hang in showed at the widescreen sides. Here the picture is whole at the left, as
 * high as the window, and the names have the column beside it. */
static int st_credits(void) {
    if (g_game_ph || game_mode() != 2) return 0;
    u32 s = rd32(0x027E09A4u);   /* (the scene as it was asked for: st_warp.c, EntranceInfo) */
    if (s - 0x02000000u >= 0x400000u || !(rd8(s + 0xC) & 0xFF)) return 0;
    int cs = rd8(s + 0xE) & 0xFF;
    return cs >= 37 && cs <= 39;
}
static float g_cred_out;   /* 0 the picture and the names .. 1 the whole window (the camera leaves the last picture: a cutscene follows) */
static void place_credits(const u32 *names) {
    g_ctx_name = "credits";
    float col = g_cw - g_ch * 4.0f / 3.0f; if (col < g_cw * 0.25f) col = g_cw * 0.25f;
    float s = col / 256.0f, o = g_cred_out * g_cred_out * (3 - 2 * g_cred_out);
    float pw = g_cw - col, ph = pw * 0.75f, cx = pw * 0.5f;
    ph += (g_ch - ph) * o; cx += (g_cw * 0.5f - cx) * o; pw += col * o;
    place_main_rect(0, cx, (g_ch - ph) * 0.5f, ph);
    if (o > 0) { if (pw < g_cw) sc_fill(pw, 0, g_cw - pw + 1, (float)g_ch, 0xFF000000u, 256, 0); return; }
    sc_fill(pw, 0, col + 1, (float)g_ch, 0xFF000000u, 256, 0);
    extern int g_tf_fit; g_tf_fit = 1;
    ROLE(R2D_UI, sc_blit(names, 256, 192, 0, 0, 256, 192, pw, (g_ch - 192 * s) * 0.5f, col, 192 * s, 256, 0, 0, 0));
    g_tf_fit = 0;
    int n = (int)(26 * s), k = (int)(12 * s);   /* (the names come and go softly, and whole: there is no screen's edge here to cut them) */
    for (int i = 0; i < n; i++) {
        int a = i < k ? 256 : 256 * (n - i) / (n - k); float t = (g_ch - 192 * s) * 0.5f;
        sc_fill(pw, floorf(t) + i, col + 1, 1, 0xFF000000u, a, 0); sc_fill(pw, ceilf(t + 192 * s) - 1 - i, col + 1, 1, 0xFF000000u, a, 0);
    }
}

/* Spirit Tracks scenes shown as the DS's two halves even with the seam camera chosen: the upper screen's list alone
 * holds what matters and the two screens are one tall view, so the halves read as one picture (measured, twin-notes
 * 71): Malladus's beast (b_last2) is staged on the upper screen only; the lower list has Link and the floor, and a
 * few green flecks of the beast. Stagnox (b_forest and its tekiya05 rematch): the two screens are one tall view and his upper half
 * (head and antlers) is in the upper list only, so the seam camera lost his head through the entrance and the fight;
 * the halves show him whole, with no crease where the screens meet. Malladus's last fight (b_last23, build 24): the
 * same in his entrance (he is in the upper list only), and in the fight the seam view left its top black. */
/* a text box on the lower screen (its sprites, found by assist_st.c), held 12 frames (they are on the engine showing that
 * screen, which changes every frame with 3D on both screens) */
static int st_lower_box(void) {
    int r[4]; int assist_st_touch_msgbox(int r[4]);
    static u64 seen; static u32 scene;
    u32 sc = gs_scene_key();
    if (sc != scene) { scene = sc; seen = 0; }
    if (assist_st_touch_msgbox(r)) seen = g_frames;   /* (its sprites are on the engine showing that screen: every other frame) */
    return seen && g_frames - seen < 12;
}
/* Malladus's last fight: Link is the player's now, or was within the last 4 seconds in this visit (a line of
 * Zelda's or a short stagger keeps the bubble; the fight's end, a long cutscene, goes back to the halves) */
static int st_last_bubble(void) {
    u64 assist_st_ctl_age(void);
    static u64 seen; static u32 scene;
    u32 sc = gs_scene_key();
    if (sc != scene) { scene = sc; seen = 0; }
    if (assist_st_ctl_age() <= 4) seen = g_frames;
    return seen && g_frames - seen < 240;
}
static int st_halves_scene(void) {
    return sc_course_is("b_last2") || sc_course_is("b_forest") || sc_course_is("tekiya05") || sc_course_is("b_last23");
}
static int g_oc_pause;   /* (place_one_camera under the pause screen: no HUD, no text boxes) */
static void place_one_camera(int touch) {
    g_ctx_name = g_seam_cam ? "seam camera" : "one camera";
    int k = g_s3d_frame[0] != ~0ull && (g_s3d_frame[1] == ~0ull || g_s3d_frame[0] > g_s3d_frame[1]) ? 0 : 1;
    if (g_seam_cam) k = g_seam_k;   /* (the list the seam camera draws: the other half's renders are skipped) */
    int w = g_s3d_w[k];
    float s = (float)g_ch / 192.0f, dw = w * s;
    if (dw < g_cw) { s = (float)g_cw / w; dw = (float)g_cw; }   /* (cover the canvas) */
    float ox = (g_cw - dw) * 0.5f, oy = (g_ch - 192 * s) * 0.5f;
    extern u16 g_3d_hd[2][192 * HD_SMAX][448 * HD_SMAX];
    extern int g_3d_hd_w[2], g_3d_hd_s[2], g_hd_back, g_hd_front; extern u64 g_hd_used;
    g_hd_used = g_frames;   /* (keep it rendered) */
    if (!pov_card(k, 1, ox, oy, dw, 192 * s)) {
        gpu3d_hd_need();   /* (... and brought back to memory only when not on the card) */
        int hb = g_3d_hd_s[g_hd_back] >= 2 ? g_hd_back : g_hd_front, S = g_3d_hd_s[hb];
        if (S >= 2 && g_3d_hd_w[hb] == w * S) {
            int hw = w * S, hh = 192 * S;
            const u32 *pixels = sc_camera_pixels(448 * HD_SMAX, g_3d_hd[hb], 0, hw, hh, 0xFF000000u);
            if (pixels) {

                sc_main_layer(pixels, hw, hh, ox, oy, dw, 192 * s);
            } else sc_blit(g_s3d[k], w, 192, 0, 0, w, 192, ox, oy, dw, 192 * s, 256, 0, 0, 0);
        } else sc_main_layer(g_s3d[k], w, 192, ox, oy, dw, 192 * s);
    }
    /* the lower screen inside that picture: x = w/2 + (X - 128) / sx, y = 96 - 96 (1 - Y/96 - cy) / sy */
    float sx = g_union_params[0], sy = g_union_params[1], cy = g_union_params[2];
    g_touch_place = (Placed){ox + s * (w * 0.5f - 128.0f / sx), oy + s * 96.0f * (1.0f - (1.0f - cy) / sy), s / sx, 256, 192, touch, 0};
    (void)sy;
    g_touch_ok = 1;
    /* the game's text boxes: the upper screen's at the top, the lower's (outside play) at the bottom */
    int playing = game_mode() == 2;
    for (int scr = 0; scr < 2 && !g_oc_pause; scr++) {
        if (scr == 1 && playing) continue;
        for (int eng = 0; eng < 2; eng++) {
            int bw, bh; const u32 *box = sc_text_box_of(g_s2d[eng][scr], &bw, &bh);
            if (!box) continue;
            float bs = (float)g_ch / 192.0f * 0.8f;
            if (bw * bs > g_cw * 0.62f) bs = g_cw * 0.62f / bw;
            ROLE(R2D_UI, sc_blit(box, bw, bh, 0, 0, bw, bh, (g_cw - bw * bs) * 0.5f, scr == 0 ? g_ch * 0.10f : g_ch * 0.96f - bh * bs, bw * bs, bh * bs, 250, 0, 0, 1));
            break;
        }
    }
    if (playing && !g_oc_pause) sc_draw_hud(touch);
    /* Spirit Tracks' title (the seam camera's scene): the DS's "Touch the screen!" and copyright
     * were on the lower screen; here the prompt names the button, as on Phantom Hourglass's */
    if (!g_game_ph && game_mode() == 1) {
        /* only once the title is up: its banner and copyright are sprites on the lower screen
         * (about 46; none during the opening flight, which a press skips to the title) */
        /* (while the logo is up the game swaps which engine shows which screen every frame, for its
         * 3D on both: taking the engine by the screen it was on picked the wrong one every other frame
         * and the prompt flickered; the banner's engine is the one holding its sprites) */
        int te = 0, vis = 0;
        for (int e = 0; e < 2; e++) {
            int n = 0;
            for (int i = 0; i < 128; i++) {
                const u8 *o = &g_oam[(e ? 0x400 : 0) + i * 8];
                if ((o[1] & 3) == 2 || (o[0] >= 192 && o[0] < 224)) continue;
                n++;
            }
            if (n > vis) { vis = n; te = e; }
        }
        u16 mb; memcpy(&mb, &g_io9[te ? 0x46C : 0x6C], 2);
        /* (and the game draws the banner's sprites only every other frame then: the words stay up for a
         * few frames after the banner was last seen, not while the screen fades) */
        static u64 seen;
        if (vis >= 20 && (!((mb >> 14) & 3) || (mb & 31) < 4)) seen = g_frames;
        else if (vis >= 20) seen = 0;
        if (seen && g_frames - seen <= 3) sc_draw_title_words();
    }
}

/* FISHING: waiting for a bite, the upper screen looks out to sea (where the fish
 * bites) and the lower one down the line; with a fish on, both show the same view
 * (the upper one with the gauge and the distance); at the catch one shows Link
 * holding the fish up on the deck and the other the sky above. One camera made a
 * tall view of the two that looked up into a stretched sky at the catch. Here one
 * screen's own view is the picture, rendered as wide as the canvas: the upper
 * screen's, but the other one when the upper is the bare sky (measured: the catch
 * shot is kept as the lower screen's here); the upper screen's gauge (at the
 * picture's left edge, as on the DS) and distance over it */
static int fish_sky(int k) {   /* the picture is mostly the deep blue sky */
    int w = g_s3d_w[k], n = 0, sky = 0;
    for (int y = 0; y < 192; y += 6) for (int x = 0; x < w; x += 6) {
        u32 c = g_s3d[k][y * w + x]; n++;
        sky += ((c >> 16) & 255) < 90 && ((c >> 8) & 255) < 110 && (c & 255) > 170;
    }
    return n && sky * 100 > n * 45;
}
static void place_fish_view(int touch) {
    g_ctx_name = "fishing";
    static int k; static u64 kf;
    if (g_frames != kf) {   /* (eased: a few frames either way before it changes) */
        static int run; kf = g_frames;
        int fresh1 = g_s3d_frame[1] != ~0ull && g_frames - g_s3d_frame[1] < 6, fresh0 = g_s3d_frame[0] != ~0ull && g_frames - g_s3d_frame[0] < 6;
        int want = !fresh0 || (fresh1 && fish_sky(0) && !fish_sky(1)) ? 1 : 0;
        run = want != k ? run + 1 : 0;
        if (run >= 3 || (k == 1 && !fresh1)) { k = want; run = 0; }
    }
    int w = g_s3d_w[k];
    float s = (float)g_ch / 192.0f, dw = w * s;
    if (dw < g_cw) { s = (float)g_cw / w; dw = (float)g_cw; }   /* (cover the canvas) */
    float ox = (g_cw - dw) * 0.5f, oy = (g_ch - 192 * s) * 0.5f;
    place_view(k, ox, oy, dw, 192 * s);
    float lx = ox + (w - 256) * 0.5f * s;   /* (the DS's 4:3 middle of the picture) */
    g_touch_place = (Placed){lx, oy, s, 256, 192, touch, 0};   /* (the lower screen looks the same way while a fish is on) */
    g_touch_ok = 1;
    int playing = game_mode() == 2;
    float gs = s * 0.75f;   /* (the gauge a little smaller than the DS's) */
    for (int eng = 0; eng < 2 && !g_oc_pause; eng++) {
        int bw, bh; const u32 *box = sc_text_box_of(g_s2d[eng][0], &bw, &bh);
        if (box) {   /* the upper screen's text box at the top, as one camera's */
            float bs = (float)g_ch / 192.0f * 0.8f;
            if (bw * bs > g_cw * 0.62f) bs = g_cw * 0.62f / bw;
            ROLE(R2D_UI, sc_blit(box, bw, bh, 0, 0, bw, bh, (g_cw - bw * bs) * 0.5f, g_ch * 0.10f, bw * bs, bh * bs, 250, 0, 0, 1));
            continue;
        }
        if (!playing) continue;
        const u32 *l = g_s2d[eng][0];
        ROLE(R2D_UI, sc_blit(l, 256, 192, 0, 0, 40, 192, g_ch * 0.015f, oy + 96 * (s - gs), 40 * gs, 192 * gs, 256, 0, 0, 1));
        ROLE(R2D_UI, sc_blit(l, 256, 192, 40, 0, 216, 192, lx + 40 * s, oy, 216 * s, 192 * s, 256, 0, 0, 1));
    }
    if (playing && !g_oc_pause) sc_draw_hud(touch);
}

void single_compose(void) {
    int seen_cine = 0;   /* (a cutscene's focus only while the field picture says so) */
    g_peek = g_peek_key && g_frames - g_peek_since >= 12;
    (void)tetra_vision();   /* (it follows the course every frame, whichever layout comes next: the opening's returns early) */
    if (!g_canvas) return;
    int a_top = gpu_a_on_top();
    int touch = a_top ? 1 : 0, other = 1 - touch;
    const u32 *top = g_job_top;
    int field_top = -1;   /* the top layer job stays unchanged until the next frame */
    u32 dc_a; memcpy(&dc_a, &g_io9[0], 4);
    int a_has_3d = (dc_a & 8) && (dc_a & 0x100);
    int capture = g_last_capture_frame != ~0ull && g_frames - g_last_capture_frame < 8;
    /* the Collection with its screens swapped (touch-screen mode 31: what you touch is
     * now on the upper screen's engine): the same one board as the Collection */
    int coll_sw = 0;
    { int game_ui_mode(void); coll_sw = game_mode() == 2 && game_ui_mode() == 31; }
    g_touch_ok = 0; g_hud_ok = 0; g_nmoved = 0; g_hud_alpha = 0; g_nhit = 0; g_mini_drawn = 0;
    if (g_hud_press > 0) g_hud_press--;
    double cpt0 = sc_cp_on() ? host_seconds() : 0;
    g_caption_bottom = 0;
    g_mainl.on = 0;
    sc_mini_reset(); g_mini_cut = 1;
    { static int env = -1; if (env < 0) { env = getenv("PH_SPLIT") != NULL; if (env) g_split_ok = 1; } }   /* (harness: test the layered path) */
    /* this frame's 2D layers belong to the screens the engines are on now */
    if ((g_need & NEED_A2D) || capture) memcpy(g_s2d[0][a_top ? 0 : 1], g_job_a2d, sizeof g_s2d[0][0]);
    if ((g_need & NEED_B2D) || capture) memcpy(g_s2d[1][a_top ? 1 : 0], g_job_b2d, sizeof g_s2d[0][0]);
    /* a shop (assist.c knows its wares): the ledger; kept from frame to frame while nothing on it changes */
    ShopView shop;
    /* (Spirit Tracks: also while the game's camera is coming down onto the counter, before its shop screen is up and
     * the screens are captured: assist_st.c, the counter coming) */
    int ledger = g_game_ph ? capture && assist_shop_view(&shop) && shop.n > 0
                           : assist_shop_view(&shop) && (shop.n > 0 || assist_st_shop_early()) && (capture || assist_st_shop_early());
    if (single_env.ledgerlog && !ledger && g_frames % 20 == 0) { ShopView t; int sv = assist_shop_view(&t); fprintf(stderr, "[ledger] f%llu none: capture %d shop %d n %d picked %d\n", (unsigned long long)g_frames, capture, sv, sv ? t.n : -1, sv ? t.picked : -1); }
    if (ledger) {
        /* steadied for the eye: the "waiting for a press" flag is read on alternate
         * frames (the two views take turns), and while a ware is being lifted and
         * described nothing is "focused" yet: it is still the one that was chosen */
        static int talk_hold, last_focus = -1;
        if (shop.talking) talk_hold = 4; else if (talk_hold > 0) { talk_hold--; shop.talking = 1; }
        if (shop.still && !shop.picked) last_focus = shop.focus;
        else if (!shop.picked && last_focus >= 0 && last_focus < shop.n) { shop.focus = last_focus; shop.talking = 1; }
    }
    /* a train board (Alfonzo's Arrange Cars, Linebeck's Purchase Car; trainboard.inc) */
    {   /* (a board's screen being changed to or from while the game's own screens would show: the board stays: tb_where) */
        extern int g_tb_hold; int from, to;
        g_tb_hold = !g_game_ph && !capture && (touch == 1 || coll_sw) && game_mode() == 2 && gs_ui_change(&from, &to) &&
                    (from == 14 || from == 19 || to == 14 || to == 19);
    }
    TrainView tv; int trainb = !g_game_ph && !single_env.notrainboard && assist_train_view(&tv) && menuart_train_load();
    if (trainb) ledger = 0;
    g_train_board = trainb;
    int train_kept = trainb && sc_train_keep_ok(&tv);

    /* the shipyard board (the shipwright's Customize; shipboard.inc) */
    YardView sv; int shipb = g_game_ph && !trainb && !single_env.noshipboard && assist_yard_view(&sv) && menuart_ship_load();
    if (shipb) ledger = 0;
    g_yard_board = shipb;
    int ship_kept = shipb && sc_ship_keep_ok(&sv);

    int ledger_kept = ledger && sc_ledger_keep_ok(&shop, NULL) && !single_env.ledgerfull;
    sc_forget_inactive_boards(trainb, shipb, ledger);
    { int lg = single_env.ledgerlog;
      if (lg && ledger) fprintf(stderr, "[ledger] f%llu kept %d: n %d picked %d pick %d focus %d btn %d talking %d still %d\n", (unsigned long long)g_frames, ledger_kept, shop.n, shop.picked, shop.pick, shop.focus, shop.focus_btn, shop.talking, shop.still); }
    if (train_kept) sc_canvas_restore(sc_train_canvas());
    else if (ship_kept) sc_canvas_restore(sc_ship_canvas());
    else if (ledger_kept) sc_canvas_restore(sc_ledger_canvas());
    else sc_canvas_begin(g_split_ok);   /* (transparent: the presentation puts black, or the main picture, under it) */
    if (sc_cp_on()) g_cp[0] += host_seconds() - cpt0;
    /* the opening at sea before the title (course demo_title until the title's
     * object appears at 027E0E20) */
    /* (the title object's pointer stays set after the title has gone, through play and
     * into the next opening after Save and Quit: only a live object, by its type's
     * table at +0, with the logo up, counts. Otherwise the opening's upper camera
     * showed as "the title", with the logo missing) */
    u32 tob = gs_title_object();
    int title_live = tob >= 0x02000000u && tob < 0x02400000u && rd32(tob) == RGN(0x021897D8u, 0x02189858u, 0x02188A98u, 0x0218AE78u) && (rd8(tob + 0x14) & 0xFF) != 0;   /* (+0x14: 0 while the opening plays: after Save and Quit the object lives through it, and the opening comes back when the title idles; 2, 4 with the logo up) */
    int one_view = capture && sc_course_is("demo_title") && !title_live;
    /* the title (the logo over the sky): the DS shows the logo's sky above and the
     * ship's deck below from two cameras that don't continue each other, so stacked
     * they showed a seam. The upper camera's shot alone is the picture (rendered as
     * wide as the canvas); the port letters the prompt and the copyright line the
     * lower screen carried (the DS's "Touch the screen!" is part of that shot) */
    int title_view = capture && sc_course_is("demo_title") && title_live && !single_env.titlestitch;
    int fish_view = capture && g_game_ph && sc_course_is("sea_fishing") && !single_env.fishunion;   /* (place_fish_view) */
    int salv_view = capture && g_game_ph && sc_course_is("sea_salvage") && !single_env.salvunion;   /* (place_blend_view) */
    int view_k = title_view ? 0 : 1;   /* the screen a one-screen view shows */
    if (g_seam_cam && !fish_view) view_k = g_seam_k;
    /* ONE CAMERA (setting "Two-screen scenes"): a scene the DS splits over both
     * screens (fights, some cutscenes) drawn as one picture from the lower screen's
     * camera, widened to take in what the upper screen showed (gpu3d.c g_3d_union);
     * PH_UNION="sx,sy,cy" overrides the framing */
    /* a train board (Alfonzo's Arrange Cars, Linebeck's Purchase Car; trainboard.inc) */
    g_ledger_on = ledger; g_shop_ledger = ledger;

    int one_cam = 0;
    {
        extern float g_3d_view_sx, g_3d_view_sy, g_3d_view_cy; extern int g_3d_union;
        static int env = -1; static float ux = 2, uy = 2, uc = 1;
        if (env < 0) { const char *u = getenv("PH_UNION"); env = u != NULL; if (u) sscanf(u, "%f,%f,%f", &ux, &uy, &uc); }
        static int oc_env = -2; if (oc_env == -2) { const char *e = getenv("PH_ONECAM"); oc_env = e ? atoi(e) : -1; }   /* (harness: force the setting) */
        int want_one = oc_env >= 0 ? oc_env : g_one_camera;
        /* Spirit Tracks' opening and title (the train demo under the logo): the two
         * halves don't meet cleanly there, so the seam camera, whatever the setting */
        int st_title = !g_game_ph && gs_mode() == GS_STARTUP && oc_env < 0;
        if (st_title) want_one = 2;
        one_cam = capture && (want_one || env) && !sc_course_is("demo_title") && !sc_course_is("boss_pluck") && !fish_view && !salv_view;
        /* SEAM CAMERA (2): one camera aimed at the line where the two screens meet:
         * the lower screen's camera with its view moved up by cy (in screen heights)
         * and widened by s, drawn from the lower screen's own list only. The game's
         * culling follows the changed view, so the list holds what that camera sees;
         * nothing from the other screen's list is merged (Spirit Tracks stages
         * separate copies of a model per screen, which merging showed twice), and the
         * other screen's renders are skipped. Drawn from the upper list (g_seam_k 0)
         * the view moves down by cy instead: the same camera when the two screens
         * continue each other. PH_SEAM="s,cy" overrides the framing, PH_SEAMK the list. */
        static float ss0 = 1.5f, sc0 = 1.0f; static int seam_env = -1;
        if (seam_env < 0) { const char *e = getenv("PH_SEAM"); seam_env = e != NULL; if (e) { sscanf(e, "%f,%f", &ss0, &sc0); g_seam_scale = ss0; g_seam_cy = sc0; } }
        float ss = st_title ? ss0 : g_seam_scale, sc = st_title ? sc0 : g_seam_cy;
        g_seam_cam = one_cam && want_one == 2 && !env;
        /* Spirit Tracks' opening and title draw the upper list (the logo is in it); everything else the lower one.
         * Set every frame: it was set to 1 outside the title and never back, so any frame before the title that
         * wasn't the start-up mode (the boot screens) left the title on the lower list, and the logo was missing */
        g_seam_k = st_title ? 0 : 1;
        if (single_env.seam_override) g_seam_k = single_env.seamk;
        /* Spirit Tracks outside its opening (build 21: no stacked halves in fights or cutscenes): the seam
         * camera on the lower screen's list at scale 2, which takes in exactly what both screens showed, as one
         * picture. Measured per scene (twin-notes 71): the lower list has Link and the boss in every fight and
         * cutscene tried, the upper one leaves Link out (Stagnox, Cragma, Skeldritch). Scenes where only the upper
         * screen's list holds something that matters, with the two screens one tall view, keep the halves
         * (st_halves_scene) */
        /* (PH too: its lower screen's list has Link; the upper one's view cut him off) */
        if (g_seam_force_k >= 0) g_seam_k = g_seam_force_k;
        if (!g_game_ph && !st_title && g_seam_cam && st_halves_scene()) {
            g_seam_cam = 0;
            /* the talk before Malladus's last fight: the line where the halves meet cut his horns and the sky, and one
             * camera, which merges both lists, shows him whole. The fight keeps the halves: they are two shots */
            static u32 room; static u64 since; static int began;   /* (the fight begins when Link is first the player's to move) */
            u64 st_ctl_frame(void);
            if (gs_scene_key() != room) { room = gs_scene_key(); since = g_frames; began = 0; }
            if (st_ctl_frame() > since + 30) began = 1;
            one_cam = !began && sc_course_is("b_last23") && !st_lower_box();   /* (with a text box: the lower screen whole, below) */
        }
        /* Spirit Tracks' shop counter (UI 16; nightly 7): the two screens are two shots, the shopkeeper over a close-up
         * of the wares on the counter, and the game takes a ware's tap where the close-up draws it. The seam camera's
         * view of the lower list (scale 2) showed the counter at half the size, so a ware had to be clicked about twice
         * as far from the screen's foot as it was drawn (the red potion halfway up the screen). The DS's two shots */
        if (!g_game_ph && !st_title && game_mode() == 2 && game_ui_mode() == 16) one_cam = g_seam_cam = 0;
        {   /* halves that aren't one camera (the shop's portrait over its counter): the
             * DS's two halves, until the scene changes (a new course or map) */
            extern int g_union_good; static int bad, off, good_seen; static u32 scene;
            u32 sc = gs_scene_key();
            if (sc != scene || !capture) { scene = sc; bad = 0; off = 0; good_seen = 0; }
            /* only a scene whose halves never fit (two different shots) goes back to the halves;
             * one that fitted keeps one camera through frames that don't (a boss fight's
             * moving parts: gpu3d.c keeps the last good map), never stacked */
            if (one_cam && !g_seam_cam && !off) {
                if (g_union_good == 1) { bad = 0; good_seen = 1; }
                else if (g_union_good == 0 && !good_seen && ++bad > 45) off = 1;
            }
            { static int ul = -1; if (ul < 0) ul = getenv("PH_UNIONLOG") != NULL;
              if (ul && g_frames % 30 == 0) { extern float g_union_ytop, g_3d_view_sy, g_3d_view_cy; fprintf(stderr, "[union] f%llu capture %d one_cam %d seam %d good %d bad %d off %d seen %d ytop %.2f view %.2f %.2f\n", (unsigned long long)g_frames, capture, one_cam, g_seam_cam, g_union_good, bad, off, good_seen, g_union_ytop, g_3d_view_sy, g_3d_view_cy); } }
            if (off && !g_seam_cam) one_cam = 0;
        }
        if (ledger) one_cam = g_seam_cam = 0;
        /* the title (Spirit Tracks: the logo is part of the 3D, the same on both screens): the seam framing
         * that suits the opening's flight puts the logo against the top edge, so once the logo is up
         * (gpu3d.c g_3d_cam_alt) the view eases to the screens' own centre, a little wider: sky above the
         * logo, the tower and the track below it, the prompt over the grass */
        float vs = ss, vc = sc;
        if (st_title && g_seam_cam) {
            extern int g_3d_cam_alt; static float k; static u64 kf;
            if (g_frames != kf) { kf = g_frames; k += ((g_3d_cam_alt >= 4 ? 1.0f : 0.0f) - k) * 0.06f; if (k < 0.002f) k = 0; if (k > 0.998f) k = 1; }
            float ts = single_env.titleview;
            vs = ss + (ts - ss) * k; vc = sc * (1.0f - k);
        }
        if (g_seam_cam) { g_3d_union = 0; g_3d_view_sx = vs; g_3d_view_sy = vs; g_3d_view_cy = g_seam_k ? vc : -vc;
                          g_union_params[0] = vs; g_union_params[1] = vs; g_union_params[2] = vc; }   /* (params: the lower screen's place, for touches) */
        else if (one_cam) {
            /* fitted to the scene: from the lower screen's bottom edge up to how high the
             * upper screen's picture reaches in this camera (gpu3d.c g_union_ytop), eased */
            extern float g_union_ytop; static float fs = 2, fc = 1; static u64 ff;
            if (!env && g_frames != ff) {
                ff = g_frames;
                /* the highest reach of the last two seconds (the boss comes and goes, the
                 * view shouldn't pump with it): grows within a second, shrinks slowly */
                static float hist[120]; static int hn;
                hist[hn++ % 120] = g_union_ytop;
                float top = 0; for (int i = 0; i < 120 && i < hn; i++) if (hist[i] > top) top = hist[i];
                top += 0.10f; if (top < 1.6f) top = 1.6f; if (top > 6.0f) top = 6.0f;
                float ts = (top + 1) * 0.5f, tc = (top - 1) * 0.5f;
                float k = ts > fs ? 0.06f : 0.015f;
                fs += (ts - fs) * k; fc += (tc - fc) * k;
                ux = uy = fs; uc = fc;
            }
            g_3d_union = 1; g_3d_view_sx = ux; g_3d_view_sy = uy; g_3d_view_cy = uc; g_union_params[0] = ux; g_union_params[1] = uy; g_union_params[2] = uc; }
        else { g_3d_union = 0; g_3d_view_sx = 1; g_3d_view_sy = 1; g_3d_view_cy = 0; }
    }
    { extern float g_3d_zoom; static float z = 1;
      float want = one_view && sc_course_is("demo_title") ? single_env.opzoom : 1.0f;
      if (title_view) want = single_env.titlezoom;   /* (the logo with sky round it, room for the words) */
      int vision = tetra_vision();
      if (vision) {   /* the DS's picture across the whole width (a third larger at 16:9), its top and bottom cut */
          float m = (float)g_cw * 192.0f / ((float)g_ch * 256.0f);
          if (m < 1) m = 1;
          if (m > 1.34f) m = 1.34f;
          want = 1.0f / m;
      }
      z += (want - z) * 0.25f; if (fabsf(z - want) < 0.01f || vision) z = want; g_3d_zoom = z; }
    { /* one view with the views alternating: skip the top renders (they halve the frame
       * time there). If the bottom picture stops being fresh, the parity was wrong */
      extern int g_3d_skip_parity; static int par = 0; static u64 flipped;
      int alt = g_s3d_seen[0] != ~0ull && g_s3d_seen[1] != ~0ull && g_frames - g_s3d_seen[0] < 4 && g_frames - g_s3d_seen[1] < 4;
      extern int g_3d_union;
      /* (one camera too: it draws on the lower screen's turn only, from that list and the
       * upper one's kept polygons: half the drawing of rendering both) */
      if ((one_view || title_view || g_seam_cam || g_3d_union) && alt && !single_env.noskip3d) {
          if (g_s3d_frame[view_k] != ~0ull && g_frames - g_s3d_frame[view_k] >= 3 && g_3d_skip_parity >= 0 && g_frames - flipped >= 8) { par ^= 1; flipped = g_frames; }
          g_3d_skip_parity = par;
      } else g_3d_skip_parity = -1; }
    for (int k = 0; k < g_nljobs; k++)
        if (g_ljobs[k].out == g_job_hud && g_ljobs[k].done && !a_top) { memcpy(g_hudw, g_job_hud, sizeof g_hudw); g_hudw_w = g_ljobs[k].w; }

    static int slog = -1; if (slog < 0) slog = getenv("PH_SINGLELOG") != NULL;
    if (slog) fprintf(stderr, "[single] f%llu menu want=%d bg=%d,%d w=%d,%d cov=%d,%d a2d=%d\n", (unsigned long long)g_frames,
        g_want_menu, g_menu_bg[0], g_menu_bg[1], job_width(g_job_mb[0]), job_width(g_job_mb[1]), sc_coverage(g_job_mb[0]), sc_coverage(g_job_mb[1]), a_2d_coverage());
    int fs_bgw = g_want_fs ? job_width(g_job_fs_bg) : 0;
    int fs_cover = 0;
    if (fs_bgw) for (int y = 0; y < 192; y += 4) for (int x = 0; x < fs_bgw; x += 4) fs_cover += (g_job_fs_bg[y * fs_bgw + x] >> 24) == 0xFF;
    /* the pause screen in a scene shown through one camera (a boss fight): the game stops its 3D and shows
     * a captured, striped copy on both screens, which fell through to the touch screen alone (the
     * stacked look, stripes and all). The last one-camera picture stays, darkened as the field is behind
     * the pause screen elsewhere, with the pause screen's own buttons over it at full height */
    static u64 oc_seen; static int oc_pause, oc_fish;   /* (oc_fish: the scene was fishing's view, place_fish_view) */
    { int assist_paused(void); int p = g_game_ph && game_mode() == 2 && assist_paused();
      if (!p) oc_pause = 0; else if (!oc_pause && g_frames - oc_seen < 12) oc_pause = 1; }
    if (trainb) {   /* Spirit Tracks' train boards (trainboard.inc): the whole window */
        sc_place_trainboard(&tv, train_kept);
    } else if (shipb) {   /* the shipyard board (shipboard.inc): the whole window */
        sc_place_shipboard(&sv, ship_kept);
    } else if (oc_pause && g_s3d_frame[1] != ~0ull) {
        g_oc_pause = 1; if (oc_fish) place_fish_view(touch); else place_one_camera(touch); g_oc_pause = 0;
        g_ctx_name = "one camera, paused";
        sc_fill(0, 0, (float)g_cw, (float)g_ch, 0xFF000000u, 128, 0);   /* the field darkened, as behind the pause elsewhere */
        float bs = (float)g_ch / 192.0f, ox = (g_cw - 256 * bs) * 0.5f;
        g_touch_place = (Placed){ox, 0, bs, 256, 192, touch, 0};
        g_touch_ok = 1;
        /* the game draws this pause's buttons in its 3D (two-screen scenes have no free backgrounds), and
         * the second came out half drawn; the port draws both where the game's are (a click or the focus
         * ring there still reaches the game's own) */
        static const struct { int y0, y1; const char *t; } btn[2] = {{47, 87, "Continue"}, {105, 145, "Save and Quit"}};
        for (int b = 0; b < 2; b++) {
            float x = ox + 48 * bs, y = btn[b].y0 * bs, w = 160 * bs, h = (btn[b].y1 - btn[b].y0) * bs;
            sc_fill(x + bs, y + bs * 1.5f, w, h, 0xFF000000u, 90, h * 0.18f);          /* shadow */
            sc_fill(x, y, w, h, 0xFF5A4614u, 255, h * 0.18f);                          /* rim */
            sc_fill(x + 2 * bs, y + 2 * bs, w - 4 * bs, h - 4 * bs, 0xFFC9B259u, 255, h * 0.14f);   /* the gold plate */
            sc_fill(x + 3 * bs, y + 3 * bs, w - 6 * bs, (h - 6 * bs) * 0.45f, 0xFFDCC874u, 255, h * 0.12f);   /* its light upper half */
            float px = h * 0.42f / 16.0f, tw = sc_text_width(btn[b].t, px);
            sc_draw_text(x + (w - tw) * 0.5f + px, y + (h - 14 * px) * 0.5f, px, btn[b].t, 0xFF2E2208u, 120);   /* (a soft drop) */
            sc_draw_text(x + (w - tw) * 0.5f, y + (h - 14 * px) * 0.5f - px, px, btn[b].t, 0xFF3A2A0Au, 255);
        }
    } else
    if (!capture && game_mode() == 3 && fs_bgw && fs_cover * 16 >= 48 * (fs_bgw / 4) * 15) {
        /* FILE SELECT: one wooden board, as wide as the screen. The title logo (the top
         * screen's content) sits on the left, the file list (what you touch) on the
         * right at a reading size; no screen boundary anywhere. */
        g_ctx_name = "fileselect";
        { static int once; const char *d = single_env.fsbgdump; if (d && !once) { once = 1; int write_png(const char *, const u32 *, int, int); write_png(d, g_job_fs_bg, fs_bgw, 192); fprintf(stderr, "[fs] board %d wide\n", fs_bgw); } }
        /* the board scaled to cover the canvas (a widened tiled BG would repeat its grain) */
        float bs = (float)g_ch / 192.0f;
        int file_role = R2D_UI;
        if (g_game_ph) {
            if ((float)g_cw / fs_bgw > bs) bs = (float)g_cw / fs_bgw;
            ROLE(R2D_UI, sc_blit(g_job_fs_bg, fs_bgw, 192, 0, 0, fs_bgw, 192, (g_cw - fs_bgw * bs) * 0.5f, (g_ch - 192 * bs) * 0.5f, fs_bgw * bs, 192 * bs, 256, 0, 0, 0));
        } else {   /* Spirit Tracks' triangles and zigzag edges repeat within 256 px: tiled across at full height,
                    * so the zigzags stay the board's top and bottom edges */
            u16 mb; memcpy(&mb, &g_io9[(touch ? 0x400 : 0) + 0x6C], 2);
            if ((mb & 31) && ((mb >> 14) == 1 || (mb >> 14) == 2)) file_role = R2D_FILE_FADE;
            sc_st_file_board(fs_bgw, bs, mb);
        }
        int side = g_cw >= g_ch * 1.6f;
        float m = g_ch * 0.04f;
        float ts = side ? g_ch * 0.80f / 192 : g_ch * 0.66f / 192;
        float tw = 256 * ts, th = 192 * ts;
        float tx = side ? g_cw - m - tw : (g_cw - tw) * 0.5f, ty = side ? (g_ch - th) * 0.5f : g_ch - m - th;
        extern int g_tf_fit;
        g_tf_fit = g_game_ph ? 0 : 2;
        ROLE(file_role, sc_blit(g_job_fs_touch, 256, 192, 0, 0, 256, 192, tx, ty, tw, th, 256, 0, 0, 1));
        g_tf_fit = 0;
        g_touch_place = (Placed){tx, ty, ts, 256, 192, touch, 0};
        g_touch_ok = 1;
        int x0, y0, x1, y1;
        if (content_box(g_job_fs_top, &x0, &y0, &x1, &y1)) {
            int w = x1 - x0, h = y1 - y0;
            float aw = side ? tx - 2 * m : g_cw - 2 * m, ah = side ? g_ch - 2 * m : ty - 2 * m;
            float ls = aw / w; if (ah / h < ls) ls = ah / h; if (ls > ts * 1.15f) ls = ts * 1.15f;
            float lx = side ? m + (aw - w * ls) * 0.5f : (g_cw - w * ls) * 0.5f;
            float ly = side ? (g_ch - h * ls) * 0.46f : m + (ah - h * ls) * 0.5f;
            int opaque = !g_game_ph && g_hd2d && !g_compare_ds;
            for (int y = y0; opaque && y < y1; y++)
                for (int x = x0; x < x1; x++) if (g_job_fs_top[y * 256 + x] >> 24 != 255) { opaque = 0; break; }
            if (!(!g_game_ph && opaque && sc_frieze_gpu(g_job_fs_top, x0, y0, w, h, lx, ly, w * ls, h * ls, ls))) {
                if (!g_game_ph) {   /* the frieze's window: a dark wooden frame with a shadow, like the file panels */
                    float f = ls * 4.0f, r = ls * 3.0f;
                    sc_fill(lx - f + ls * 3, ly - f + ls * 4, w * ls + 2 * f, h * ls + 2 * f, 0xFF0A1A08u, 90, r);
                    sc_fill(lx - f, ly - f, w * ls + 2 * f, h * ls + 2 * f, 0xFF4A2A12u, 256, r);
                }
                ROLE(R2D_UI, sc_blit(g_job_fs_top, 256, 192, x0, y0, w, h, lx, ly, w * ls, h * ls, 256, 0, 0, !opaque));
            }
        }
        {   /* the port's settings, from the file screen too: a button in the corner
             * with the key / buttons that open them anywhere */
            int sch = dialogue_scheme();
            const char *k = sch == DLG_KBM ? "Esc" : sch == DLG_PS ? "PS" : sch == DLG_NS ? "Home" : "Guide";
            float h = g_ch * 0.062f, px = h * 0.56f / 16.0f, kp = h * 0.5f / 16.0f * 1.6f;
            float kw = sc_text_width(k, kp) + h * 0.6f, ww = sc_text_width("Settings", px);
            float w = h * 0.2f + kw + h * 0.25f + ww + h * 0.35f, x = g_ch * 0.03f, y = g_ch * 0.03f;
            sc_fill(x, y, w, h, 0xFF1B1D24u, 200, h * 0.3f);
            float kx = x + h * 0.2f, ky = y + h * 0.13f, kh = h * 0.74f;
            sc_fill(kx, ky + kh * 0.08f, kw, kh, 0xFF15130Fu, 190, kh * 0.22f);
            sc_fill(kx, ky, kw, kh * 0.92f, 0xFFEDE6D2u, 256, kh * 0.22f);
            sc_draw_text(kx + (kw - sc_text_width(k, kp)) * 0.5f, ky + (kh * 0.92f - 16 * kp) * 0.5f - kp * 0.3f, kp, k, 0xFF2A241Au, 256);
            sc_draw_text(kx + kw + h * 0.25f, y + (h - 14 * px) / 2 - px, px, "Settings", 0xFFF6F1E4u, 256);
            sc_hit(x, y, w, h, HUD_SETTINGS);
        }
    } else if (!capture && touch == 0 && a_has_3d && assist_ship_view() && !single_env.noyard) {
        sc_place_shipview();
    } else if (!capture && touch == 0 && a_has_3d && !coll_sw) {
        /* FIELD: the 3D view with the HUD; the top screen is the map (or a text box, or nothing) */
        int bx0, by0, bx1, by1;
        int kind = sc_classify_top(top, &bx0, &by0, &bx1, &by1);
        field_top = kind;
        int halted = gs_msg_halted();
        int made = 0, marking = 0, mark = kind == TOP_PICTURE && assist_mark_scene(&made, &marking);
        static int story_was;
        int credits = st_credits();
        if (!credits) g_cred_out = 0;
        else {   /* (the bars of a cutscene: the camera draws back from the last picture into the room, to the end) */
            u16 wv; memcpy(&wv, &g_io9[0x44], 2);
            if (g_cred_out > 0 || ((dc_a & 0x2000) && ((wv >> 8) > 8 || ((wv & 0xFF) < 184 && (wv & 0xFF) > (wv >> 8))))) g_cred_out += 1 / 45.0f;
            if (g_cred_out >= 1) { g_cred_out = 1; credits = 0; }
        }
        int story = credits ? 0 : g_game_ph ? ph_story(top) : (kind == TOP_TEXT || kind == TOP_EMPTY) && st_story(a_top);
        if (credits) place_credits(top);
        else if (story && g_game_ph) place_story(story_was ? (a_top ? g_job_a2d : g_job_b2d) : NULL);   /* (the words' layers are drawn from the frame after) */
        else if (story) place_story(story_was ? (a_top ? g_job_a2d : g_job_b2d) : NULL);   /* (the same: from the first letter) */
        else if (mark) sc_place_mark(top, made, marking);
        else { place_main(0); edge_cover(); st_bar_sides(); sc_cinema_bars(); }
        story_was = story;
        if (mark || story || credits) {}
        else if (kind == TOP_TEXT) {
            g_ctx_name = "field+text";
            /* the message box at the top of the picture, just under the hearts row and
             * clear of the item icon, still well above reading size */
            int w, h;
            const u32 *box = sc_message_box(a_top ? g_job_a2d : g_job_b2d, &w, &h);
            if (box) {
                float s = (float)g_ch / 192.0f * 0.8f;
                if (w * s > g_cw * 0.62f) s = g_cw * 0.62f / w;
                ROLE(R2D_UI, sc_blit(box, w, h, 0, 0, w, h, (g_cw - w * s) * 0.5f, g_ch * 0.10f, w * s, h * s, 250, 0, 0, 1));
            }
        } else if (kind == TOP_PICTURE) {
            g_ctx_name = "field";
            /* the corner map belongs to play: it fades with the picture and stays out
             * of cutscenes (letterboxed by window 0) */
            u16 mb; memcpy(&mb, &g_io9[0x6C], 2);
            int mf = (mb >> 14) & 3 ? (mb & 31) > 16 ? 16 : (mb & 31) : 0;
            u16 wv; memcpy(&wv, &g_io9[0x44], 2);
            int cine = (dc_a & 0x2000) && ((wv >> 8) > 8 || ((wv & 0xFF) < 184 && (wv & 0xFF) > (wv >> 8)));
            { extern int g_cine_now; g_cine_now = cine; seen_cine = 1; }   /* (gl3d's cutscene focus) */
            int alpha = 256 * (16 - mf) / 16;
            /* fade the corner map while Link (or what the action prompt points at)
             * is under it, so it never hides him */
            int under = 0;
            {
                float h = sc_mini_h(), w = h * 244 / 170, x = sc_mini_x(w), y = sc_mini_top();
                float lx, ly; assist_link_screen(&lx, &ly);
                const Placed *p = &g_touch_place;
                float X = p->x + (lx + (p->wide ? g_screen_wide_ext : 0)) * p->s, Y = p->y + ly * p->s;
                float m = g_ch * 0.06f;   /* his body around the measured point */
                /* (not at sea: the ship is in the middle of the view, and Link's field position is
                 * stale there; with the larger map sizes it put him "under" the map and the map
                 * faded for the whole voyage) */
                if (!(g_game_ph && sc_course_is("sea")) && X > x - m && X < x + w + m && Y > y - m * 2 && Y < y + h + m * 0.5f) under = 1;
                float ax, ay; const char *verb;
                if (assist_prompt(&ax, &ay, &verb)) {
                    float AX = p->x + (ax + (p->wide ? g_screen_wide_ext : 0)) * p->s, AY = p->y + ay * p->s;
                    if (AX > x - m && AX < x + w + m && AY > y - m && AY < y + h + m * 2) under = 1;
                }
            }
            {   /* aiming an item (a boomerang's path, a bombchu's, a reticle): the whole view is the
                 * player's to point at, so the corner map makes room */
                float ax, ay; int apath;
                if (assist_aim(&ax, &ay, &apath)) under = 2;
                /* answers to a question (speech bubbles at the right of the touch screen, where the
                 * map sits): it steps aside until one is picked */
                int assist_answers_up(void);
                if (assist_answers_up()) under = 2;
                /* the place-name card on entering (ST): over the map or its labels, they step aside */
                int c0, c1, c2, c3;
                if (sc_place_card(&c0, &c1, &c2, &c3)) {
                    float h = sc_mini_h(), w = h * 244 / 170, x = sc_mini_x(w), y = sc_mini_top(); const Placed *p = &g_touch_place;
                    float X0 = p->x + (c0 + (p->wide ? g_screen_wide_ext : 0)) * p->s, X1 = p->x + (c2 + (p->wide ? g_screen_wide_ext : 0)) * p->s;
                    float Y0 = p->y + c1 * p->s, Y1 = p->y + c3 * p->s, lab = g_ch * 0.062f * 3.5f;   /* (the labels' room left of the map) */
                    if (X1 > x - lab && X0 < x + w && Y1 > y && Y0 < y + h) under = 2;
                }
            }
            float want = under == 2 ? 0.0f : under ? 0.18f : 1.0f;
            g_mini_aside = under == 2;
            g_mini_fade += (want - g_mini_fade) * 0.18f;
            /* only in play itself: a panel the game puts over the field (the Slate,
             * ...) is a screen of its own, without the map or the port's HUD */
            int game_ui_mode(void);
            int assist_paused(void);
            int play = game_ui_mode() == 1 && !assist_paused();   /* (the pause screen is no play: no corner map, no HUD) */
            if (!play) g_ctx_name = "panel";
            int shown = !halted && !cine && !g_iris && play ? alpha : 0, sea = g_game_ph && sc_course_is("sea");
            if (!g_game_ph) {   /* it comes and goes in a few frames, not at once; after a black screen it waits a little (the
                                 * door's circle starts a frame or two later: the map flashed alone on the black) */
                static float v; static u64 last, black;
                float d = g_frames - last > 3 || g_peek ? 1e9f : (float)(g_frames - last);
                last = g_frames;
                if (d > 1e8f) { v = 0; black = g_frames; }
                if (!alpha) black = g_frames;
                if (v > shown) v = fmaxf((float)shown, v - 40 * (d > 3 ? 3 : d));
                else if (g_frames - black > 4) v = fminf((float)shown, v + 26 * (d > 3 ? 3 : d));
                if (v > alpha) v = (float)alpha;
                shown = (int)v;
            }
            g_hud_alpha = !g_peek ? shown : 0;
            if (g_peek) sc_minimap(top, 1, alpha);
            else if (sea ? alpha > 0 && !g_mini_hidden && play : shown > 0 && !g_mini_hidden) sc_minimap(top, 0, (int)((sea ? alpha : shown) * g_mini_fade));
            if (!g_peek) top_remark(top);
            if (!g_game_ph && !g_peek) sc_top_look(top, alpha, cine);
            /* (at sea the DS keeps the chart up through talk and the spyglass view:
             * Ciela adding a newly found island to it, Linebeck's remarks; it stays
             * in the corner) */
        } else g_ctx_name = "field (no map)";
    } else if (!capture && touch == 1 && a_has_3d && game_ui_mode() == 21 && !sc_course_is("sea") && a_2d_coverage() < 70 &&
               !single_env.noyard) {
        /* (the shipyard's Customize: at sea the Collection is mode 21 too, with the sea's 3D on the upper screen, and
         * was shown as the shipyard's board; on land too where the field's 3D stays on under it. Customize's upper
         * screen is mostly the ship (2D over 15% of it), the Collection's is its panel (all of it)) */
        sc_place_shipyard(top);
    } else if (!capture && (touch == 1 || coll_sw) &&
               sc_black_share(top) >= 99 && sc_black_share(g_job_touch) >= 99) {
        /* FADE-TO-BLACK BETWEEN FIELD AND MENU: keep the canvas pure black instead of
         * drawing a ghostly empty map frame or flashing a 2-pane blur layout for 1-2 frames. */
        g_ctx_name = "menu";
        sc_fill(0, 0, (float)g_cw, (float)g_ch, 0xFF000000u, 256, 0);
    } else if (!capture && (touch == 1 || coll_sw) && (a_2d_coverage() > 70 || coll_sw) &&
               (!g_want_menu || !job_width(g_job_mb[0]) || !job_width(g_job_mb[1])) &&
               sc_black_share(top) >= 75 && sc_black_share(g_job_touch) >= 75) {
        /* First frame entering a two-screen menu while still fading up from black: wait
         * one frame for g_job_mb to populate so the 2-pane fallback never flashes. */
        g_ctx_name = "menu";
        sc_fill(0, 0, (float)g_cw, (float)g_ch, 0xFF000000u, 256, 0);
    } else if (!capture && (touch == 1 || coll_sw) && (a_2d_coverage() > 70 || coll_sw) && g_want_menu &&
               job_width(g_job_mb[0]) && job_width(g_job_mb[1]) &&
               sc_coverage(g_job_mb[0]) >= 95 && sc_coverage(g_job_mb[1]) >= 95) {
        /* TWO-SCREEN MENU (Collection, ...): one board across the screen, what the
         * top screen shows on its left half, what you touch on its right half */
        g_ctx_name = "menu";
        float s = g_cw / 544.0f; if (g_ch / 224.0f < s) s = g_ch / 224.0f;
        int W = (int)(g_cw / s + 0.999f), H = (int)(g_ch / s + 0.999f);
        if (W > 768) W = 768;
        if (H > 400) H = 400;
        /* (Spirit Tracks' letters: the upper screen's lowest background is no panel but the picture itself, the
         * map a letter marks; taken for the board it was lost, and its top rows ran along the board's top edge.
         * When it doesn't look like the touch screen's panel, the board is the touch screen's alone and the
         * upper screen's background is shown whole with the rest of that screen) */
        int top_pic = 0;
        if (!g_game_ph) {
            long m[2][3] = {{0}};
            for (int k = 0; k < 2; k++) for (int y = 36; y < 156; y += 6) for (int x = 24; x < 232; x += 6) {
                u32 v = g_job_mb[k][y * 256 + x];
                m[k][0] += (v >> 16) & 255; m[k][1] += (v >> 8) & 255; m[k][2] += v & 255;
            }
            long d = labs(m[0][0] - m[1][0]) + labs(m[0][1] - m[1][1]) + labs(m[0][2] - m[1][2]);
            top_pic = d / (20 * 35) > 90;   /* (mean colours, summed over the three channels) */
        }
        /* (and a model the upper screen shows in 3D, the Collection's treasures and train parts: the 3D isn't in
         * the layers above, so the upper screen goes in whole, as drawn, 3D included, when its picture differs
         * from those layers put together) */
        int top3d = 0;
        int gpu3d_last_polys(void);
        if (!g_game_ph && a_top && a_has_3d && job_width(top) == 256 && gpu3d_last_polys() > 0) {
            int diff = 0;
            for (int y = 0; y < 192; y += 2) for (int x = 0; x < 256; x += 2) {
                u32 c = g_job_mc[0][y * 256 + x], want = (c >> 24) ? c : g_job_mb[0][y * 256 + x], got = top[y * 256 + x];
                int d = abs((int)((want >> 16) & 255) - (int)((got >> 16) & 255)) + abs((int)((want >> 8) & 255) - (int)((got >> 8) & 255)) + abs((int)(want & 255) - (int)(got & 255));
                diff += d > 48;
            }
            top3d = diff > 40;
        }
        if (top3d) top_pic = 1;
        sc_build_board(top_pic ? g_job_mb[1] : g_job_mb[0], g_job_mb[1], W, H);
        ROLE(R2D_UI, sc_blit(g_board, W, H, 0, 0, W, H, 0, 0, W * s, H * s, 256, 0, 0, 0));
        float y0 = (H - 192) * 0.5f, xl = W * 0.25f - 128, xr = W * 0.75f - 128;
        if (top3d) sc_framed(top, 256, 192, 0, 0, 256, 192, xl * s, y0 * s, 256 * s, 192 * s, 256);
        else {
            if (top_pic) ROLE(R2D_UI, sc_framed(g_job_mb[0], 256, 192, 0, 0, 256, 192, xl * s, y0 * s, 256 * s, 192 * s, 256));
            ROLE(R2D_UI, sc_blit(g_job_mc[0], 256, 192, 0, 0, 256, 192, xl * s, y0 * s, 256 * s, 192 * s, 256, 0, 0, 1));
        }
        /* the touch screen's corner buttons (Back, Exit) go to the board's corners */
        static u32 mc[256 * 192];
        memcpy(mc, g_job_mc[1], sizeof mc);
        float m = g_ch * 0.035f;
        for (int side = 0; side < 2; side++) {
            int x0, x1;
            int y0b = 160;
            int ok = sc_corner_button(g_job_mobj, side, &x0, &x1, &y0b);
            if (slog) {
                int lo = 256, hi = -1, top = 999;
                for (int y = 140; y < 192; y++) for (int k = 0; k < 40; k++) { int x = side ? 255 - k : k; if (g_job_mobj[y * 256 + x] >> 24) { if (x < lo) lo = x; if (x > hi) hi = x; if (y < top) top = y; } }
                fprintf(stderr, "[single] corner %d ok=%d lo=%d hi=%d top=%d\n", side, ok, lo, hi, top);
            }
            if (!ok) continue;
            int w = x1 - x0, h = 192 - y0b;
            float dx = side ? g_cw - m - w * s : m, dy = g_ch - m - h * s;
            ROLE(R2D_UI, sc_blit(g_btn[side], 256, 192, x0, y0b, w, h, dx, dy, w * s, h * s, 256, 0, 0, 1));
            g_moved[g_nmoved++] = (Moved){x0, y0b, x1, 192, dx, dy, s};
            /* (the train's screens, Arrange Cars, Purchase Car and the Collection's: the wall under the button is a pattern over the
             * board, so the hole takes the wall 32 pixels further in, one repeat of it, instead of the board's plain colour) */
            int wall = !g_game_ph && (game_ui_mode() == 13 || game_ui_mode() == 14 || game_ui_mode() == 19), in = side ? -32 : 32;
            for (int y = y0b; y < 192; y++) for (int x = x0; x < x1; x++) if (g_btn[side][y * 256 + x] >> 24) {
                int from = y * 256 + x + in;
                mc[y * 256 + x] = wall && x + in >= 0 && x + in < 256 && !(g_job_mobj[from] >> 24) ? g_job_mc[1][from] : 0;
            }
        }
        /* what the DS cut at its screen edges (Spirit Tracks' page tabs, half out of sight) sits in the
         * middle of the board here: it fades out as if tucked under the board, not sliced */
        if (!g_game_ph)
            for (int y = 0; y < 192; y++)
                for (int k = 0; k < 10; k++)
                    for (int side = 0; side < 2; side++) {
                        u32 *p = &mc[y * 256 + (side ? 255 - k : k)];
                        u32 a = *p >> 24;
                        if (a) { a = a * (u32)(k + 1) / 11u; *p = (*p & 0x00FFFFFFu) | (a ? a : 1) << 24; }
                    }
        ROLE(R2D_UI, sc_blit(mc, 256, 192, 0, 0, 256, 192, xr * s, y0 * s, 256 * s, 192 * s, 256, 0, 0, 1));
        g_touch_place = (Placed){xr * s, y0 * s, s, 256, 192, 1, 0};
        g_touch_ok = 1;
    } else if (!capture && (touch == 1 ? a_2d_coverage() > 70 : !a_has_3d) && sc_black_share(top) == 100 && sc_black_share(g_job_touch) >= 50) {
        /* A QUESTION ON BLACK (saving before the last fight): nothing on the upper screen, a box and its answers on the
         * other: that one alone, whole, instead of two empty frames side by side */
        g_ctx_name = "menu";
        float s = (float)g_ch / 192.0f * 0.92f, x = (g_cw - 256 * s) * 0.5f, y = (g_ch - 192 * s) * 0.5f;
        sc_fill(0, 0, (float)g_cw, (float)g_ch, 0xFF000000u, 256, 0);
        ROLE(R2D_UI, sc_blit(g_job_touch, 256, 192, 0, 0, 256, 192, x, y, 256 * s, 192 * s, 256, 0, 0, 0));
        g_touch_place = (Placed){x, y, s, 256, 192, 1, 0};
        g_touch_ok = 1;
    } else if (!capture && (touch == 1 ? a_2d_coverage() > 70 : !a_has_3d)) {
        /* TWO-PANE MENU (Collection, ...): both screens are menu panels. One menu
         * with the information on the left and what you touch on the right, both
         * large enough to read, over the menu's own background. */
        g_ctx_name = "menu";
        sc_backdrop_blur(g_job_touch, 256, 192, 110);
        float gap = g_ch * 0.03f, pw = (g_cw - 3 * gap) * 0.5f, ph = pw * 192 / 256;
        if (ph > g_ch - 2 * gap) { ph = g_ch - 2 * gap; pw = ph * 256 / 192; }
        float y = (g_ch - ph) * 0.5f, xl = (g_cw - 2 * pw - gap) * 0.5f, xr = xl + pw + gap;
        ROLE(R2D_UI, sc_framed(top, 256, 192, 0, 0, 256, 192, xl, y, pw, ph, 256));
        ROLE(R2D_UI, sc_framed(g_job_touch, 256, 192, 0, 0, 256, 192, xr, y, pw, ph, 256));
        g_touch_place = (Placed){xr, y, pw / 256, 256, 192, 1, 0};
        g_touch_ok = 1;
    } else if (!capture && touch == 1 && a_has_3d) {
        /* MAP ON THE TOUCH SCREEN: the map is the picture, the game a small window */
        /* The map at full height on the left (its Memo/Erase tools stay clear), the
         * live game view in the column that leaves on the right. */
        g_ctx_name = "map";
        float s = (float)g_ch / 192.0f, mw = 256 * s;
        if (!g_game_ph && game_ui_mode() == 9) {
            /* THE SPIRIT FLUTE: Link playing (the upper screen, with its row of pipes) is the picture; the
             * buttons are the notes (the legend over the picture, single_draw_flute; assist_st.c plays them) */
            /* (as a single-screen game shows it: the whole picture, Link playing in the wide view at the chosen resolution,
             * the pipes at its foot. The upper screen here is engine A's picture, 3D and all, so it is placed as the field
             * is: high resolution and wide. It was the DS's 256 x 192 picture, 4:3 and blocky: playtest) */
            g_ctx_name = "flute";
            place_flute(touch);
        } else {
            if (!g_game_ph) map_slide();
            map_panel(top, mw);
            int mrole = !g_game_ph && game_ui_mode() == 2 ? R2D_MAP : R2D_UI;
            if (!sc_map_gpu(g_job_touch, mw, (float)g_ch, mrole))
                ROLE(mrole, sc_blit(g_job_touch, 256, 192, 0, 0, 256, 192, 0, 0, mw, (float)g_ch, 256, 0, 0, 0));
            g_touch_place = (Placed){0, 0, s, 256, 192, 1, 0};
            g_touch_ok = 1;
        }
    } else if (ledger) {
        sc_place_ledger(&shop, ledger_kept);
    } else if (capture && sc_course_is("boss_pluck") && g_s3d_frame[0] != ~0ull && g_frames - g_s3d_frame[0] < 6) {
        /* TWO VIEWS (Crayk): the arena (the touch screen) is the picture; Crayk's eye view (the top
         * screen) is a round bubble, the way the fight presents it: you watch Link through the
         * invisible boss's eye. While the top screen tells his entrance (the intro camera, high over
         * the arena, the name card) the top screen is the picture, whole: it was in the bubble,
         * small. It ends when the top camera drops to his eye (the camera manager's +8 camera under
         * 5 units up; the entrance camera is ~19 up, his eye ~1.5-1.8) or the player has Link
         * (PlayerControl +0x7C); after that the bubble stays, except through a long loss of control
         * with the top camera off his eye (the fight's end). Playtests 2026-12-21: the arena was
         * the DS-sized picture (low resolution); "I want the camera to show Crayk when his title
         * card is on screen" and his eye view in the bubble; and the fight ran slowly once the
         * views were high resolution (read back from the graphics card and converted every frame:
         * ~25 ms a frame at 8x). Now the main picture stays on the card (pov_card) and the bubble is
         * the DS-sized eye view, scaled smoothly. */
        static u64 ctl_at; static int ctl_room = -1;
        int top_eye = 0;
        {   u32 pc = rd32(0x027E0FB8u);
            int ctl = pc >= 0x02000000u && pc < 0x02400000u && rd8(pc + 0x7C);
            int room = (int)rd8(rd32(0x027E09A4u) + 0x0A);   /* (a new visit starts over) */
            if (room != ctl_room || g_frames < ctl_at) { ctl_room = room; ctl_at = 0; }
            if (ctl) ctl_at = g_frames;
            u32 cm = rd32(0x027E0F64u), c8 = cm >= 0x02000000u && cm < 0x02400000u ? rd32(cm + 8) : 0;
            if (c8 >= 0x02000000u && c8 < 0x02400000u) top_eye = (s32)rd32(c8 + 0x264) < 5 * 4096;
        }
        int eye = single_env.povearly || top_eye || (ctl_at && g_frames - ctl_at < 240);
        g_ctx_name = eye ? "pov" : "pov intro";
        int main_k = eye ? 1 : 0, w = g_s3d_w[main_k];
        float s = (float)g_ch / 192.0f, dw = w * s;
        if (main_k == 0 && dw < g_cw) { s = (float)g_cw / w; dw = (float)g_cw; }   /* (the entrance covers the canvas) */
        place_view_at(main_k, 1, (g_cw - dw) * 0.5f, (g_ch - 192 * s) * 0.5f, dw, 192 * s);
        g_touch_place = (Placed){(g_cw - w * s) * 0.5f, 0, s, w, 192, touch, 1};
        g_touch_ok = eye;
        sc_draw_hud(touch);
        if (!eye) goto pov_done;
        float d = g_ch * 0.40f, bx = g_cw - d - g_ch * 0.035f, by = g_ch * 0.36f;   /* (under the item icon and its "Put Away") */
        int tw = g_s3d_w[0];
        float rim = g_ch * 0.012f;
        u32 ring[1] = {0xFF2A2018u};
        sc_blit(ring, 1, 1, 0, 0, 1, 1, bx - rim * 1.6f + g_ch * 0.006f, by - rim * 1.6f + g_ch * 0.01f, d + rim * 3.2f, d + rim * 3.2f, 90, 0, 1, 0);   /* shadow */
        sc_blit(ring, 1, 1, 0, 0, 1, 1, bx - rim, by - rim, d + 2 * rim, d + 2 * rim, 256, 0, 1, 0);                                             /* rim */
        /* the square middle of the eye view, filling the circle */
        sc_blit(g_s3d[0], tw, 192, (tw - 192) / 2, 0, 192, 192, bx, by, d, d, 256, 0, 1, 0);
        pov_done:;
    } else if (capture && !g_game_ph && sc_course_is("b_last23") && (st_last_bubble() || st_lower_box()) &&
               g_s3d_frame[0] != ~0ull && g_s3d_frame[1] != ~0ull && g_frames - g_s3d_frame[0] < 6 && g_frames - g_s3d_frame[1] < 6) {
        /* TWO VIEWS (Spirit Tracks, Malladus's last fight, b_last23): once Link is the player's, the DS's two screens
         * are two shots: a close shot from behind Link and Zelda up at Malladus (the upper screen) over the arena (the
         * lower one). The arena is the picture, wide and at the chosen resolution; the close shot is a bubble, as
         * Crayk's eye view is in Phantom Hourglass. Before that his entrance is one tall view over both screens and stays
         * the halves (below), and in the talk that follows only the lower screen holds anything (below). Chosen
         * 2026-12-22 from a mockup: "this looks better overall". */
        int bubble = st_last_bubble();
        g_ctx_name = bubble ? "last fight" : "last fight talk";
        int w = g_s3d_w[1];
        float s = (float)g_ch / 192.0f, dw = w * s;
        if (dw < g_cw) { s = (float)g_cw / w; dw = (float)g_cw; }   /* (cover the canvas) */
        float ox = (g_cw - dw) * 0.5f, oy = (g_ch - 192 * s) * 0.5f;
        static int povk = -1; if (povk < 0) { const char *e = getenv("ST_LASTPOV"); povk = e ? atoi(e) : 1; }
        place_view_at(1, povk, ox, oy, dw, 192 * s);
        g_touch_place = (Placed){ox, oy, s, w, 192, touch, 1};
        g_touch_ok = 1;
        if (!bubble) {
            /* THE TALK before the fight (Zelda and Link, "You distract Malladus ..."): the upper screen is only sky, the
             * two of them and the text box are the lower screen's; as the halves the box covered their faces. The lower
             * screen whole, its text box at the foot */
            {   /* its text box, built from its own sprites (box palette 14, words 15, page arrow 13) on the engine showing the
                 * lower screen: with 3D on both screens in turn the box is in neither the 2D layers nor the 3D pictures here.
                 * Kept from the last frame it was found (the engines trade screens every frame) */
                static u32 bimg[256 * 192]; static int have, kr[4];
                int r[4]; int assist_st_touch_msgbox(int r[4]);
                int gpu2d_obj_image(int, int, u32 *, int, int, int *, int *);
                if (assist_st_touch_msgbox(r)) {
                    int e = gpu_a_on_top() ? 1 : 0;
                    static u32 px[64 * 64];
                    memset(bimg, 0, sizeof bimg);
                    for (int i = 127; i >= 0; i--) {   /* (sprite 0 drawn last: on top) */
                        const u8 *o = &g_oam[(e ? 0x400 : 0) + i * 8];
                        int pal = o[5] >> 4;
                        if ((o[1] & 3) == 2 || pal < 13) continue;
                        int x = (o[2] | o[3] << 8) & 0x1FF, y = o[0], w, h;
                        if (x >= 256) x -= 512;
                        if (y >= 192) y -= 256;
                        if (x >= r[2] || y >= r[3] || !gpu2d_obj_image(e, i, px, 64, 64, &w, &h) || x + w <= r[0] || y + h <= r[1]) continue;
                        for (int yy = 0; yy < h; yy++) for (int xx = 0; xx < w; xx++) {
                            int X = x + xx, Y = y + yy; u32 c = px[yy * w + xx];
                            if (X >= 0 && X < 256 && Y >= 0 && Y < 192 && (c >> 24)) bimg[Y * 256 + X] = c;
                        }
                    }
                    memcpy(kr, r, sizeof kr); have = 1;
                } else if (!st_lower_box()) have = 0;
                if (have) {
                    int bw = kr[2] - kr[0], bh = kr[3] - kr[1];
                    float bs = (float)g_ch / 192.0f * 0.8f;
                    if (bw * bs > g_cw * 0.62f) bs = g_cw * 0.62f / bw;
                    ROLE(R2D_UI, sc_blit(bimg, 256, 192, kr[0], kr[1], bw, bh, (g_cw - bw * bs) * 0.5f, g_ch * 0.96f - bh * bs, bw * bs, bh * bs, 256, 0, 0, 1));
                }
            }
            goto last_done;
        }
        sc_draw_hud(touch);
        /* the close shot: the DS-sized upper picture's 4:3 middle, in a framed bubble at the top right */
        float bh = g_ch * 0.34f, bw = bh * 4 / 3, mg = g_ch * 0.035f, bx = g_cw - bw - mg, by = mg;
        float rim = g_ch * 0.008f;
        u32 shade[1] = {0xFF000000u}, ring[1] = {0xFFB8A878u};
        sc_blit(shade, 1, 1, 0, 0, 1, 1, bx - rim + g_ch * 0.006f, by - rim + g_ch * 0.01f, bw + 2 * rim, bh + 2 * rim, 90, 0, 1, 0);
        sc_blit(ring, 1, 1, 0, 0, 1, 1, bx - rim, by - rim, bw + 2 * rim, bh + 2 * rim, 256, 0, 1, 0);
        int tw = g_s3d_w[0];
        sc_blit(g_s3d[0], tw, 192, (tw - 256) / 2, 0, 256, 192, bx, by, bw, bh, 256, 0, 1, 0);
        /* the upper screen's text box (Zelda's lines in the fight) at the top, clear of the bubble */
        for (int eng = 0; eng < 2; eng++) {
            int tbw, tbh; const u32 *box = sc_text_box_of(g_s2d[eng][0], &tbw, &tbh);
            if (!box) continue;
            float bs = (float)g_ch / 192.0f * 0.8f, room = bx - 2 * mg;
            if (tbw * bs > room) bs = room / tbw;
            ROLE(R2D_UI, sc_blit(box, tbw, tbh, 0, 0, tbw, tbh, mg + (room - tbw * bs) * 0.5f, g_ch * 0.10f, tbw * bs, tbh * bs, 250, 0, 0, 1));
            break;
        }
        last_done:;
    } else if (title_view && g_s3d_frame[0] != ~0ull && g_frames - g_s3d_frame[0] < 6) {
        g_ctx_name = "title";
        int w = g_s3d_w[0];
        float s = (float)g_ch / 192.0f, dw = w * s;
        if (dw < g_cw) { s = (float)g_cw / w; dw = (float)g_cw; }   /* (cover the canvas) */
        place_view(0, (g_cw - dw) * 0.5f, (g_ch - 192 * s) * 0.5f, dw, 192 * s);
        {   /* a click anywhere is a touch on the (unseen) lower screen */
            float ts = fmaxf((float)g_cw / 256, (float)g_ch / 192);
            g_touch_place = (Placed){(g_cw - 256 * ts) * 0.5f, (g_ch - 192 * ts) * 0.5f, ts, 256, 192, touch, 0};
            g_touch_ok = 1;
        }
        sc_draw_title_words();
    } else if (fish_view && ((g_s3d_frame[0] != ~0ull && g_frames - g_s3d_frame[0] < 6) || (g_s3d_frame[1] != ~0ull && g_frames - g_s3d_frame[1] < 6))) {
        place_fish_view(touch); oc_seen = g_frames; oc_fish = 1;   /* (the pause keeps it, as one camera's) */
    } else if (salv_view && g_s3d_frame[1] != ~0ull && g_frames - g_s3d_frame[1] < 6) {
        g_ctx_name = "salvage";
        int w = g_s3d_w[1];
        float s = (float)g_ch / 192.0f, dw = w * s;
        if (dw < g_cw) { s = (float)g_cw / w; dw = (float)g_cw; }   /* (cover the canvas) */
        /* the dive is the lower screen's camera (the upper one watches the ship from the surface); the game builds the
         * sea round the arm only as wide as the DS screen, so the wide picture's sides showed the bare backdrop (light
         * blue panels beside the dark water): the sides are the deep sea's colour instead */
        static int dk = -2; if (dk == -2) { const char *e = getenv("PH_SALVK"); dk = e ? atoi(e) : -1; }
        if (dk == 2) place_blend_view((g_cw - dw) * 0.5f, (g_ch - 192 * s) * 0.5f, dw, 192 * s);   /* (tests) */
        else place_view(dk >= 0 ? dk : 1, (g_cw - dw) * 0.5f, (g_ch - 192 * s) * 0.5f, dw, 192 * s);
        float l = g_cw * 0.5f - 128 * s, r = g_cw * 0.5f + 128 * s;
        if (dk < 0 && dw > 256 * s + 2) {
            sc_fill(0, 0, l, (float)g_ch, 0xFF081233u, 256, 0); sc_fill(r, 0, g_cw - r, (float)g_ch, 0xFF081233u, 256, 0);
        }
        /* the lower screen's own 2D over the dive (the arm's hearts, the depth line, Back), and a text box from either */
        for (int eng = 0; eng < 2; eng++) {
            int bw, bh; const u32 *box = sc_text_box_of(g_s2d[eng][0], &bw, &bh);
            if (box) {
                float bs = (float)g_ch / 192.0f * 0.8f;
                if (bw * bs > g_cw * 0.62f) bs = g_cw * 0.62f / bw;
                sc_blit(box, bw, bh, 0, 0, bw, bh, (g_cw - bw * bs) * 0.5f, g_ch * 0.10f, bw * bs, bh * bs, 250, 0, 0, 1);
            }
        }
        if (game_mode() == 2) sc_draw_hud(touch);   /* (the lower screen's own sprites: the arm's hearts, its depth line, Back) */
        g_touch_place = (Placed){(g_cw - w * s) * 0.5f, (g_ch - 192 * s) * 0.5f, s, w, 192, touch, 1};
        g_touch_ok = 1;
    } else if (one_view && g_s3d_frame[1] != ~0ull && g_frames - g_s3d_frame[1] < 6) {
        /* ONE VIEW (the opening at sea before the title): the two screens' cameras
         * don't continue each other there, so a stitched picture shows a seam. The
         * lower screen's shot is the picture, rendered as wide as the canvas. */
        g_ctx_name = "one view";
        int k = 1;
        int w = g_s3d_w[k];
        float s = (float)g_ch / 192.0f, dw = w * s;
        if (dw < g_cw) { s = (float)g_cw / w; dw = (float)g_cw; }   /* (cover the canvas) */
        place_view(k, (g_cw - dw) * 0.5f, (g_ch - 192 * s) * 0.5f, dw, 192 * s);
        g_touch_place = (Placed){(g_cw - w * s) * 0.5f, (g_ch - 192 * s) * 0.5f, s, w, 192, touch, 1};
        g_touch_ok = 1;
    } else if (one_cam && ((g_s3d_frame[0] != ~0ull && g_frames - g_s3d_frame[0] < 6) || (g_s3d_frame[1] != ~0ull && g_frames - g_s3d_frame[1] < 6))) {
        place_one_camera(touch); oc_seen = g_frames; oc_fish = 0;
    } else if (capture && g_s3d_frame[0] != ~0ull && g_s3d_frame[1] != ~0ull &&
               g_frames - g_s3d_frame[0] < 6 && g_frames - g_s3d_frame[1] < 6) {
        /* ONE TALL VIEW: the top screen continues the bottom one upward. Each half is
         * rendered wide enough that the two stacked make a 16:9 picture. */
        g_ctx_name = "stitched";
        float s = (float)g_ch / 384.0f;
        /* at high resolution when the card has both halves (gl3d.c glshow_hd_stack): this frame's picture goes over its
         * own half, the other keeps the one before */
        extern u64 g_hd_used; extern int g_stack_rows, g_stitched_3d, g_hd_front; int glshow_hd_stack(int half, int slot, int ds_w, int *w, int *h);
        g_hd_used = g_frames; g_stack_rows = g_ch / 2; g_stitched_3d = 1;
        int nk = g_s3d_frame[0] > g_s3d_frame[1] ? 0 : 1, hw, hh, hd = 0;
        if (g_split_ok && !g_mainl.on && g_s3d_w[0] == g_s3d_w[1] && glshow_hd_stack(g_s3d_frame[nk] == g_frames ? nk : -1, g_hd_front, g_s3d_w[nk], &hw, &hh)) {
            hd = 1; float dw = g_s3d_w[nk] * s;
            g_mainl.px = NULL; g_mainl.w = hw; g_mainl.h = hh; g_mainl.x = (g_cw - dw) * 0.5f; g_mainl.y = 0; g_mainl.dw = dw; g_mainl.dh = (float)g_ch; g_mainl.on = 1; g_mainl.gl = 1; g_mainl.soft = 0;
        }
        for (int k = 0; k < 2 && !hd; k++) {
            int w = g_s3d_w[k];
            sc_blit(g_s3d[k], w, 192, 0, 0, w, 192, (g_cw - w * s) * 0.5f, k * 192 * s, w * s, 192 * s, 256, 0, 0, 0);
        }
        /* each screen's own 2D layers (HUD, text, logos) over its half; engine B's
         * capture bitmaps are left out, they only redisplay the other 3D frame */
        if (!hd) feather_seam(g_ch / 2, g_ch / 192 > 1 ? g_ch / 192 : 1);   /* one DS pixel: halves come from alternate frames, so only soften the cut */
        int playing = game_mode() == 2;
        for (int k = 0; k < 2; k++)
            for (int eng = 1; eng >= 0; eng--) {
                if (playing && k == 1) continue;   /* the HUD is drawn full size below */
                ROLE(R2D_UI, sc_blit(g_s2d[eng][k], 256, 192, 0, 0, 256, 192, (g_cw - 256 * s) * 0.5f, k * 192 * s, 256 * s, 192 * s, 256, 0, 0, 1));
            }
        g_touch_place = (Placed){(g_cw - 256 * s) * 0.5f, 192 * s, s, 256, 192, touch, 0};
        g_touch_ok = 1;
        if (playing) {
            /* in a fight the HUD (hearts, item, Menu/Items, boss name) keeps the size
             * and place it has everywhere else */
            sc_draw_hud(touch);
        }
    } else {
        /* everything else for now: the touch screen as the picture */
        g_ctx_name = capture ? "dual-3d" : "2d";
        place_main(touch);
    }
    {   /* the focus rings fade with the touch screen (the game's own fades: master brightness) */
        u16 mb; memcpy(&mb, &g_io9[(touch ? 0x400 : 0) + 0x6C], 2);
        int mf = mb & 31; if (mf > 16) mf = 16;
        g_ring_a = ((mb >> 14) & 3) == 1 || ((mb >> 14) & 3) == 2 ? 256 * (16 - mf) / 16 : 256;
    }
    {   /* the answer the action button would pick: a ring around its bubble */
        int cx, cy;
        if (g_touch_ok && assist_choice(&cx, &cy)) {
            const Placed *p = &g_touch_place;
            float X = (float)(cx - 52 + (p->wide ? g_screen_wide_ext : 0)), Y = (float)(cy - 13);
            float x = p->x + X * p->s, y = p->y + Y * p->s, w = 104 * p->s, h = 26 * p->s, t = g_ch * 0.007f;
            sc_focus_ring(x, y, w, h, t);
        }
    }
    {   /* menu focus (assist.c): a ring around the focused button / item */
        int x0, y0, x1, y1, dx;
        /* the pause screen's buttons slide in and out, and the ring ran after them: it waits until they stand still */
        static u32 sum; static u64 moved, paused_at; int assist_paused(void);
        if (!g_game_ph) {
            u16 pw; memcpy(&pw, &g_io9[0x304], 2);
            const u8 *o = &g_oam[pw & 0x8000 ? 0x400 : 0]; u32 h = 0;
            for (int i = 0; i < 128; i++) { u32 v; memcpy(&v, o + i * 8, 4); h = h * 31 + v; }
            if (h != sum) { sum = h; moved = g_frames; }
            if (assist_paused()) paused_at = g_frames;
        }
        if (g_bar_gone && g_frames - g_bar_gone < 12) {}   /* (the bar just went: the ring stood alone on the black) */
        else if (paused_at && g_frames - paused_at < 20 && (g_frames - moved < 8 || g_frames != paused_at)) {}
        else if ((g_touch_ok || g_hud_ok) && assist_focus(&x0, &y0, &x1, &y1, &dx)) {
            /* (scenes through one camera draw the touch screen's sprites full size over the view (draw_hud): the ring
             * goes where they are, not on the view's own mapping of the touch screen. Spirit Tracks' Tower lobby, "Do you
             * want to go back to the entrance?": the ring sat on the message's words) */
            const Placed *p = g_hud_ok ? &g_hud_place : &g_touch_place;
            /* (... unless nothing of the HUD is there: a target in the touch screen's 3D, the shop's wares on its counter
             * (nightly 7), is where the scene draws that screen) */
            if (g_hud_ok && g_touch_ok && g_hud_img) {
                int ox = g_hud_place.wide ? dx : 0, any = 0;
                int sx0 = x0 + ox, sx1 = x1 + ox;
                if (sx0 < 0) sx0 = 0;
                if (sx1 > g_hud_place.w) sx1 = g_hud_place.w;
                int sy0 = y0 < 0 ? 0 : y0, sy1 = y1 > 192 ? 192 : y1;
                int stepx = (sx1 - sx0) > 12 ? (sx1 - sx0) / 4 : 2;
                int stepy = (sy1 - sy0) > 12 ? (sy1 - sy0) / 4 : 2;
                for (int sy = sy0; sy < sy1 && !any; sy += stepy)
                    for (int sx = sx0; sx < sx1 && !any; sx += stepx)
                        if (g_hud_img[sy * g_hud_place.w + sx] >> 24) any = 1;
                if (!any) p = &g_touch_place;
            }
            float X0 = p->x + (x0 + (p->wide ? dx : 0)) * p->s, Y0 = p->y + y0 * p->s, s = p->s;
            float w = (x1 - x0) * s, h = (y1 - y0) * s;
            for (int i = 0; i < g_nmoved; i++) {   /* a piece drawn elsewhere (menu corner buttons) */
                const Moved *m = &g_moved[i];
                int ix = (x1 < m->x1 ? x1 : m->x1) - (x0 > m->x0 ? x0 : m->x0);
                int iy = (y1 < m->y1 ? y1 : m->y1) - (y0 > m->y0 ? y0 : m->y0);
                int ta = (x1 - x0) * (y1 - y0), ma = (m->x1 - m->x0) * (m->y1 - m->y0), mn = ta < ma ? ta : ma;
                if (ix > 0 && iy > 0 && ix * iy * 2 >= mn) {
                    int rx0 = x0 > m->x0 ? x0 : m->x0, ry0 = y0 > m->y0 ? y0 : m->y0;
                    int rx1 = x1 < m->x1 ? x1 : m->x1, ry1 = y1 < m->y1 ? y1 : m->y1;
                    X0 = m->dx + (rx0 - m->x0) * m->s; Y0 = m->dy + (ry0 - m->y0) * m->s;
                    s = m->s; w = (rx1 - rx0) * s; h = (ry1 - ry0) * s;
                }
            }
            float t = g_ch * 0.0050f, pad = g_ch * 0.0012f;
            float x = X0 - pad, y = Y0 - pad; w += 2 * pad; h += 2 * pad;
            sc_focus_ring(x, y, w, h, t);
        }
    }
    if (game_mode() == 2) { sc_draw_pen(); sc_draw_surface_pen(); sc_draw_aim(); }
    if (game_mode() == 2) single_draw_flute();
    if (game_mode() == 2) sc_draw_map_icon(); else g_map_icon = 0;
    { double t = sc_cp_on() ? host_seconds() : 0; if (game_mode() == 2) sc_draw_field_hud(); sc_draw_rub(); if (sc_cp_on()) g_cp[4] += host_seconds() - t; }
    if (game_mode() == 2) sc_draw_prompt();   /* (over the HUD's own buttons: the corner map's Map / Hide covered "Speak" beside it) */
    if (game_mode() == 2) sc_draw_rail_marks();
    if (!seen_cine) { extern int g_cine_now; g_cine_now = 0; }
    sc_draw_fold();
    sc_draw_inspector();
    sc_draw_toast();
    g_want_fs = !capture && game_mode() == 3;
    if (!g_want_fs && g_fs_board) { free(g_fs_board); g_fs_board = NULL; }
    int in_map_view = !capture && touch == 1 && !coll_sw && a_has_3d && !g_game_ph && (game_ui_mode() == 2 || game_ui_mode() == 3) && a_2d_coverage() <= 70;
    g_want_menu = !capture && (touch == 1 || coll_sw || (!g_game_ph && (g_bar_linger > 0 || game_ui_mode() == 6))) && game_mode() == 2 && !in_map_view;
    {   /* the next frame's needs, from what this one showed */
        g_need = 0;
        if (capture) {
            /* stitched / bubble: engine A changes screens every frame, so next frame it
             * is on the other one: its 2D layers there, or the HUD if that is the bottom */
            g_need |= NEED_B2D | (a_top ? NEED_HUD : NEED_A2D);
            g_wide_touch_off = strcmp(g_ctx_name, "dual-3d") != 0;
        } else if (g_want_fs && !strcmp(g_ctx_name, "fileselect")) {
            u16 mb; memcpy(&mb, &g_io9[(touch ? 0x400 : 0) + 0x6C], 2);
            if (mb & 31) g_need |= NEED_TOP | NEED_TOUCH;
            g_wide_touch_off = 0;
        } else {
            int kind = field_top >= 0 ? field_top : sc_classify_top(top, &(int){0}, &(int){0}, &(int){0}, &(int){0});
            g_need |= NEED_TOP;
            if (touch == 1) g_need |= NEED_TOUCH | NEED_A2D;             /* menus, map */
            if (!a_has_3d) g_need |= NEED_TOUCH;                         /* 2D-only screens */
            if (kind == TOP_TEXT) g_need |= a_top ? NEED_A2D : NEED_B2D; /* the message box */
            if (!strcmp(g_ctx_name, "storybook")) g_need |= a_top ? NEED_A2D : NEED_B2D;   /* (the narration, however short) */
            if ((g_bar_linger || (!g_game_ph && game_ui_mode() == 6)) && !a_top) g_need |= NEED_A2D;              /* Spirit Tracks' menu bar, carried to the edges */
            if (!strcmp(g_ctx_name, "flute")) g_need |= NEED_FLUTE | NEED_A2D | NEED_B2D;   /* the flute's pipes over its own 3D; each screen's 2D (the touch screen's text box) */
            g_wide_touch_off = 0;
        }
    }
    note_bg_layers();
    veil_step(top);
    if (!g_game_ph && !strcmp(g_ctx_name, "menu")) { extern u64 g_hd_used; g_hd_used = g_frames; }   /* (the first picture back was the DS's own, coarse) */
    request_jobs(other);   /* for the next frame */
    if (sc_cp_on()) {
        static double tot; static int n; tot += host_seconds() - cpt0;
        if (++n == 300) {
            char b[256]; int o = snprintf(b, sizeof b, "[comp] %dx%d %s:", g_cw, g_ch, g_ctx_name);
            double sum = 0; for (int i = 0; i < 5; i++) { o += snprintf(b + o, sizeof b - o, " %s %.2f", g_cpn[i], g_cp[i] / n * 1e3); sum += g_cp[i]; g_cp[i] = 0; }
            fprintf(stderr, "%s, other %.2f, total %.2f ms\n", b, (tot - sum) / n * 1e3, tot / n * 1e3); tot = 0; n = 0;
        }
    }
    sc_canvas_end();
    /* stitched scenes want a wider 3D picture than the field view */
    {
        extern int g_stack_rows, g_stitched_3d;
        int last_view = !strncmp(g_ctx_name ? g_ctx_name : "", "last fight", 10);   /* (Malladus's last fight: one screen's view, as Crayk's) */
        int stitched_next = !ledger && capture && !(one_view || one_cam || title_view) && !sc_course_is("boss_pluck") && !last_view;
        int want = one_view || one_cam || title_view ? (int)(g_cw * 192.0f / g_ch + 0.5f) + 2
                 : stitched_next ? (int)(g_cw * 384.0f / g_ch + 0.5f) : -1;
        g_3d_ext_override = ledger ? 0 : want < 0 ? -1 : ((want - 256) / 2 > 256 ? 256 : (want - 256) / 2);
        g_stitched_3d = stitched_next;
        g_stack_rows = stitched_next ? g_ch / 2 : 0;
    }
}

/* ------------------------------------------------------------- public */
void single_init(int cw, int ch) {
    load_environment();
    if (cw > 4096) cw = 4096;   /* (the blitter's column tables) */
    g_cw = cw; g_ch = ch;
    free(g_canvas);
    g_canvas = calloc((size_t)cw * ch, 4);
    sc_canvas_reset();
}
/* the whole picture in memory (the canvas over the main layer): for screenshots,
 * thumbnails, the menu's backdrop and the harness. It is put together on each call
 * (millions of pixels): not for every frame - single_size() answers "how big". */
const u32 *single_canvas(int *w, int *h) { *w = g_cw; *h = g_ch; return g_canvas ? sc_flat() : NULL; }
int single_size(int *w, int *h) { *w = g_cw; *h = g_ch; return g_canvas != NULL; }
/* the canvas as drawn: premultiplied, over the main layer if there is one */
const u32 *single_overlay(int *w, int *h) { *w = g_cw; *h = g_ch; return g_canvas; }
const char *single_context(void) { return g_ctx_name; }
/* the map key: held, it shows the big map (after a moment, so a tap doesn't flash it);
 * tapped, it switches the corner map off or on */
void single_set_peek(int on) {
    if (on && !g_peek_key) { g_peek_key = 1; g_peek_since = g_frames; }
    else if (!on && g_peek_key) {
        g_peek_key = 0;
        if (g_frames - g_peek_since < 12) g_mini_hidden ^= 1;
        g_peek = 0;
    }
}
int single_minimap_hidden(void) { return g_mini_hidden; }

int single_touch(float cx, float cy, int *tx, int *ty) {
    for (int i = 0; i < g_nmoved; i++) {
        const Moved *m = &g_moved[i];
        float X = (cx - m->dx) / m->s + m->x0, Y = (cy - m->dy) / m->s + m->y0;
        if (X >= m->x0 && X < m->x1 && Y >= m->y0 && Y < m->y1) { *tx = (int)X; *ty = (int)Y; return 1; }
    }
    if (g_hud_ok) {   /* a HUD element under the point takes the touch */
        const Placed *h = &g_hud_place;
        int X = (int)((cx - h->x) / h->s), Y = (int)((cy - h->y) / h->s);
        if (X >= 0 && Y >= 0 && X < h->w && Y < 192 && (g_hud_img[Y * h->w + X] >> 24)) {
            *tx = h->wide ? gpu2d_wide_to_ds(h->engine, X, Y) : X; *ty = Y; return 1;
        }
    }
    if (!g_touch_ok) return 0;
    const Placed *p = &g_touch_place;
    if (cy < p->y && cy >= 0) cy = p->y;   /* above a stitched scene: the touch screen's top edge */
    float X = (cx - p->x) / p->s, Y = (cy - p->y) / p->s;
    if (X < 0 || Y < 0 || X >= p->w || Y >= p->h) return 0;
    int ix = (int)X, iy = (int)Y;
    *tx = p->wide ? gpu2d_wide_to_ds(p->engine, ix, iy) : ix;
    *ty = iy;
    return 1;
}

/* ------------------------------------------------------------- settings menu */
/* Drawn with the compositor's helpers into the menu's own buffer (any layout): the
 * game's last picture blurred behind a parchment board, tabs, rows, a help line and
 * the buttons for this device. */

void single_set_minimap_hidden(int h) { g_mini_hidden = h ? 1 : 0; }
