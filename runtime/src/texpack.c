/* Texture packs: the game's 3D textures replaced by pictures in the "textures" folder
 * next to the program, found by a hash of the texture's data and palette (so a
 * replacement follows the texture wherever it is in VRAM), and an optional dump of
 * every texture the game draws (textures/dump/<hash>.png) to start a pack from.
 * A replacement may be larger than the original (2x, 4x ...): it is sampled at its
 * own resolution, which is what the high-resolution 3D view shows. */
#ifdef _WIN32
#include <windows.h>   /* before rt.h: arm.h defines a macro named R */
#include <direct.h>
#endif
#include <dirent.h>
#include <sys/stat.h>
#include "rt.h"
#include "settings.h"
#include "texpack.h"
#include "perf.h"
#include <math.h>
#include <pthread.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_THREAD_LOCALS   /* (MinGW emulates them: slow, and nothing here needs them) */
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_FAILURE_STRINGS   /* (a shared variable, and two threads read here) */
/* PNG-only builds leave two checked arithmetic helpers unused in stb. */
#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "../third_party/stb_image.h"
#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif

int g_tex_packs = 1, g_tex_dump, g_compare_ds;
int g_terrain_hd = 1;

#define NSLOT 32768   /* open addressing on the hash */
enum { S_EMPTY, S_FILE, S_READY, S_BAD, S_QUEUED };   /* S_FILE: there, not read; S_QUEUED: a worker's to read */
enum { PACK_BASE = 1, PACK_TERRAIN = 2 };
/* Interpolated polygons and gpu3d's memo can outlive a reload. Only the
 * render thread publishes a handle. Keep its address stable for that hash
 * and layer, and decode into private storage until the first actual use. */
typedef struct Handle {
    TexRepl image;
    u64 hash;
    struct Handle *next;
} Handle;
static Handle *g_handles[NSLOT];
typedef struct {
    u64 hash;
    double used;
    int state, early;
    Handle *handle;
    int layers, mat, published;
} Slot;   /* early: read ahead, not asked for yet */
static Slot g_slot[NSLOT];
static int g_scanned, g_count;
static u32 g_reload_gen;
u32 texpack_generation(void) { return g_reload_gen; }
static u64 g_dumped[NSLOT]; static int g_ndumped;   /* (a table like g_slot's: 0 empty) */

static Slot *slot(u64 h, int make) {
    for (u32 i = (u32)(h * 0x9E3779B97F4A7C15ull >> 49) & (NSLOT - 1), n = 0; n < NSLOT; i = (i + 1) & (NSLOT - 1), n++) {
        int st = __atomic_load_n(&g_slot[i].state, __ATOMIC_RELAXED);
        if (st && g_slot[i].hash == h) return &g_slot[i];
        if (!st) { if (!make || g_count >= NSLOT * 3 / 4) return NULL; g_slot[i].hash = h; return &g_slot[i]; }
    }
    return NULL;
}
static const char *pack_dir(void) {
    static char dir[1200];
    if (!dir[0]) {
        const char *e = getenv("PH_TEXTURES");
        if (e) snprintf(dir, sizeof dir, "%s/", e);
        else snprintf(dir, sizeof dir, "%stextures/", exe_dir());
    }
    return dir;
}

const char *texpack_dir(void) { return pack_dir(); }
/* The pictures are read by two threads of their own, so entering a place doesn't stop the game while dozens of PNGs
 * are unpacked: until a picture is there the DS's own shows. Tests (--control) and PH_TFSYNC=1 read at once. */
#define PACK_BUDGET ((size_t)1 << 30)    /* pictures kept in memory; over it, the ones unused for ten seconds go */
static size_t g_bytes;   /* atomic while readers are running */
static pthread_mutex_t g_mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_go = PTHREAD_COND_INITIALIZER, g_idle = PTHREAD_COND_INITIALIZER;
static int g_q[NSLOT], g_qh, g_qn, g_busy;
static void read_one(Slot *s) {
    if (s->early && __atomic_load_n(&g_bytes, __ATOMIC_RELAXED) > PACK_BUDGET / 2) { __atomic_store_n(&s->state, S_FILE, __ATOMIC_RELEASE); return; }   /* (enough read ahead) */
    char p[1300]; int w = 0, h = 0, n;
    u8 *px = NULL;
    int terrain = 0;
    for (int layer = PACK_TERRAIN; layer && !px; layer >>= 1) {
        if (!(s->layers & layer)) continue;
        terrain = layer == PACK_TERRAIN;
        snprintf(p, sizeof p, "%s%s%016llx.png", pack_dir(), layer == PACK_TERRAIN ? "terreno/" : "", (unsigned long long)s->hash);
        px = stbi_load(p, &w, &h, &n, 4);
        if (px && (w > 4096 || h > 4096)) { stbi_image_free(px); px = NULL; }
        if (!px) LOG(0, "texture pack: cannot read %s (a PNG of at most 4096 x 4096)\n", p);
    }
    Handle *handle = px ? calloc(1, sizeof *handle) : NULL;
    TexRepl *r = handle ? &handle->image : NULL;
    if (px && !r) { stbi_image_free(px); px = NULL; }
    if (px) {
        static u32 serial;
        int opaque = 1, any_zero = 0;
        for (size_t i = 0, np = (size_t)w * h; i < np; i++) {
            u8 a = px[i * 4 + 3];
            if (a != 255) { opaque = 0; if (!a) { any_zero = 1; break; } }
        }
        r->terrain = terrain; r->mat = s->mat; r->opaque = (u8)opaque;
        if (any_zero) tex_bleed(px, w, h);
        r->w = w; r->h = h; r->rgba = (u32 *)px; r->serial = __atomic_add_fetch(&serial, 1, __ATOMIC_RELAXED);
        s->used = host_seconds(); s->handle = handle;
        __atomic_add_fetch(&g_bytes, (size_t)w * h * 4, __ATOMIC_RELAXED);
    }
    __atomic_store_n(&s->state, px ? S_READY : S_BAD, __ATOMIC_RELEASE);
}
static void *reader(void *arg) {
    (void)arg;
    pthread_mutex_lock(&g_mx);
    for (;;) {
        while (!g_qn) { if (!g_busy) pthread_cond_broadcast(&g_idle); pthread_cond_wait(&g_go, &g_mx); }
        Slot *s = &g_slot[g_q[g_qh]]; g_qh = (g_qh + 1) % NSLOT; g_qn--; g_busy++;
        pthread_mutex_unlock(&g_mx);
        read_one(s);
        pthread_mutex_lock(&g_mx); g_busy--;
    }
    return NULL;
}
static int at_once(void) { extern int g_control; static int e = -1; if (e < 0) { const char *v = getenv("PH_TFSYNC"); e = v ? atoi(v) : g_control; } return e; }
static void want(Slot *s, int early) {   /* early: after all the others */
    s->early = early;
    if (at_once()) { read_one(s); return; }
    static int started, ok;
    if (!started) {
        int host_cpu_count(void);
        int nt = host_cpu_count() / 2;
        if (nt < 2) nt = 2;
        if (nt > 6) nt = 6;
        started = 1; pthread_t t;
        for (int i = 0; i < nt; i++) if (!pthread_create(&t, NULL, reader, NULL)) { pthread_detach(t); ok = 1; }
    }
    if (!ok) { read_one(s); return; }
    pthread_mutex_lock(&g_mx);
    __atomic_store_n(&s->state, S_QUEUED, __ATOMIC_RELAXED);
    if (early) g_q[(g_qh + g_qn++) % NSLOT] = (int)(s - g_slot);
    else { g_qh = (g_qh + NSLOT - 1) % NSLOT; g_qn++; g_q[g_qh] = (int)(s - g_slot); }
    pthread_cond_signal(&g_go);
    pthread_mutex_unlock(&g_mx);
}
int texpack_waiting(void) { pthread_mutex_lock(&g_mx); int n = g_qn + g_busy; pthread_mutex_unlock(&g_mx); return n; }
int texpack_count(void) { return g_count; }
int texpack_has(u64 h) { Slot *s = slot(h, 0); return s && __atomic_load_n(&s->state, __ATOMIC_RELAXED) != S_BAD; }
static u64 g_tints[64], g_shapes[64]; static int g_ntints;   /* (shape 0: known by its looks alone) */
int texpack_tints(const u64 **h, const u64 **shape) { *h = g_tints; *shape = g_shapes; return g_ntints; }
static const TexRepl *publish(Slot *s) {
    Handle *fresh = s->handle;
    if (s->published) return &fresh->image;
    s->published = 1;
    Handle **head = &g_handles[(u32)s->hash & (NSLOT - 1)];
    for (Handle *h = *head; h; h = h->next) {
        if (h->hash != s->hash || h->image.terrain != fresh->image.terrain) continue;
        h->image = fresh->image;
        free(fresh);
        s->handle = h;
        return &h->image;
    }
    fresh->hash = s->hash;
    fresh->next = *head;
    *head = fresh;
    return &fresh->image;
}

static void drop(Slot *s) {
    Handle *h = s->handle;
    if (!h) return;
    stbi_image_free(h->image.rgba);
    h->image.rgba = NULL;
    if (!s->published) free(h);
    s->handle = NULL;
    s->published = 0;
}
static void trim(double idle) {   /* the pictures not used for `idle` seconds (time, not frames: a loaded state takes those back) */
    double now = host_seconds();
    for (int i = 0; i < NSLOT; i++) {
        Slot *s = &g_slot[i];
        if (__atomic_load_n(&s->state, __ATOMIC_ACQUIRE) != S_READY || now - s->used <= idle) continue;
        __atomic_sub_fetch(&g_bytes, (size_t)s->handle->image.w * s->handle->image.h * 4, __ATOMIC_RELAXED);
        drop(s);
        __atomic_store_n(&s->state, S_FILE, __ATOMIC_RELEASE);
    }
}
void texpack_frame(void) {
    static double next; double now = host_seconds();
    if (now < next || __atomic_load_n(&g_bytes, __ATOMIC_RELAXED) <= PACK_BUDGET) return;
    next = now + 1; trim(10);
    if (__atomic_load_n(&g_bytes, __ATOMIC_RELAXED) > PACK_BUDGET) trim(2);
}
static int scan_layer(const char *dir, int layer) {
    DIR *d = opendir(dir);
    if (!d) return 0;
    int count = 0;
    struct dirent *de;
    while ((de = readdir(d))) {
        const char *n = de->d_name;
        if (strlen(n) != 20 || strcasecmp(n + 16, ".png")) continue;
        /* strtoull also accepts leading spaces, signs and a 0x prefix. */
        if (strspn(n, "0123456789abcdefABCDEF") != 16) continue;
        char *end;
        u64 h = strtoull(n, &end, 16);
        if (end != n + 16) continue;
        Slot *s = slot(h, 1);
        if (!s || (s->layers & layer)) continue;
        s->layers |= layer;
        count++;
        if (!s->state) { s->state = S_FILE; g_count++; }
    }
    closedir(d);
    return count;
}
static void scan(void) {
    g_scanned = 1;
    extern int g_control;
    if (g_control && !getenv("PH_TEXTURES")) return;
    const char *dir = pack_dir();
    /* Finish both scans before starting readers. A bad HD file falls back
     * to the base pack, or to the game when the base has no such texture. */
    scan_layer(dir, PACK_BASE);
    if (g_terrain_hd && !g_game_ph) {
        char path[1300];
        snprintf(path, sizeof path, "%sterreno", dir);
        int count = scan_layer(path, PACK_TERRAIN);
        if (count) LOG(0, "texture pack: %d HD terrain textures\n", count);
    }
    {   /* what the pictures are made of: lines "hash number" */
        char path[1300]; snprintf(path, sizeof path, "%sfx/materiales.txt", dir);
        FILE *f = fopen(path, "r"); unsigned long long h; int m;
        if (f) { while (fscanf(f, "%llx %d", &h, &m) == 2) { Slot *s = slot(h, 0); if (s) s->mat = m; } fclose(f); }
    }
    {   /* the ones drawn in changing colours: one hash a line */
        char path[1300]; snprintf(path, sizeof path, "%sfx/tintes.txt", dir);
        FILE *f = fopen(path, "r"); unsigned long long h; g_ntints = 0;
        if (f) { while (g_ntints < 16 && fscanf(f, "%llx", &h) == 1) g_tints[g_ntints++] = h; fclose(f); }
        unsigned long long z; snprintf(path, sizeof path, "%sfx/formas.txt", dir);   /* and the ones known by their drawing: "shape hash" */
        f = fopen(path, "r");
        if (f) { while (g_ntints < 64 && fscanf(f, "%llx %llx", &z, &h) == 2) { g_shapes[g_ntints] = z; g_tints[g_ntints++] = h; } fclose(f); }
    }
    if (g_count) LOG(0, "texture pack: %d replacement textures in %s\n", g_count, dir);
}
/* BUILT-IN REPLACEMENTS: textures the port draws itself (nothing from the game's
 * files). The "RUB!" bubble (frozen in ice, gels stuck to Link: the DS asks for the
 * stylus rubbed over him; here the stick shaken left and right, or the walk keys)
 * is three textures: the speech bubble, a sheet with the arrows and the "RUB!" label,
 * and the stylus. The label sheet and the stylus are drawn anew at 4x: the same
 * arrows over "SHAKE!", and a thumbstick (controller prompts) or an arrow key
 * (keyboard prompts) in the stylus's place, sliding as it did. */
#define H_RUB_LABEL 0x82fd5ff86f8c9913ull   /* 64x64: arrows (y 11-25), RUB! (y 43-58) */
#define H_RUB_PEN   0xb9a075e5ca9b96fcull   /* 32x64: the stylus (x 6-26, y 10-54) */
static const u8 k_glyph[][7] = {   /* 5x7, rows top first, bit 4 = left */
    ['S' - 'A'] = {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E},
    ['H' - 'A'] = {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11},
    ['A' - 'A'] = {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11},
    ['K' - 'A'] = {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11},
    ['E' - 'A'] = {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F},
};
static const u8 k_bang[7] = {0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04};
static inline u32 rgba(int r, int g, int b, int a) { return (u32)r | (u32)g << 8 | (u32)b << 16 | (u32)a << 24; }
static void put(TexRepl *t, int x, int y, u32 c) { if (x >= 0 && y >= 0 && x < t->w && y < t->h) t->rgba[y * t->w + x] = c; }
static void disc(TexRepl *t, float cx, float cy, float rx, float ry, u32 c) {
    for (int y = (int)(cy - ry) - 1; y <= (int)(cy + ry) + 1; y++)
        for (int x = (int)(cx - rx) - 1; x <= (int)(cx + rx) + 1; x++) {
            float dx = (x + 0.5f - cx) / rx, dy = (y + 0.5f - cy) / ry;
            if (dx * dx + dy * dy <= 1.0f) put(t, x, y, c);
        }
}
static void rrect(TexRepl *t, int x0, int y0, int x1, int y1, int r, u32 c) {
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) {
        int dx = x < x0 + r ? x0 + r - x : x >= x1 - r ? x - (x1 - r - 1) : 0, dy = y < y0 + r ? y0 + r - y : y >= y1 - r ? y - (y1 - r - 1) : 0;
        if (dx * dx + dy * dy <= r * r) put(t, x, y, c);
    }
}
static void tri(TexRepl *t, float ax, float ay, float bx, float by, float cx, float cy, u32 c) {
    int x0 = (int)fminf(ax, fminf(bx, cx)), x1 = (int)fmaxf(ax, fmaxf(bx, cx)), y0 = (int)fminf(ay, fminf(by, cy)), y1 = (int)fmaxf(ay, fmaxf(by, cy));
    for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
        float px = x + 0.5f, py = y + 0.5f;
        float d1 = (px - bx) * (ay - by) - (ax - bx) * (py - by), d2 = (px - cx) * (by - cy) - (bx - cx) * (py - cy), d3 = (px - ax) * (cy - ay) - (cx - ax) * (py - ay);
        if (!(((d1 < 0) || (d2 < 0) || (d3 < 0)) && ((d1 > 0) || (d2 > 0) || (d3 > 0)))) put(t, x, y, c);
    }
}
static void arrows(TexRepl *t, int s, float y0, float y1, float x0, float x1, u32 c) {   /* a double arrow, in texel units of the original */
    float my = (y0 + y1) * 0.5f * s, hh = (y1 - y0) * 0.5f * s, head = 11.0f * s;
    tri(t, x0 * s, my, x0 * s + head, my - hh, x0 * s + head, my + hh, c);
    tri(t, x1 * s, my, x1 * s - head, my - hh, x1 * s - head, my + hh, c);
    for (int y = (int)(my - hh * 0.4f); y < (int)(my + hh * 0.4f); y++) for (int x = (int)(x0 * s + head - 1); x < (int)(x1 * s - head + 1); x++) put(t, x, y, c);
}
static void label_text(TexRepl *t, const char *s, int cx, int top, int sc, u32 fg) {
    int n = (int)strlen(s), w = n * 6 * sc - sc - (s[n - 1] == '!' ? 3 * sc : 0), x = cx - w / 2;
    for (int i = 0; i < n; i++, x += 6 * sc) {
        if (s[i] == '!') x -= 2 * sc;   /* (its glyph is centred in its cell: closer to the word) */
        const u8 *g = s[i] == '!' ? k_bang : k_glyph[s[i] - 'A'];
        for (int r = 0; r < 7; r++) for (int c = 0; c < 5; c++)
            if (g[r] >> (4 - c) & 1) for (int yy = 0; yy < sc; yy++) for (int xx = 0; xx < sc; xx++) put(t, x + c * sc + xx, top + r * sc + yy, fg);
    }
}
const TexRepl *texpack_builtin(u64 h) {
    static TexRepl label = {.serial = ~0u}, pen_pad = {.serial = ~1u}, pen_key = {.serial = ~2u}; static int made;
    if (h != H_RUB_LABEL && h != H_RUB_PEN) return NULL;
    if (!made) {
        made = 1;
        const int S = 4;
        label.w = label.h = 64 * S; label.rgba = calloc((size_t)label.w * label.h, 4);
        pen_pad.w = pen_key.w = 32 * S; pen_pad.h = pen_key.h = 64 * S;
        pen_pad.rgba = calloc((size_t)pen_pad.w * pen_pad.h, 4); pen_key.rgba = calloc((size_t)pen_key.w * pen_key.h, 4);
        if (label.rgba) {
            arrows(&label, S, 11, 25, 1, 60, rgba(255, 199, 128, 255));
            rrect(&label, 3 * S, 42 * S, 61 * S, 60 * S, 3 * S, rgba(104, 44, 14, 255));      /* the label's brown plate */
            label_text(&label, "SHAKE!", 32 * S, 51 * S - 21, 6, rgba(255, 248, 236, 255));   /* 6 px a texel row: 42 px tall, 210 wide */
        }
        if (pen_pad.rgba) {   /* a thumbstick seen from above at a slant: base, shaft, cap */
            TexRepl *t = &pen_pad;
            disc(t, 16 * S, 46 * S, 10 * S, 5 * S, rgba(40, 40, 46, 255));
            for (int y = 30 * S; y < 46 * S; y++) for (int x = 13 * S; x < 19 * S; x++) put(t, x, y, rgba(58, 58, 66, 255));
            disc(t, 16 * S, 26 * S, 10 * S, 7 * S, rgba(30, 30, 36, 255));
            disc(t, 16 * S, 25 * S, 9 * S, 6 * S, rgba(92, 92, 104, 255));
            disc(t, 16 * S, 24.5f * S, 6 * S, 4 * S, rgba(122, 122, 136, 255));
        }
        if (pen_key.rgba) {   /* a key with the left / right arrows */
            TexRepl *t = &pen_key;
            rrect(t, 5 * S, 18 * S, 27 * S, 44 * S, 3 * S, rgba(60, 60, 68, 255));
            rrect(t, 6 * S, 18 * S, 26 * S, 41 * S, 3 * S, rgba(236, 236, 240, 255));
            tri(t, 8 * S, 29.5f * S, 14 * S, 25 * S, 14 * S, 34 * S, rgba(50, 50, 58, 255));
            tri(t, 24 * S, 29.5f * S, 18 * S, 25 * S, 18 * S, 34 * S, rgba(50, 50, 58, 255));
        }
    }
    int dialogue_scheme(void);
    if (h == H_RUB_LABEL && label.rgba) return &label;
    if (h == H_RUB_PEN) return dialogue_scheme() == 0 ? (pen_key.rgba ? &pen_key : NULL) : (pen_pad.rgba ? &pen_pad : NULL);
    return NULL;
}
const TexRepl *texpack_find(u64 h) {
    if (!g_tex_packs || g_compare_ds) return NULL;
    if (!g_scanned) {
        scan();
        if (!at_once()) for (int i = 0; i < NSLOT; i++) if (g_slot[i].state == S_FILE) want(&g_slot[i], 1);   /* (all of a small pack, from the start) */
    }
    if (!g_count) return NULL;
    Slot *s = slot(h, 0);
    if (!s) return NULL;
    int st = __atomic_load_n(&s->state, __ATOMIC_ACQUIRE);
    if (st == S_FILE) {
        want(s, 0); st = __atomic_load_n(&s->state, __ATOMIC_ACQUIRE);
    }
    if (st != S_READY) return NULL;
    s->used = host_seconds();
    return publish(s);
}
void texpack_reload(void) {
    pthread_mutex_lock(&g_mx);
    g_qn = 0;   /* (what waits is dropped; what is being read is waited for) */
    while (g_busy) pthread_cond_wait(&g_idle, &g_mx);
    for (int i = 0; i < NSLOT; i++) drop(&g_slot[i]);
    g_ntints = 0;
    memset(g_shapes, 0, sizeof g_shapes);
    memset(g_slot, 0, sizeof g_slot); g_bytes = 0; g_count = 0; g_scanned = 0;
    g_reload_gen++;
    pthread_mutex_unlock(&g_mx);
}
void texpack_select(int mode) {
    g_tex_packs = mode != 0;
    if (mode && !g_game_ph && g_terrain_hd != (mode == 2)) {
        g_terrain_hd = mode == 2;
        texpack_reload();
    }
}
static u64 *dump_slot(u64 h) {
    for (u32 i = (u32)h & (NSLOT - 1), n = 0; n < NSLOT; i = (i + 1) & (NSLOT - 1), n++) if (!g_dumped[i] || g_dumped[i] == h) return &g_dumped[i];
    return NULL;
}
int texpack_dumped(u64 h) { u64 *d = dump_slot(h); return !d || *d == h || g_ndumped >= NSLOT * 3 / 4; }
void texpack_dump(u64 h, const u32 *argb, int w, int hh) {
    u64 *entry = dump_slot(h);
    if (!entry || *entry == h || g_ndumped >= NSLOT * 3 / 4) return;
    *entry = h; g_ndumped++;
    char dir[1200], parent[1200], p[1300];
    snprintf(parent, sizeof parent, "%s", pack_dir()); snprintf(dir, sizeof dir, "%sdump", pack_dir());
#ifdef _WIN32
    _mkdir(parent); _mkdir(dir);
#else
    mkdir(parent, 0755); mkdir(dir, 0755);
#endif
    snprintf(p, sizeof p, "%s/%016llx.png", dir, (unsigned long long)h);
    struct stat st; if (stat(p, &st) == 0) return;
    int write_png_alpha(const char *path, const u32 *argb, int w, int h);
    write_png_alpha(p, argb, w, hh);
}
