"""retoques.py <base 4x> <tex> <repite.json> <datos> <carpeta con las de detalle.py>: lo que se corrige despues, textura a textura.

juntas.json     parejas [pared de arriba, pared de abajo] de la Torre: las lineas siguen de una pieza a otra
recuadros.json  {huella: [x0, y0, x1, y1, difuminado]} en puntos de la DS: ese recuadro se calca de la DS, porque la 4x borro un rasgo
rectas.json     dibujos de lineas rectas: los puntos de la DS, sin redondear
esferas.json    un degradado limpio en vez de los escalones que inventaba la 4x
torre.json      {huella: [lados]} (0 izquierda, 1 abajo, 2 derecha, 3 arriba): la roca de la Torre llega al borde sin la raya del agrandado"""
import json, os, sys
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from pathlib import Path
import numpy as np
from PIL import Image, ImageFilter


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


def recuadro(orig, sal, calcos, h, x0, y0, x1, y1, b):
    a, r = lee(sal / f'{h}.png'), lee(calcos / f'{h}.png'); k = a.shape[1] / Image.open(orig / f'{h}.png').width; c = lambda n: (np.arange(n) + .5) / k
    f = lambda v, p, q: np.clip((v - p) / b + .5, 0, 1) * np.clip((q - v) / b + .5, 0, 1); m = (f(c(a.shape[0]), y0, y1)[:, None] * f(c(a.shape[1]), x0, x1)[None])[..., None]
    guarda(sal / f'{h}.png', a * (1 - m) + r * m)


if __name__ == '__main__':
    base, tex, _, datos, sal, calcos = map(Path, sys.argv[1:7]); orig = tex / 'orig'; J = lambda n: json.loads((datos / n).read_text())
    juntas(orig, sal, J('juntas.json'))
    for h, v in J('recuadros.json').items(): recuadro(orig, sal, calcos, h, *v)
    for h in J('rectas.json'): recta(orig, sal, h)
    for h in J('esferas.json'): esfera(orig, sal, h)
    for h, v in J('torre.json').items(): orilla_torre(sal, h, v)
    haz(base, sal, '603335296f19a0a1')
    velo(orig, sal, '335228448446ca90')
    print('retoques puestos')
