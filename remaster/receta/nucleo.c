/* nucleo.c: las dos cuentas lentas de escenario.py (toma y a_lo_largo), iguales y mucho mas rapidas. crear.py lo compila en cada PC. */
#include <stdint.h>
#include <math.h>
#ifdef _WIN32
#define SALE __declspec(dllexport)
#else
#define SALE
#endif
static inline __attribute__((always_inline)) void punto(const float *a, int h, int w, int c, float y, float x, float *o) {   /* muestreo bilineal */
    float my = h - 1.001f, mx = w - 1.001f; y = y < 0 ? 0 : y > my ? my : y; x = x < 0 ? 0 : x > mx ? mx : x;
    int j = (int)y, i = (int)x; float fy = y - j, fx = x - i; const float *p = a + ((int64_t)j * w + i) * c, *q = p + (int64_t)w * c;
    float A = (1 - fx) * (1 - fy), B = fx * (1 - fy), C = (1 - fx) * fy, D = fx * fy;
    for (int z = 0; z < c; z++) o[z] = p[z] * A + p[z + c] * B + q[z] * C + q[z + c] * D;
}
SALE void toma(const float *a, int h, int w, int c, const float *Y, const float *X, int n, float *o) { for (int k = 0; k < n; k++, o += c) punto(a, h, w, c, Y[k], X[k], o); }
/* j: la imagen con tx y ty detras (c + 2 canales); coh: cuanto se sigue el trazo en cada punto; v: los pesos de los n pasos */
static inline __attribute__((always_inline)) void sigue(const float *j, int h, int w, int c, const float *coh, float d, int n, const float *v, float peso, float *o) {
    int cc = c + 2; float t[8], s[8];
    for (int64_t k = 0; k < (int64_t)h * w; k++) {
        const float *p = j + k * cc; float q = coh[k];
        if (q == 0) { for (int z = 0; z < c; z++) o[k * c + z] = p[z]; continue; }   /* sin trazo: la media de un punto consigo mismo */
        for (int z = 0; z < c; z++) s[z] = p[z];
        for (int l = 1; l >= -1; l -= 2) {
            float y = (float)(k / w), x = (float)(k % w), dx = p[c] * l, dy = p[c + 1] * l;
            for (int i = 0; i < n; i++) {
                x += dx * q * d; y += dy * q * d; punto(j, h, w, cc, y, x, t);
                for (int z = 0; z < c; z++) s[z] += t[z] * v[i];
                float r = sqrtf(t[c] * t[c] + t[c + 1] * t[c + 1]) + 1e-6f; if (t[c] * dx + t[c + 1] * dy < 0) r = -r;
                dx = t[c] / r; dy = t[c + 1] / r;
            }
        }
        for (int z = 0; z < c; z++) o[k * c + z] = s[z] / peso;
    }
}
SALE void largo(const float *j, int h, int w, int c, const float *coh, float d, int n, const float *v, float peso, float *o) {
    if (c == 4) sigue(j, h, w, 4, coh, d, n, v, peso, o); else if (c == 1) sigue(j, h, w, 1, coh, d, n, v, peso, o); else sigue(j, h, w, c, coh, d, n, v, peso, o);
}
