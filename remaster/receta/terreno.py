"""terreno.py <base 4x> <materiales> <salida>: el suelo de los pueblos y del tren y el anden, como los hacia Terreno.cs.

Los colores, las manchas y las siluetas son de la DS (la version 4x); las pinceladas, de las laminas pintadas."""
import sys
from pathlib import Path
from multiprocessing import Pool
import numpy as np
from PIL import Image
from scipy import ndimage as nd
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from hilos import cuantos

S = lambda a, b, v: (lambda t: t * t * (3 - 2 * t))(np.clip((v - a) / (b - a), 0, 1))
entero = lambda a: np.clip(np.floor(a + .5), 0, 255)
lee = lambda p, m='RGB': np.asarray(Image.open(p).convert(m)).astype(np.float64)
# huella: (material, ancho, se repite en x, en y)
PIEZAS = {'cde56b1bd1b0e686': ('prado', 512, 1, 1), '573190ff8a3d977a': ('borde', 512, 0, 0), '442bc6b1b6bae489': ('borde', 512, 0, 0), '68496d4bad5a879d': ('borde', 512, 0, 0), 'aa3a256fa8a6f008': ('borde', 512, 0, 0),
          '4142edf77b25e873': ('talud', 512, 1, 0), '602161c7258a95ef': ('talud2', 512, 1, 0), '9f6318eee0ab870f': ('campo', 1024, 1, 1), 'a3f63db9cf8d5b79': ('tierra', 1024, 0, 0), 'eaa9173e33b45584': ('playa', 1024, 0, 0),
          '0bc4804c794dcd13': ('anden', 512, 1, 1), '4d261a9459513e8a': ('ladrillos', 256, 1, 1), '5446d1c5a6a9b99c': ('tejas', 512, 1, 0),
          '980077bd3347da45': ('madera', 1024, 1, 1)}
TONO = {'tejas': 1.5, 'ladrillos': .8}                                   # en puntos de la DS
BOSQUE = '86308e3aa0f8249e'


def cose(a, eje):
    """los dos bordes opuestos acaban en el mismo color, para que se repita sin raya"""
    a = np.swapaxes(a, 0, eje).copy(); n = len(a); b = n // 32; t = .5 * (1 - S(0, b, np.arange(b)))[:, None, None]; p, q = a[:b].copy(), a[n - b:][::-1].copy()
    a[:b] = entero(p + (q - p) * t); a[n - b:] = entero(q + (p - q) * t)[::-1]; return np.swapaxes(a, 0, eje)


def toma(a, u, v):
    """el color en cada (u, v), de 0 a 1; u y v son mallas"""
    h, w = a.shape[:2]; x, y = np.clip(u * w - .5, 0, w - 1), np.clip(v * h - .5, 0, h - 1); i, j = x.astype(int), y.astype(int); k, l = np.minimum(i + 1, w - 1), np.minimum(j + 1, h - 1); fx, fy = (x - i)[..., None], (y - j)[..., None]
    return (a[j, i] * (1 - fx) + a[j, k] * fx) * (1 - fy) + (a[l, i] * (1 - fx) + a[l, k] * fx) * fy


def cuatro(a, u, v, w, h): return sum(toma(a, u + i * .25 / w, v + j * .25 / h) for i in (-1, 1) for j in (-1, 1)) / 4


def pieza(h):
    tipo, W, rx, ry = PIEZAS[h]; o = lee(BASE / f'{h}.png', 'RGBA'); alfa = o[..., 3]; o = o[..., :3]; H = W * o.shape[0] // o.shape[1]
    verde = tipo in ('prado', 'borde', 'campo', 'tierra', 'playa'); m = lee(MAT / ('prado.png' if verde else 'talud.png' if tipo[:5] == 'talud' else f'{tipo}.png')); media = m.mean((0, 1)); om = o.mean((0, 1))
    if verde: m = cose(cose(m, 1), 0)
    u, v = np.meshgrid((np.arange(W) + .5) / W, (np.arange(H) + .5) / H); b = toma(o, u, v); s, t = u, v
    if tipo == 'talud2': s = 1 - s
    p = cuatro(m, s, t, W, H); e = lambda a: a[..., None]; borde = np.minimum(np.minimum(u, 1 - u), np.minimum(v, 1 - v))
    if verde:                                                            # solo lo verde: caminos y tierra conservan su silueta
        hay = S(4, 32, b[..., 1] - b[..., 0]); campo = tipo in ('campo', 'tierra', 'playa'); d = p - media
        if tipo != 'prado': hay = hay * S(0, .009 if campo else .024, borde)
        if campo: r = b + e(hay) * (d * .78 + (cuatro(m, (2 * v + .13) % 1, (2 * u + .41) % 1, W // 2, H // 2) - media) * .36 + np.array([-7, -3, 10]))
        else: bajo = b + (np.array([179, 219, 78]) - b) * e(.54 * S(138, 208, b[..., 1])); r = b + (bajo + d * .85 + np.array([-8, -3, 1]) - b) * e(hay)
    elif tipo[:5] == 'talud': r = b + (p + (om - media) * .78 - b) * e(.84 * S(0, .10, v) * S(0, .10, 1 - v))
    else: r = p + (om - media) * {'anden': .92, 'tejas': .45}.get(tipo, .80)
    if tipo in ('tejas', 'ladrillos'): z = W / o.shape[1] * 4; r = r + nd.gaussian_filter(b - r, (z * TONO[tipo], z * TONO[tipo], 0), mode='wrap')      # el dibujo de la lamina con los tonos que la DS tiene en cada sitio
    r = entero(r); r = cose(r, 1) if rx else r; r = cose(r, 0) if ry else r
    y, x = np.arange(H) * o.shape[0] // H, np.arange(W) * o.shape[1] // W; guarda(h, r, alfa[y][:, x]); return h


def bosque(h):
    """el suelo del bosque comparte dibujo con dos filas de arboles, que no se tocan"""
    a = lee(BASE / f'{h}.png', 'RGBA'); u, v = np.meshgrid((np.arange(512) + .5) / 512, (np.arange(256) + .5) / 256); p = cuatro(cose(lee(MAT / 'bosque.png'), 1), u, v * .79, 512, 256); z = a[768:, :, :3]
    a[768:, :, :3] = entero(z + (p - np.array([14, 3, 14]) - z) * (.88 * S(0, .04, v))[..., None]); guarda(h, a[..., :3], a[..., 3]); return h


def guarda(h, a, alfa): Image.fromarray(np.dstack([a, alfa]).astype(np.uint8)).save(SAL / f'{h}.png')
def arranca(*a): global BASE, MAT, SAL; BASE, MAT, SAL = a
def una(h): return bosque(h) if h == BOSQUE else pieza(h)


if __name__ == '__main__':
    a = tuple(map(Path, sys.argv[1:4])); a[2].mkdir(parents=True, exist_ok=True)
    with Pool(cuantos(6, 1.2), arranca, a) as P: print(len(P.map(una, [*PIEZAS, BOSQUE], chunksize=1)), 'texturas de terreno en', a[2])
