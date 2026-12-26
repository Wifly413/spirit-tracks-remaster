"""laminas.py <base 4x> <repite.json> <laminas.json> <materiales> <salida>: suelos y rocas grandes con una pincelada muy suave encima.

{huella: [[[lamina, fuerza, donde], ...], nitidez]}: de la lamina solo se toma lo que se aparta de su color medio, asi que el dibujo y el color son los de la DS.
donde: null en toda; verde, agua (hierba que no es agua), nieve o azul, solo en esa parte."""
import json, os, sys
from pathlib import Path
from multiprocessing import Pool
import numpy as np
from PIL import Image, ImageFilter
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from hilos import cuantos

f32 = np.float32; octeto = lambda a: np.clip(a, 0, 255).astype(np.uint8); media = lambda a: a.mean(axis=(0, 1), keepdims=True)
lum = lambda b: .299 * b[..., 0] + .587 * b[..., 1] + .114 * b[..., 2]


def cose(a, bw):
    """la lamina se repite sin raya: sus bordes opuestos se mezclan"""
    a = a.astype(f32)
    for eje in (1, 0):
        n = a.shape[eje]; b = min(bw, n // 4); k = np.clip(1 - np.abs(np.arange(n, dtype=f32) - n / 2.) / b, 0, 1); k = (.5 - .5 * np.cos(k * np.pi)).reshape((1, -1, 1) if eje else (-1, 1, 1)); a = np.roll(a, n // 2, axis=eje) * (1 - k) + a * k
    return a


def encaja(a, h, w):
    H, W = a.shape[:2]; im = Image.fromarray(octeto(a))
    if H / W == h / w: return np.asarray(im.resize((w, h), Image.LANCZOS), f32)
    k = max(w / W, h / H); nw, nh = max(w, int(round(W * k))), max(h, int(round(H * k))); x, y = (nw - w) // 2, (nh - h) // 2; return np.asarray(im.resize((nw, nh), Image.LANCZOS).crop((x, y, x + w, y + h)), f32)


def laminas(M):
    lee = lambda n: np.asarray(Image.open(M / n).convert('RGB'), f32); nieve = cose(lee('nieve_suelo.png'), 32); d = lum(nieve - media(nieve)); n5 = encaja(nieve, 512, 512); m = encaja(cose(lee('castillo_marmol.png')[384:488, 336:480], 24), 512, 512)
    return dict(nieve=nieve, pradera=cose(lee('tren_pradera.png'), 32), arena=cose(np.clip(128 + d[..., None] * np.array([1.12, .98, .72], f32), 0, 255), 32), pincel=np.clip(m * .65 + (n5 - media(n5) + media(m)) * .35, 0, 255))


def funde(m, r=3):
    m = np.clip(m, 0, 1).astype(f32)
    for _ in range(2):
        for eje in (1, 0):
            c = np.cumsum(np.pad(m, [(r, r) if e == eje else (0, 0) for e in (0, 1)], mode='edge'), axis=eje); c = c if eje else c.T; q = (c[:, 2 * r:] - np.pad(c[:, :-2 * r - 1], ((0, 0), (1, 0)))) / (2 * r + 1); m = q if eje else q.T
    return np.clip(m, 0, 1)


def donde(cual, b):
    v, a, z = b[..., 1] - b[..., 0], b[..., 1] - b[..., 2], b[..., 2] - b[..., 0]
    return np.clip(funde({'verde': (v - 4) / 18, 'agua': np.clip((v - 6) / 16, 0, 1) * np.clip((a - 8) / 20, 0, 1), 'nieve': (lum(b) - 190) / 28, 'azul': (z - 12) / 16}[cual]), 0, 1)


def orilla(h, w, rx, ry):
    """donde la textura no se repite, la pincelada se apaga al llegar al borde"""
    m = np.ones((h, w), f32)
    for n, rep, a in ((w, rx, m.T), (h, ry, m)):
        if rep: continue
        k = max(2, int(round(n * .03))); r = (.5 - .5 * np.cos(np.linspace(0, np.pi, k, dtype=f32)))[:, None]; a[:k] *= r; a[n - k:] *= r[::-1]
    return m


def cierra(a, rx, ry):
    for eje, rep in ((1, rx), (0, ry)):
        if not rep: continue
        z = np.swapaxes(a, 0, eje).copy(); n = len(z); b = min(4, n // 8); p, q = z[:b].copy(), z[n - b:].copy(); borde = .5 * (p[:1] + q[-1:]); k = np.linspace(0, 1, b, dtype=f32)[:, None, None]
        z[:b] = p * (1 - (1 - k) ** 2) + borde * (1 - k) ** 2; z[n - b:] = q * (1 - k ** 2) + borde * k ** 2; a = np.swapaxes(z, 0, eje)
    return a


def hace(h):
    capas, nitidez = LISTA[h]; im = Image.open(BASE / f'{h}.png').convert('RGBA'); k = 512 / max(im.size)
    if k > 1: im = im.resize(tuple(max(1, int(round(v * k))) for v in im.size), Image.LANCZOS)
    b = np.asarray(im, f32); H, W = b.shape[:2]; rx, ry = ('repite' in e for e in REPITE.get(h, ('', ''))); w0 = orilla(H, W, rx, ry) * (b[..., 3] > 0); c = b[..., :3].copy()
    for l, f, d in capas: s = encaja(LAM[l], H, W); c = c + (s - media(s)) * (f * (w0 if d is None else donde(d, b) * w0)[..., None])
    if nitidez: c = np.clip(c, 0, 255); s = np.clip(c + (c - np.asarray(Image.fromarray(octeto(c)).filter(ImageFilter.GaussianBlur(2)), f32)) * nitidez, 0, 255); c = c * (1 - w0[..., None]) + s * w0[..., None]
    o = octeto(np.dstack([cierra(np.clip(c, 0, 255), rx, ry), b[..., 3]])); a = o[..., 3]; a[(a > 244) & (a < 255)] = 244; Image.fromarray(o).save(SAL / f'{h}.png'); return h


def arranca(b, r, l, m, s): global BASE, REPITE, LISTA, LAM, SAL; BASE, SAL = b, s; REPITE, LISTA = json.loads(r.read_text()), json.loads(l.read_text()); LAM = laminas(m)


if __name__ == '__main__':
    a = tuple(map(Path, sys.argv[1:6])); a[4].mkdir(parents=True, exist_ok=True); L = list(json.loads(a[2].read_text()))
    with Pool(cuantos(8, .5), arranca, a) as P: print(len(P.map(hace, L, chunksize=4)), 'texturas en', a[4])
