"""vias.py <salida> <via de la DS>...: las vias, trazadas sobre el dibujo de la DS.

Las placas, los rombos y los railes son figuras rectas: se dibujan con el filo limpio en el mismo sitio y con los colores que la DS
tiene dentro de cada una. El borde de arena conserva sus escalones; bordes.py lo ondula. Medidas en puntos de la DS (64 x 64)."""
import sys
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw

W, S = 1024, 2; N = W * S; n = 64
# alta y baja: medio ancho arriba, y de arriba, y de la punta; railes: filas que ocupan; rombos: alto y bajo de cada uno
VIAS = {'a73ab235b4b648dc': dict(alta=(25.6, 9, 61), baja=(25, 55, 5.5), railes=((16, 19), (45.4, 48.2)), rombos=((17.4, 4.4, 5), (46.6, 4.3, 5)), filo=1.5, luz=2.7, punta=2.6, sombra=.12, mata=0),
        '70fd1d0a0e140df2': dict(alta=(18.9, 9.6, 61.5), baja=(19.6, 54, 2.6), railes=((17.2, 22.7), (41.2, 46.7)), rombos=((19.9, 6.1, 5.4), (43.4, 6, 5.4)), filo=1.6, luz=2.8, punta=4, sombra=.22, mata=1)}
VIAS['1a33a409a5cc663a'] = VIAS['70fd1d0a0e140df2']
entero = lambda m, k: m.reshape(k, N // k, k, N // k).mean((1, 3))


def traza(*P):
    """poligonos en una mascara que se repite a lo largo"""
    im = Image.new('L', (N, N)); d = ImageDraw.Draw(im)
    for p in P:
        for x in (-n, 0, n): d.polygon([((a + x) * N / n - .5, b * N / n - .5) for a, b in p], fill=1)
    return np.asarray(im).astype(np.float32)


def mete(p, r):
    """el triangulo, r puntos mas adentro"""
    p = np.array(p, float); L = np.hypot(*(np.roll(p, -1, 0) - np.roll(p, -2, 0)).T); c = (p * L[:, None]).sum(0) / L.sum(); a, b = p[1] - p[0], p[2] - p[0]; rad = abs(a[0] * b[1] - a[1] * b[0]) / L.sum(); return c + (p - c) * (1 - r / rad)


def romo(p, R, r=1.2):
    """con las puntas redondeadas: R las dos primeras, r la ultima"""
    p = np.array(p, float); L = []
    for i, k in enumerate((R, R, r)):
        a, b, c = p[i - 1], p[i], p[(i + 1) % 3]; u, v = (a - b) / np.hypot(*(a - b)), (c - b) / np.hypot(*(c - b)); t = np.linspace(0, 1, 16)[:, None]; L.append((1 - t) ** 2 * (b + u * k) + 2 * t * (1 - t) * b + t * t * (b + v * k))
    return np.concatenate(L)


def tinta(o, w, s):
    """los colores de la DS que pesan w, en manchas suaves de s puntos; a lo largo dan la vuelta"""
    q = (np.arange(W) + .5) * n / W; d = q[:, None] - np.arange(n) - .5; y = np.exp(-.5 * (d / s) ** 2); x = np.exp(-.5 * (((d + n / 2) % n - n / 2) / s) ** 2); f = lambda z: np.einsum('ai,bj,ijk->abk', y, x, z, optimize=True)
    w = (w + 1e-7)[..., None]; return f(o * w) / np.maximum(f(w), 1e-30)


def via(o, v):
    c, hay = o[..., :3], (o[..., 3] > 127).astype(float); A, y0, y1 = v['alta']; B, z1, z0 = v['baja']; placas = [[(-A, y0), (A, y0), (0, y1)], [(32 + B, z1), (32 - B, z1), (32, z0)]]
    R, G, Z = c[..., 0], c[..., 1], c[..., 2]; l = c.mean(2); hay = hay * (abs(R - Z) < 125); cerca = np.zeros(n); f = (np.arange(W) + .5) * n / W      # sin el amarillo de los railes
    for a, b in v['railes']: cerca[int(a) - 1:int(np.ceil(b)) + 1] = 1
    libre = (1 - cerca)[:, None]; arena, verde, pardo = (hay * m for m in ((R > G + 6) & (l > 158), (G >= R + 3) & (l < 150), (R > G + 6) & (l < 100)))
    mata = np.clip((G - R - 4) / 26, 0, 1) * (Z < 95) * (o[..., 3] > 127) * v['mata']; mata[6:57] = 0; tono = lambda m, q: (lambda z, k: z[(k >= np.quantile(k, q[0])) & (k <= np.quantile(k, q[1]))].mean(0))(c[m > 0], l[m > 0])
    placa, luz, fondo = (traza(*(romo(mete(p, r), v['punta'] * (1 - r / 5)) for p in placas)) for r in (0, v['filo'], v['luz'])); rombo = traza(*([(x - a, y), (x, y - b), (x + a, y), (x, y + b)] for y, a, b in v['rombos'] for x in (0, 32)))
    d, e, g = (entero(m, n) for m in (placa, luz, fondo)); r = tinta(c, arena * libre * (1 - d) ** 4, 1.1)
    if v['mata']: k = np.clip((np.asarray(Image.fromarray(mata.astype(np.float32)).resize((W, W), Image.BICUBIC)) - .42) * 9 + .5, 0, 1)[..., None]; r = r * (1 - k) + tinta(c, mata, .7) * k
    medio = tinta(c, verde * libre * g ** 4, 1.6)                        # cada placa: filo oscuro, canto claro y fondo, con los tonos que la DS tiene en cada sitio
    osc = tono(verde * libre * ((d - e) > .4), (.05, .4)); cla = tono(verde * libre * ((e - g) > .3), (.6, .95)); par = tono(pardo * (entero(rombo, n) > .5), (.1, .6))
    for m, t in ((placa, osc), (luz, medio * .45 + cla * .55), (fondo, medio), (rombo * placa, par)): k = entero(m, W)[..., None]; r = r * (1 - k) + t * k
    for a, b in v['railes']:                                             # cada rail, con las filas de la DS que son solo suyas, y su sombra
        h = np.maximum(a - f, f - b); r = r * (1 - v['sombra'] * np.exp(-(np.maximum(h, 0) / .8) ** 2))[:, None, None]; q = np.arange(int(np.ceil(a)), int(b)); t = np.median(c[q], 1)
        t = np.stack([np.interp(f, q + .5, t[:, j]) for j in range(3)], -1)[:, None]; k = entero(traza([(0, a), (n, a), (n, b), (0, b)]), W)[..., None]; r = r * (1 - k) + t * k
    return np.dstack([r, np.kron(o[..., 3] > 127, np.ones((W // n, W // n))) * 255])


if __name__ == '__main__':
    for p in map(Path, sys.argv[2:]): Image.fromarray(np.clip(via(np.asarray(Image.open(p).convert('RGBA')).astype(float), VIAS[p.stem]) + .5, 0, 255).astype(np.uint8)).save(Path(sys.argv[1]) / p.name)
