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
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "rt.h"
#include "gpu3d_poly.h"
#include "interp3d.h"

int g_frame_rate;   /* the setting: index into k_frame_rates; 0 = as the game draws it */
const int k_frame_rates[FR_COUNT] = {0, 60, 120, 144, 165, 240};
const char *const k_frame_rate_names[FR_COUNT] = {"Off (as the game)", "60", "120", "144", "165", "240"};

typedef struct {
    Poly *p; int n, cap, scale;
    Poly *off; int noff, offcap;
    int *sub, *pos;   /* the polygons in the order the game sent them (p is in drawing order): sub[k] = index in p, pos[i] = k */
    GlFrame gf;
    u8 regs[0x100];   /* snapshot of 0x300..0x3FF regs for deferred slot rendering & interpolation */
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
void gl3d_clear_deferred(int slot);
int gl3d_render_now(const Poly *const *order, int n, const GlFrame *f);
void interp3d_reset(void) {
    g_rec[0].ok = g_rec[1].ok = g_z.ok = 0;
    g_match_for[0] = g_match_for[1] = 0;
    g_hn = 0; g_dly = 0;
    gl3d_clear_deferred(-1);
}

/* Drawing sorts a permutation of the submitted array by height. Invert it
 * directly when every slot is present once. Combined camera lists can come
 * from separate arrays, so compare byte addresses and keep the general sort. */
static void submission_order(Rec *r, const Poly *const *order, int n) {
    if (!n) return;
    uintptr_t base = (uintptr_t)order[0];
    for (int i = 1; i < n; i++) if ((uintptr_t)order[i] < base) base = (uintptr_t)order[i];
    memset(r->sub, -1, (size_t)n * sizeof *r->sub);
    for (int i = 0; i < n; i++) {
        uintptr_t offset = (uintptr_t)order[i] - base, k = offset / sizeof(Poly);
        if (k >= (uintptr_t)n || offset % sizeof(Poly) || r->sub[k] != -1) goto sort;
        r->sub[k] = i;
        r->pos[i] = (int)k;
    }
    return;
sort:
    for (int i = 0; i < n; i++) r->sub[i] = i;
    for (int gap = n / 2; gap > 0; gap /= 2) {
        for (int i = gap; i < n; i++) {
            int idx = r->sub[i];
            const Poly *key = order[idx];
            int j = i;
            while (j >= gap && (uintptr_t)order[r->sub[j - gap]] > (uintptr_t)key) {
                r->sub[j] = r->sub[j - gap];
                j -= gap;
            }
            r->sub[j] = idx;
        }
    }
    for (int k = 0; k < n; k++) r->pos[r->sub[k]] = k;
}
/* The projection scale is a power of two. Only the highest set bit of
 * any absolute clip coordinate matters. Unsigned negation covers INT_MIN. */
static inline u32 magnitude(s32 x) { return x < 0 ? 0u - (u32)x : (u32)x; }
static int clip_scale(const Poly *p, int n) {
    u32 bits = 0;
    for (int i = 0; i < n; i++) for (int k = 0; k < p[i].nin; k++) {
        const Vtx *v = &p[i].in[k];
        bits |= magnitude(v->x) | magnitude(v->y) | magnitude(v->z) | magnitude(v->w);
    }
    int scale = 64;
    for (u32 limit = 1u << 24; scale > 1 && bits >= limit; limit <<= 1) scale >>= 1;
    return scale;
}
/* Offscreen casters belong to the same submission as the visible polygons.
 * The GPU list is already being reused when an older frame is displayed. */
#ifdef PH_SDL
int gl3d_copy_offview(Poly **out, int *cap);
void gl3d_shadow_source(Poly *off, int n, const SceneCam *cam);
#else
#define gl3d_copy_offview(out, cap) 0
#define gl3d_shadow_source(off, n, cam) ((void)0)
#endif
static int draw_saved(const Rec *r, const Poly *const *order, int n, const GlFrame *gf) {
    if (!g_game_ph) gl3d_shadow_source(r->off, r->noff, &r->cam);
    int ok = gf->slot == 2 ? gl3d_render(order, n, gf) : gl3d_render_now(order, n, gf);
    if (!g_game_ph) gl3d_shadow_source(NULL, 0, NULL);
    return ok;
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
    submission_order(r, order, n);
    r->scale = clip_scale(r->p, n);
    r->n = n; r->gf = *gf; r->gf.readback = 0; r->gf.out = NULL; r->gf.out_alpha = NULL;
    if (gf->regs) memcpy(r->regs, gf->regs, sizeof r->regs);
    r->cam = g_scene_cam[slot & 1];
    r->noff = g_game_ph ? 0 : gl3d_copy_offview(&r->off, &r->offcap);
    r->frame = g_frames; r->serial = g_3d_serial + 1;   /* (gpu3d_vblank counts the render after drawing it) */
    r->loads = g_state_loads; r->ok = 1;
    hist_add(r->serial, r->frame);
}
void interp3d_drop(int slot) {   /* (gpu3d.c, before the back is drawn again: the picture there becomes the older one) */
    Rec *r = &g_rec[slot & 1];
    gl3d_clear_deferred(slot & 1);
    if (r->ok) { Rec t = g_z; g_z = *r; *r = t; }
    r->ok = 0;
}
int interp3d_draw_slot(int slot) {
    const Rec *r = &g_rec[slot & 1];
    if (!r->ok || r->loads != g_state_loads || r->n <= 0) return 0;
    static const Poly **ord; static int cap;
    if (r->n > cap) { const Poly **q = realloc(ord, sizeof *q * (size_t)r->n); if (!q) return 0; ord = q; cap = r->n; }
    for (int i = 0; i < r->n; i++) ord[i] = &r->p[i];
    GlFrame gf = r->gf; gf.slot = slot & 1; gf.readback = 0; gf.regs = r->regs;
    g_scene_cam[slot & 1] = r->cam;
    return draw_saved(r, ord, r->n, &gf);
}

/* ---- the match: newer polygon i -> older polygon g_match[i] (or -1) ----
 * The same polygon of the same model has the same key in both lists (gpu3d.c: its attributes,
 * texture and texture coordinates, not its place). Where a key repeats (floor tiles, the copies
 * of one enemy) the nearest unused copy on screen is taken: things move a little between two
 * pictures, much less than the distance between two copies. */
static int *g_match, g_match_cap;
/* A successful corners() result also serves the forward link pass. Keep
 * only the winning permutation. An unset first byte requests a fresh map. */
static u8 (*g_corner_map)[4];
static void remember_map(int i, int n, const int map[4]) {
    if (g_corner_map) for (int v = 0; v < n; v++) g_corner_map[i][v] = (u8)map[v];
}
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
static int same_shape(const Poly *a, const Poly *b, int map[4]) {
    int n = b->nin;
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
static int g_wcam_ok;
static float g_wmA[12], g_wmB[12], g_weyeA[3], g_weyeB[3];
static int cam_world(const SceneCam *k, float m[12], float eye[3]) {
    if (!k->ok || fabsf(k->p[0]) < 1e-6f || fabsf(k->p[5]) < 1e-6f) return 0;
    const float *c = k->c, *p = k->p;
    const float inv = 1.0f / 4096.0f;
    float inv0 = inv / p[0], inv5 = inv / p[5];
    for (int i = 0; i < 3; i++) {
        const float *r = c + i * 3;
        m[i * 4] = r[0] * inv0; m[i * 4 + 1] = r[1] * inv5; m[i * 4 + 2] = -r[2] * inv + m[i * 4]*p[8] + m[i * 4 + 1]*p[9];
        eye[i] = m[i * 4 + 3] = -(c[9] * r[0] + c[10] * r[1] + c[11] * r[2]);
    }
    return 1;
}
static void wcam_set(const Rec *A, const Rec *B) {
    g_wcam_ok = A->cam.outdoors == B->cam.outdoors && cam_world(&A->cam, g_wmA, g_weyeA) && cam_world(&B->cam, g_wmB, g_weyeB);
}
static int is_persp(const Poly *p) {
    if (p->nin < 3) return 0;
    for (int v = 0; v < p->nin; v++) if (p->in[v].w != 4096) return 1;
    return 0;
}
static inline void to_world(const float m[12], const Vtx *v, float o[3]) {
    o[0] = m[0] * v->x + m[1] * v->y + m[2] * v->w + m[3];
    o[1] = m[4] * v->x + m[5] * v->y + m[6] * v->w + m[7];
    o[2] = m[8] * v->x + m[9] * v->y + m[10] * v->w + m[11];
}
/* o and v are both in [0,n), so walking either way wraps at most once. */
static inline int corner_index(int o, int dir, int v, int n) {
    int u = o + dir * v;
    return u < 0 ? u + n : u >= n ? u - n : u;
}
/* Align a's corners to b's in 3D world space; writes map and returns max squared corner distance. */
static float corners_world(const Poly *a, const Poly *b, const float wa[4][3], const float wb[4][3], int map[4], float *sum_out) {
    int n = b->nin, bo = 0, bd = 1;
    float best_score = 1e30f, best_max = 1e30f, best_sum = 1e30f;
    for (int dir = 1; dir >= -1; dir -= 2)
        for (int o = 0; o < n; o++) {
            float sum = 0, mx = 0, pen = 0;
            for (int v = 0; v < n; v++) {
                int u = corner_index(o, dir, v, n);
                float dx = wa[u][0] - wb[v][0], dy = wa[u][1] - wb[v][1], dz = wa[u][2] - wb[v][2];
                float d2 = dx * dx + dy * dy + dz * dz;
                sum += d2; if (d2 > mx) mx = d2;
                if (sum >= best_score) break;   /* all remaining terms are nonnegative, ties keep the first map */
                if (a->in[u].s != b->in[v].s || a->in[u].t != b->in[v].t) pen += 1e-4f;
            }
            float sc = sum + pen + (dir < 0 ? 1e-5f : 0.0f);
            if (sc < best_score - 1e-12f) { best_score = sc; best_max = mx; best_sum = sum; bo = o; bd = dir; }
        }
    for (int v = 0; v < n; v++) map[v] = corner_index(bo, bd, v, n);
    if (sum_out) *sum_out = best_sum;
    return best_max;
}
/* Models kept whole in between. Polygons of one model share corners, and where a corner was (or will be) is known from
 * any of them. Used for two things: a polygon only one of the two pictures has (the DS leaves out the ones turned away,
 * and an arm swinging turns some every picture) moves with its neighbours and shows while it faces the camera, instead
 * of standing still beside the body for half the time; and a polygon matched to its twin in the other leg, which would
 * be drawn half way between both, goes where its neighbours say. */
typedef struct { s32 k[4], to[3][4]; u16 n[3], generation; } Joint;
static Joint *g_joint; static int g_jointcap;
static u16 g_joint_generation;
static void v4(const Vtx *v, s32 o[4]) { o[0] = v->x; o[1] = v->y; o[2] = v->z; o[3] = v->w; }
static inline u32 joint_hash(const s32 k[4]) {
    u32 h = (u32)k[0] * 73856093u ^ (u32)k[1] * 19349663u ^ (u32)k[2] * 83492791u ^ (u32)k[3] * 2654435761u; h ^= h >> 15;
    return h;
}
static Joint *joint(const s32 k[4], int add) {
    for (u32 h = joint_hash(k);; h++) {
        Joint *j = &g_joint[h & (u32)(g_jointcap - 1)];
        if (j->generation != g_joint_generation) {
            if (!add) return NULL;
            memcpy(j->k, k, sizeof j->k);
            memset(j->n, 0, sizeof j->n);   /* to[c] is valid only when n[c] is nonzero */
            j->generation = g_joint_generation;
            return j;
        }
        if (!memcmp(j->k, k, 16)) return j;
    }
}
static Joint *joint_add(const s32 k[4], const s32 to[4]) {
    Joint *j = joint(k, 1);
    for (int c = 0; c < 3; c++) {
        if (j->n[c] && memcmp(j->to[c], to, 16)) continue;
        if (!j->n[c]) memcpy(j->to[c], to, 16);
        if (j->n[c] < 60000) j->n[c]++;
        return j;
    }
    return j;
}
static int joint_best(const Joint *j) { int b = 0; for (int c = 1; c < 3; c++) if (j->n[c] > j->n[b]) b = c; return b; }
static int joints_new(int polys) {   /* empty, with room for that many polygons' corners */
    int cap = 1024; while (cap < polys * 8) cap *= 2;
    /* Three independent tables per pair. Only clear the full allocation on wrap. */
    if (cap > g_jointcap) {
        Joint *table = calloc((size_t)cap, sizeof *table);
        if (!table) return 0;
        free(g_joint); g_joint = table; g_jointcap = cap;
        g_joint_generation = 1;
    } else if (++g_joint_generation == 0) {
        memset(g_joint, 0, (size_t)g_jointcap * sizeof *g_joint);
        g_joint_generation = 1;
    }
    return 1;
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
/* During one search b's known corners never change. Every accepted candidate
 * must match all of them, so a second success is always a tie. */
static const s32 *known_corners(const Poly *b, const s32 *known[4]) {
    const s32 *one = NULL;
    for (int v = 0; v < b->nin; v++) {
        s32 k[4]; v4(&b->in[v], k);
        const Joint *j = joint(k, 0);
        known[v] = j ? j->to[joint_best(j)] : NULL;
        if (j) one = known[v];
    }
    return one;
}
static int has_corner(const Poly *a, const s32 at[4]) {
    for (int v = 0; v < a->nin; v++) {
        s32 k[4]; v4(&a->in[v], k);
        if (!memcmp(k, at, sizeof k)) return 1;
    }
    return 0;
}
static int fits_corners(const Poly *a, const s32 *known[4], const int map[4]) {
    for (int v = 0; v < a->nin; v++) if (known[v]) {
        s32 to[4]; v4(&a->in[map[v]], to);
        if (memcmp(known[v], to, sizeof to)) return 0;
    }
    return 1;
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
/* Each polygon is compared with a whole row or column of candidates. */
static void side_lengths(const Poly *poly, const float *L, float lengths[4]) {
    for (int v = 0; v < poly->nin; v++) {
        const Vtx *p = &poly->in[v], *q = &poly->in[v + 1 == poly->nin ? 0 : v + 1];
        float x = (float)(p->x - q->x) / L[0], y = (float)(p->y - q->y) / L[5], z = (float)(p->w - q->w);
        lengths[v] = sqrtf(x * x + y * y + z * z);
    }
}
/* 0..1: how much a could be b, by the length of its sides in the world, which a turning arm keeps; far_: from where it would be */
static float alike(const Poly *a, const Poly *b, const float sa[4], const float sb[4], float far_) {
    float dif = 0, all = 0;
    far_ /= ((b->attr >> 4) & 3) == 3 ? 24.0f : 80.0f;   /* (the sides of a volume are all alike: there the place tells) */
    if (far_ >= 1 || !same_view(a, b)) return 0;
    for (int v = 0; v < b->nin; v++) {
        dif += fabsf(sa[v] - sb[v]); all += sa[v] + sb[v];
    }
    float k = 1.0f - 4.0f * dif / (all + 1.0f) - far_;
    return k > 0 ? k : 0;
}
static int align(const Rec *A, const Rec *B, unsigned char *taken) {
    static int la[ALIGN], lb[ALIGN]; static float best[ALIGN + 1][ALIGN + 1], got[ALIGN][ALIGN], ca[ALIGN][2], cb[ALIGN][2]; u64 done[8], fk; int nd = 0, made = 0;
    const float *L = B->cam.p; g_naligned = 0;
    if (!B->cam.ok || L[0] == 0 || L[5] == 0) return 0;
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
        float sa[ALIGN][4], sb[ALIGN][4];
        for (int i = 0; i < nb; i++) {
            side_lengths(&B->p[lb[i]], L, sb[i]);
            centre(&B->p[lb[i]], &cb[i][0], &cb[i][1]); mx += cb[i][0] / nb; my += cb[i][1] / nb;
        }
        for (int i = 0; i < na; i++) {
            side_lengths(&A->p[la[i]], L, sa[i]);
            centre(&A->p[la[i]], &ca[i][0], &ca[i][1]); mx -= ca[i][0] / na; my -= ca[i][1] / na;
        }
        for (int i = 0; i <= na; i++) best[i][nb] = 0;
        for (int j = 0; j <= nb; j++) best[na][j] = 0;
        for (int i = na - 1; i >= 0; i--) for (int j = nb - 1; j >= 0; j--) {
            float g = got[i][j] = alike(&A->p[la[i]], &B->p[lb[j]], sa[i], sb[j],
                                        fabsf(cb[j][0] - ca[i][0] - mx) + fabsf(cb[j][1] - ca[i][1] - my));
            float m = best[i + 1][j] > best[i][j + 1] ? best[i + 1][j] : best[i][j + 1];
            best[i][j] = g > 0 && g + best[i + 1][j + 1] >= m ? g + best[i + 1][j + 1] : m;
        }
        for (int i = 0, j = 0; i < na && j < nb;) {
            if (got[i][j] > 0 && best[i][j] == got[i][j] + best[i + 1][j + 1]) {
                const Poly *a = &A->p[la[i]], *b = &B->p[lb[j]]; int map[4]; corners(a, b, map);
                for (int v = 0; v < b->nin; v++) { s32 k[4], to[4]; v4(&b->in[v], k); v4(&a->in[map[v]], to); joint_add(k, to); }
                remember_map(lb[j], b->nin, map);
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
static int candidate(const Poly *a, const Poly *b, int pass, int has_joints, int map[4]) {
    if (pass == 2) {
        if (!same_shape(a, b, map)) return 0;
    } else if (has_joints) corners(a, b, map);
    return !has_joints || joints_agree(a, b, map) >= 0;
}
/* Once the uniqueness pass is over, taken polygons cannot participate in
 * any later search. Splice them out lazily without changing tie order. */
static inline int available(int *link, const int *next, const unsigned char *taken) {
    int j = *link;
    if (j >= 0 && taken[j]) {
        do j = next[j]; while (j >= 0 && taken[j]);
        *link = j;
    }
    return j;
}
/* Kept with the cached match, including when a pair is drawn more than once. */
static unsigned char *g_amatched;
static void match(const Rec *A, const Rec *B) {
    if (g_match_for[0] == A->serial && g_match_for[1] == B->serial && g_match_loads == A->loads) return;
    g_match_for[0] = A->serial; g_match_for[1] = B->serial; g_match_loads = A->loads;
    if (B->n > g_match_cap) {
        free(g_match); free(g_corner_map);
        g_match = malloc(sizeof(int) * (size_t)B->n);
        g_corner_map = malloc(sizeof *g_corner_map * (size_t)B->n);
        g_match_cap = g_match ? B->n : 0;
    }
    if (g_corner_map) memset(g_corner_map, 0xFF, sizeof *g_corner_map * (size_t)B->n);
    g_match_good = 0;
    if (!g_match) return;
    int H = 1; while (H < A->n * 2 || H < B->n * 2) H <<= 1;
    int na = A->n ? A->n : 1, nb = B->n ? B->n : 1;
    static int *head, *next, *bhead, *bnext, hcap, nacap, nbcap;
    static u64 *ka, *kb1, *kb2;
    static float *cx, *cy, *bx_a, *by_a, (*wac)[3];
    static unsigned char *waok;
    if (H > hcap) {
        free(head); free(bhead);
        head = malloc(sizeof(int) * (size_t)H * 3);
        bhead = malloc(sizeof(int) * (size_t)H);
        hcap = head && bhead ? H : 0;
        if (!hcap) return;
    }
    if (na > nacap) {
        int c = na + 512;
        free(next); free(ka); free(cx); free(cy); free(g_amatched); free(wac); free(waok);
        next = malloc(sizeof(int) * (size_t)c * 3);
        ka = malloc(sizeof(u64) * (size_t)c * 3);
        cx = malloc(sizeof(float) * (size_t)c); cy = malloc(sizeof(float) * (size_t)c);
        g_amatched = malloc((size_t)c);
        wac = malloc(sizeof(*wac) * (size_t)c); waok = malloc((size_t)c);
        nacap = next && ka && cx && cy && g_amatched && wac && waok ? c : 0;
        if (!nacap) return;
    }
    if (nb > nbcap) {
        int c = nb + 512;
        free(bnext); free(bx_a); free(by_a); free(kb1); free(kb2);
        bnext = malloc(sizeof(int) * (size_t)c);
        bx_a = malloc(sizeof(float) * (size_t)c); by_a = malloc(sizeof(float) * (size_t)c);
        kb1 = malloc(sizeof(u64) * (size_t)c); kb2 = malloc(sizeof(u64) * (size_t)c);
        nbcap = bnext && bx_a && by_a && kb1 && kb2 ? c : 0;
        if (!nbcap) return;
    }
    memset(g_amatched, 0, (size_t)na);
    memset(head, -1, sizeof(int) * (size_t)H * 3);
    memset(bhead, -1, sizeof(int) * (size_t)H);
    for (int i = A->n - 1; i >= 0; i--) {
        ka[i] = A->p[i].key; ka[na + i] = loose_key(&A->p[i], 1); ka[2 * na + i] = loose_key(&A->p[i], 2);
        for (int l = 0; l < 3; l++) {
            u32 h = (u32)(ka[l * na + i] ^ (ka[l * na + i] >> 32)) & (u32)(H - 1);
            next[l * na + i] = head[l * H + h]; head[l * H + h] = i;
        }
        centre(&A->p[i], &cx[i], &cy[i]);
    }
    for (int q = B->n - 1; q >= 0; q--) {
        int i = B->sub[q]; const Poly *b = &B->p[i];
        u32 h = (u32)(b->key ^ (b->key >> 32)) & (u32)(H - 1);
        bnext[q] = bhead[h]; bhead[h] = q;
        centre(b, &bx_a[i], &by_a[i]);
        kb1[i] = loose_key(b, 1); kb2[i] = loose_key(b, 2);
    }
    int matched = 0;
    for (int i = 0; i < B->n; i++) g_match[i] = -1;
    wcam_set(A, B);
    /* First the polygons there is only one of, and from them, through the corners they share, the ones with a twin (the
     * two hands, the two knees): of the two, the one whose corners are where its neighbours' are. The order they were
     * sent in, used below, loses its place whenever one of the two pictures leaves out some that the other has. */
    if (g_link_off < 0) { const char *e = getenv("PH_INTERPLINK"); g_link_off = e && !atoi(e); }
    g_naligned = 0;
    int has_joints = !g_link_off && joints_new(A->n + B->n);
    if (has_joints) matched += align(A, B, g_amatched);
    if (has_joints) {
        int more = 1;
        for (int turn = 0; turn < 10 && more; turn++) {
            more = 0;
            for (int q = 0; q < B->n; q++) {
                int i = B->sub[q]; const Poly *b = &B->p[i];
                if (!b->nin || g_match[i] >= 0) continue;
                u32 h = (u32)(b->key ^ (b->key >> 32)) & (u32)(H - 1);
                int best = -1, copies = 0, bmap[4];
                const s32 *known[4], *required = turn ? known_corners(b, known) : NULL;
                if (turn && !required) continue;
                float bx = bx_a[i], by = by_a[i];
                for (int j = head[h]; j >= 0; j = next[j]) {
                    if (ka[j] != b->key || !same_view(&A->p[j], b)) continue;
                    if (!turn && ++copies > 1) { best = -1; break; }
                    float dx = bx - cx[j], dy = by - cy[j], d = dx * dx + dy * dy;
                    if (g_amatched[j] || d > (turn ? 48.0f * 48.0f : 16.0f * 16.0f)) continue;
                    if (!turn) { best = j; continue; }
                    if (!has_corner(&A->p[j], required)) continue;
                    int map[4]; corners(&A->p[j], b, map);
                    if (!fits_corners(&A->p[j], known, map)) continue;
                    if (best >= 0) { best = -1; break; }
                    best = j;
                    memcpy(bmap, map, sizeof bmap);
                }
                if (best < 0) continue;
                if (!turn) {   /* (only one in the newer picture too, within +-400 submission slots) */
                    int twin = 0;
                    for (int w = bhead[h]; w >= 0; w = bnext[w]) {
                        if (w != q && abs(w - q) < 400 && B->p[B->sub[w]].key == b->key) { twin = 1; break; }
                    }
                    if (twin) continue;
                    corners(&A->p[best], b, bmap);
                }
                for (int v = 0; v < b->nin; v++) { s32 k[4], to[4]; v4(&b->in[v], k); v4(&A->p[best].in[bmap[v]], to); joint_add(k, to); }
                remember_map(i, b->nin, bmap);
                g_amatched[best] = 1; g_match[i] = best; matched++; more = 1;
            }
        }
    }
    /* Match remaining static 3D world geometry by unclipped world-space corners before 2D screen passes. */
    if (g_wcam_ok) {
        memset(waok, 0, (size_t)na);
        for (int j = 0; j < A->n; j++) {
            const Poly *a = &A->p[j];
            if (g_amatched[j] || !is_persp(a)) continue;
            float cx3 = 0, cy3 = 0, cz3 = 0;
            for (int v = 0; v < a->nin; v++) {
                float w[3]; to_world(g_wmA, &a->in[v], w);
                cx3 += w[0]; cy3 += w[1]; cz3 += w[2];
            }
            float invn = 1.0f / (float)a->nin;
            wac[j][0] = cx3 * invn; wac[j][1] = cy3 * invn; wac[j][2] = cz3 * invn;
            waok[j] = 1;
        }
        for (int q = 0; q < B->n; q++) {
            int i = B->sub[q]; const Poly *b = &B->p[i];
            if (g_match[i] >= 0 || aligned(b) || !is_persp(b)) continue;
            float wb[4][3], wbc[3] = {0, 0, 0};
            for (int v = 0; v < b->nin; v++) {
                to_world(g_wmB, &b->in[v], wb[v]);
                wbc[0] += wb[v][0]; wbc[1] += wb[v][1]; wbc[2] += wb[v][2];
            }
            float invn = 1.0f / (float)b->nin;
            wbc[0] *= invn; wbc[1] *= invn; wbc[2] *= invn;
            float ex = wbc[0] - g_weyeB[0], ey = wbc[1] - g_weyeB[1], ez = wbc[2] - g_weyeB[2];
            float dist = sqrtf(ex * ex + ey * ey + ez * ez);
            float tol = 0.015f + 0.0012f * dist, tol2 = tol * tol, ctol2 = tol2 * 4.0f;
            u64 want1 = kb1[i], want2 = kb2[i];
            u32 h = (u32)(want2 ^ (want2 >> 32)) & (u32)(H - 1);
            int best = -1, btier = 9, bmap[4], reuse = 0; float bsum = 1e30f;
            int *chain = next + 2 * na;
            for (int j = available(&head[2 * H + h], chain, g_amatched); j >= 0; j = available(&chain[j], chain, g_amatched)) {
                if (!waok[j] || ka[2 * na + j] != want2 || !same_view(&A->p[j], b)) continue;
                float dx = wac[j][0] - wbc[0], dy = wac[j][1] - wbc[1], dz = wac[j][2] - wbc[2];
                if (dx * dx + dy * dy + dz * dz > ctol2) continue;
                int tier = ka[j] == b->key ? 0 : ka[na + j] == want1 ? 1 : 2;
                if (tier > btier) continue;
                const Poly *a = &A->p[j]; float wa[4][3], sum = 0; int map[4];
                for (int v = 0; v < a->nin; v++) to_world(g_wmA, &a->in[v], wa[v]);
                float mx2 = corners_world(a, b, wa, wb, map, &sum);
                if (mx2 > tol2) continue;
                if (has_joints && joints_agree(a, b, map) < 0) continue;
                if (tier < btier || sum < bsum) { btier = tier; bsum = sum; best = j; reuse = mx2 < 0.0025f; memcpy(bmap, map, sizeof bmap); }
            }
            if (best >= 0) {
                /* Same world-space acceptance test as corners(). */
                if (reuse) remember_map(i, b->nin, bmap);
                if (has_joints) for (int v = 0; v < b->nin; v++) { s32 k[4], to[4]; v4(&b->in[v], k); v4(&A->p[best].in[bmap[v]], to); joint_add(k, to); }
                g_amatched[best] = 1; g_match[i] = best; matched++;
            }
        }
    }
    /* Three passes in the order the game sent the polygons */
    int cm[4];
    for (int pass = 0; pass < 3; pass++)
        for (int k = 0; k < B->n; k++) {
            int i = B->sub[k];
            const Poly *b = &B->p[i];
            if (!b->nin || g_match[i] >= 0 || aligned(b)) continue;
            float bx = bx_a[i], by = by_a[i];
            u64 want = pass == 0 ? b->key : pass == 1 ? kb1[i] : kb2[i];
            const u64 *kp = ka + (size_t)pass * na;
            int best = -1; float bd = 48.0f * 48.0f;
            if (k > 0 && g_match[B->sub[k - 1]] >= 0) {
                int ra = A->pos[g_match[B->sub[k - 1]]] + 1;
                if (ra < A->n) {
                    int j = A->sub[ra];
                    if (!g_amatched[j] && kp[j] == want && same_view(&A->p[j], b)) {
                        int ip = B->sub[k - 1], jp = g_match[ip];
                        float px = bx_a[ip], py = by_a[ip];
                        float ex = (bx - cx[j]) - (px - cx[jp]), ey = (by - cy[j]) - (py - cy[jp]);
                        if (ex * ex + ey * ey < 4.0f * 4.0f && candidate(&A->p[j], b, pass, has_joints, cm)) {
                            best = j;
                            if (has_joints) remember_map(i, b->nin, cm);
                        }
                    }
                }
            }
            if (best < 0) {
                float pdx = 1e9f, pdy = 1e9f;
                if (k > 0 && g_match[B->sub[k - 1]] >= 0) {
                    int ip = B->sub[k - 1], jp = g_match[ip];
                    pdx = bx_a[ip] - cx[jp]; pdy = by_a[ip] - cy[jp];
                }
                u32 h = (u32)(want ^ (want >> 32)) & (u32)(H - 1);
                int *chain = next + pass * na;
                for (int j = available(&head[pass * H + h], chain, g_amatched); j >= 0; j = available(&chain[j], chain, g_amatched)) {
                    if (kp[j] != want || !same_view(&A->p[j], b)) continue;
                    float ddx = bx - cx[j], ddy = by - cy[j], d = ddx * ddx + ddy * ddy;
                    if (d >= bd) continue;
                    if (d > 16.0f * 16.0f && (ddx - pdx) * (ddx - pdx) + (ddy - pdy) * (ddy - pdy) > 6.0f * 6.0f) continue;
                    if (candidate(&A->p[j], b, pass, has_joints, cm)) {
                        bd = d; best = j;
                        if (has_joints) remember_map(i, b->nin, cm);
                    }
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
            g_amatched[best] = 1;
            g_match[i] = best; matched++;
        }
    { int dbg = log_misses();
      if (dbg) fprintf(stderr, "[match] f%llu %d of %d\n", (unsigned long long)g_frames, matched, B->n); }
    g_match_good = B->n > 0 && matched * 2 >= B->n;
}

/* The picture between the shown 3D picture and the next one, t of the way (0..1). 1 and drawn
 * into output picture 2 when it could be; 0: show the front picture as it is. */
static Poly *g_mix; static const Poly **g_mixp; static int g_mixcap;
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
    int n = b->nin, bad_w = 0;
    for (int v = 0; v < n; v++) if (a->in[v].w <= 0 || b->in[v].w <= 0) bad_w = 1;
    if (g_wcam_ok && is_persp(a) && is_persp(b)) {
        float wa[4][3], wb[4][3];
        for (int v = 0; v < n; v++) { to_world(g_wmA, &a->in[v], wa[v]); to_world(g_wmB, &b->in[v], wb[v]); }
        int wmap[4];
        float mx2 = corners_world(a, b, wa, wb, wmap, NULL);
        if (mx2 < 0.0025f) { memcpy(map, wmap, sizeof wmap); return; }
        if (bad_w) {
            /* Moving polygon straddling the near clip plane: align by centroid-relative 3D shape + UVs */
            float ca[3] = {0, 0, 0}, cb[3] = {0, 0, 0};
            for (int v = 0; v < n; v++) for (int k = 0; k < 3; k++) { ca[k] += wa[v][k]; cb[k] += wb[v][k]; }
            for (int k = 0; k < 3; k++) { ca[k] /= n; cb[k] /= n; }
            float best = 1e30f; int bo = 0, bd = 1;
            for (int dir = 1; dir >= -1; dir -= 2)
                for (int o = 0; o < n; o++) {
                    float c = dir < 0 ? 1e-4f : 0.0f;
                    for (int v = 0; v < n; v++) {
                        int u = corner_index(o, dir, v, n);
                        float dx = (wa[u][0] - ca[0]) - (wb[v][0] - cb[0]);
                        float dy = (wa[u][1] - ca[1]) - (wb[v][1] - cb[1]);
                        float dz = (wa[u][2] - ca[2]) - (wb[v][2] - cb[2]);
                        c += dx * dx + dy * dy + dz * dz;
                        if (a->in[u].s != b->in[v].s || a->in[u].t != b->in[v].t) c += 10.0f;
                    }
                    if (c < best - 1e-9f) { best = c; bo = o; bd = dir; }
                }
            for (int v = 0; v < n; v++) map[v] = corner_index(bo, bd, v, n);
            return;
        }
    }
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
                int u = corner_index(o, dir, v, n);
                float dx = ax[u] - bx[v], dy = ay[u] - by[v];
                c += dx * dx + dy * dy;
                if (a->in[u].s != b->in[v].s || a->in[u].t != b->in[v].t) c += 1.0f;   /* (clip space: the screen is 2 wide) */
            }
            if (c < best - 1e-9f) { best = c; bo = o; bd = dir; }
        }
    for (int v = 0; v < n; v++) map[v] = corner_index(bo, bd, v, n);
}
typedef struct { s32 at[4][4]; u8 map[4]; u8 linked; int joint_slot[4]; } Other;   /* its corners in the other picture; 0: not known */
static Other *g_ob, *g_oa; static int g_obcap, g_oacap; static u32 g_link_for[2] = {~0u, ~0u}; static int g_link_ok;
/* the corners of a polygon the other picture hasn't got: the shared ones are known, the rest move as those do */
static int follow(const Poly *p, Other *o) {
    int known = 0, has[4] = {0}; double mv[4] = {0};
    int trans = p->translucent || ((p->attr >> 16) & 31) != 31;
    if (p->nin < 3 || (((p->attr >> 4) & 3) == 3 && !aligned(p))) return 0;
    float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
    for (int v = 0; v < p->nin; v++) {
        s32 k[4]; v4(&p->in[v], k);
        const Joint *j = joint(k, 0);
        if (!j) continue;
        has[v] = 1; known++; memcpy(o->at[v], j->to[joint_best(j)], 16);
        for (int c = 0; c < 4; c++) mv[c] += (double)o->at[v][c] - k[c];
    }
    for (int v = 0; v < p->nv; v++) { const Vtx *q = &p->v[v]; if (q->sx < x0) x0 = q->sx; if (q->sx > x1) x1 = q->sx; if (q->sy < y0) y0 = q->sy; if (q->sy > y1) y1 = q->sy; }
    if (trans && !aligned(p) && known < 2) return 0;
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
        int map[4];
        if (g_corner_map && g_corner_map[i][0] != 0xFF) {
            for (int v = 0; v < b->nin; v++) map[v] = g_corner_map[i][v];
        } else corners(&A->p[j], b, map);
        for (int v = 0; v < b->nin; v++) {
            s32 k[4]; v4(&b->in[v], k); v4(&A->p[j].in[map[v]], g_ob[i].at[v]);
            g_ob[i].map[v] = (u8)map[v];
            /* Slots stay fixed until joints_new starts the reverse pass. */
            g_ob[i].joint_slot[v] = (int)(joint_add(k, g_ob[i].at[v]) - g_joint);
        }
        g_ob[i].linked = 1;
    }
    for (int i = 0; i < B->n; i++) {
        const Poly *b = &B->p[i];
        if (!g_ob[i].linked) { g_ob[i].linked = follow(b, &g_ob[i]) ? 2 : 0; continue; }
        int wrong = 0;   /* (a corner most of its neighbours have elsewhere: it was paired with its twin; as if it had no pair) */
        for (int v = 0; v < b->nin && !wrong; v++) {
            const Joint *j = &g_joint[g_ob[i].joint_slot[v]];
            if (!j->n[1]) continue;   /* every neighbour agrees */
            int c = joint_best(j), own = 0; for (int q = 0; q < 3; q++) if (j->n[q] && !memcmp(j->to[q], g_ob[i].at[v], 16)) own = j->n[q];
            wrong = j->n[c] > own;
        }
        if (wrong) { Other o; if (follow(b, &o)) { memcpy(g_ob[i].at, o.at, sizeof o.at); g_ob[i].linked = 3; } }
    }
    /* Only unmatched old faces consult the reverse table. A hash collision
     * admits extra votes, never drops one. joint_add still checks all four
     * coordinates and receives the votes in their original order. */
    u8 needed[4096] = {0};
    int any = 0;
    for (int j = 0; j < A->n; j++) if (!g_amatched[j]) {
        const Poly *a = &A->p[j];
        for (int v = 0; v < a->nin; v++) {
            s32 k[4]; v4(&a->in[v], k);
            needed[joint_hash(k) & 4095] = 1;
        }
        any = 1;
    }
    if (any) {
        joints_new(A->n + B->n);
        for (int i = 0; i < B->n; i++) if (g_ob[i].linked == 1) {
            for (int v = 0; v < B->p[i].nin; v++) {
                const s32 *k = g_ob[i].at[v];
                if (!needed[joint_hash(k) & 4095]) continue;
                s32 to[4]; v4(&B->p[i].in[v], to); joint_add(k, to);
            }
        }
        for (int j = 0; j < A->n; j++) if (!g_amatched[j])
            g_oa[j].linked = follow(&A->p[j], &g_oa[j]) ? 2 : 0;
    }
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
/* clip_plane in gpu3d.c copies each vertex unchanged when all six
 * inequalities hold. Keep the general clipper for crossings and w <= 0. */
static int project_inside(Poly *p, const Vtx *in) {
    int n = p->nin, width = p->clip_xw ? p->clip_xw : 256;
    if (n < 3 || n > 4) return 0;
    for (int i = 0; i < n; i++) {
        const Vtx *v = &in[i];
        s32 w = v->w;
        if (w <= 0 || v->y < -w || v->y > w || v->z < -w || v->z > w ||
            llabs((s64)v->x) * 256 > (s64)w * width) return 0;
    }
    /* Same arithmetic and operation order as gpu3d_project. */
    p->nv = n; p->ymin = 1e9f; p->ymax = -1e9f;
    for (int i = 0; i < n; i++) {
        Vtx *v = &p->v[i];
        *v = in[i];
        float w = (float)v->w;
        v->sx = ((float)v->x + w) * p->vw / (2.0f * w) + p->vx0;
        v->sy = ((float)-v->y + w) * p->vh / (2.0f * w) + p->vy0;
        if (p->wbuffer) v->sz = w;
        else {
            float z = (((float)v->z * 16384.0f / w) + 16383.0f) * 512.0f;
            v->sz = z < 0 ? 0 : z > 16777215.0f ? 16777215.0f : z;
        }
        if (v->sy < p->ymin) p->ymin = v->sy;
        if (v->sy > p->ymax) p->ymax = v->sy;
    }
    return 1;
}
/* k is a power of two (clip_scale). Bias negatives to truncate toward zero. */
static inline s32 unscale(s32 x, int k, int shift) {
    return (x + (x < 0 ? k - 1 : 0)) >> shift;
}
static int project_k(Poly *p, const Vtx *in, int k) {
    int inside = project_inside(p, in);
    if (!inside && gpu3d_project(p, in, p->nin) <= 0) return 0;
    int shift = __builtin_ctz((unsigned)k);
    /* Whole shadow casters, water UVs and tile borders use the unclipped
     * corners too. They must describe the same instant as the visible face. */
    p->clipped = p->nv != p->nin;
    for (int v = 0; v < p->nin; v++) {
        Vtx *o = &p->in[v];
        *o = in[v];
        if (!inside && !p->clipped && (o->x != p->v[v].x || o->y != p->v[v].y ||
                            o->z != p->v[v].z || o->w != p->v[v].w)) p->clipped = 1;
        o->x = unscale(o->x, k, shift); o->y = unscale(o->y, k, shift); o->z = unscale(o->z, k, shift); o->w = unscale(o->w, k, shift);
    }
    if (k > 1)   /* (w back to the game's scale: the renderer's perspective, w-buffer depth and fog use it) */
        for (int v = 0; v < p->nv; v++) {
            Vtx *o = &p->v[v];
            o->x = unscale(o->x, k, shift); o->y = unscale(o->y, k, shift); o->z = unscale(o->z, k, shift);
            o->w = o->w >= k ? o->w >> shift : 1;
            if (p->wbuffer) o->sz /= (float)k;
        }
    return 1;
}
static inline s32 iround_d(double v) { return (s32)(v >= 0.0 ? v + 0.5 : v - 0.5); }
static inline s32 iround_f(float v) { return (s32)(v >= 0.0f ? v + 0.5f : v - 0.5f); }
static inline s32 between(s32 a, s32 b, double t, int k) { return iround_d(((double)a + ((double)b - a) * t) * k); }
/* A tile entering or leaving the view must scroll with the other tiles of
 * the same sheet. Only propagate a uniform translation across a shared edge. */
static int uv_step(int d, u32 tex, int axis) {
    if (!(tex & (1u << (16 + axis)))) return d;
    int period = 128 << ((tex >> (20 + 3 * axis)) & 7);
    if (tex & (1u << (18 + axis))) period *= 2;
    d %= period;
    return d > period / 2 ? d - period : d < -period / 2 ? d + period : d;
}
static void scroll_edge(Poly *m, const Rec *A, const Rec *B, int older, float t) {
    if (!m->repl || m->repl->mat != MAT_WATER || !g_link_ok) return;
    for (int i = 0; i < B->n; i++) {
        int j = g_match[i];
        const Poly *b = &B->p[i];
        if (j < 0 || b->tex != m->tex || b->pltt != m->pltt || g_ob[i].linked != 1) continue;
        const Poly *a = &A->p[j];
        int ds = 0, dt = 0, shared = 0;
        for (int v = 0; v < b->nin; v++) {
            const Vtx *va = &a->in[g_ob[i].map[v]], *vb = &b->in[v], *q = older ? va : vb;
            int x = uv_step(vb->s - va->s, m->tex, 0), y = uv_step(vb->t - va->t, m->tex, 1);
            if (v && (x != ds || y != dt)) { shared = 0; break; }
            ds = x; dt = y;
            for (int k = 0; k < m->nin; k++) {
                const Vtx *r = &m->in[k];
                if (q->x == r->x && q->y == r->y && q->w == r->w) { shared++; break; }
            }
        }
        if (shared < 2) continue;
        for (int k = 0; k < m->nin; k++) {
            m->in[k].s = iround_f(m->in[k].s + (older ? ds : 0) - ds * (1.0f - t));
            m->in[k].t = iround_f(m->in[k].t + (older ? dt : 0) - dt * (1.0f - t));
        }
        return;
    }
}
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
void pool_run_n(void (*fn)(void *, int, int), void *ctx, int bands);
typedef struct {
    const Rec *A, *B;
    u8 *keep;
    double t;
    float ft;
    int nb, kpic;
} MixJob;
static void mix_worker(void *ctx, int wi, int nw) {
    const MixJob *J = ctx;
    const Rec *A = J->A, *B = J->B;
    int i0 = J->nb * wi / nw, i1 = J->nb * (wi + 1) / nw;
    double t = J->t; float ft = J->ft; int kpic = J->kpic;
    for (int i = i0; i < i1; i++) {
        Poly *m = &g_mix[i];
        int j = g_match[i];
        if (j >= 0) {
            size_t off = offsetof(Poly, attr);
            memcpy((char *)m + off, (const char *)&B->p[i] + off, sizeof *m - off);
            m->nv = 0;
        } else *m = B->p[i];
        int keep = 1;
        if (j < 0 && g_link_ok && g_ob[i].linked) {
            scroll_edge(m, A, B, 0, ft);
            keep = put_followed(m, g_ob[i].at, 0, t, kpic);
        }
        else if (j < 0 && t < 0.5) keep = 0;
        if (j >= 0) {
            const Poly *a = &A->p[j];
            Vtx in[4];
            int map[4];
            if (g_link_ok) { for (int v = 0; v < m->nin; v++) map[v] = g_ob[i].map[v]; }
            else corners(a, m, map);
            int k = kpic;
            double dt = t;
            int span_s = 16, span_t = 16;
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
                if (va->s != vb->s || va->t != vb->t) {
                    int ds = uv_step(vb->s - va->s, m->tex, 0);
                    int dtt = uv_step(vb->t - va->t, m->tex, 1);
                    if (abs(ds) * 2 <= span_s && abs(dtt) * 2 <= span_t) {
                        in[v].s = iround_f((float)vb->s - (float)ds * (1.0f - ft));
                        in[v].t = iround_f((float)vb->t - (float)dtt * (1.0f - ft));
                    }
                }
                in[v].r = va->r == vb->r ? vb->r : iround_f((float)va->r + (float)(vb->r - va->r) * ft);
                in[v].g = va->g == vb->g ? vb->g : iround_f((float)va->g + (float)(vb->g - va->g) * ft);
                in[v].b = va->b == vb->b ? vb->b : iround_f((float)va->b + (float)(vb->b - va->b) * ft);
            }
            {
                int aa = (int)((a->attr >> 16) & 31), ab = (int)((m->attr >> 16) & 31);
                if (aa != ab && aa && ab) {
                    int al = iround_f((float)aa + (float)(ab - aa) * ft);
                    m->attr = (m->attr & ~(31u << 16)) | ((u32)al << 16);
                    int fmt = (m->tex >> 26) & 7;
                    m->translucent = (al > 0 && al < 31) || fmt == 1 || fmt == 6;
                }
            }
            keep = project_k(m, in, k);
        }
        J->keep[i] = (u8)keep;
    }
}
/* Only restore edge faces dropped by this interpolation. A visible
 * face already casts from its full corners, including its own motion. */
static void shadow_missing(Rec *src, const Poly *p) {
    if (!p->clipped || p->nin < 3 || ((p->attr >> 16) & 31) != 31 ||
        ((p->attr >> 4) & 3) == 3 || !is_persp(p)) return;
    if (src->noff == src->offcap) {
        Poly *q = realloc(src->off, sizeof(Poly) * (size_t)(src->noff + 64));
        if (!q) return;
        src->off = q; src->offcap += 64;
    }
    src->off[src->noff++] = *p;
}

static int render_pair(Rec *A, Rec *B, double t) {
    if (A->gf.S != B->gf.S || A->gf.ext != B->gf.ext) return 0;
    { static double f = -2; if (f == -2) { const char *e = getenv("PH_INTERPFORCE"); f = e ? atof(e) : -1; } if (f >= 0) t = f; }   /* (debug: every picture in between at this t) */
    if (t > 1) t = 1;
    wcam_set(A, B);
    match(A, B);
    if (!g_match_good) return 0;
    if (B->n + A->n > g_mixcap) {
        free(g_mix); free(g_mixp);
        int cap = B->n + A->n;
        g_mix = malloc(sizeof(Poly) * (size_t)cap); g_mixp = malloc(sizeof(Poly *) * (size_t)cap);
        g_mixcap = g_mix && g_mixp ? cap : 0;
        if (!g_mixcap) return 0;
    }
    static u8 *g_mix_keep; static int g_mix_keepcap;
    if (B->n > g_mix_keepcap) {
        u8 *kp = realloc(g_mix_keep, (size_t)(B->n + 256));
        if (!kp) return 0;
        g_mix_keep = kp; g_mix_keepcap = B->n + 256;
    }
    float ft = (float)t;
    Rec *src = ft < 0.5f ? A : B;
    int original_noff = src->noff;
    extern int g_sun_shadows;
    int guard = !g_game_ph && g_sun_shadows && src->cam.ok && src->cam.outdoors;
    int nm = 0;
    link_pair(A, B);
    int kpic = A->scale < B->scale ? A->scale : B->scale;
    int nb = B->n;
    {
        MixJob mj = { A, B, g_mix_keep, t, ft, nb, kpic };
        if (nb >= 128) pool_run_n(mix_worker, &mj, nb >= 512 ? 8 : 4);
        else mix_worker(&mj, 0, 1);
    }
    {
        static int tr_on = -1; static float tr_x, tr_y;
        if (tr_on < 0) { const char *e = getenv("PH_INTERPTRACE"); tr_on = e && sscanf(e, "%f,%f", &tr_x, &tr_y) == 2; }
        int dbg = log_misses();
        for (int i = 0; i < nb; i++) {
            Poly *m = &g_mix[i]; int j = g_match[i];
            if (guard && !g_mix_keep[i] && (src == B || j >= 0))
                shadow_missing(src, &src->p[src == B ? i : j]);
            if (g_mix_keep[i]) {
                if (tr_on && j >= 0) {
                    float ax, ay, bx, by, mx, my; centre(&A->p[j], &ax, &ay); centre(&B->p[i], &bx, &by); centre(m, &mx, &my);
                    if (fabsf(bx - tr_x) < 12 && fabsf(by - tr_y) < 12)
                        fprintf(stderr, "[trace] f%llu t %.3f i %d key %016llx A %.2f,%.2f B %.2f,%.2f mix %.2f,%.2f\n", (unsigned long long)g_frames, t, i, (unsigned long long)B->p[i].key, ax, ay, bx, by, mx, my);
                }
                g_mixp[nm++] = m;
            } else if (dbg && j >= 0) {
                float bx, by; centre(&B->p[i], &bx, &by); fprintf(stderr, "[gone] f%llu t %.3f at %.0f,%.0f nin %d\n", (unsigned long long)g_frames, t, bx, by, m->nin);
            }
        }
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
                if (with) scroll_edge(m, A, B, 1, ft);
                if (with && !put_followed(m, g_oa[j].at, 1, t, kpic)) {
                    if (guard && src == A) shadow_missing(src, &A->p[j]);
                    continue;
                }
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
    gf.regs = B->regs;
    {   /* the camera between too, or what is worked out in the world would tremble */
        const SceneCam *ca = &A->cam, *cb = &B->cam; SceneCam *m = &g_scene_cam[2];
        *m = *cb; m->ok = ca->ok && cb->ok;
        for (int i = 0; i < 12; i++) m->c[i] = ca->c[i] + (cb->c[i] - ca->c[i]) * ft;
        for (int i = 0; i < 16; i++) m->p[i] = ca->p[i] + (cb->p[i] - ca->p[i]) * ft;
        m->sun_reach = ca->sun_reach + (cb->sun_reach - ca->sun_reach) * ft;
        m->t = ca->t + (cb->t - ca->t) * ft;
    }
    int drawn = draw_saved(src, g_mixp, nm, &gf);
    src->noff = original_noff;
    return drawn ? 1 : 0;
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
    GlFrame gf = Rr->gf; gf.slot = 2; gf.readback = 0; gf.regs = Rr->regs;
    g_scene_cam[2] = Rr->cam;
    return draw_saved(Rr, ord, Rr->n, &gf) ? 1 : 0;
}
int interp3d_show(double frac) {
    { int clips_paused(void); if (clips_paused()) return interp3d_redraw() ? 2 : 1; }
    Rec *Z = &g_z, *A = &g_rec[g_hd_front & 1], *B = &g_rec[g_hd_back & 1];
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
