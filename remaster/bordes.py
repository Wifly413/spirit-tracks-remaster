"""bordes.py <carpeta con PNG> [--copia carpeta] : suaviza el borde de las texturas recortadas (transparencia si / no).

El motor convierte el alfa en un borde nitido de un pixel de pantalla (gl3d.c, recorte()). Para eso el alfa tiene que
bajar poco a poco alrededor del borde: si salta de 0 a 255, se ven los escalones de la propia textura. Ademas rellena
el color de los pixeles transparentes junto al borde, para que no asome un halo. Las vias se tratan aparte: el borde
de arena, que tenia dientes de los pixeles de la DS, queda ondulado. Se puede repetir: lo ya suavizado no se toca."""
import sys, shutil
from multiprocessing import Pool
from pathlib import Path
import numpy as np
from PIL import Image
from hilos import cuantos

ESCALONES = {'139bf5eaad220e0d': 5.0}   # dibujos con los escalones de la DS: se redondean mas
VIAS = {'70fd1d0a0e140df2', 'a73ab235b4b648dc'}


def gauss(a, s, eje, modo):
    r = max(1, int(s * 3)); k = np.exp(-.5 * (np.arange(-r, r + 1) / s) ** 2); k /= k.sum()
    p = [(0, 0)] * a.ndim; p[eje] = (r, r)
    return np.apply_along_axis(lambda v: np.convolve(v, k, 'valid'), eje, np.pad(a, p, mode=modo))


def rellena(rgb, dentro, pasos=12):
    """lleva el color de dentro hacia fuera, pixel a pixel"""
    c = rgb * dentro[..., None]; w = dentro.astype(np.float32)
    for _ in range(pasos):
        sc, sw = np.zeros_like(c), np.zeros_like(w)
        P, Q = np.pad(c, ((1, 1), (1, 1), (0, 0))), np.pad(w, 1)
        for y in (0, 1, 2):
            for x in (0, 1, 2):
                sc += P[y:y + c.shape[0], x:x + c.shape[1]]; sw += Q[y:y + c.shape[0], x:x + c.shape[1]]
        n = (w == 0) & (sw > 0)
        c[n] = sc[n] / sw[n][:, None]; w[n] = 1
    return np.where((w > 0)[..., None], c, rgb)


def via(a):
    """una via: el alto de la arena de cada columna, ondulado en vez de dentado; a lo largo, la textura se repite"""
    H, W = a.shape; d = a >= 128; y = np.arange(H)[:, None]
    onda = lambda h: (lambda g: g.mean() + (g - g.mean()) * .45)(gauss(h.astype(np.float32), W / 20, 0, 'wrap'))
    ar, ab = onda(d.argmax(0)), onda(H - d[::-1].argmax(0))
    return np.clip(np.minimum(y - ar, ab - y) / 4 + .5, 0, 1) * 255


def una(x):
    f, copia = x; im = Image.open(f)
    if im.mode != 'RGBA': return
    q = np.asarray(im); es_via = f.stem in VIAS; hay = (np.bincount(q[..., 3].ravel(), minlength=256) > 0); n = hay.sum()
    if not es_via and n > 2 or not hay[:128].any(): return
    if es_via and n > 60: return
    p = q.astype(np.float32); a = p[..., 3]; s = ESCALONES.get(f.stem, min(a.shape) / 170)
    b = via(a) if es_via else gauss(gauss(a, s, 0, 'edge'), s, 1, 'edge')
    rgb = rellena(p[..., :3], a >= 128, 40 if es_via else 12)
    if copia:
        copia.mkdir(parents=True, exist_ok=True)
        if not (copia / f.name).exists(): shutil.copyfile(f, copia / f.name)
    Image.fromarray(np.clip(np.dstack([rgb, b]) + .5, 0, 255).astype('uint8')).save(f); return f"{f.stem} {'via' if es_via else ''}"


def main():
    car = Path(sys.argv[1]); copia = Path(sys.argv[sys.argv.index('--copia') + 1]) if '--copia' in sys.argv else None
    with Pool(cuantos(10, .5)) as P: L = [r for r in P.imap(una, [(f, copia) for f in sorted(car.glob('*.png'))], 8) if r]
    print(*L, f'{len(L)} suavizadas', sep='\n')


if __name__ == '__main__': main()
