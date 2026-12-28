/* Private interface of the single-screen compositor. */
#ifndef SINGLE_INTERNAL_H
#define SINGLE_INTERNAL_H

#include <math.h>
#include "region.h"
#include "rt.h"
#include "layers.h"
#include "single.h"

#include "assist.h"
#include "font.h"
#include "dialogue.h"
#include "tr.h"

extern u32 g_screen[2][256 * 192];
extern int g_screen_wide_w, g_screen_wide_ext;
int gpu_a_on_top(void);

enum { R2D_NONE, R2D_UI, R2D_HUD, R2D_MAP, R2D_FILE_FADE };
#define ROLE(r, call) do { int role_ = g_blit_role; g_blit_role = (r); call; g_blit_role = role_; } while (0)
typedef struct { float x, y, s; int w, h; int engine; int wide; } Placed;

enum { TOP_PICTURE, TOP_EMPTY, TOP_TEXT };
#define S3W 768

double host_seconds(void);
int game_ui_mode(void);

typedef struct { float x, y, w, h; int what; } HudHit;
enum { HUD_MAP = 1, HUD_MINI = 2, HUD_SETTINGS = 3, HUD_FROG = 80, HUD_SHOP = 100, HUD_TRAIN = 300, HUD_SHIP = 400 };   /* HUD_TRAIN + what: assist_train_click */   /* HUD_FROG + 0..5 a frog, + 8 the chooser, + 9 Draw it yourself / Choose a frog */   /* HUD_SHOP + what: assist_shop_click */

static inline u32 lerp_px(u32 a, u32 b, int t /* 0..256 */) {
    u32 rb = ((a & 0xFF00FF) * (256 - t) + (b & 0xFF00FF) * t) >> 8 & 0xFF00FF;
    u32 ag = (((a >> 8) & 0xFF00FF) * (256 - t) + ((b >> 8) & 0xFF00FF) * t) & 0xFF00FF00u;
    return ag | rb;
}
static inline u32 mix(u32 dst, u32 src, int a /* 0..256 */) { return lerp_px(dst, src, a); }
static inline u32 rgb555(u16 c) {
    u32 r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
    return 0xFF000000u | ((r << 3 | r >> 2) << 16) | ((g << 3 | g >> 2) << 8) | (b << 3 | b >> 2);
}

/* Environment overrides are fixed at startup. */
typedef struct {
    int visionlog, noedgecover, viewlog, remarklog, ledgerlog, ledgerfull;
    int notrainboard, noshipboard, titlestitch, fishunion, salvunion;
    int noskip3d, noyard, povearly, toplook, rublog, rupeelog, shopcrops;
    int seam_override, seamk;
    float titleview, opzoom, titlezoom;
    char *fsbgdump, *ledgerdump;
} SingleEnv;
extern SingleEnv single_env;
typedef struct { u32 c; float px; u8 fx, fy, set, crisp; int w, h; u8 *m; } GMask;
extern int g_hd2d, g_hd2d_style, g_split_ok;
extern int g_hudw_w, g_hud_ok, g_nhit, g_mini_copy_ok, g_mini_drawn;
void sc_canvas_reset(void);
int sc_main_layer_active(void);

/* single.c */
int sc_course_is(const char *name);
const u32 *sc_touch_picture(int e, int *w);
int sc_cp_on(void);
void sc_main_layer(const u32 *px, int w, int h, float x, float y, float dw, float dh);
void sc_main_layer_ver(u32 ver);
int sc_g_mainl_soft_ok(const u32 *px);
const u32 *sc_flat(void);
void sc_merge_main(void);
const u32 *sc_camera_pixels(int stride, const u16 src[][stride], int x0, int w, int h, u32 background);
const u32 *sc_text_box_of(const u32 *img, int *w, int *h);
int sc_remark_seg(float x, float y, float px, const char *line, int draw);
extern int g_cw, g_ch;
extern u32 *g_canvas;
extern int g_peek;
extern int g_mini_hidden;
extern float g_mini_fade;
extern const char *g_ctx_name;
extern Placed g_touch_place;
extern int g_touch_ok;
extern u32 g_job_touch[512 * 192];
extern u32 g_job_fs_bg[768 * 192], g_job_fs_top[512 * 192];
extern u32 g_s3d[2][192 * S3W];
extern u32 g_s2d[2][2][256 * 192];
extern int g_s3d_w[2];
extern u64 g_s3d_frame[2];
extern u32 g_hudw[768 * 192];
extern Placed g_hud_place;
extern const u32 *g_hud_img;
extern double g_cp[8];
extern int g_mini_aside;

/* single_draw.c */
void sc_touched(int x0, int y0, int x1, int y1);
void sc_touched_all(void);
void sc_canvas_begin(int transparent);
void sc_canvas_restore(const u32 *kept);
void sc_canvas_end(void);
int sc_canvas_empty_rect(int x0, int y0, int x1, int y1);
int sc_hd2d_swap(const u32 **src, int *sw, int *cx, int *cy, int *cw, int *ch, float dw, int filt);
int sc_hd2d_swap_v(const u32 **src, int *sw, int *cx, int *cy, int *cw, int *ch, float dw, int filt, u32 *ver_out);
void sc_blit(const u32 *src, int sw, int sh, int cx, int cy, int cw, int ch,
                 float dx, float dy, float dw, float dh, int alpha, float radius, int circle, int srcalpha);
void sc_fill(float dx, float dy, float dw, float dh, u32 color, int alpha, float radius);
void sc_backdrop_blur(const u32 *img, int w, int h, int darken);
void sc_dim(int amount /* 0..256 darker */);
void sc_framed(const u32 *src, int sw, int sh, int cx, int cy, int cw, int ch,
                   float dx, float dy, float dw, float dh, int alpha);
void sc_outline(float x, float y, float w, float h, float t, u32 c, int a);
void sc_focus_ring(float x, float y, float w, float h, float t);
float sc_snap_px(float px);
const GMask *sc_glyph_mask(u32 c, const FontGlyph *g, float px, float gx, float y);
float sc_draw_text(float x, float y, float px, const char *s, u32 color, int alpha);
float sc_text_width(const char *s, float px);
float sc_pad_cap(float x, float y, float h, int action, int alpha, int draw);
float sc_button_width2(float h, int roll);
float sc_button_width(float h);
void sc_draw_button2(float x, float y, float h, int alpha, int roll);
void sc_draw_button(float x, float y, float h, int alpha);
void sc_ring(float cx, float cy, float r, float t, u32 c, int a);
extern int g_canvas_kept, g_dtrack;
extern int g_blit_role;
extern int g_blit_noletters;
extern int g_backdrop_direct;
void sc_mini_reset(void);
void sc_mini_flatten(void);
int sc_map_gpu(const u32 *img, float dw, float dh, int role);
int sc_frieze_gpu(const u32 *img, int x0, int y0, int w, int h, float lx, float ly, float dw, float dh, float ls);
int single_mini_layer(const u32 **px, int *w, int *h, int *stride, u32 *ver, int *dy0, int *dy1,
                      float *x, float *y, float *dw, float *dh, float *r, float *b, float *shx, float *shy, int *alpha, int *smooth);
void single_mini_style(u32 *rim, u32 *shc, int *sha, float *orad);
extern int g_ring_a;

/* single_boards.c */
void sc_st_file_board(int fs_bgw, float bs, u16 mb);
static inline int sc_is_dark(u32 c) { return ((c >> 16) & 0xFF) + ((c >> 8) & 0xFF) + (c & 0xFF) < 60; }
int sc_classify_top(const u32 *img, int *bx0, int *by0, int *bx1, int *by1);
int sc_black_share(const u32 *img);
const u32 *sc_message_box(const u32 *img, int *bw, int *bh);
void sc_build_board(const u32 *top, const u32 *bot, int W, int H);
int sc_corner_button(const u32 *img, int right, int *x0, int *x1, int *y0);
int sc_coverage(const u32 *img);
float sc_text_rim(float x, float y, float px, const char *t, u32 fg, u32 rim, int a);
void sc_text_in(float x, float y, float maxw, float h, float px, const char *t, u32 fg, u32 rim, int centre, int a);
int sc_wrap_lines(const char *t, float px, float maxw, char ln[][200], int maxl);
extern u32 *g_fs_board;
extern u32 g_board[768 * 400];
extern u32 g_btn[2][256 * 192];

/* single_hud.c */
void sc_ledger_grab(int scr);
void sc_draw_hud(int touch);
void sc_draw_map_icon(void);
void sc_draw_pen(void);
void sc_draw_aim(void);
void sc_draw_prompt(void);
float sc_mini_h(void);
float sc_mini_top(void);
float sc_mini_x(float w);
void sc_top_look(const u32 *top, int alpha, int cine);
void sc_minimap(const u32 *img, int big, int alpha);
void sc_draw_title_words(void);
void sc_hit(float x, float y, float w, float h, int what);
void sc_draw_rail_marks(void);
void sc_draw_surface_pen(void);
void sc_draw_fold(void);
void sc_draw_inspector(void);
void sc_draw_toast(void);
int sc_place_card(int *cx0, int *cy0, int *cx1, int *cy1);
void sc_cinema_bars(void);
void sc_draw_rub(void);
void sc_draw_field_hud(void);
const u32 *sc_train_canvas(void);
const u32 *sc_ship_canvas(void);
const u32 *sc_ledger_canvas(void);
void sc_forget_inactive_boards(int train, int ship, int ledger);
void sc_place_ledger(const ShopView *v, int kept);
int sc_ledger_keep_ok(const ShopView *v, u32 *key_out);
void sc_place_mark(const u32 *top, int made, int marking);
void sc_place_shipyard(const u32 *top);
void sc_place_shipview(void);
extern int g_ledger_on;
void single_draw_flute(void);
extern int g_map_icon;
extern u32 g_mini_copy[244 * 170];
extern int g_hud_alpha;
extern HudHit g_hit[24];
extern int g_hud_press;
extern int g_settings_req;
extern float g_caption_bottom;

void sc_place_trainboard(const TrainView *v, int kept);
int sc_train_keep_ok(const TrainView *v);
void sc_place_shipboard(const YardView *v, int kept);
int sc_ship_keep_ok(const YardView *v);

#endif
