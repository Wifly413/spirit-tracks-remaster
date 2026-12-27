#pragma once
#include "rt.h"
#include "assist.h"
#include "gamestate.h"
#include "gpu3d_poly.h"
#include "dialogue.h"
#include "romfs.h"
#include "settings.h"
#include <math.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

extern u8 g_oam[];
extern u8 g_io9[];
int gpu_a_on_top(void);
int gpu2d_obj_tight(int e, int i, int *x0, int *y0, int *x1, int *y1);
int gpu2d_obj_wide_dx(int e, int i);
const u32 *single_bg_layer(int bg);
const u32 *single_obj_layer(void);

static inline float q12(u32 v) {
    return (float)(s32)v / 4096.0f;
}
static inline int in_ram(u32 a) {
    return (a >= 0x02000000u && a < 0x02400000u) || (a >= 0x027E0000u && a < 0x027E4000u);
} /* (main RAM, DTCM) */

#define FCC(a, b, c, d) ((u32)(a) << 24 | (u32)(b) << 16 | (u32)(c) << 8 | (u32)(d))
typedef struct {
    s16 x0, y0, x1, y1;
} Rect;
#define MAX_TG 64
#define MAX_JUNC 48

static inline int obj_hidden(const u8 *o) {
    return (o[1] & 3) == 2;
}
static inline int obj_raw_x(const u8 *o) {
    return o[2] | (o[3] & 1) << 8;
}
static inline int obj_x(const u8 *o) {
    int x = obj_raw_x(o);
    return x >= 256 ? x - 512 : x;
}
static inline int obj_y(const u8 *o) {
    return o[0] >= 192 ? o[0] - 256 : o[0];
}
static inline int obj_tile(const u8 *o) {
    return o[4] | (o[5] & 3) << 8;
}
/* Shape 3 is reserved. Callers reject it before indexing. */
static inline int obj_width(int shape, int size) {
    static const u8 widths[3][4] = {{8, 16, 32, 64}, {16, 32, 32, 64}, {8, 8, 16, 32}};
    return widths[shape][size];
}
static inline int obj_height(int shape, int size) {
    return obj_width(shape ? 3 - shape : 0, size);
}
typedef struct {
    int on, whistle, look, has_tgt, rabbit;
    u64 want;
    float lx, ly, tx, ty, my, bx, by;
    u32 tgt;
} StTrain;
extern StTrain g_tr;
typedef struct {
    int on;
    float x, y;
    u64 at;
} StCrosshair;
extern StCrosshair g_xh; /* (at: the last frame it was moved, fired or on a creature) */
/* World projection and pen scripts */
int st_camera(float *c, float *p);
int st_project(float wx, float wy, float wz, float *sx, float *sy);
void st_script_clear(void);
void st_push(int down, float x, float y, int frames);
void st_pen_up_first(void);
void st_tap(float x, float y);
void st_shop_wares_track(void);
void st_shop_wares(void);
void st_tb_find_rows(void);
int st_tb_shown(int sty[3]);

/* Touch targets and keyboard */
int assist_st_touch_msgbox(int r[4]);
int st_touch_engine(void);
u32 st_dcnt(void);
int st_back_target(void);
void st_ui_choices(int mode, int ui, const int *touch);
void st_ui_move(int dx, int dy);
void st_ui_key_pressed(int x, int y);
void st_ui_reset(void);
void st_ui_prepare(int mode, int ui);
void st_ui_keys(AssistInput *in, AssistInput *prev, u16 dn, u16 *keys, u16 *ext, int mode, int ui);

/* Routing, train and flute */
int st_rail_train(float *x, float *y);
void st_via_toggle(float x, float y);
int st_rail_route(float fx, float fy, float tx, float ty);
void st_rail_junctions(void);
int st_junc_at(const Rect *t);
int st_train_notch(void);
int st_riding_now(void);
int st_touch_sprite_at(float x, float y, int m);
int st_train_target(void);
void st_train_frame(const AssistInput *in, const AssistInput *prev, u16 *keys, u16 dn, int *touch, int *tx, int *ty);
void st_flute_frame(AssistInput *in, AssistInput *prev, u16 *keys, int *touch, int *tx, int *ty, int dx);
extern int g_nscript, g_frames_nav;
extern Rect g_tg[MAX_TG], g_focus_rect;
extern int g_ntg, g_focus, g_nav, g_focus_ok, g_msg_box, g_name_on, g_nchoice;
extern char g_bgdbg[256];
extern u64 g_rail_lesson, g_riding_at;
extern Rect g_junc[MAX_JUNC];
extern int g_njunc, g_nvia, g_via_last, g_flute_on, K_FL_X0;
extern float K_NET_LEAD;
