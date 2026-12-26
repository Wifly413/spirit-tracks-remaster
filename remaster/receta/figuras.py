"""figuras.py <tex> <repite.json> <figuras.json> <esrgan> <temporal> <salida> [--hilos n]: personajes, tren y objetos en la mano, a 4x.

Cada textura se agranda con el modelo que mejor la respeto (m) y luego:
  s  es lo unico que se hace: ampliar, recortar y suavizar el borde (las primeras tandas)
  c  recorte redondo: el contorno sigue la curva y no los escalones de la DS
  f  el color vuelve al de la DS punto a punto; sin f, solo el tono de las zonas lisas
  b  otro fotograma de la misma animacion: lo que no cambia en la DS sale igual en los dos
  e  margen vertical estirado aunque se repita"""
import argparse, json, os, subprocess, sys
for v in ('OPENBLAS_NUM_THREADS', 'OMP_NUM_THREADS'): os.environ.setdefault(v, '1')
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from pathlib import Path
from multiprocessing import Pool
import numpy as np
from PIL import Image
import bordes, orillas
from hilos import cuantos, tarjeta

MODELO = {'v': 'realesr-animevideov3', 'x': 'realesrgan-x4plus', 'a': 'realesrgan-x4plus-anime'}; P = 8
lee = lambda p, m='RGBA': np.asarray(Image.open(p).convert(m)).astype(np.float32)
octeto = lambda a: np.clip(a, 0, 255).round().astype(np.uint8)
cerca = lambda a: a.repeat(4, 0).repeat(4, 1)
def difumina(a, s): return bordes.gauss(bordes.gauss(a, s, 0, 'edge'), s, 1, 'edge')
def baja(a): H, W, C = a.shape; return a.reshape(H // 4, 4, W // 4, 4, C).mean((1, 3))


def sube(a, modo=Image.BICUBIC):
    p = np.pad(a, ((4, 4), (4, 4), (0, 0)), 'edge'); H, W = p.shape[:2]
    return np.dstack([np.asarray(Image.fromarray(p[..., c]).resize((W * 4, H * 4), modo)) for c in range(a.shape[2])])[16:-16, 16:-16]


def vecinos(o): p = np.pad(o, ((1, 1), (1, 1), (0, 0)), 'edge'); return np.stack([p[1 + y:1 + y + o.shape[0], 1 + x:1 + x + o.shape[1]] for y in (-1, 0, 1) for x in (-1, 0, 1)])


def fiel(hd, o, n=4):
    """la media de cada bloque de 4x4 vuelve al punto de la DS, sin salirse de los colores vecinos"""
    V = vecinos(o); lo, hi = cerca(V.min(0)), cerca(V.max(0))
    for _ in range(n): hd = np.clip(hd + sube(o - baja(hd), Image.BILINEAR) * .8, lo, hi)
    return hd


def color(hd, o, sc=28, R=3):
    """solo el tono: cada punto toma la diferencia (DS - agrandada) de los puntos cercanos lisos y de su mismo color"""
    H, W = hd.shape[:2]; h, w = o.shape[:2]; b = baja(hd); res = o - b
    liso = 1 / (1 + (baja(((hd - cerca(b)) ** 2).sum(2, keepdims=True))[..., 0] / 60) ** 2) + .003
    yy, xx = np.mgrid[:H, :W]; ty, tx = yy // 4, xx // 4; num = np.zeros_like(hd); den = np.full((H, W, 1), 1e-9)
    for dy in range(-R, R + 1):
        for dx in range(-R, R + 1):
            y, x = ty + dy, tx + dx; ok = (y >= 0) & (y < h) & (x >= 0) & (x < w); y = y.clip(0, h - 1); x = x.clip(0, w - 1)
            ds = ((yy - (y * 4 + 1.5)) ** 2 + (xx - (x * 4 + 1.5)) ** 2) / 16
            k = ok * np.exp(-ds / (2 * 1.3 ** 2) - ((hd - b[y, x]) ** 2).sum(2) / (2 * sc * sc)) * liso[y, x]; num += res[y, x] * k[..., None]; den += k[..., None]
    V = vecinos(o); return np.clip(hd + num / den, sube(V.min(0), Image.BILINEAR), sube(V.max(0), Image.BILINEAR))


def margen(a, h, d):
    px = py = P; mx, my = ('symmetric' if 'refleja' in e else 'wrap' if 'repite' in e else 'edge' for e in REP.get(h) or ('', ''))
    if 's' in d: px, py = min(P, a.shape[1]), min(P, a.shape[0]); mx, my = ('wrap' if 'repite' in e else 'reflect' if 'refleja' in e else 'edge' for e in REP.get(h) or ('', ''))
    if 'e' in d: my = 'edge'
    return np.pad(np.pad(a, ((py, py), (0, 0), (0, 0)), my), ((0, 0), (px, px), (0, 0)), mx), px, py


def entrada(h, d):
    o = lee(A.tex / f'orig/{h}.png'); a = o[..., 3]
    t = 'op' if a.min() == 255 else 'bin' if set(np.unique(a)) <= {0, 255} or 's' in d and not ((a > 8) & (a < 247)).any() else 'suave'
    if 's' in d:                                                         # primero se rellena lo transparente y luego va el margen
        if t != 'op': o = np.dstack([bordes.rellena(o[..., :3], a >= 128 if t == 'bin' else a > 8, pasos=16), a])
        q, px, py = margen(o, h, d)
    else:
        q, px, py = margen(o, h, d)
        if t != 'op': q[..., :3] = bordes.rellena(q[..., :3], q[..., 3] >= (128 if t == 'bin' else 8), pasos=16)
    return o, q, t, px, py


def prepara(h): d = L[h]; q = entrada(h, d)[1]; Image.fromarray((octeto(q) if 's' not in d else np.clip(q + .5, 0, 255).astype(np.uint8))[..., :3]).save(A.temporal / f"in_{d['m']}/{h}.png")


def alfa(o, q, t, d, px, py):
    H, W = q.shape[:2]; h, w = o.shape[:2]; corta = lambda a: a[py * 4:(py + h) * 4, px * 4:(px + w) * 4]
    if t == 'op': return np.full((h * 4, w * 4), 255.)
    if 'c' in d: u = difumina((difumina(cerca(q[..., 3]), 3.6) >= 128) * 255., .8)
    else:
        u = np.asarray(Image.fromarray(q[..., 3]).resize((W * 4, H * 4), Image.BICUBIC))
        if t == 'bin': u = difumina((u >= 128) * 255., max(.8, min(h, w) * 4 / 170))
    u = np.clip(corta(u) + .5, 0, 255).astype(np.uint8).astype(float); u[(u >= 245) & (u <= 254)] = 244; return u


def sencilla(h, d):
    """las primeras tandas: agrandar, recortar el margen y suavizar el borde"""
    o, q, t, px, py = entrada(h, d); hh, w = o.shape[:2]; corta = lambda a: a[py * 4:(py + hh) * 4, px * 4:(px + w) * 4]; c = corta(lee(A.temporal / f"{d['m']}/{h}.png", 'RGB'))
    if t == 'op': a = np.full(c.shape[:2], 255.)
    else:
        a = corta(np.asarray(Image.fromarray(q[..., 3].astype(np.uint8)).resize((q.shape[1] * 4, q.shape[0] * 4), Image.BICUBIC)).astype(np.float32))
        if t == 'bin': c = bordes.rellena(c, a >= 128, pasos=12); a = difumina((a >= 128).astype(np.float32) * 255, max(.8, min(c.shape[:2]) / 170))
        else: a = np.clip(a, 0, 244)
    im = Image.fromarray(np.clip(np.dstack([c, a]) + .5, 0, 255).astype(np.uint8)); k = 512 / max(im.size)
    return im if k >= 1 else im.resize(tuple(max(1, round(v * k)) for v in im.size), Image.LANCZOS)


def pinta(h):
    """el color de la textura agrandada, sin tocar todavia los fotogramas"""
    d = L[h]; o, q, t, px, py = entrada(h, d); c = color(lee(A.temporal / f"{d['m']}/{h}.png", 'RGB'), q[..., :3])[P * 4:-P * 4, P * 4:-P * 4]; a = alfa(o, q, t, d, px, py)
    if t == 'bin': c = bordes.rellena(c, a >= 128, 16)
    return (fiel(c, o[..., :3], 2) if 'f' in d else c), a


def hace(h):
    d = L[h]
    if 's' in d: sencilla(h, d).save(A.salida / f'{h}.png'); return h
    c, a = pinta(h); o = Image.open(A.tex / f'orig/{h}.png').convert('RGBA')
    if 'b' in d:
        b = np.asarray(Image.open(A.tex / f"orig/{d['b']}.png").convert('RGB')).astype(float); z = np.clip(difumina(cerca((np.abs(np.asarray(o)[..., :3] - b).sum(2) > 0) * 255.), 3) / 90, 0, 1)[..., None]; c = c * z + pinta(d['b'])[0] * (1 - z)
    r = octeto(np.dstack([c, a])); n, _ = orillas.arregla(r, np.asarray(o)); Image.fromarray(r if n is None else n).save(A.salida / f'{h}.png'); return h


def arranca(a): global A, L, REP; A = a; L = json.loads(a.lista.read_text()); REP = json.loads(a.repite.read_text())


if __name__ == '__main__':
    p = argparse.ArgumentParser()
    for n in ('tex', 'repite', 'lista', 'esrgan', 'temporal', 'salida'): p.add_argument(n, type=Path)
    p.add_argument('--hilos', type=int, default=cuantos(10, 0.4)); a = p.parse_args(); arranca(a); a.salida.mkdir(parents=True, exist_ok=True); M = sorted({d['m'] for d in L.values()})
    for m in M: (a.temporal / f'in_{m}').mkdir(parents=True, exist_ok=True); (a.temporal / m).mkdir(exist_ok=True)
    with Pool(a.hilos, arranca, (a,)) as T:
        T.map(prepara, L, chunksize=8)
        for m in M:
            with tarjeta(): r = subprocess.run([a.esrgan / 'realesrgan-ncnn-vulkan.exe', '-i', a.temporal / f'in_{m}', '-o', a.temporal / m, '-n', MODELO[m], '-s', '4', '-f', 'png', '-m', a.esrgan / 'models'], capture_output=True, text=True, errors='replace')
            if r.returncode or len(list((a.temporal / m).glob('*.png'))) < sum(d['m'] == m for d in L.values()): sys.exit(f'El agrandado {MODELO[m]} ha fallado:\n{r.stderr[-800:]}')
        n = len(T.map(hace, L, chunksize=2))
    print(n, 'texturas en', a.salida)
