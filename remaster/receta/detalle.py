"""detalle.py <base 4x> <tex> <repite.json> <lista.json> <salida> [--nucleo nucleo.dll] [--prado prado.png] [huella ...]: las texturas de mas calidad.

Mismo dibujo, a 16x (8x las grandes): escenario.trazo repasa la 4x siguiendo sus propias lineas. La lista dice, por huella, lo
que se decidio al revisar cada una: m materia (roca, con grano; piel, color plano), s cuanto de la 4x lisa se mezcla donde no hay
lineas que seguir, r grano de esa mezcla, ds se calca de la DS porque la 4x cambiaba el dibujo, v musgo [familia, fuerza]."""
import argparse, ctypes, json, os, re, sys, tempfile
for v in ('OPENBLAS_NUM_THREADS', 'OMP_NUM_THREADS'): os.environ.setdefault(v, '1')
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from pathlib import Path
from multiprocessing import Pool
import numpy as np
from PIL import Image
from scipy import ndimage as nd
import escenario as E
from hilos import cuantos

LARGO = .30                                                              # el alisado largo redondea las esquinas de las piedras
_largo = E.a_lo_largo
def nucleo(dll):
    """toma y a_lo_largo de escenario.py, en C: las mismas cuentas"""
    D = ctypes.CDLL(str(dll)); F = ctypes.POINTER(ctypes.c_float); I = ctypes.c_int; p = lambda v: v.ctypes.data_as(F); c = lambda v: np.ascontiguousarray(v, np.float32)
    D.toma.argtypes = [F, I, I, I, F, F, I, F]; D.toma.restype = None; D.largo.argtypes = [F, I, I, I, F, ctypes.c_float, I, F, ctypes.c_float, F]; D.largo.restype = None
    def toma(a, y, x):
        a, y, x = c(a), c(y), c(x); n = a.size // (a.shape[0] * a.shape[1]); o = np.empty(y.shape + (n,), np.float32); D.toma(p(a), a.shape[0], a.shape[1], n, p(y), p(x), y.size, p(o)); return o
    def f(a, tx, ty, coh, largo, n=7):
        j = c(np.dstack([a, tx, ty])); h, w, k = a.shape; o = np.empty((h, w, k), np.float32); v = np.exp(-2. * (np.arange(1, n + 1) / n) ** 2); q = c(np.broadcast_to(coh, (h, w)))
        D.largo(p(j), h, w, k, p(q), largo / n, n, p(c(v)), 1 + 2 * v.sum(), p(o)); return o
    return toma, f


def prepara(a):
    """en cada proceso: el nucleo en C si esta compilado, y el alisado mas corto"""
    global A; A = a; f = _largo
    if a.nucleo: E.toma, f = nucleo(a.nucleo)
    E.a_lo_largo = lambda a, tx, ty, coh, largo, n=7: f(a, tx, ty, np.clip(coh - .12, 0, 1), largo * LARGO, n)


def sigue(o, eje):
    """la textura continua de un borde al otro (si no, sus bordes se tratan como cortados)"""
    a = o[..., :3] if not eje else o[..., :3].transpose(1, 0, 2); return np.abs(a[:, 0] - a[:, -1]).mean() < 1.35 * np.abs(np.diff(a, axis=1)).mean() + 2


def briznas(n):
    p = np.asarray(Image.open(A.prado).convert('RGB').resize((512, 512), Image.LANCZOS)).astype(np.float32) @ E.LUM[:3]
    d = p - nd.gaussian_filter(p, 9, mode='wrap'); d = np.clip(d / d.std(), -2.2, 2.6); return np.tile(d, (n // 512 + 1, n // 512 + 1))[:n, :n]


def musgo(cual, rgb):
    """que parte es musgo o hierba, por familia"""
    r, g, b = rgb[..., 0], rgb[..., 1], rgb[..., 2]
    if cual == 'claro': return E.suave(112, 88, rgb @ E.LUM[:3])
    if cual == 'todo': return np.ones_like(r)
    if cual == 'verde': return E.suave(46, 66, g - b)
    return E.suave(6, 20, g - b) * E.suave(-4, 6, g - r)


def hace(h):
    d = LISTA[h]; o = E.leer(A.tex / f'orig/{h}.png'); q = A.base / f'{h}.png'; w, H = Image.open(q).size; k = 16 if max(w, H) <= 256 else 8; donde = A.base
    rp = REPITE.get(h, ['', '']); rx, ry = 'repite' in rp[0] and sigue(o, 0), 'repite' in rp[1] and sigue(o, 1)
    with tempfile.TemporaryDirectory() as t:
        if d.get('ds'):
            donde = Path(t); q = donde / f'{h}.png'; Image.open(A.tex / f'orig/{h}.png').convert('RGBA').resize((w, H), Image.BICUBIC).save(q)
        c = E.trazo(h, donde, k, rx, ry, d.get('m', 'roca'), 4 if d.get('m', 'roca') == 'roca' else 0); b = E.leer(q)[..., :3]
    s = d.get('s', 0)
    if s:                                                                # roca, tierra, nieve sobre muro: sin lineas que seguir, el trazo las cuaja en manchas
        l = E.ampliar(b, k // 4); l = l + (l - E.g(l, k * .22)) * .7; n = c.shape[:2]
        v = E.ruido(*n, 1.0, 21) * .55 + E.ruido(*n, 2.6, 22) * .55 + E.ruido(*n, 6, 23) * .5; lum = (l @ E.LUM[:3])[..., None]
        c[..., :3] = c[..., :3] * (1 - s) + l * s + v[..., None] * d.get('r', 0) * s * (.25 + .75 * np.clip(lum / 130, 0, 1.2))
    if 'v' in d and A.prado:
        m = E.g(musgo(d['v'][0], E.ampliar(E.g(b, 1.5), k // 4)).astype(np.float32), 2.0); c[..., :3] *= (1 + d['v'][1] * briznas(max(c.shape[:2]))[:c.shape[0], :c.shape[1]] * m)[..., None]
    Image.fromarray(np.clip(c, 0, 255).round().astype(np.uint8)).save(A.salida / f'{h}.png'); return h


def arranca(a):
    global LISTA, REPITE; prepara(a); LISTA = json.loads(a.lista.read_text()); REPITE = json.loads(a.repite.read_text())


if __name__ == '__main__':
    p = argparse.ArgumentParser()
    for n in ('base', 'tex', 'repite', 'lista', 'salida'): p.add_argument(n, type=Path)
    p.add_argument('--nucleo', type=Path); p.add_argument('--prado', type=Path); p.add_argument('--hilos', type=int, default=cuantos(10, 0.55)); p.add_argument('solo', nargs='*')
    a = p.parse_args(); a.salida.mkdir(parents=True, exist_ok=True); L = json.loads(a.lista.read_text()); L = [h for h in L if not a.solo or h in a.solo]
    if a.nucleo: a.nucleo = a.nucleo.resolve()
    L.sort(key=lambda h: -(a.base / f'{h}.png').stat().st_size)          # las grandes primero, para que al final no quede una sola
    with Pool(a.hilos, arranca, (a,)) as P:
        for i, h in enumerate(P.imap_unordered(hace, L), 1):
            if i % 100 == 0: print(i, 'de', len(L), flush=True)
    print(len(L), 'texturas en', a.salida)
