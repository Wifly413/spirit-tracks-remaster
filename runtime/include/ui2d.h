/* HD pieces for the 2D (runtime/src/ui2d.c): the game's sprites drawn again at 4x */
#pragma once
#include "arm.h"
void ui2d_snapshot(void);      /* gpu2d.c, once the frame's 2D is drawn: which sprites it shows, and where */
/* the sprites with an HD piece that show in this picture's crop: how many (0: none); *sig changes when they do */
int ui2d_prepare(const u32 *src, int sw, int cx, int cy, int cw, int ch, u32 *sig);
void ui2d_draw(u32 *dst, int k, const u32 *box);   /* ... drawn over the crop enlarged k times */
int ui2d_engine(const u32 *src, int *layers);    /* which of the DS's two 2D engines drew a picture, and the layers in it; -1 unknown (a copy) */
extern const u32 *g_ui2d_clean;    /* set between ui2d_prepare and ui2d_draw: the crop without its letters (textfont.c) */
/* a painted-out letter's pixel (made from the ones beside it) and the colour that should be under it */
static inline int ui2d_near(u32 p, u16 c) {
    int r = (int)((p >> 19) & 31) - (c & 31), g = (int)((p >> 11) & 31) - ((c >> 5) & 31), b = (int)((p >> 3) & 31) - ((c >> 10) & 31);
    return (p >> 24) == 255 && r > -6 && r < 6 && g > -6 && g < 6 && b > -6 && b < 6;
}
/* the message box (a light sheet, a grey line around it, round corners): its frames in a picture, and drawn again at k times */
int frame_find(const u32 *p, int w, int h, u32 *sig);
void frame_draw(u32 *dst, int k, const u32 *p, int w, int h);
const u32 *ui2d_object(int e, int i, int k);   /* a sprite's HD piece at k times its size, or NULL */
int ui2d_count(void);              /* pieces in the pack */
