"""retoques.py <base 4x> <tex> <repite.json> <datos> <carpeta con las de detalle.py>: lo que se corrige despues, textura a textura.

juntas.json     parejas [pared de arriba, pared de abajo] de la Torre: las lineas siguen de una pieza a otra
recuadros.json  {huella: [x0, y0, x1, y1, difuminado]} en puntos de la DS: ese recuadro se calca de la DS, porque la 4x borro un rasgo
rectas.json     dibujos de lineas rectas: los puntos de la DS, sin redondear
esferas.json    un degradado limpio en vez de los escalones que inventaba la 4x
redondas.json   bolas: los interruptores; aros {huella: [x, y]}: el centro de lo que tiene que acabar en un circulo; lisos {huella: s}: bordes que seguian los escalones de la DS; arena: los pozos y sus lados que se tocan
dibujos.json    ojos e interruptores {huella: [suavidad (una, o una por figura), contorno, parte, ...]} en puntos de la DS: cada figura es [cx, cy, rx, ry], una curva por [x, y] ([x, y, 1] es una esquina) o {y: [figuras juntas], c: color, si es de uno solo}
flecos.json     {huella: [izquierda, arriba, derecha, abajo]}: los flecos de una alfombra, y cuantos puntos de la DS ocupan en cada lado (0: no hay)
torre.json      {huella: [lados]} (0 izquierda, 1 abajo, 2 derecha, 3 arriba): la roca de la Torre llega al borde sin la raya del agrandado"""
import json, os, sys
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw, ImageFilter


def lee(p): return np.asarray(Image.open(p).convert('RGBA')).astype(np.float64)
def guarda(p, a): Image.fromarray(np.clip(a + .5, 0, 255).astype(np.uint8)).save(p)


def casa(a, b):
    """a y b: filas desde el borde comun hacia dentro. Se alinean sus dibujos (hasta 9 puntos a cada lado) y se vuelve poco a poco al propio."""
    x = np.arange(512); saltos = np.arange(-9, 10); toma = lambda fila, pos: np.stack([np.interp(pos, x, c) for c in fila.T], -1)
    coste = lambda d: np.convolve(abs(toma(a[7], x + d) - toma(b[7], x - d)).mean(1), np.ones(13) / 13, 'same') + .35 * abs(d)
    C = np.stack([coste(d) for d in saltos], 1); pena = 3 * np.abs(saltos[:, None] - saltos) ** 2; pasos = []
    for j in range(1, 512): e = C[j - 1, :, None] + pena; pasos.append(e.argmin(0)); C[j] += e.min(0)
    k = C[-1].argmin(); ds = [saltos[k]]
    for p in reversed(pasos): k = p[k]; ds.append(saltos[k])
    d = np.convolve(ds[::-1], np.ones(9) / 9, 'same'); medio = (toma(a[7], x + d) + toma(b[7], x - d)) / 2
    for f, s in ((a, 1), (b, -1)):
        for i in range(23):
            w = (1 + np.cos(np.pi * max(0, (i - 2) / 21))) / 2; q = toma(f[max(i, 6)], x + s * d * w); f[i] = medio + (q - medio) * min(1, max(0, (i - 2) / 10))


def juntas(orig, sal, L):
    for par in L:
        o = [lee(sal / f'{h}.png') for h in par]; z = [v.copy() for v in o]; ds = [lee(orig / f'{h}.png') for h in par]
        casa(z[0][::-1, :, :3], z[1][:, :, :3])                          # donde la DS tampoco casa, se deja como estaba
        e = np.convolve(np.repeat(abs(ds[0][-1, :, :3] - ds[1][0, :, :3]).mean(1), 16), np.ones(25) / 25, 'same'); w = np.clip((30 - e) / 14, 0, 1)[None, :, None]
        for h, a, b in zip(par, o, z): Image.fromarray((a + (b - a) * w).round().astype(np.uint8)).save(sal / f'{h}.png')


def gauss(a, s):
    r = int(3 * s) + 1; k = np.exp(-.5 * (np.arange(-r, r + 1) / s) ** 2); k /= k.sum()
    for eje in (0, 1): p = [(0, 0), (0, 0)]; p[eje] = (r, r); a = np.apply_along_axis(np.convolve, eje, np.pad(a, p, mode='edge'), k, 'valid')
    return a


def recta(orig, sal, h):
    W = Image.open(sal / f'{h}.png').size; o = Image.open(orig / f'{h}.png').convert('RGBA'); o.resize(W, Image.NEAREST).filter(ImageFilter.GaussianBlur(W[0] / o.width * .10)).save(sal / f'{h}.png')


def esfera(orig, sal, h):
    a = lee(sal / f'{h}.png'); o = lee(orig / f'{h}.png'); n = o.shape[0]; W = a.shape[0]; hay = (o[..., 3:] > 127).astype(float); m = W * 2 // n
    def sube(z): return np.stack([gauss(np.asarray(Image.fromarray(np.pad(z[..., i], 2, mode='edge').astype(np.float32)).resize((W * (n + 4) // n,) * 2, Image.BICUBIC)), W / n * .9) for i in range(z.shape[2])], -1)[m:m + W, m:m + W]
    guarda(sal / f'{h}.png', np.dstack([sube(o[..., :3] * hay) / np.maximum(sube(hay), .05), a[..., 3]]))


def orilla_torre(sal, h, lados):
    a = lee(sal / f'{h}.png'); vista = lambda i: (a.transpose(1, 0, 2), a[::-1], a.transpose(1, 0, 2)[::-1], a)[i]
    for i in lados: e = vista(i); e[:3, :, :3] = e[3:4, :, :3]
    Image.fromarray(a.astype(np.uint8)).save(sal / f'{h}.png')


def haz(base, sal, h):
    """el haz de luz de las salidas: sin los escalones de la DS"""
    a = lee(base / f'{h}.png'); al = a[..., 3] / 255; k = np.exp(-np.arange(-21, 22) ** 2 / 98); k /= k.sum()
    def G(z):
        z = np.pad(z, 21, mode='edge')
        for eje in (0, 1): z = np.apply_along_axis(np.convolve, eje, z, k, 'valid')
        return z
    B = G(al); c = np.stack([G(a[..., i] * al) / np.maximum(B, 1e-3) for i in range(3)], -1); Image.fromarray(np.dstack([np.clip(c, 0, 255), np.clip((B - .012) / .97, 0, 1) * 255]).round().astype(np.uint8)).save(sal / f'{h}.png')


def velo(orig, sal, h, s=1.5, K=16):
    """el velo claro del mar de la aldea: manchas suaves con los tonos de la DS, que se repiten sin costura. Las lineas nitidas las pone la red que va encima"""
    a = lee(orig / f'{h}.png')[..., :3]; n = len(a); k = np.fft.fftfreq(n) * n; i = np.r_[0:n // 2, -n // 2:0]; G = np.zeros((n * K, n * K, 3), complex)
    filtro = np.exp(-2 * (np.pi * s / n) ** 2 * (k[:, None] ** 2 + k[None] ** 2) - 1j * np.pi * (K - 1) / K * (k[:, None] + k[None]) / n)   # suaviza y deja cada punto de la DS en su sitio
    G[np.ix_(i, i)] = np.fft.fft2(a, axes=(0, 1)) * filtro[..., None]; guarda(sal / f'{h}.png', np.fft.ifft2(G, axes=(0, 1)).real * K * K)


def lados_de(z, k, signo):
    """el tono mas claro (1) o mas oscuro (-1) alrededor de cada punto, a punto y medio de la DS"""
    from scipy import ndimage as nd
    r = int(k * 1.6); q = nd.zoom(z, .25, order=1); q = (nd.maximum_filter if signo > 0 else nd.minimum_filter)(q, footprint=np.hypot(*np.mgrid[-r // 4:r // 4 + 1, -r // 4:r // 4 + 1]) <= r / 4)
    return nd.zoom(q, (z.shape[0] / q.shape[0], z.shape[1] / q.shape[1]), order=1)


def arena(orig, sal, L, W=512):
    """los pozos de arena: las ondas de la 4x se cortaban de una pieza a otra. Los tonos de la DS sin escalones, el mismo corte de la orilla en los lados que se tocan y el grano de la arena lisa"""
    n = 32; k = W // n; m = 4; g = lee(sal / f"{L['lisa']}.png")[..., :3]; g = g - np.dstack([gauss(g[..., i], k * .8) for i in range(3)])
    corte = lee(orig / f"{L['orilla']}.png")[..., :3].mean(0); w = np.clip(1 - np.arange(n) / 5, 0, 1)[:, None, None]
    for h, lados in L['piezas'].items():
        o = lee(orig / f'{h}.png')[..., :3]                              # lados: arriba y abajo, el corte de izquierda a derecha; derecha, de abajo arriba
        if 'arriba' in lados: o = o * (1 - w) + corte[None] * w
        if 'abajo' in lados: o = o * (1 - w[::-1]) + corte[None] * w[::-1]
        if 'derecha' in lados: v = w[::-1].transpose(1, 0, 2); o = o * (1 - v) + corte[::-1, None] * v
        p = np.pad(o, ((m, m), (m, m), (0, 0)), mode='edge').repeat(k, 0).repeat(k, 1); a = np.dstack([gauss(p[..., i], k * .95) for i in range(3)])
        z = a.mean(2); lo, hi = [gauss(q, k * .7) for q in (lados_de(z, k, -1), lados_de(z, k, 1))]; t = np.clip((z - lo) / (hi - lo + 5), 0, 1)   # cada onda, una pincelada: tono llano y borde definido
        for _ in range(2): t = t + (t * t * (3 - 2 * t) - t) * .9
        a = (a + (lo + (hi - lo) * t - z)[..., None])[m * k:-m * k, m * k:-m * k]; guarda(sal / f'{h}.png', np.dstack([a + g, np.full((W, W), 255.)]))


def jarron(orig, sal, h, W=512, S=3):
    """el jarron es un dibujo plano y la 4x le invento una boca con picos: el mismo dibujo (panza, borde, boca y cenefa) con el contorno limpio; dentro de cada parte, los tonos de la DS en su sitio"""
    N = W * S; y, x = (np.mgrid[:N, :N] + .5) * 32 / N; o = lee(orig / f'{h}.png'); hay = o[..., 3] > 127
    oval = lambda cx, cy, rx, ry: (((x - cx) / rx) ** 2 + ((y - cy) / ry) ** 2 < 1).astype(np.float32)
    def linea(P):                                                        # una curva por esos puntos, con las esquinas apenas redondeadas
        P = np.array(P, float); g = np.interp(np.arange(-2, 34, .05), P[:, 0], P[:, 1]); k = np.exp(-.5 * (np.arange(-40, 41) * .05 / .55) ** 2); return np.interp(x[0], np.arange(-2, 34, .05), np.convolve(np.pad(g, 40, mode='edge'), k / k.sum(), 'valid'))
    arriba = linea([(-2, 13), (1.2, 13.8), (3.6, 20.4), (6.2, 19.6), (11, 14.9), (18.8, 21.1), (22.6, 18.8), (28.3, 13.8), (34, 14.6)])
    abajo = linea([(-2, 21.4), (4.6, 25.6), (8, 22.7), (13.6, 22.7), (18.8, 25.8), (22.8, 25), (26, 21), (29, 20.4), (34, 23.4)])
    panza = oval(16, 18.7, 16.2, 14.4); borde = oval(16, 5.1, 13.1, 5.3); boca = oval(16, 4.35, 7.9, 2.75); fondo = oval(16, 6.5, 6.9, 2.8); cenefa = ((y > arriba) & (y < abajo)).astype(np.float32)
    partes = [panza * (1 - borde) * (1 - cenefa), panza * (1 - borde) * cenefa, borde * (1 - boca), boca * (1 - fondo), boca * fondo]
    guarda(sal / f'{h}.png', pinta(o, hay, partes, np.maximum(panza, borde), W, .62))


def pinta(o, hay, partes, forma, W, s, fijo=None):
    """cada parte (mascaras de lado N, multiplo de W) con los puntos de la DS que caen dentro de ella, en manchas suaves de s puntos (una s, o una por parte). fijo {parte: color}: las de un solo color"""
    N = len(forma); n = len(o); rgb = 0; suma = 0; chico = lambda m, n: m.reshape(n, N // n, n, N // n).mean((1, 3))
    K = [np.exp(-.5 * (((np.arange(W) + .5) * n / W)[:, None] - np.arange(n) - .5) ** 2 / v ** 2) for v in (s if isinstance(s, list) else [s] * len(partes))]; sube = lambda z, k=K[0]: np.einsum('ai,bj,ij...->ab...', k, k, z, optimize=True)
    for i, (m, k) in enumerate(zip(partes, K)):
        p = (chico(m, n) ** 3 * hay + 1e-7 * hay)[..., None]; w = chico(m, W)[..., None]; rgb = rgb + w * (fijo[i] if fijo and i in fijo else sube(o[..., :3] * p, k) / np.maximum(sube(p, k), 1e-12)); suma = suma + w
    fuera = sube(o[..., :3] * hay[..., None]) / np.maximum(sube(hay[..., None].astype(float)), 1e-12)
    return np.dstack([np.where(suma > .02, rgb / np.maximum(suma, .02), fuera), chico(forma, W) * 255])


def figura(P, N, n=32):
    """la figura, rellena, en una mascara de lado N"""
    if isinstance(P, dict): return np.max([figura(p, N, n) for p in P['y']], 0)
    if not isinstance(P[0], list): y, x = (np.mgrid[:N, :N] + .5) * n / N; return (((x - P[0]) / P[2]) ** 2 + ((y - P[1]) / P[3]) ** 2 < 1).astype(np.float32)
    q = np.array([p[:2] for p in P], float); pico = [len(p) > 2 for p in P]; m = len(q); t = np.linspace(0, 1, 24, endpoint=False)[:, None]; L = []
    for i in range(m):                                                   # Catmull-Rom; en las esquinas la curva empieza y acaba sin mirar al otro lado
        a, b, c, d = q[i - 1], q[i], q[(i + 1) % m], q[(i + 2) % m]; u = (c - b if pico[i] else (c - a) / 2); v = (c - b if pico[(i + 1) % m] else (d - b) / 2)
        L.append((2 * t ** 3 - 3 * t ** 2 + 1) * b + (t ** 3 - 2 * t ** 2 + t) * u + (3 * t ** 2 - 2 * t ** 3) * c + (t ** 3 - t ** 2) * v)
    im = Image.new('L', (N, N)); ImageDraw.Draw(im).polygon([tuple(p) for p in np.concatenate(L) * N / n - .5], fill=1); return np.asarray(im).astype(np.float32)


def dibujo(orig, sal, h, s, forma, *partes, W=512, S=3):
    """el dibujo de la DS con cada zona en su sitio y el borde limpio: cada parte tapa a las anteriores. Con caja, solo ese trozo de la textura"""
    o = lee(orig / f'{h}.png'); caja = None
    if isinstance(s, dict):
        s, caja = s['s'], s['caja']; a = lee(sal / f'{h}.png'); z = a.shape[0] // o.shape[0]; x0, y0, x1, y1 = caja; o = o[y0:y1, x0:x1]; m = max(o.shape[:2]); o = np.pad(o, ((0, m - o.shape[0]), (0, m - o.shape[1]), (0, 0))); W = m * z
    n = len(o); F = figura(forma, W * S, n); M = [F]
    for P in partes: m = figura(P, W * S, n) * F; M = [k * (1 - m) for k in M] + [m]
    r = pinta(o, o[..., 3] > 127, M, F, W, s, {i: np.array(P['c'], float) for i, P in enumerate((forma, *partes)) if isinstance(P, dict) and 'c' in P})
    if caja: a[y0 * z:y1 * z, x0 * z:x1 * z] = r[:(y1 - y0) * z, :(x1 - x0) * z]; r = a
    guarda(sal / f'{h}.png', r)


def liso(orig, sal, h, s):
    """el borde de la DS sin escalones (s: cuanto se alisa, en puntos de la DS); el color no se toca"""
    a = lee(sal / f'{h}.png'); m = lee(orig / f'{h}.png')[..., 3] > 127; k = a.shape[0] // m.shape[0]; g = gauss(m.repeat(k, 0).repeat(k, 1).astype(float), s * k)
    dy, dx = np.gradient(g); a[..., 3] = 255 * np.clip((g - .5) / np.maximum(np.hypot(dy, dx), 1e-4) + .5, 0, 1); guarda(sal / f'{h}.png', a)


def bola(orig, sal, h, W=512, S=3):
    """las bolas de los interruptores: un circulo, su cerco y el brillo, sin los dientes que saco la 4x de los escalones de la DS"""
    N = W * S; y, x = (np.mgrid[:N, :N] + .5) * 32 / N; o = lee(orig / f'{h}.png'); disco = lambda cx, cy, r: (np.hypot(x - cx, y - cy) < r).astype(np.float32)
    todo, dentro, brillo = disco(16, 16, 15.2), disco(16, 16, 13.3), disco(10.6, 9.4, 3.5)
    guarda(sal / f'{h}.png', pinta(o, o[..., 3] > 127, [todo * (1 - dentro), dentro * (1 - brillo), brillo], todo, W, .85))


def aro(orig, sal, h, cx, cy):
    """ruedas y bolas: el contorno de fuera es un circulo con centro en (cx, cy), en puntos de la DS; el color del filo, el de un poco mas adentro"""
    o = lee(orig / f'{h}.png')[..., 3] > 127; a = lee(sal / f'{h}.png'); n = o.shape[0]; W = a.shape[0]; k = W / n
    y, x = np.mgrid[:n, :o.shape[1]] + .5; d = np.hypot(x - cx, y - cy); g = np.arctan2(y - cy, x - cx); t = np.floor(g / np.pi * 48).astype(int)
    r = float(np.percentile([d[o & (t == i)].max() for i in np.unique(t[o & (d > .8 * d[o].max())])], 70)) + .15   # hasta donde llega, segun el angulo
    y, x = (np.mgrid[:W, :a.shape[1]] + .5) / k; d = np.hypot(x - cx, y - cy); e = r - n / 20; f = np.where(d > e, e + (d - e) * .15, d) / np.maximum(d, 1e-6)
    px = np.clip((cx + (x - cx) * f) * k - .5, 0, a.shape[1] - 1.001); py = np.clip((cy + (y - cy) * f) * k - .5, 0, W - 1.001); i, j = py.astype(int), px.astype(int); u, v = (py - i)[..., None], (px - j)[..., None]
    c = (a[i, j] * (1 - v) + a[i, j + 1] * v) * (1 - u) + (a[i + 1, j] * (1 - v) + a[i + 1, j + 1] * v) * u; c[..., 3] = np.where(d > e, 255 * np.clip((r - d) * k + .5, 0, 1), a[..., 3])
    guarda(sal / f'{h}.png', c); return r


def recuadro(orig, sal, calcos, h, x0, y0, x1, y1, b):
    a, r = lee(sal / f'{h}.png'), lee(calcos / f'{h}.png'); k = a.shape[1] / Image.open(orig / f'{h}.png').width; c = lambda n: (np.arange(n) + .5) / k
    f = lambda v, p, q: np.clip((v - p) / b + .5, 0, 1) * np.clip((q - v) / b + .5, 0, 1); m = (f(c(a.shape[0]), y0, y1)[:, None] * f(c(a.shape[1]), x0, x1)[None])[..., None]
    guarda(sal / f'{h}.png', a * (1 - m) + r * m)


def fleco(orig, sal, h, lados):
    """hebras finas con los pardos de la DS, donde la 4x saco garabatos negros"""
    o = lee(orig / f'{h}.png'); s = lee(sal / f'{h}.png'); k = s.shape[1] // o.shape[1]; r = np.random.RandomState(7)
    def alisa(p, n, a): g = np.exp(-.5 * ((p[:, None] - np.arange(n) - .5) / a) ** 2); return g / g.sum(1, keepdims=True)
    for i, n in enumerate(lados):
        if not n: continue
        A, S = (v.transpose(1, 0, 2) if i % 2 else v for v in (o, s)); A, S = (v[:, ::-1] if i > 1 else v for v in (A, S)); L = A.shape[0]; m = n + 2     # S es una vista: se pinta en s
        y, x = (np.arange(L * k) + .5) / k, (np.arange(m * k) + .5) / k; j = np.floor(y / .8).astype(int); g = abs(y / .8 - j - .5) * 2
        luz = (1 + r.uniform(-.13, .13, 2 * L)[j]) * (1.02 - .34 * np.clip((g - .3) / .7, 0, 1) ** 1.4)
        t = np.einsum('ya,abc,xb->yxc', alisa(y, L, 1.3), A[:, :m, :3], alisa(x, m, .38)) * (1 + (luz[:, None] - 1) * np.clip((x - .8) / .5, 0, 1))[..., None]
        fin = (n - .8 + r.uniform(-.7, .45, 2 * L)[j] - .5 * g ** 2)[:, None]; al = np.clip((fin - x) * k * .55 + .5, 0, 1)[..., None]       # cada hebra acaba en punta redonda sobre la cinta
        cinta = np.median(A[8:-8, n, :3], 0) * (1 - .12 * np.exp(-np.clip(x - fin, 0, 9) / .35))[..., None]
        a, b = (lados[(i + 1) % 2], lados[(i + 1) % 2 + 2]); esq = np.minimum(y if a else 99, L - y if b else 99)[:, None] - x                          # las esquinas, en inglete
        w = (np.clip((m - x) * k / 4, 0, 1) * np.clip(esq * k / 3 + .5, 0, 1))[..., None]; S[:, :m * k, :3] = (t * al + cinta * (1 - al)) * w + S[:, :m * k, :3] * (1 - w)
    guarda(sal / f'{h}.png', s)


if __name__ == '__main__':
    base, tex, _, datos, sal, calcos = map(Path, sys.argv[1:7]); orig = tex / 'orig'; J = lambda n: json.loads((datos / n).read_text())
    juntas(orig, sal, J('juntas.json'))
    for h, v in J('recuadros.json').items(): recuadro(orig, sal, calcos, h, *v)
    for h in J('rectas.json'): recta(orig, sal, h)
    for h in J('esferas.json'): esfera(orig, sal, h)
    for h, v in J('torre.json').items(): orilla_torre(sal, h, v)
    for h, v in J('flecos.json').items(): fleco(orig, sal, h, v)
    haz(base, sal, '603335296f19a0a1')
    velo(orig, sal, '335228448446ca90')
    for h in ('f35e8be83883b0f6', '09417a713931bb45', '346fe65d0efb72d1'): jarron(orig, sal, h)
    for h in J('redondas.json')['bolas']: bola(orig, sal, h)
    for h, c in J('redondas.json')['aros'].items(): aro(orig, sal, h, *c)
    for h, v in J('redondas.json')['lisos'].items(): liso(orig, sal, h, v)
    for h, v in J('dibujos.json').items(): dibujo(orig, sal, h, *v)
    arena(orig, sal, J('redondas.json')['arena'])
    print('retoques puestos')
