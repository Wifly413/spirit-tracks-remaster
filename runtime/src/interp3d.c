/* Frame interpolation for the 3D world (Settings > Display > Frame rate).
 *
 * Phantom Hourglass (and Spirit Tracks) draw their 3D world about 30 times a second: the DS
 * builds a new polygon list every other frame, and the same picture is shown twice. With a
 * higher frame rate chosen, the pictures in between are made here from the two newest lists:
 * each polygon of the newer list is found in the older one (match(): the same model's same
 * polygon by gpu3d.c's identity key, which ignores where the view puts it, following the order
 * the game sent them, then looser keys) and drawn where it was in between. The 2D on top
 * (hearts, map, text) is not changed.
 *
 * The pictures in between come from pictures the game had made already: the 3D is shown a
 * little behind (interp3d_show: about 1.5 of the game's pictures, 1/20 of a second more than the
 * DS), on an even clock fitted to when the game's pictures arrive (it holds some for 3 frames
 * instead of 2; each still moves the world one step), and each picture is the 3D at the moment it
 * reaches the monitor (frontend_present_frac), so the movement keeps an even pace whatever the
 * monitor's rate.
 *
 * Not interpolated: polygons new in the newer list or that moved far (a camera cut, something
 * appearing), polygons clipped differently (corner count changed), and whole pictures when few
 * polygons match (a scene change, two-screen scenes whose lists take turns between the screens).
 * Only for the 3D drawn by the graphics card with the window drawn on the card too.
 *
 * Kept outside the save states (link_order.mk): it holds copies of the newest lists only; a
 * load makes them stale and they are dropped (interp3d_reset from state.c).
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "rt.h"
#include "gpu3d_poly.h"
#include "interp3d.h"

int g_frame_rate;   /* the setting: index into k_frame_rates; 0 = as the game draws it */
const int k_frame_rates[FR_COUNT] = {0, 60, 120, 144, 165, 240};
const char *const k_frame_rate_names[FR_COUNT] = {"Off (as the game)", "60", "120", "144", "165", "240"};

typedef struct {
    Poly *p; int n, cap;
    int *sub, *pos;   /* the polygons in the order the game sent them (p is in drawing order): sub[k] = index in p, pos[i] = k */
    GlFrame gf;
    SceneCam cam;     /* snapshot of this picture's world camera (so Z->A doesn't read B's camera from g_scene_cam[slot]) */
    u64 frame;        /* g_frames when it was drawn */
    u32 serial;       /* g_3d_serial it was drawn as */
    u32 loads;        /* g_state_loads then */
    int ok;
} Rec;
static Rec g_rec[2];          /* by output picture: 0 / 1 (gpu3d.c's front / back) */
u32 g_state_loads;            /* state.c: one more each time a state is loaded */
extern u32 g_3d_serial;
extern int g_hd_front, g_hd_back;

/* When each picture is shown. The game moves its world one step per picture, but holds every
 * fifth picture or so for 3 frames instead of 2 (a real DS does the same: about 55 pictures in
 * 120 frames). Timed by the clock, the in-between pictures then slowed to half speed for those 3
 * frames, five times a second: a judder that smooth pictures made plain (ground textures seemed
 * to shimmer). So the 3D is timed in pictures instead: a straight line fitted to when the recent
 * pictures arrived (picture number against frame) gives an even clock, and the picture shown is
 * that clock less a delay g_dly (in pictures) just long enough that the picture it needs has
 * always arrived. Every picture then gets the same share of time, and the world moves at an even
 * pace. */
static Rec g_z;               /* the picture before the shown one (made into the back's buffers before) */
#define HIST 48
static double g_hs[HIST], g_hf[HIST];   /* recent pictures: number (serial) and the frame it arrived */
static int g_hn, g_hi;
static double g_dly;          /* the delay, in pictures */
static void hist_add(u32 serial, u64 frame) {
    int last = (g_hi + HIST - 1) % HIST;
    if (g_hn && ((double)serial != g_hs[last] + 1 || (double)frame <= g_hf[last] || (double)frame - g_hf[last] > 4)) g_hn = 0;   /* (a gap: start again) */
    if (!g_hn) { g_hi = 0; g_dly = 0; }   /* (the delay then grows from none: no step back when the pictures start again) */
    g_hs[g_hi] = serial; g_hf[g_hi] = (double)frame; g_hi = (g_hi + 1) % HIST; if (g_hn < HIST) g_hn++;
}
/* the even clock: picture number at frame time x is a + r x; 0 when there is too little to go on */
static int hist_fit(double *a, double *r, double *need) {
    if (g_hn < 4) return 0;
    double ms = 0, mf = 0;
    for (int i = 0; i < g_hn; i++) { ms += g_hs[i]; mf += g_hf[i]; }
    ms /= g_hn; mf /= g_hn;
    double sff = 0, sfs = 0;
    for (int i = 0; i < g_hn; i++) { sff += (g_hf[i] - mf) * (g_hf[i] - mf); sfs += (g_hf[i] - mf) * (g_hs[i] - ms); }
    if (sff <= 0) return 0;
    *r = sfs / sff;
    if (*r < 0.2 || *r > 1.05) return 0;   /* (not a steady stream of pictures) */
    *a = ms - *r * mf;
    /* the delay needed: just before picture s arrives the clock must not have passed s - 1 */
    double late = 0;
    for (int i = 0; i < g_hn; i++) { double d = *a + *r * g_hf[i] - g_hs[i]; if (d > late) late = d; }
    *need = 1.0 + late + 0.15;
    return 1;
}

static u32 g_match_for[2], g_match_loads;   /* the two serials and state-load generation it was made for */
static u32 g_link_loads;
void interp3d_reset(void) {
    g_rec[0].ok = g_rec[1].ok = g_z.ok = 0;
    g_match_for[0] = g_match_for[1] = 0;
    g_hn = 0; g_dly = 0;
}

static const Poly *const *g_sort_order;
static int by_address(const void *a, const void *b) {
    const Poly *x = g_sort_order[*(const int *)a], *y = g_sort_order[*(const int *)b];
    return x < y ? -1 : x > y;
}
void interp3d_keep(int slot, const Poly *const *order, int n, const GlFrame *gf) {
    Rec *r = &g_rec[slot & 1];
    r->ok = 0;
    { int clips_replaying(void); if (!g_frame_rate && !clips_replaying()) return; }   /* (a clip's replay keeps them for its pause: interp3d_redraw) */
    if (n > r->cap) {
        Poly *q = realloc(r->p, sizeof(Poly) * (size_t)n);
        if (!q) return;
        r->p = q;
        int *s1 = realloc(r->sub, sizeof(int) * (size_t)n), *s2 = s1 ? realloc(r->pos, sizeof(int) * (size_t)n) : NULL;
        if (s1) r->sub = s1;
        if (s2) r->pos = s2;
        if (!s1 || !s2) return;
        r->cap = n;
    }
    for (int i = 0; i < n; i++) r->p[i] = *order[i];
    /* the order sent: the list is one array in that order, so by address (drawing sorts by height) */
    g_sort_order = order;
    for (int i = 0; i < n; i++) r->sub[i] = i;
    qsort(r->sub, (size_t)n, sizeof(int), by_address);
    for (int k = 0; k < n; k++) r->pos[r->sub[k]] = k;
    r->n = n; r->gf = *gf; r->gf.readback = 0; r->gf.out = NULL; r->gf.out_alpha = NULL;
    r->cam = g_scene_cam[slot & 1];
    r->frame = g_frames; r->serial = g_3d_serial + 1;   /* (gpu3d_vblank counts the render after drawing it) */
    r->loads = g_state_loads; r->ok = 1;
    hist_add(r->serial, r->frame);
}
void interp3d_drop(int slot) {   /* (gpu3d.c, before the back is drawn again: the picture there becomes the older one) */
    Rec *r = &g_rec[slot & 1];
    if (r->ok) { Rec t = g_z; g_z = *r; *r = t; }
    r->ok = 0;
}

/* ---- the match: newer polygon i -> older polygon g_match[i] (or -1) ----
 * The same polygon of the same model has the same key in both lists (gpu3d.c: its attributes,
 * texture and texture coordinates, not its place). Where a key repeats (floor tiles, the copies
 * of one enemy) the nearest unused copy on screen is taken: things move a little between two
 * pictures, much less than the distance between two copies. */
static int *g_match, g_match_cap;
static int g_match_good;     /* enough of the picture matched to interpolate */
static void centre(const Poly *p, float *x, float *y) {
    float sx = 0, sy = 0;
    /* A floor triangle clipped to the edge of the view may acquire a
     * fourth corner in one picture. Its visible centroid then jumps much
     * farther than the camera moved. Track the same input corners as long
     * as the whole face is in front of the eye and reasonably close. */
    if (p->clipped && p->nin) {
        int i = 0;
        for (; i < p->nin; i++) {
            const Vtx *v = &p->in[i];
            float w = (float)v->w;
            if (w <= 0 || fabsf((float)v->x) > 4 * w || fabsf((float)v->y) > 4 * w) break;
            sx += (float)v->x / w;
            sy += (float)v->y / w;
        }
        if (i == p->nin) {
            *x = p->vx0 + (1 + sx / i) * p->vw * 0.5f;
            *y = p->vy0 + (1 - sy / i) * p->vh * 0.5f;
            return;
        }
        sx = sy = 0;
    }
    for (int v = 0; v < p->nv; v++) { sx += p->v[v].sx; sy += p->v[v].sy; }
    *x = p->nv ? sx / p->nv : 0; *y = p->nv ? sy / p->nv : 0;
}
/* Looser keys for the polygons whose own key (gpu3d.c) changed between the two pictures:
 * 1: without its polygon ID and alpha (the game gives grass tufts and people new ones);
 * 2: also without its texture coordinates (scrolling water and grass), used only for a polygon
 *    of the same shape in the same place: two layers of one model share a texture (Linebeck's
 *    scarf lies on his coat), and matched by centre alone the scarf took the coat's corners. */
static u64 loose_key(const Poly *p, int level) {
    u64 h = 1469598103934665603ull;
    #define MIXK(v) (h = (h ^ (u64)(u32)(v)) * 1099511628211ull)
    MIXK(p->attr & 0xFFFFu); MIXK(p->tex); MIXK(p->pltt); MIXK(p->nin);
    if (level < 2) for (int v = 0; v < p->nin; v++) { MIXK(p->in[v].s); MIXK(p->in[v].t); }
    #undef MIXK
    return h | 1;
}
static void corners(const Poly *a, const Poly *b, int map[4]);
/* a has b's shape: after moving by the centres' difference, each corner within 1.5 DS pixels
 * and a fifth of the polygon's size */
static int same_shape(const Poly *a, const Poly *b) {
    int map[4], n = b->nin;
    corners(a, b, map);
    float sa[4][2], sb[4][2], ca[2] = {0, 0}, cb[2] = {0, 0};
    for (int v = 0; v < n; v++) {
        const Vtx *va = &a->in[map[v]], *vb = &b->in[v];
        float wa = va->w > 0 ? (float)va->w : 1.0f, wb = vb->w > 0 ? (float)vb->w : 1.0f;
        sa[v][0] = (float)va->x / wa * b->vw * 0.5f; sa[v][1] = (float)va->y / wa * b->vh * 0.5f;
        sb[v][0] = (float)vb->x / wb * b->vw * 0.5f; sb[v][1] = (float)vb->y / wb * b->vh * 0.5f;
        ca[0] += sa[v][0]; ca[1] += sa[v][1]; cb[0] += sb[v][0]; cb[1] += sb[v][1];
    }
    for (int q = 0; q < 2; q++) { ca[q] /= n; cb[q] /= n; }
    float size = 0;   /* (a big polygon seen in perspective changes shape more as the camera moves; a limb bends) */
    for (int v = 0; v < n; v++) { float r = fabsf(sb[v][0] - cb[0]) + fabsf(sb[v][1] - cb[1]); if (r > size) size = r; }
    float tol = 1.5f + 0.2f * size;
    for (int v = 0; v < n; v++) {
        float dx = (sa[v][0] - ca[0]) - (sb[v][0] - cb[0]), dy = (sa[v][1] - ca[1]) - (sb[v][1] - cb[1]);
        if (dx * dx + dy * dy > tol * tol) return 0;
    }
    return 1;
}
static int same_view(const Poly *a, const Poly *b) {
    return a->nin == b->nin && a->vw == b->vw && a->vh == b->vh && a->vx0 == b->vx0 && a->vy0 == b->vy0;
}
/* Models kept whole in between. Polygons of one model share corners, and where a corner was (or will be) is known from
 * any of them. Used for two things: a polygon only one of the two pictures has (the DS leaves out the ones turned away,
 * and an arm swinging turns some every picture) moves with its neighbours and shows while it faces the camera, instead
 * of standing still beside the body for half the time; and a polygon matched to its twin in the other leg, which would
 * be drawn half way between both, goes where its neighbours say. */
typedef struct { s32 k[4], to[3][4]; u16 n[3]; u8 used; } Joint;
static Joint *g_joint; static int g_jointcap;
static void v4(const Vtx *v, s32 o[4]) { o[0] = v->x; o[1] = v->y; o[2] = v->z; o[3] = v->w; }
static Joint *joint(const s32 k[4], int add) {
    u32 h = (u32)k[0] * 73856093u ^ (u32)k[1] * 19349663u ^ (u32)k[2] * 83492791u ^ (u32)k[3] * 2654435761u; h ^= h >> 15;
    for (;; h++) {
        Joint *j = &g_joint[h & (u32)(g_jointcap - 1)];
        if (!j->used) { if (!add) return NULL; memset(j, 0, sizeof *j); memcpy(j->k, k, 16); j->used = 1; return j; }
        if (!memcmp(j->k, k, 16)) return j;
    }
}
static void joint_add(const s32 k[4], const s32 to[4]) {
    Joint *j = joint(k, 1);
    for (int c = 0; c < 3; c++) {
        if (j->n[c] && memcmp(j->to[c], to, 16)) continue;
        if (!j->n[c]) memcpy(j->to[c], to, 16);
        if (j->n[c] < 60000) j->n[c]++;
        return;
    }
}
static int joint_best(const Joint *j) { int b = 0; for (int c = 1; c < 3; c++) if (j->n[c] > j->n[b]) b = c; return b; }
static int joints_new(int polys) {   /* empty, with room for that many polygons' corners */
    int cap = 1024; while (cap < polys * 8) cap *= 2;
    if (cap > g_jointcap) { free(g_joint); g_joint = malloc(sizeof(Joint) * (size_t)cap); g_jointcap = g_joint ? cap : 0; }
    for (int i = 0; i < g_jointcap; i++) g_joint[i].used = 0;
    return g_jointcap > 0;
}
/* b's corners against the ones known: -1 a would put one of them elsewhere, else how many it puts where they are */
static int joints_agree(const Poly *a, const Poly *b, const int map[4]) {
    int n = 0;
    for (int v = 0; v < b->nin; v++) {
        s32 k[4], to[4]; v4(&b->in[v], k); const Joint *t = joint(k, 0); if (!t) continue;
        v4(&a->in[map[v]], to); if (memcmp(t->to[joint_best(t)], to, 16)) return -1;
        n++;
    }
    return n;
}
/* A shape drawn in one colour (Link's white silhouette in the dark; the volumes of the round shadows and of a dark room's
 * lights) has no texture to tell its polygons apart: they all have one key (and another ID in each picture), and paired
 * with the nearest they tore it. But a model's polygons are always sent in the same order, only some are left out (turned
 * away): so the two lists are laid side by side in that order, as two texts are compared, the pairs being those that keep
 * the most shape. */
static int plain_colour(const Poly *p) { return !(p->tex >> 26 & 7) && p->nin >= 3; }
#define ALIGN 256
static u64 g_aligned[8]; static int g_naligned;
static int aligned(const Poly *p) {
    if (!plain_colour(p) || !g_naligned) return 0;
    u64 key = loose_key(p, 1);
    for (int d = 0; d < g_naligned; d++) if (g_aligned[d] == key) return 1;
    return 0;
}
/* 0..1: how much a could be b, by the length of its sides in the world, which a turning arm keeps; far_: from where it would be */
static float alike(const Poly *a, const Poly *b, const float *L, float far_) {
    float dif = 0, all = 0; int n = b->nin;
    far_ /= ((b->attr >> 4) & 3) == 3 ? 24.0f : 80.0f;   /* (the sides of a volume are all alike: there the place tells) */
    if (far_ >= 1 || !same_view(a, b)) return 0;
    for (int v = 0; v < n; v++) {
        const Vtx *p = &a->in[v], *q = &a->in[(v + 1) % n], *t = &b->in[v], *u = &b->in[(v + 1) % n];
        float x = (float)(p->x - q->x) / L[0], y = (float)(p->y - q->y) / L[5], z = (float)(p->w - q->w), l = sqrtf(x * x + y * y + z * z);
        x = (float)(t->x - u->x) / L[0]; y = (float)(t->y - u->y) / L[5]; z = (float)(t->w - u->w);
        float m = sqrtf(x * x + y * y + z * z); dif += fabsf(l - m); all += l + m;
    }
    float k = 1.0f - 4.0f * dif / (all + 1.0f) - far_;
    return k > 0 ? k : 0;
}
static int align(const Rec *A, const Rec *B, unsigned char *taken) {
    static int la[ALIGN], lb[ALIGN]; static float best[ALIGN + 1][ALIGN + 1], got[ALIGN][ALIGN], ca[ALIGN][2], cb[ALIGN][2]; u64 done[8], fk; int nd = 0, made = 0;
    const float *L = g_scene_cam[B->gf.slot].p; g_naligned = 0;
    if (!g_scene_cam[B->gf.slot].ok || L[0] == 0 || L[5] == 0) return 0;
    for (int q = 0; q < B->n && nd < 8; q++) {
        const Poly *f = &B->p[B->sub[q]]; int na = 0, nb = 0, old = !plain_colour(f);
        if (old) continue;
        fk = loose_key(f, 1);   /* (its ID is another in each picture) */
        for (int d = 0; d < nd && !old; d++) old = done[d] == fk;
        if (old) continue;
        done[nd++] = fk;
        float mx = 0, my = 0;   /* how much the whole moved */
        for (int k = q; k < B->n && nb <= ALIGN; k++) if (plain_colour(&B->p[B->sub[k]]) && loose_key(&B->p[B->sub[k]], 1) == fk) { if (nb < ALIGN) lb[nb] = B->sub[k]; nb++; }
        for (int k = 0; k < A->n && na <= ALIGN; k++) if (plain_colour(&A->p[A->sub[k]]) && loose_key(&A->p[A->sub[k]], 1) == fk) { if (na < ALIGN) la[na] = A->sub[k]; na++; }
        if (nb < 4 || na < 4 || nb > ALIGN || na > ALIGN) continue;
        g_aligned[g_naligned++] = fk;
        for (int i = 0; i < nb; i++) { centre(&B->p[lb[i]], &cb[i][0], &cb[i][1]); mx += cb[i][0] / nb; my += cb[i][1] / nb; }
        for (int i = 0; i < na; i++) { centre(&A->p[la[i]], &ca[i][0], &ca[i][1]); mx -= ca[i][0] / na; my -= ca[i][1] / na; }
        for (int i = 0; i <= na; i++) best[i][nb] = 0;
        for (int j = 0; j <= nb; j++) best[na][j] = 0;
        for (int i = na - 1; i >= 0; i--) for (int j = nb - 1; j >= 0; j--) {
            float g = got[i][j] = alike(&A->p[la[i]], &B->p[lb[j]], L, fabsf(cb[j][0] - ca[i][0] - mx) + fabsf(cb[j][1] - ca[i][1] - my)), m = best[i + 1][j] > best[i][j + 1] ? best[i + 1][j] : best[i][j + 1];
            best[i][j] = g > 0 && g + best[i + 1][j + 1] >= m ? g + best[i + 1][j + 1] : m;
        }
        for (int i = 0, j = 0; i < na && j < nb;) {
            if (got[i][j] > 0 && best[i][j] == got[i][j] + best[i + 1][j + 1]) {
                const Poly *a = &A->p[la[i]], *b = &B->p[lb[j]]; int map[4]; corners(a, b, map);
                for (int v = 0; v < b->nin; v++) { s32 k[4], to[4]; v4(&b->in[v], k); v4(&a->in[map[v]], to); joint_add(k, to); }
                taken[la[i]] = 1; g_match[lb[j]] = la[i]; made++; i++; j++;
            } else if (best[i + 1][j] >= best[i][j + 1]) i++; else j++;
        }
    }
    return made;
}
static int log_misses(void) {
    static int enabled = -1;
    if (enabled < 0) enabled = getenv("PH_INTERPMISS") != NULL;
    return enabled;
}

static int g_link_off = -1;   /* PH_INTERPLINK=0 (tests): without any of it */
static void match(const Rec *A, const Rec *B) {
    if (g_match_for[0] == A->serial && g_match_for[1] == B->serial && g_match_loads == A->loads) return;
    g_match_for[0] = A->serial; g_match_for[1] = B->serial; g_match_loads = A->loads;
    if (B->n > g_match_cap) { free(g_match); g_match = malloc(sizeof(int) * (size_t)B->n); g_match_cap = g_match ? B->n : 0; }
    g_match_good = 0;
    if (!g_match) return;
    int H = 1; while (H < A->n * 2) H <<= 1;
    int na = A->n ? A->n : 1;
    int *head = malloc(sizeof(int) * (size_t)H * 3), *next = malloc(sizeof(int) * (size_t)na * 3);
    u64 *ka = malloc(sizeof(u64) * (size_t)na * 3);   /* A's keys at levels 0 (its own), 1, 2 */
    float *cx = malloc(sizeof(float) * (size_t)na), *cy = malloc(sizeof(float) * (size_t)na);
    unsigned char *taken = calloc((size_t)na, 1);
    #define FREE_ALL() do { free(head); free(next); free(ka); free(cx); free(cy); free(taken); } while (0)
    if (!head || !next || !ka || !cx || !cy || !taken) { FREE_ALL(); return; }
    for (int i = 0; i < H * 3; i++) head[i] = -1;
    for (int i = A->n - 1; i >= 0; i--) {
        ka[i] = A->p[i].key; ka[na + i] = loose_key(&A->p[i], 1); ka[2 * na + i] = loose_key(&A->p[i], 2);
        for (int l = 0; l < 3; l++) {
            u32 h = (u32)(ka[l * na + i] ^ (ka[l * na + i] >> 32)) & (u32)(H - 1);
            next[l * na + i] = head[l * H + h]; head[l * H + h] = i;
        }
        centre(&A->p[i], &cx[i], &cy[i]);
    }
    int matched = 0;
    for (int i = 0; i < B->n; i++) g_match[i] = -1;
    /* First the polygons there is only one of, and from them, through the corners they share, the ones with a twin (the
     * two hands, the two knees): of the two, the one whose corners are where its neighbours' are. The order they were
     * sent in, used below, loses its place whenever one of the two pictures leaves out some that the other has. */
    if (g_link_off < 0) { const char *e = getenv("PH_INTERPLINK"); g_link_off = e && !atoi(e); }
    g_naligned = 0;
    if (!g_link_off && joints_new(A->n + B->n)) {
        int more = 1; matched += align(A, B, taken);
        for (int turn = 0; turn < 10 && more; turn++) {
            more = 0;
            for (int q = 0; q < B->n; q++) {
                int i = B->sub[q]; const Poly *b = &B->p[i];
                if (!b->nin || g_match[i] >= 0) continue;
                u32 h = (u32)(b->key ^ (b->key >> 32)) & (u32)(H - 1);
                int best = -1, ba = 0, tie = 0, copies = 0, bmap[4]; float bx = 0, by = 0;
                for (int j = head[h]; j >= 0; j = next[j]) {
                    if (ka[j] != b->key || !same_view(&A->p[j], b)) continue;
                    if (!copies++) centre(b, &bx, &by);
                    float dx = bx - cx[j], dy = by - cy[j], d = dx * dx + dy * dy; int map[4], a;
                    if (taken[j] || d > (turn ? 48.0f * 48.0f : 16.0f * 16.0f)) continue;
                    if (!turn) { if (copies > 1) break; best = j; corners(&A->p[j], b, bmap); continue; }
                    corners(&A->p[j], b, map); a = joints_agree(&A->p[j], b, map);
                    if (a > ba) { ba = a; best = j; tie = 0; memcpy(bmap, map, sizeof bmap); } else if (a == ba) tie = 1;
                }
                if (best < 0 || (!turn && copies > 1) || (turn && (ba < 1 || tie))) continue;
                if (!turn) {   /* (only one in the newer picture too) */
                    int twin = 0; for (int w = q + 1; w < B->n && w < q + 400 && !twin; w++) twin = B->p[B->sub[w]].key == b->key;
                    for (int w = q - 1; w >= 0 && w > q - 400 && !twin; w--) twin = B->p[B->sub[w]].key == b->key;
                    if (twin) continue;
                }
                for (int v = 0; v < b->nin; v++) { s32 k[4], to[4]; v4(&b->in[v], k); v4(&A->p[best].in[bmap[v]], to); joint_add(k, to); }
                taken[best] = 1; g_match[i] = best; matched++; more = 1;
            }
        }
    }
    /* Two passes in the order the game sent the polygons: the same polygon (same key) first, then
     * for what is left the same shape whose texture coordinates moved. Each pass first tries the
     * polygon sent after the last one matched (a model's polygons come in the same order every
     * time, so copies with one key inside one model, like the left and right legs, are told apart),
     * then the nearest free copy on screen (things move a little between two pictures, much less
     * than the distance between two copies). Farther than 48 DS pixels: a cut, not motion. */
    #define AGREES(j) (g_link_off || (corners(&A->p[j], b, cm), joints_agree(&A->p[j], b, cm) >= 0))
    int cm[4];
    for (int pass = 0; pass < 3; pass++)
        for (int k = 0; k < B->n; k++) {
            int i = B->sub[k];
            const Poly *b = &B->p[i];
            if (!b->nin || g_match[i] >= 0 || aligned(b)) continue;
            float bx, by; centre(b, &bx, &by);
            u64 want = pass ? loose_key(b, pass) : b->key;
            const u64 *kp = ka + (size_t)pass * na;
            int best = -1; float bd = 48.0f * 48.0f;
            if (k > 0 && g_match[B->sub[k - 1]] >= 0) {
                int ra = A->pos[g_match[B->sub[k - 1]]] + 1;
                if (ra < A->n) {
                    int j = A->sub[ra];
                    if (!taken[j] && kp[j] == want && same_view(&A->p[j], b) && (pass < 2 || same_shape(&A->p[j], b))) {
                        /* (and it moved as the one before it did: a part of the same thing; a floor
                         * tile further along with the same key would move by a tile's width) */
                        int ip = B->sub[k - 1], jp = g_match[ip];
                        float px, py; centre(&B->p[ip], &px, &py);
                        float ex = (bx - cx[j]) - (px - cx[jp]), ey = (by - cy[j]) - (py - cy[jp]);
                        if (ex * ex + ey * ey < 4.0f * 4.0f && AGREES(j)) best = j;
                    }
                }
            }
            if (best < 0) {
                /* Nearest free copy: within 16 DS pixels, or within 48 when it moved as the polygon
                 * sent before it did (the scene turning fast); a lone copy farther than 16 is another
                 * one (two puffs of the ship's spray 35 pixels apart were paired: a streak). */
                float pdx = 1e9f, pdy = 1e9f;
                if (k > 0 && g_match[B->sub[k - 1]] >= 0) {
                    int ip = B->sub[k - 1], jp = g_match[ip]; float px, py; centre(&B->p[ip], &px, &py);
                    pdx = px - cx[jp]; pdy = py - cy[jp];
                }
                u32 h = (u32)(want ^ (want >> 32)) & (u32)(H - 1);
                for (int j = head[pass * H + h]; j >= 0; j = next[(size_t)pass * na + j]) {
                    if (taken[j] || kp[j] != want || !same_view(&A->p[j], b)) continue;
                    float ddx = bx - cx[j], ddy = by - cy[j], d = ddx * ddx + ddy * ddy;
                    if (d >= bd) continue;
                    if (d > 16.0f * 16.0f && (ddx - pdx) * (ddx - pdx) + (ddy - pdy) * (ddy - pdy) > 6.0f * 6.0f) continue;
                    if ((pass < 2 || same_shape(&A->p[j], b)) && AGREES(j)) { bd = d; best = j; }
                }
            }
            if (best < 0) {
                int dbg = log_misses();
                if (dbg && pass == 2) {   /* debug: why a polygon found no older copy */
                    int same = 0, shape = 0;
                    for (int j = 0; j < A->n; j++) { same += A->p[j].key == b->key; shape += ka[2 * na + j] == want; }
                    fprintf(stderr, "[miss] f%llu at %.0f,%.0f key %016llx copies %d shapes %d tex %08x attr %08x\n", (unsigned long long)g_frames, bx, by, (unsigned long long)b->key, same, shape, b->tex, b->attr);
                }
                continue;
            }
            taken[best] = 1;
            g_match[i] = best; matched++;
        }
    { int dbg = log_misses();
      if (dbg) fprintf(stderr, "[match] f%llu %d of %d\n", (unsigned long long)g_frames, matched, B->n); }
    FREE_ALL();
    #undef FREE_ALL
    #undef AGREES
    g_match_good = B->n > 0 && matched * 2 >= B->n;
}

/* The picture between the shown 3D picture and the next one, t of the way (0..1). 1 and drawn
 * into output picture 2 when it could be; 0: show the front picture as it is. */
static Poly *g_mix; static const Poly **g_mixp; static int g_mixcap; static unsigned char *g_amatched;
static int pair_ok(const Rec *A, const Rec *B) {
    if (!g_frame_rate || !A->ok || !B->ok) return 0;
    if (A->loads != g_state_loads || B->loads != g_state_loads) return 0;
    if (A->serial + 1 != B->serial || B->frame <= A->frame || B->frame - A->frame > 4) return 0;   /* (one after the other) */
    if (A->gf.S != B->gf.S || A->gf.ext != B->gf.ext) return 0;
    { extern int g_3d_union, g_3d_skip_parity; if (g_3d_union || g_3d_skip_parity >= 0) return 0; }   /* (two-screen scenes) */
    return 1;
}
/* Which corner of a is corner v of b. Usually the same number, but a polygon and its twin (the
 * front and back faces of a scarf or a coat: same texture, same place) can be matched to each
 * other, and their corners run the other way round: paired by number they twisted the polygon
 * in between, and NPCs' clothes flickered. So the turn (and direction) that puts each corner
 * nearest its partner is taken, corners with the same texture point first. */
static void corners(const Poly *a, const Poly *b, int map[4]) {
    int n = b->nin;
    float ax[4], ay[4], bx[4], by[4];
    for (int v = 0; v < n; v++) {
        float wa = a->in[v].w > 0 ? (float)a->in[v].w : 1.0f, wb = b->in[v].w > 0 ? (float)b->in[v].w : 1.0f;
        ax[v] = (float)a->in[v].x / wa; ay[v] = (float)a->in[v].y / wa;
        bx[v] = (float)b->in[v].x / wb; by[v] = (float)b->in[v].y / wb;
    }
    float best = 1e30f; int bo = 0, bd = 1;
    for (int dir = 1; dir >= -1; dir -= 2)
        for (int o = 0; o < n; o++) {
            float c = 0;
            for (int v = 0; v < n; v++) {
                int u = ((o + dir * v) % n + n) % n;
                float dx = ax[u] - bx[v], dy = ay[u] - by[v];
                c += dx * dx + dy * dy;
                if (a->in[u].s != b->in[v].s || a->in[u].t != b->in[v].t) c += 1.0f;   /* (clip space: the screen is 2 wide) */
            }
            if (c < best - 1e-9f) { best = c; bo = o; bd = dir; }
        }
    for (int v = 0; v < n; v++) map[v] = ((bo + bd * v) % n + n) % n;
}
typedef struct { s32 at[4][4]; u8 linked; } Other;   /* its corners in the other picture; 0: not known */
static Other *g_ob, *g_oa; static int g_obcap, g_oacap; static u32 g_link_for[2] = {~0u, ~0u}; static int g_link_ok;
/* the corners of a polygon the other picture hasn't got: the shared ones are known, the rest move as those do */
static int follow(const Poly *p, Other *o) {
    int known = 0, has[4] = {0}; double mv[4] = {0};
    if (p->nin < 3 || ((p->translucent || ((p->attr >> 16) & 31) != 31 || ((p->attr >> 4) & 3) == 3) && !aligned(p))) return 0;
    float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
    for (int v = 0; v < p->nin; v++) {
        s32 k[4]; v4(&p->in[v], k);
        const Joint *j = joint(k, 0);
        if (!j) continue;
        has[v] = 1; known++; memcpy(o->at[v], j->to[joint_best(j)], 16);
        for (int c = 0; c < 4; c++) mv[c] += (double)o->at[v][c] - k[c];
    }
    for (int v = 0; v < p->nv; v++) { const Vtx *q = &p->v[v]; if (q->sx < x0) x0 = q->sx; if (q->sx > x1) x1 = q->sx; if (q->sy < y0) y0 = q->sy; if (q->sy > y1) y1 = q->sy; }
    if (!known || (known < 2 && (x1 - x0 > 24 || y1 - y0 > 24))) return 0;
    for (int v = 0; v < p->nin; v++) if (!has[v]) { s32 k[4]; v4(&p->in[v], k); for (int c = 0; c < 4; c++) o->at[v][c] = k[c] + (s32)llround(mv[c] / known); }
    return 1;
}
static void link_pair(const Rec *A, const Rec *B) {
    if (g_link_for[0] == A->serial && g_link_for[1] == B->serial && g_link_loads == A->loads) return;
    g_link_for[0] = A->serial; g_link_for[1] = B->serial; g_link_loads = A->loads; g_link_ok = 0;
    if (g_link_off) return;
    if (B->n > g_obcap) { free(g_ob); g_ob = malloc(sizeof(Other) * (size_t)B->n); g_obcap = g_ob ? B->n : 0; }
    if (A->n > g_oacap) { free(g_oa); g_oa = malloc(sizeof(Other) * (size_t)A->n); g_oacap = g_oa ? A->n : 0; }
    if ((B->n && !g_obcap) || (A->n && !g_oacap) || !joints_new(A->n + B->n)) return;
    /* from the newer picture back to the older */
    for (int i = 0; i < B->n; i++) {
        const Poly *b = &B->p[i]; int j = g_match[i]; g_ob[i].linked = 0;
        if (j < 0) continue;
        int map[4]; corners(&A->p[j], b, map);
        for (int v = 0; v < b->nin; v++) { s32 k[4]; v4(&b->in[v], k); v4(&A->p[j].in[map[v]], g_ob[i].at[v]); joint_add(k, g_ob[i].at[v]); }
        g_ob[i].linked = 1;
    }
    for (int i = 0; i < B->n; i++) {
        const Poly *b = &B->p[i];
        if (!g_ob[i].linked) { g_ob[i].linked = follow(b, &g_ob[i]) ? 2 : 0; continue; }
        int wrong = 0;   /* (a corner most of its neighbours have elsewhere: it was paired with its twin; as if it had no pair) */
        for (int v = 0; v < b->nin && !wrong; v++) {
            s32 k[4]; v4(&b->in[v], k); const Joint *j = joint(k, 0); if (!j) continue;
            int c = joint_best(j), own = 0; for (int q = 0; q < 3; q++) if (j->n[q] && !memcmp(j->to[q], g_ob[i].at[v], 16)) own = j->n[q];
            wrong = j->n[c] > own;
        }
        if (wrong) { Other o; if (follow(b, &o)) { memcpy(g_ob[i].at, o.at, sizeof o.at); g_ob[i].linked = 3; } }
    }
    /* and from the older on to the newer, for what only the older one has */
    joints_new(A->n + B->n);
    for (int i = 0; i < B->n; i++) if (g_ob[i].linked == 1) for (int v = 0; v < B->p[i].nin; v++) { s32 to[4]; v4(&B->p[i].in[v], to); joint_add(g_ob[i].at[v], to); }
    for (int j = 0; j < A->n; j++) g_oa[j].linked = 0;
    for (int i = 0; i < B->n; i++) if (g_match[i] >= 0) g_oa[g_match[i]].linked = 1;
    for (int j = 0; j < A->n; j++) g_oa[j].linked = g_oa[j].linked ? 0 : (u8)(follow(&A->p[j], &g_oa[j]) ? 2 : 0);
    g_link_ok = 1;
}
/* would the DS draw it (gpu3d.c: which way round its corners go) */
static int faces(const Vtx *in, u32 attr) {
    double ux = (double)in[0].x - in[1].x, uy = (double)in[0].y - in[1].y, uw = (double)in[0].w - in[1].w;
    double tx = (double)in[2].x - in[1].x, ty = (double)in[2].y - in[1].y, tw = (double)in[2].w - in[1].w;
    double d = in[1].x * (uy * tw - uw * ty) + in[1].y * (uw * tx - ux * tw) + in[1].w * (ux * ty - uy * tx);
    return d < 0 ? (attr & 0x80) != 0 : d > 0 ? (attr & 0x40) != 0 : 1;
}
/* project p with corners in, whose coordinates are k times the game's */
static int project_k(Poly *p, const Vtx *in, int k) {
    if (gpu3d_project(p, in, p->nin) <= 0) return 0;
    if (k > 1)   /* (w back to the game's scale: the renderer's perspective, w-buffer depth and fog use it) */
        for (int v = 0; v < p->nv; v++) {
            Vtx *o = &p->v[v];
            o->x /= k; o->y /= k; o->z /= k;
            o->w = o->w / k > 0 ? o->w / k : 1;
            if (p->wbuffer) o->sz /= (float)k;
        }
    return 1;
}
static s32 between(s32 a, s32 b, double t, int k) { return (s32)llround(((double)a + ((double)b - a) * t) * k); }
/* one only one picture has, t of the way from `from` to `to` (each its own corners or where they are in the other) */
static int put_followed(Poly *m, const s32 at[4][4], int older, double t, int k) {
    Vtx in[4];
    for (int v = 0; v < m->nin; v++) {
        s32 o[4]; v4(&m->in[v], o); in[v] = m->in[v];
        const s32 *a = older ? o : at[v], *b = older ? at[v] : o;
        in[v].x = between(a[0], b[0], t, k); in[v].y = between(a[1], b[1], t, k); in[v].z = between(a[2], b[2], t, k); in[v].w = between(a[3], b[3], t, k);
    }
    return faces(in, m->attr) && project_k(m, in, k);
}
static int render_pair(const Rec *A, const Rec *B, double t) {
    if (A->gf.S != B->gf.S || A->gf.ext != B->gf.ext) return 0;
    { static double f = -2; if (f == -2) { const char *e = getenv("PH_INTERPFORCE"); f = e ? atof(e) : -1; } if (f >= 0) t = f; }   /* (debug: every picture in between at this t) */
    if (t > 1) t = 1;
    match(A, B);
    if (!g_match_good) return 0;
    if (B->n + A->n > g_mixcap) {
        free(g_mix); free(g_mixp); free(g_amatched);
        int cap = B->n + A->n;
        g_mix = malloc(sizeof(Poly) * (size_t)cap); g_mixp = malloc(sizeof(Poly *) * (size_t)cap); g_amatched = malloc((size_t)cap);
        g_mixcap = g_mix && g_mixp && g_amatched ? cap : 0;
        if (!g_mixcap) return 0;
    }
    float ft = (float)t;
    int nm = 0;
    link_pair(A, B);
    /* What is in one picture only (something appearing, a puff of spray, a polygon whose match was
     * refused) is drawn from the older picture in the first half and from the newer in the second:
     * drawn from the newer all through, it jumped ahead and back at each picture of the game's own. */
    int kpic = 64;   /* the corners' precision (see below): as much as the biggest coordinate leaves room for */
    {
        double mx = 1;
        for (int i = 0; i < B->n; i++) { const Poly *q = &B->p[i]; for (int v = 0; v < q->nin; v++) {
            double c4[4] = {q->in[v].x, q->in[v].y, q->in[v].z, q->in[v].w}; for (int z = 0; z < 4; z++) if (fabs(c4[z]) > mx) mx = fabs(c4[z]); } }
        for (int i = 0; i < A->n; i++) { const Poly *q = &A->p[i]; for (int v = 0; v < q->nin; v++) {
            double c4[4] = {q->in[v].x, q->in[v].y, q->in[v].z, q->in[v].w}; for (int z = 0; z < 4; z++) if (fabs(c4[z]) > mx) mx = fabs(c4[z]); } }
        while (kpic > 1 && mx * kpic >= 1073741824.0) kpic /= 2;
    }
    memset(g_amatched, 0, (size_t)A->n);
    for (int i = 0; i < B->n; i++) if (g_match[i] >= 0) g_amatched[g_match[i]] = 1;
    int nb = B->n;
    for (int i = 0; i < nb; i++) {
        Poly *m = &g_mix[i];
        *m = B->p[i];
        int j = g_match[i];
        int keep = 1;
        if (j < 0 && g_link_ok && g_ob[i].linked) keep = put_followed(m, g_ob[i].at, 0, t, kpic);
        else if (j < 0 && t < 0.5) keep = 0;
        if (j >= 0) {   /* the corners before clipping, in between; then clipped and projected as the DS would */
            const Poly *a = &A->p[j];
            Vtx in[4];
            int map[4];
            corners(a, m, map);
            /* Corners in between, in clip space with k times the precision: x, y, z and w all
             * scaled alike project to the same place, and rounding a scaled corner moves it k
             * times less. Rounded at the game's own precision, two layers a hair apart (Linebeck's
             * scarf on his coat) swapped depth now and then, and the clothes flickered. */
            /* (one k for the whole picture: a corner shared by two polygons must land on exactly
             * the same place in both, or hairline gaps open between them) */
            int k = kpic;
            double dt = t;
            int span_s = 16, span_t = 16;   /* (the polygon's span of its texture, 12.4; at least a texel) */
            { int s0 = 1 << 30, s1 = -(1 << 30), t0 = 1 << 30, t1 = -(1 << 30);
              for (int v = 0; v < m->nin; v++) { int ss = m->in[v].s, tt = m->in[v].t; if (ss < s0) s0 = ss; if (ss > s1) s1 = ss; if (tt < t0) t0 = tt; if (tt > t1) t1 = tt; }
              if (s1 - s0 > span_s) span_s = s1 - s0;
              if (t1 - t0 > span_t) span_t = t1 - t0; }
            for (int v = 0; v < m->nin; v++) {
                const Vtx *va = &a->in[map[v]], *vb = &m->in[v];
                in[v] = *vb;
                in[v].x = between(g_link_ok ? g_ob[i].at[v][0] : va->x, vb->x, dt, k);
                in[v].y = between(g_link_ok ? g_ob[i].at[v][1] : va->y, vb->y, dt, k);
                in[v].z = between(g_link_ok ? g_ob[i].at[v][2] : va->z, vb->z, dt, k);
                in[v].w = between(g_link_ok ? g_ob[i].at[v][3] : va->w, vb->w, dt, k);
                /* texture coordinates too, when they slid (scrolling water and sky) but not when they
                 * jumped to another picture in the texture (grass tufts and other animated things
                 * swap pictures in one sheet: slid across the sheet they showed other pictures in
                 * between); a slide is less than half the polygon's own span of the texture, and
                 * the short way round a repeating texture */
                if (va->s != vb->s || va->t != vb->t) {
                    int ps = 16 * (8 << ((m->tex >> 20) & 7)), pt = 16 * (8 << ((m->tex >> 23) & 7));   /* (a texture's width / height in 12.4) */
                    int ds = vb->s - va->s, dtt = vb->t - va->t;
                    if (m->tex & (1u << 16)) { ds %= ps; if (ds > ps / 2) ds -= ps; if (ds < -ps / 2) ds += ps; }   /* (repeating: the short way round) */
                    if (m->tex & (1u << 17)) { dtt %= pt; if (dtt > pt / 2) dtt -= pt; if (dtt < -pt / 2) dtt += pt; }
                    if (abs(ds) * 2 <= span_s && abs(dtt) * 2 <= span_t) {
                        in[v].s = (s32)lroundf((float)vb->s - (float)ds * (1.0f - ft));
                        in[v].t = (s32)lroundf((float)vb->t - (float)dtt * (1.0f - ft));
                    }
                }
                in[v].r = (s32)lroundf((float)va->r + (float)(vb->r - va->r) * ft);
                in[v].g = (s32)lroundf((float)va->g + (float)(vb->g - va->g) * ft);
                in[v].b = (s32)lroundf((float)va->b + (float)(vb->b - va->b) * ft);
            }
            {   /* transparency in between too (spray and smoke fade as they go) */
                int aa = (int)((a->attr >> 16) & 31), ab = (int)((m->attr >> 16) & 31);
                if (aa != ab && aa && ab) {
                    int al = (int)lroundf((float)aa + (float)(ab - aa) * ft);
                    m->attr = (m->attr & ~(31u << 16)) | ((u32)al << 16);
                    int fmt = (m->tex >> 26) & 7;
                    m->translucent = (al > 0 && al < 31) || fmt == 1 || fmt == 6;
                }
            }
            keep = project_k(m, in, k);
            { static int on = -1; static float tx, ty;
              if (on < 0) { const char *e = getenv("PH_INTERPTRACE"); on = e && sscanf(e, "%f,%f", &tx, &ty) == 2; }
              if (on) { float ax, ay, bx, by, mx, my; centre(a, &ax, &ay); centre(&B->p[i], &bx, &by); centre(m, &mx, &my);
                        if (fabsf(bx - tx) < 12 && fabsf(by - ty) < 12)
                            fprintf(stderr, "[trace] f%llu t %.3f i %d key %016llx A %.2f,%.2f B %.2f,%.2f mix %.2f,%.2f\n", (unsigned long long)g_frames, t, i, (unsigned long long)B->p[i].key, ax, ay, bx, by, mx, my); } }
        }
        if (!keep) {
            int dbg = log_misses();
            if (dbg && j >= 0) { float bx, by; centre(&B->p[i], &bx, &by); fprintf(stderr, "[gone] f%llu t %.3f at %.0f,%.0f nin %d\n", (unsigned long long)g_frames, t, bx, by, m->nin); }
            continue;
        }
        g_mixp[nm++] = m;
    }
    {   /* Keep opaque polygons strictly before translucent ones even when alpha interpolation
         * makes a previously-opaque polygon translucent (prevents depth/blending occlusion). */
        int any_misplaced = 0, seen_tr = 0;
        for (int i = 0; i < nm; i++) {
            if (g_mixp[i]->translucent) seen_tr = 1;
            else if (seen_tr) { any_misplaced = 1; break; }
        }
        if (any_misplaced) {
            static const Poly **tmp; static int tmpcap;
            if (nm > tmpcap) { free(tmp); tmp = malloc(sizeof(const Poly *) * (size_t)nm); tmpcap = tmp ? nm : 0; }
            if (tmp) {
                int k = 0;
                for (int i = 0; i < nm; i++) if (!g_mixp[i]->translucent) tmp[k++] = g_mixp[i];
                for (int i = 0; i < nm; i++) if (g_mixp[i]->translucent) tmp[k++] = g_mixp[i];
                memcpy(g_mixp, tmp, sizeof(const Poly *) * (size_t)nm);
            }
        }
    }
    {   /* the older picture's own (see above): opaque ones before the newer's see-through ones */
        int no = 0; while (no < nm && !g_mixp[no]->translucent) no++;
        for (int pass = 0; pass < 2; pass++)
            for (int j = 0; j < A->n; j++) {
                if (g_amatched[j] || (A->p[j].translucent != 0) != pass) continue;
                int with = g_link_ok && g_oa[j].linked;
                if (!with && t >= 0.5) continue;
                Poly *m = &g_mix[nb++];
                *m = A->p[j];
                if (with && !put_followed(m, g_oa[j].at, 1, t, kpic)) continue;
                if (aligned(m)) {   /* beside the one sent before it, with that one's ID: elsewhere it would be drawn over the rest of its shape */
                    int at = -1; u64 key = loose_key(m, 1);
                    for (int k = A->pos[j] - 1; k >= 0 && k > A->pos[j] - 200 && at < 0; k--) {
                        int h = A->sub[k]; if (!g_amatched[h] || loose_key(&A->p[h], 1) != key) continue;
                        for (int q = 0; q < nm; q++) if (g_mixp[q] < g_mix + B->n && g_match[g_mixp[q] - g_mix] == h) { at = q; break; }
                    }
                    if (at >= 0) { m->attr = (m->attr & ~(63u << 24)) | (g_mixp[at]->attr & 63u << 24); at++; memmove(&g_mixp[at + 1], &g_mixp[at], sizeof(Poly *) * (size_t)(nm - at)); g_mixp[at] = m; nm++; if (at < no) no++; continue; }
                }
                if (!pass) { memmove(&g_mixp[no + 1], &g_mixp[no], sizeof(Poly *) * (size_t)(nm - no)); g_mixp[no++] = m; nm++; }
                else g_mixp[nm++] = m;
            }
    }
    GlFrame gf = B->gf;
    gf.slot = 2;
    gf.readback = 0;
    {   /* the camera between too, or what is worked out in the world would tremble */
        const SceneCam *ca = &A->cam, *cb = &B->cam; SceneCam *m = &g_scene_cam[2];
        *m = *cb; m->ok = ca->ok && cb->ok;
        for (int i = 0; i < 12; i++) m->c[i] = ca->c[i] + (cb->c[i] - ca->c[i]) * ft;
        for (int i = 0; i < 16; i++) m->p[i] = ca->p[i] + (cb->p[i] - ca->p[i]) * ft;
        m->t = ca->t + (cb->t - ca->t) * ft;
    }
    return gl3d_render(g_mixp, nm, &gf) ? 1 : 0;
}

/* how far the next 3D picture is from the shown one, in frames (1 to 4; 0: not known) */
int interp3d_interval(void) {
    const Rec *A = &g_rec[g_hd_front & 1], *B = &g_rec[g_hd_back & 1];
    if (!A->ok || !B->ok || B->frame <= A->frame) return 0;
    u64 d = B->frame - A->frame;
    return d >= 1 && d <= 4 ? (int)d : 0;
}
/* frames since the next picture was drawn (0 on the frame it was drawn) */
int interp3d_age(void) {
    const Rec *B = &g_rec[g_hd_back & 1];
    if (!B->ok || g_frames < B->frame) return -1;
    return (int)(g_frames - B->frame);
}

/* The 3D for a picture seen `frac` of a frame after this frame began (frac may pass 1: seen
 * after the next frame began). 0: the shown one as usual (gpu3d.c's front); 1: the newest
 * (back); 2: drawn in between, into gl3d's output picture 2. */
/* the newest 3D picture drawn again (a clip's replay, paused: the camera moves), into the in-between output (2) */
static int interp3d_redraw(void) {
    const Rec *Rr = g_rec[g_hd_back & 1].ok ? &g_rec[g_hd_back & 1] : g_rec[g_hd_front & 1].ok ? &g_rec[g_hd_front & 1] : NULL;
    if (!Rr || Rr->n <= 0) return 0;
    static const Poly **ord; static int cap;
    if (Rr->n > cap) { const Poly **q = realloc(ord, sizeof *q * (size_t)Rr->n); if (!q) return 0; ord = q; cap = Rr->n; }
    for (int i = 0; i < Rr->n; i++) ord[i] = &Rr->p[i];
    GlFrame gf = Rr->gf; gf.slot = 2; gf.readback = 0;
    g_scene_cam[2] = Rr->cam;
    return gl3d_render(ord, Rr->n, &gf) ? 1 : 0;
}
int interp3d_show(double frac) {
    { int clips_paused(void); if (clips_paused()) return interp3d_redraw() ? 2 : 1; }
    const Rec *Z = &g_z, *A = &g_rec[g_hd_front & 1], *B = &g_rec[g_hd_back & 1];
    if (!pair_ok(A, B) || B->serial != g_3d_serial) return 0;   /* (the newest is the last made) */
    { extern int g_3d_union, g_3d_skip_parity; if (g_3d_union || g_3d_skip_parity >= 0) return 0; }   /* (two-screen scenes) */
    double x = (double)g_frames + frac, a, rate, need, c;   /* x: the moment shown, in frames */
    if (hist_fit(&a, &rate, &need)) {
        /* the delay follows what is needed, a little at a time (a step in it would be a step in
         * the movement); until it has caught up, a picture not there yet shows the newest */
        static double last_x;
        double dx = x - last_x; last_x = x;
        double up = dx > 0 && dx < 4 ? 0.5 * rate * dx : 0.002;   /* (at most half the pictures' own pace: a moment of slow motion) */
        if (need > g_dly) g_dly += need - g_dly < up ? need - g_dly : up; else g_dly += (need - g_dly) * 0.002;
        if (g_dly > 2.5) g_dly = 2.5;
        {   /* the fitted line, smoothed: each picture arriving moves it a little; followed at once,
             * the pictures in between stepped short once per arrival */
            static double cs = -1;
            double f = a + rate * x, step = dx > 0 && dx < 4 ? rate * dx : 0;
            if (cs < 0 || fabs(f - (cs + step)) > 0.5) cs = f;
            else cs += step + (f - (cs + step)) * 0.05;
            c = cs - g_dly;   /* the picture shown, as a number with a fraction */
        }
    } else c = (double)B->serial;   /* (no steady stream yet: the newest, as the game shows it) */
    { static int dbg = -1; if (dbg < 0) dbg = getenv("PH_INTERPDBG") != NULL;
      if (dbg) fprintf(stderr, "[show] f%llu x %.3f c %.3f Z %u A %u B %u dly %.2f hn %d\n", (unsigned long long)g_frames, x, c, Z->serial, A->serial, B->serial, g_dly, g_hn); }
    if (c >= (double)B->serial - 0.001) return 1;
    if (c >= (double)A->serial) {
        double t = c - (double)A->serial;
        if (t <= 0.001) return 0;
        return render_pair(A, B, t) ? 2 : 0;
    }
    if (!pair_ok(Z, A) || Z->serial + 1 != A->serial || A->gf.S != Z->gf.S || A->gf.ext != Z->gf.ext) return 0;
    double t = c - (double)Z->serial;
    if (t < 0.001) t = 0.001;   /* (further behind than the pictures kept: the oldest) */
    if (t >= 0.999) return 0;
    return render_pair(Z, A, t) ? 2 : 0;
}
