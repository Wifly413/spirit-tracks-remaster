/* nucleo.c: las cuentas lentas de escenario.py, iguales y mucho mas rapidas. crear.py lo compila en cada PC, para su procesador.
   Los tipos de 4 numeros a la vez son de gcc: donde el procesador no los tiene, los parte el compilador. */
#include <stdint.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define SALE __declspec(dllexport)
#else
#define SALE
#endif
#define DENTRO static inline __attribute__((always_inline))
typedef float F4 __attribute__((vector_size(16))); typedef float F8 __attribute__((vector_size(32))); typedef double D4 __attribute__((vector_size(32)));
#define LEE(T, p) ({ T v_; memcpy(&v_, (p), sizeof v_); v_; })
DENTRO void punto(const float *a, int h, int w, int c, float y, float x, float *o) {   /* muestreo bilineal */
    float my = h - 1.001f, mx = w - 1.001f; y = y < 0 ? 0 : y > my ? my : y; x = x < 0 ? 0 : x > mx ? mx : x;
    int j = (int)y, i = (int)x; float fy = y - j, fx = x - i; const float *p = a + ((int64_t)j * w + i) * c, *q = p + (int64_t)w * c;
    float A = (1 - fx) * (1 - fy), B = fx * (1 - fy), C = (1 - fx) * fy, D = fx * fy;
    for (int z = 0; z < c; z++) o[z] = p[z] * A + p[z + c] * B + q[z] * C + q[z + c] * D;
}
SALE void toma(const float *a, int h, int w, int c, const float *Y, const float *X, int n, float *o) { for (int k = 0; k < n; k++, o += c) punto(a, h, w, c, Y[k], X[k], o); }

/* a: la imagen; tx, ty: hacia donde va el trazo; coh: cuanto se sigue en cada punto; v: los pesos de los n pasos. De ocho en ocho puntos: cada paso espera al anterior */
#define OCHO for (int e = 0; e < 8; e++)
#define SIGUE(NOMBRE, V, CC, C) \
static void NOMBRE(const float *j, int h, int w, const float *coh, float d, int n, const float *v, float peso, float *o) { \
    const float my = h - 1.001f, mx = w - 1.001f; const int64_t m = (int64_t)h * w; \
    for (int64_t k = 0; k < m; k += 8) { \
        int64_t K[8]; float q[8]; V s[8]; int hay = 0; OCHO { K[e] = k + e < m ? k + e : m - 1; q[e] = coh[K[e]]; s[e] = LEE(V, j + K[e] * CC); hay |= q[e] != 0; } \
        for (int l = 1; hay && l >= -1; l -= 2) { \
            float y[8], x[8], dx[8], dy[8], fy[8], fx[8], tx[8], ty[8]; int J[8], I[8]; OCHO { y[e] = (float)(K[e] / w); x[e] = (float)(K[e] % w); dx[e] = j[K[e] * CC + C] * l; dy[e] = j[K[e] * CC + C + 1] * l; } \
            for (int i = 0; i < n; i++) { \
                OCHO { x[e] += dx[e] * q[e] * d; y[e] += dy[e] * q[e] * d; } \
                OCHO { float a = y[e] < 0 ? 0 : y[e], b = x[e] < 0 ? 0 : x[e]; a = a > my ? my : a; b = b > mx ? mx : b; J[e] = (int)a; I[e] = (int)b; fy[e] = a - J[e]; fx[e] = b - I[e]; } \
                OCHO { \
                    const float *a = j + ((int64_t)J[e] * w + I[e]) * CC, *b = a + (int64_t)w * CC; float A = fx[e], B = fy[e]; \
                    V t = LEE(V, a) * ((1 - A) * (1 - B)) + LEE(V, a + CC) * (A * (1 - B)) + LEE(V, b) * ((1 - A) * B) + LEE(V, b + CC) * (A * B); s[e] += t * v[i]; tx[e] = t[C]; ty[e] = t[C + 1]; \
                } \
                OCHO { float r = sqrtf(tx[e] * tx[e] + ty[e] * ty[e]) + 1e-6f; r = tx[e] * dx[e] + ty[e] * dy[e] < 0 ? -r : r; dx[e] = tx[e] / r; dy[e] = ty[e] / r; } \
            } \
        } \
        OCHO for (int z = 0; z < C; z++) o[K[e] * C + z] = q[e] == 0 ? j[K[e] * CC + z] : s[e][z] / peso;   /* sin trazo: el punto tal cual */ \
    } \
}
SIGUE(sigue4, F8, 8, 4) SIGUE(sigue1, F4, 4, 1)
SALE int largo(const float *a, const float *tx, const float *ty, int h, int w, int c, const float *coh, float d, int n, const float *v, float peso, float *o) {
    int cc = c == 4 ? 8 : 4; int64_t m = (int64_t)h * w; float *j; if ((c != 4 && c != 1) || !(j = malloc(m * cc * sizeof *j))) return 0;
    for (int64_t k = 0; k < m; k++) { float *q = j + k * cc; for (int z = 0; z < cc; z++) q[z] = z < c ? a[k * c + z] : z == c ? tx[k] : z == c + 1 ? ty[k] : 0; }
    (c == 4 ? sigue4 : sigue1)(j, h, w, coh, d, n, v, peso, o); free(j); return 1;
}

/* n sumas de un filtro simetrico (signo 1) o antisimetrico (-1): f, los pesos de 0 a r; P y Q, las lineas a cada lado; el orden, el de scipy */
DENTRO void filtra(const float **P, const float **Q, const double *f, int r, int n, float *o) {
    int x = 0;
    for (; x + 16 <= n; x += 16) {
        #define L(p, i) __builtin_convertvector(LEE(F4, (p) + x + (i) * 4), D4)
        D4 a = L(P[0], 0) * f[0], b = L(P[0], 1) * f[0], c = L(P[0], 2) * f[0], d = L(P[0], 3) * f[0];
        for (int k = r; k; k--) { const float *p = P[k], *q = Q[k]; double g = f[k]; a += (L(p, 0) + L(q, 0)) * g; b += (L(p, 1) + L(q, 1)) * g; c += (L(p, 2) + L(q, 2)) * g; d += (L(p, 3) + L(q, 3)) * g; }
        #undef L
        #define G(i, v) { F4 t_ = __builtin_convertvector(v, F4); memcpy(o + x + (i) * 4, &t_, 16); }
        G(0, a) G(1, b) G(2, c) G(3, d)
        #undef G
    }
    for (; x < n; x++) { double s = P[0][x] * f[0]; for (int k = r; k; k--) s += ((double)P[k][x] + Q[k][x]) * f[k]; o[x] = (float)s; }
}
/* gauss: nd.gaussian_filter(a, (s, s, 0), mode='nearest'): primero a lo alto y luego a lo ancho */
SALE int gauss(const float *a, int h, int w, int c, const double *f, int r, float *o) {
    int64_t W = (int64_t)w * c; float *t = malloc((W + 2 * (int64_t)r * c) * sizeof *t); const float **P = malloc((2 * r + 2) * sizeof *P), **Q = P + r + 1; if (!t || !P) { free(t); free(P); return 0; }
    float *m = malloc(h * W * sizeof *m); if (!m) { free(t); free(P); return 0; }
    for (int y = 0; y < h; y++) {
        for (int k = 0; k <= r; k++) { P[k] = a + (y - k < 0 ? 0 : y - k) * W; Q[k] = a + (y + k >= h ? h - 1 : y + k) * W; }
        filtra(P, Q, f, r, (int)W, m + y * W);
    }
    for (int k = 0; k <= r; k++) { P[k] = t + (int64_t)(r - k) * c; Q[k] = t + (int64_t)(r + k) * c; }
    for (int y = 0; y < h; y++) {
        const float *l = m + y * W; memcpy(t + (int64_t)r * c, l, W * sizeof *t);
        for (int k = 0; k < r; k++) for (int z = 0; z < c; z++) { t[k * c + z] = l[z]; t[(int64_t)(r + w + k) * c + z] = l[W - c + z]; }
        filtra(P, Q, f, r, (int)W, o + y * W);
    }
    free(m); free(t); free(P); return 1;
}
/* tensor: los Sobel de todos los canales, sumados en xx, yy, xy */
SALE void tensor(const float *a, int h, int w, int c, float *xx, float *yy, float *xy) {
    int64_t W = (int64_t)w * c;
    for (int y = 0; y < h; y++) {
        const float *u = a + (y ? y - 1 : 0) * W, *m = a + y * W, *d = a + (y + 1 < h ? y + 1 : y) * W; float *X = xx + (int64_t)y * w, *Y = yy + (int64_t)y * w, *Z = xy + (int64_t)y * w;
        for (int x = 0; x < w; x++) {
            int64_t p = (int64_t)(x ? x - 1 : 0) * c, i = (int64_t)x * c, q = (int64_t)(x + 1 < w ? x + 1 : x) * c; float A = 0, B = 0, C = 0;
            for (int z = 0; z < c; z++) {
                float gx = (u[q + z] - u[p + z]) + 2 * (m[q + z] - m[p + z]) + (d[q + z] - d[p + z]), gy = (d[p + z] - u[p + z]) + 2 * (d[i + z] - u[i + z]) + (d[q + z] - u[q + z]);
                A += gx * gx; B += gy * gy; C += gx * gy;
            }
            X[x] = A; Y[x] = B; Z[x] = C;
        }
    }
}
/* rumbo: la direccion del trazo (tangente unitaria) y cuanto trazo hay, de esas tres sumas ya alisadas; se escriben encima */
SALE void rumbo(float *xx, float *yy, float *xy, int64_t n) {
    for (int64_t k = 0; k < n; k++) {
        double A = xx[k], B = yy[k], S = 2. * xy[k], C = A - B, d = sqrt(C * C + S * S), c = d > 0 ? C / d : 1, s = d > 0 ? S / d : 0;   /* el angulo doble; aqui, su mitad */
        double g = sqrt((1 + fabs(c)) * .5), p = fabs(s) / (2 * g), co = c >= 0 ? g : p, se = c >= 0 ? p : g; se = s < 0 ? -se : se;
        xx[k] = (float)-se; yy[k] = (float)co; xy[k] = (float)((d + 1e-6) / (A + B + 60));
    }
}
DENTRO float escalon(float a, float b, float v) { float t = (v - a) / (b - a); t = t < 0 ? 0 : t > 1 ? 1 : t; return t * t * (3 - 2 * t); }
/* traves: escenario.a_traves; l, la luz de la imagen ya alisada */
SALE void traves(const float *a, const float *l, int h, int w, int c, const float *tx, const float *ty, float s, float paso, float umbral, float *o) {
    int64_t k = 0;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++, k++) {
        float nx = -ty[k], ny = tx[k], p, q, p2, q2;
        punto(l, h, w, 1, y + ny * (2 * s), x + nx * (2 * s), &p2); punto(l, h, w, 1, y + ny * (-2 * s), x + nx * (-2 * s), &q2);
        float z = p2 + q2 - 2 * l[k], f = escalon(umbral, umbral * 3, fabsf(p2 - q2)) * escalon(.2f, 1.2f, fabsf(z)), lado = 0;
        if (f > 0) { punto(l, h, w, 1, y + ny * paso, x + nx * paso, &p); punto(l, h, w, 1, y - ny * paso, x - nx * paso, &q); lado = ((z < 0) == (p > q) ? 1.f : -1.f) * f * paso; }
        if (c == 4) punto(a, h, w, 4, y + ny * lado, x + nx * lado, o); else punto(a, h, w, c, y + ny * lado, x + nx * lado, o);
        o += c;
    }
}
/* amplia: aumento k con los coeficientes q de la curva (spline de orden 3, con 12 puntos de margen a cada lado) */
SALE int amplia(const double *q, int h, int w, int c, int k, float *o) {
    int64_t W = (int64_t)(w + 24) * c; double *t = malloc(W * sizeof *t), *p = malloc(k * 4 * sizeof *p); int *i0 = malloc(k * sizeof *i0); if (!t || !p || !i0) { free(t); free(p); free(i0); return 0; }
    for (int i = 0; i < k; i++) {                                        /* los cuatro pesos de cada fase, los mismos en todos los puntos */
        double x = (i + .5) / k - .5, f = floor(x), u = x - f, v = 1 - u; i0[i] = (int)f + 11; double *g = p + i * 4;
        g[0] = v * v * v / 6; g[1] = (u * u * (u - 2) * 3 + 4) / 6; g[2] = (v * v * (v - 2) * 3 + 4) / 6; g[3] = 1 - g[0] - g[1] - g[2];
    }
    for (int y = 0; y < h; y++) for (int i = 0; i < k; i++) {
        const double *g = p + i * 4, *A = q + (y + i0[i]) * W, *B = A + W, *C = B + W, *D = C + W; for (int64_t x = 0; x < W; x++) t[x] = A[x] * g[0] + B[x] * g[1] + C[x] * g[2] + D[x] * g[3];
        for (int x = 0; x < w; x++) for (int e = 0; e < k; e++) {
            const double *b = t + (int64_t)(x + i0[e]) * c, *f = p + e * 4;
            for (int z = 0; z < c; z++) *o++ = (float)(b[z] * f[0] + b[z + c] * f[1] + b[z + 2 * c] * f[2] + b[z + 3 * c] * f[3]);
        }
    }
    free(t); free(p); free(i0); return 1;
}
