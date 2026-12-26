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
    """las cuentas pesadas de escenario.py, en C: las mismas"""
    from functools import lru_cache
    D = ctypes.CDLL(str(dll)); P = ctypes.c_void_p; I = ctypes.c_int; R = ctypes.c_float; p = lambda v: v.ctypes.data; c = lambda v, t=np.float32: np.ascontiguousarray(v, t); py = {n: getattr(E, n) for n in ('g', 'ruido')}
    for n, sale, v in (('toma', None, [P, I, I, I, P, P, I, P]), ('largo', I, [P, P, P, I, I, I, P, R, I, P, R, P]), ('gauss', I, [P, I, I, I, P, I, P]), ('tensor', None, [P, I, I, I, P, P, P]), ('rumbo', None, [P, P, P, ctypes.c_int64]),
                       ('traves', None, [P, P, I, I, I, P, P, R, R, R, P]), ('amplia', I, [P, I, I, I, I, P])): f = getattr(D, n); f.argtypes = v; f.restype = sale
    def cabe(r):
        if not r: raise MemoryError('nucleo.c')
    def toma(a, y, x):
        a, y, x = c(a), c(y), c(x); n = a.size // (a.shape[0] * a.shape[1]); o = np.empty(y.shape + (n,), np.float32); D.toma(p(a), a.shape[0], a.shape[1], n, p(y), p(x), y.size, p(o)); return o
    def a_lo_largo(a, tx, ty, coh, largo, n=7):
        h, w, k = a.shape; o = np.empty((h, w, k), np.float32); v = np.exp(-2. * (np.arange(1, n + 1) / n) ** 2); q = c(np.broadcast_to(coh, (h, w))); a, tx, ty, u = c(a), c(tx), c(ty), c(v)
        cabe(D.largo(p(a), p(tx), p(ty), h, w, k, p(q), largo / n, n, p(u), 1 + 2 * v.sum(), p(o))); return o
    def g(a, s):
        if a.dtype != np.float32 or s <= 0: return py['g'](a, s)
        r = int(4 * s + .5); f = np.exp(-.5 / (s * s) * np.arange(-r, r + 1) ** 2); f = c((f / f.sum())[r:], np.float64); a = c(a); o = np.empty_like(a); cabe(D.gauss(p(a), a.shape[0], a.shape[1], a[0, 0].size, p(f), r, p(o))); return o
    def direccion(a, s):
        a = c(a); h, w, k = a.shape; v = [np.empty((h, w), np.float32) for _ in range(3)]; D.tensor(p(a), h, w, k, *map(p, v)); v = [g(x, s) for x in v]; D.rumbo(*map(p, v), h * w); return v
    def a_traves(a, tx, ty, s, paso, umbral):
        a, tx, ty = c(a), c(tx), c(ty); h, w, k = a.shape; l = g(c(a @ E.LUM[:k] + (a[..., 3] * .8 if k > 3 else 0)), s); o = np.empty_like(a); D.traves(p(a), p(l), h, w, k, p(tx), p(ty), s, paso, umbral, p(o)); return o
    def ampliar(a, k):
        h, w, n = a.shape; q = c(np.stack([nd.spline_filter(np.pad(a[..., i], 12, mode='edge'), 3, np.float64, mode='nearest') for i in range(n)], -1), np.float64); o = np.empty((h * k, w * k, n), np.float32); cabe(D.amplia(p(q), h, w, n, k, p(o))); return o
    E.toma, E.a_lo_largo, E.g, E.direccion, E.a_traves, E.ampliar = toma, a_lo_largo, g, direccion, a_traves, ampliar
    E.ruido = lru_cache(8)(py['ruido'])                                  # las del mismo tamano llevan el mismo ruido


def prepara(a):
    """en cada proceso: el nucleo en C si esta compilado, y el alisado mas corto"""
    global A; A = a; f = _largo
    if a.nucleo: nucleo(a.nucleo); f = E.a_lo_largo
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
