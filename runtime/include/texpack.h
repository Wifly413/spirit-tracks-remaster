/* texture packs (runtime/src/texpack.c) */
#pragma once
#include "arm.h"
/* rgba: bytes R, G, B, A per texel. The struct itself is never freed (polygons kept for drawing in between hold
 * pointers to it); its picture is, and rgba is NULL then. serial: no two pictures read have the same one. */
typedef struct TexRepl_ { u32 *rgba; int w, h; u32 serial; int terrain, mat; u8 opaque; const struct TexRepl_ *base; float tint[12]; } TexRepl;   /* mat: what it is made of (MAT_*, textures/fx/materiales.txt) */
/* base: this is that picture in other colours (a texture whose palette the game animates, gl3d.c tinted()); tint: new colour = 3 rows of (r, g, b, 1) */
enum { MAT_NONE, MAT_GRASS, MAT_WATER, MAT_GRASSY, MAT_SAND, MAT_PERSON, MAT_SKY, MAT_SURF, MAT_INSIDE = 12 };   /* GRASSY: grass beside something else */
extern int g_compare_ds;                             /* F3: show the DS's own textures (not a setting: never saved) */
const char *texpack_dir(void);                       /* the textures folder, with its last slash */
void texpack_frame(void);                            /* once a 3D picture: keeps the memory within its limit */
void tex_bleed(u8 *rgba, int w, int h);              /* gl3d.c */
extern int g_tex_packs, g_tex_dump;
extern int g_terrain_hd;   /* Spirit Tracks: prefer matching PNGs under textures/terreno/ */
void texpack_select(int mode);   /* 0 disabled, 1 base, 2 with terrain */
const TexRepl *texpack_find(u64 hash);               /* NULL: none, or still being read (in the background) */
const TexRepl *texpack_builtin(u64 old_hash);        /* the pictures the port draws itself */
void texpack_reload(void);                           /* read the folder again (new and changed pictures) */
u32 texpack_generation(void);                        /* incremented on every reload */
int texpack_count(void); int texpack_waiting(void);  /* pictures in the folder / not read yet */
int texpack_has(u64 hash);                           /* there is a picture for it, read or not */
int texpack_tints(const u64 **h, const u64 **shape);  /* the pictures whose colours the game animates (textures/fx/tintes.txt, formas.txt) */
int texpack_dumped(u64 hash);
void texpack_dump(u64 hash, const u32 *argb, int w, int h);
