"""halos.py <tex> <repite.json> <lista.json> <salida> [--hilos n]: resplandores, sombras y degradados, a 16x (8x los grandes).

La DS guarda la opacidad con 8 o 32 niveles y el color con 32: de ahi salen los escalones. Se busca la imagen mas lisa que, reducida
al tamano de la DS y redondeada como ella, vuelve a dar la misma textura. No anade nada: mismo dibujo, color y opacidad.
La lista dice, por huella: v cuanto alisa, en puntos de la DS (0.6); p distancia entre dos tonos, si su paleta tiene menos (8.2);
o [x, y, rx, ry] el contorno es ese ovalo (en puntos de la DS), que la DS dibujaba en escalones."""
import argparse, json, os, sys
for v in ('OPENBLAS_NUM_THREADS', 'OMP_NUM_THREADS'): os.environ.setdefault(v, '1')
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from pathlib import Path
from multiprocessing import Pool
import numpy as np
from PIL import Image
from scipy import ndimage as nd
import bordes

M = 6                                                                    # margen, en puntos de la DS


def modos(h, o):
    """como sigue la textura fuera de cada borde, segun la usan los modelos; si se repite pero no casa, se estira"""
    r = []
    for eje, e in zip((1, 0), (REP.get(h) or ['', ''])):
        a = o if eje else o.transpose(1, 0, 2); casa = np.abs(a[:, 0] - a[:, -1]).mean() < 1.35 * np.abs(np.diff(a, axis=1)).mean() + 2
        r.append('symmetric' if 'refleja' in e else 'wrap' if 'repite' in e and casa else 'edge')
    return r


def sube(a, k, orden): return np.dstack([nd.zoom(a[..., c], k, order=orden, mode='nearest', grid_mode=True) for c in range(a.shape[2])])
def baja(a, k): H, W, C = a.shape; return a.reshape(H // k, k, W // k, k, C).mean((1, 3))


def liso(o, paso, k, v, n=24):
    """o: valores de la DS; paso: distancia entre dos niveles suyos, por canal"""
    V = np.stack([np.roll(o, (y, x), (0, 1)) for y in (-1, 0, 1) for x in (-1, 0, 1)]); tol = paso * .5; lo, hi = sube(V.min(0) - tol * .5, k, 1), sube(V.max(0) + tol * .5, k, 1); x = sube(o, k, 1)
    for i in range(n):
        x = nd.gaussian_filter(x, (v * k, v * k, 0), mode='nearest')
        for _ in range(2): r = o - baja(x, k); r = np.sign(r) * np.maximum(np.abs(r) - tol, 0); x = np.clip(x + sube(r, k, 1), lo, hi)
    return x


def hace(h):
    d = L[h]; o = np.asarray(Image.open(A.tex / f'orig/{h}.png').convert('RGBA')).astype(np.float64); f = IND[h][0][3]; H, W = o.shape[:2]; al = o[..., 3]
    if al.min() < 255: o[..., :3] = bordes.rellena(o[..., :3].astype(np.float32), al > 0, pasos=16)
    mx, my = modos(h, o); q = np.pad(np.pad(o, ((M, M), (0, 0), (0, 0)), my), ((0, 0), (M, M), (0, 0)), mx); k = 4
    x = liso(q, np.array([d.get('p', 8.2)] * 3 + [36.4 if f == 1 else 8.2 if f == 6 else .5]), k, d.get('v', .6)); g = 16 if max(H, W) < 128 else 8
    x = nd.gaussian_filter(sube(x, g // 4, 1), (g / 8, g / 8, 0), mode="nearest")
    x = x[M * g:-M * g, M * g:-M * g]; a = x[..., 3]
    if 'o' in d:
        cx, cy, rx, ry = d['o']; yy, xx = np.mgrid[:a.shape[0], :a.shape[1]]; r = np.hypot(((xx + .5) / g - cx) / rx, ((yy + .5) / g - cy) / ry)
        a = np.clip(.5 + (1 - r) * min(rx, ry) * g / 6, 0, 1) * 255; a[(a > 244) & (a < 255)] = 244
    elif al.min() < 255:                                                 # lo opaco sigue opaco; de 245 a 254 el motor pondria un contorno
        dentro = nd.zoom((nd.minimum_filter(al, 3, mode='nearest') == 255) * 1, g, order=0, grid_mode=True, mode='nearest') == 1
        a = np.where(dentro | (a >= 253), 255, np.clip(a, 0, 244)); a[nd.zoom(nd.maximum_filter(al, 3, mode='nearest'), g, order=0, grid_mode=True, mode='nearest') == 0] = 0; a[a < 1.5] = 0
    else: a[:] = 255
    x[..., 3] = a; Image.fromarray(np.clip(x + .5, 0, 255).astype(np.uint8)).save(A.salida / f'{h}.png'); return h, np.abs(baja(x, g) - o)[..., 3].mean()


def arranca(a): global A, L, REP, IND; A = a; L = json.loads(a.lista.read_text()); REP = json.loads(a.repite.read_text()); IND = json.loads((a.tex / 'indice.json').read_text())


if __name__ == '__main__':
    p = argparse.ArgumentParser()
    for n in ('tex', 'repite', 'lista', 'salida'): p.add_argument(n, type=Path)
    p.add_argument('--hilos', type=int, default=max(1, min(10, (os.cpu_count() or 4) - 2))); a = p.parse_args(); a.salida.mkdir(parents=True, exist_ok=True); arranca(a)
    with Pool(a.hilos, arranca, (a,)) as T: r = T.map(hace, sorted(L, key=lambda h: -(a.tex / f'orig/{h}.png').stat().st_size), chunksize=1)
    print(len(r), 'texturas en', a.salida)
