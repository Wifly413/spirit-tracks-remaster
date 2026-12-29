/* settings.ini next to the program (runtime/src/settings.c) */
#pragma once
#include "arm.h"

const char *exe_dir(void);                 /* with a trailing separator */
void settings_load(void);
int settings_save(void);   /* 0: it could not be written (the file from before stays) */
/* Writing over a player's file so that a full disk, a crash or a power cut never leaves it half written: everything
 * goes to PATH.tmp, and only a whole one takes the file's place. 1 when done; 0 leaves the old file as it was. */
int file_write_safe(const char *path, const void *data, size_t n);
int file_commit(FILE *f, const char *tmp, const char *path, int ok, int sync);   /* the same for a file written in pieces: closes f */
const char *setting_get(const char *key, const char *dflt);
const char *language_dir(void);   /* "Spanish": the cartridge's folder of the game's language */
int setting_int(const char *key, int dflt);
void setting_set(const char *key, const char *val);
void setting_set_int(const char *key, int v);

/* the settings menu (runtime/src/menu.c, drawn by single.c) */
#define MENU_MAX_ITEMS 32   /* (Spirit Tracks' Display page has 21 rows, Phantom Hourglass' more: 16 dropped the last ones) */
typedef struct {
    const char *label;
    char value[48];      /* "" for buttons */
    int arrows;          /* the value can be changed with left / right */
    const char *help;    /* one line under the list */
    int slider;          /* 0..100: drawn as a slider (value[] is its label), -1: plain text */
} MenuRow;
typedef struct {
    int tab, ntabs;
    const char *tabs[6];
    int nrows, cursor;
    MenuRow rows[MENU_MAX_ITEMS];
    int scheme;          /* button names for the hints: DLG_KBM / DLG_XBOX / DLG_PS */
    float preview_mix;   /* minimap preview transition, 0..1 */
    float appear;        /* 0..1 opening animation */
    const u32 *pic; int pw, ph;   /* a picture beside the rows (a save state's), or NULL */
    const char *pic_caption;
    int peek;            /* the corner map's size is being chosen: show the picture behind, sharp */
} MenuView;

/* single.c draws the menu into an ARGB buffer and reports where things are, so the
 * mouse can click them */
typedef struct { float x, y, w, h; } MenuBox;
extern MenuBox g_menu_slider[MENU_MAX_ITEMS];   /* each row's slider track (w = 0: none), as last drawn */
void single_menu_draw(u32 *buf, int w, int h, const u32 *backdrop, int bw, int bh, const MenuView *v,
                      MenuBox *tab_boxes, MenuBox *row_boxes, MenuBox *close_box);
