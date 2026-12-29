/* The port's own words on the screen are written in English in the code. With the game in another language they are
 * looked up here, where they are drawn (single.c): runtime/data/es.inc holds the Spanish ones, one pair a line. A '#'
 * in a pair stands for a number ("State # saved"; "#2" in the translation, for the second one). "Something: the rest"
 * is looked up in two parts when the whole isn't there. What isn't found stays as it is: names, versions, key caps. */
#include "rt.h"
#include "tr.h"
#include <string.h>

typedef struct { const char *en, *to; } Pair;
static const Pair k_es[] = {
#include "../data/es.inc"
    {NULL, NULL}
};
#define SLOTS 2048   /* (a power of two, well over the pairs) */
static const Pair *g_slot[SLOTS];
static u32 hash(const char *s) { u32 h = 2166136261u; while (*s) h = (h ^ (u8)*s++) * 16777619u; return h ^ h >> 15; }
static const char *find(const char *s) {
    for (u32 k = hash(s) & (SLOTS - 1); g_slot[k]; k = (k + 1) & (SLOTS - 1)) if (!strcmp(g_slot[k]->en, s)) return g_slot[k]->to;
    return NULL;
}
static int ready(void) {
    static int on = -1;
    if (on < 0) {
        int settings_language(void);
        on = settings_language() == 5;
        if (on) for (const Pair *p = k_es; p->en; p++) {
            u32 k = hash(p->en) & (SLOTS - 1); while (g_slot[k]) k = (k + 1) & (SLOTS - 1);
            g_slot[k] = p;
        }
    }
    return on;
}
const char *tr(const char *s) {
    if (!s || !*s || !ready()) return s;
    const char *t = find(s);
    if (t) return t;
    /* the same with its numbers as '#' */
    char key[256]; const char *num[4]; int len[4], n = 0, ok = 1; size_t k = 0;
    for (const char *p = s; *p; ) {
        if (k + 2 > sizeof key) { ok = 0; break; }
        if (*p >= '0' && *p <= '9') {
            if (n == 4) { ok = 0; break; }
            num[n] = p; while (*p >= '0' && *p <= '9') p++;
            len[n] = (int)(p - num[n]); n++; key[k++] = '#';
        } else key[k++] = *p++;
    }
    key[k] = 0;
    static char out[8][320]; static int at;
    if (!ok || !n || !(t = find(key))) {
        const char *c = strstr(s, ": "); char head[96];
        if (!c || (size_t)(c - s) + 2 > sizeof head) return s;
        memcpy(head, s, (size_t)(c - s) + 1); head[c - s + 1] = 0;
        const char *h = tr(head), *r = tr(c + 2);
        if (h == head && r == c + 2) return s;
        char both[320]; snprintf(both, sizeof both, "%s %s", h, r);
        char *o = out[at = (at + 1) & 7]; memcpy(o, both, sizeof both); return o;
    }
    char *o = out[at = (at + 1) & 7]; size_t w = 0; int q = 0;
    for (; *t && w + 1 < sizeof out[0]; t++) {
        if (*t != '#' || q >= n) { o[w++] = *t; continue; }
        int m = q++; if (t[1] >= '1' && t[1] <= '4' && t[1] - '1' < n) m = *++t - '1';
        for (int i = 0; i < len[m] && w + 1 < sizeof out[0]; i++) o[w++] = num[m][i];
    }
    o[w] = 0;
    return o;
}
