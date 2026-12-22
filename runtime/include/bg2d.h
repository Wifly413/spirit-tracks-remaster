/* HD backgrounds for the 2D: maps and menu screens drawn from whole 4x pictures (runtime/src/bg2d.c) */
#pragma once
#include "arm.h"
typedef struct {
    int kind;              /* 0 text, 1 affine (8-bit map), 2 extended (16-bit map) */
    int w, h, wrap, prio;  /* in pixels */
    int hofs, vofs;        /* text */
    s32 rx, ry; int pa, pb, pc, pd;   /* the others */
    u32 chr, scr; int c256, ext, slot;
} BgInfo;
void gpu2d_bg_begin(void);                                /* gpu2d.c: a frame's palettes are summed once */
int gpu2d_bg_info(int e, int bg, BgInfo *b);              /* 0: off, the 3D or a bitmap */
u64 gpu2d_bg_key(int e, const BgInfo *b, int cx, int cy); /* a quick sum of a map's 8x8 cell: tile, flips, palette */
void gpu2d_bg_cell(int e, const BgInfo *b, int cx, int cy, u16 *out);   /* its 64 colours, 0x8000 where clear */
int gpu2d_wide_cols(int e, s16 *xs);                      /* the wide picture's columns as DS ones (-1: a flat fill); its width */
u16 gpu2d_backdrop(int e);
/* an engine's colour effects: the layers they are for (bits 0-3 BG, 4 sprites, 5 backdrop), what is blended under them, 1 blend
 * 2 brighter 3 darker, the shares in 16ths; the whole screen's brightness (1 up, 2 down, and how much) */
typedef struct { u8 t1, t2, effect, eva, evb, evy, mm, mf; } Fx2d;
void gpu2d_fx(int e, Fx2d *f);
static inline u16 fx_bright(u16 c, int ev, int up) {
    int r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
    if (up) { r += ((31 - r) * ev) >> 4; g += ((31 - g) * ev) >> 4; b += ((31 - b) * ev) >> 4; } else { r -= (r * ev) >> 4; g -= (g * ev) >> 4; b -= (b * ev) >> 4; }
    return (u16)(r | g << 5 | b << 10);
}
static inline u32 fx_bright8(u32 c, int ev, int up) {
    int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
    if (up) { r += ((255 - r) * ev) >> 4; g += ((255 - g) * ev) >> 4; b += ((255 - b) * ev) >> 4; } else { r -= (r * ev) >> 4; g -= (g * ev) >> 4; b -= (b * ev) >> 4; }
    return (c & 0xFF000000u) | (u32)r << 16 | (u32)g << 8 | (u32)b;
}
static inline u16 fx_blend(u16 a, u16 b, int ea, int eb) {
    int r = ((a & 31) * ea + (b & 31) * eb) >> 4, g = (((a >> 5) & 31) * ea + ((b >> 5) & 31) * eb) >> 4, l = (((a >> 10) & 31) * ea + ((b >> 10) & 31) * eb) >> 4;
    return (u16)((r > 31 ? 31 : r) | (g > 31 ? 31 : g) << 5 | (l > 31 ? 31 : l) << 10);
}
static inline u32 fx_blend8(u32 a, u32 b, int ea, int eb) {   /* (a's alpha kept) */
    u32 r = (((a >> 16) & 255) * ea + ((b >> 16) & 255) * eb) >> 4, g = (((a >> 8) & 255) * ea + ((b >> 8) & 255) * eb) >> 4, l = ((a & 255) * ea + (b & 255) * eb) >> 4;
    return (a & 0xFF000000u) | (r > 255 ? 255 : r) << 16 | (g > 255 ? 255 : g) << 8 | (l > 255 ? 255 : l);
}
static inline u16 fx_screen(const Fx2d *f, u16 c) { return f->mm ? fx_bright(c, f->mf, f->mm == 1) : c; }
static inline u32 fx_screen8(const Fx2d *f, u32 c) { return f->mm ? fx_bright8(c, f->mf, f->mm == 1) : c; }

void bg2d_snapshot(void);
int bg2d_prepare(const u32 *src, int sw, int cx, int cy, int cw, int ch, u32 *sig);   /* 1: there is something to draw */
void bg2d_draw(u32 *dst, int k, const u16 *own, u8 *done);   /* own: pixels a sprite with an HD piece covers (drawn too); done: set where drawn */
u32 bg2d_gen(void);                                       /* changes when a picture has been read */
void bg2d_list(FILE *o);
void bg2d_dump(FILE *o);
