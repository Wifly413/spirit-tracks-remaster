"""tiras.py <carpeta files de la ROM> <indice.json de extraer.py> <carpeta de las texturas de la DS> <textures>: el color de las caras lisas.

Muchas caras de los modelos no llevan dibujo: toman su color de una tira de la textura de menos de un punto de ancho (la maza de
los Big Blin, de tres filas). La versión HD redondea esas tiras como si fueran un dibujo y la cara sale de otro color. Aquí, en los
puntos que usan esas caras, vuelve el color de la DS. Si también los usa una cara con dibujo, solo cuando el color no se parece en nada."""
import json, os, sys
from collections import defaultdict
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path
import numpy as np
from PIL import Image
import nsbmd
from hilos import cuantos

FINA = 1.3                                                                # puntos de la DS: más ancha que esto, la cara lleva dibujo
LEJOS, MUCHO = 20, 60                                                     # cuánto se tiene que apartar el color de una cara para tocarla: sola, o con un dibujo encima

APARTE = {'7d4222c5c92c90fc'}                                              # la rueda de BTIR: sus caras finas van por el borde del círculo, que se quedaría con dientes


def reparto(n):
    """pesos de las esquinas de puntos repartidos por un triángulo, n por lado, con los bordes"""
    i, j = np.meshgrid(np.arange(n + 1), np.arange(n + 1)); m = i + j <= n; i, j = i[m], j[m]; return np.stack([i, j, n - i - j], 1) / n


def dobla(x, n, repite, refleja):
    if repite: x = np.mod(x, 2 * n if refleja else n); x = np.where(x < n, x, 2 * n - x)
    return np.clip(x, 0, n - 1e-3)


def caras(tarea):
    """{textura: [(las tres esquinas en puntos de la DS, repetición)]} de un archivo de modelos"""
    raiz, ruta = tarea; sal = defaultdict(set); b = nsbmd.lz10(ruta.read_bytes()); clave = ruta.relative_to(raiz).as_posix().split('.')[0]
    for q in nsbmd.narc(b) if b[:4] == b'NARC' else [b]:
        q = nsbmd.lz10(q) if q[:1] == b'\x10' else q
        if q[:4] != b'BMD0': continue
        T = nsbmd.telas(q)
        for n, C, _ in nsbmd.modelos(q):
            for c in C:
                if c.mat not in T[n]: continue
                t, rep = T[n][c.mat]
                for k in ((0, 1, 2), (0, 2, 3))[:len(c.uv) - 2]: sal[clave, t].add((tuple(c.uv[i] for i in k), rep))
    return dict(sal)


def arregla(tarea):
    h, tri, orig, hd = tarea; d = np.asarray(Image.open(orig).convert('RGBA')).astype(np.float32); s = np.asarray(Image.open(hd).convert('RGBA')).astype(np.float32); H, W = d.shape[:2]; k = s.shape[0] // H
    if k < 2 or s.shape[:2] != (H * k, W * k): return h, 0
    otras = np.zeros((H, W), bool); tira = np.zeros((2, H * k, W * k), bool)
    for uv, rep in tri:
        p = np.array(uv, float) / 16; lado = [np.linalg.norm(p[i] - p[i - 1]) for i in range(3)]; u, v = p[1] - p[0], p[2] - p[0]; largo = max(lado)
        fina = abs(u[0] * v[1] - u[1] * v[0]) / max(largo, 1e-6) < FINA; q = reparto(int(np.clip(np.ceil(largo * (k if fina else 1.5)), 2, 600))) @ p
        x, y = (dobla(q[:, i], n, rep >> i & 1, rep >> i + 2 & 1) for i, n in ((0, W), (1, H))); a = d[y.astype(int), x.astype(int)]; Y, X = (y * k).astype(int), (x * k).astype(int); z = s[Y, X]
        if not fina: otras[y.astype(int), x.astype(int)] = True; continue
        va, vz = a[:, 3] > 127, z[:, 3] > 127
        if va.mean() <= .3: continue
        e = 999 if vz.mean() < .3 else np.linalg.norm(a[va, :3].mean(0) - z[vz, :3].mean(0))
        if e > LEJOS: tira[int(e > MUCHO), Y, X] = True
    g = np.pad(tira, ((0, 0), (1, 1), (1, 1))); tira = np.logical_or.reduce([np.roll(g, (i, j), (1, 2)) for i in (-1, 0, 1) for j in (-1, 0, 1)])[:, 1:-1, 1:-1]     # un punto más, por el suavizado
    grande = lambda m: m.repeat(k, 0).repeat(k, 1); tira = (tira[1] | tira[0] & grande(~otras)) & grande(d[..., 3] > 127)
    if not tira.any(): return h, 0
    s[tira] = grande(d)[tira]; Image.fromarray(s.astype(np.uint8)).save(hd); return h, int(tira.sum())


if __name__ == '__main__':
    raiz, indice, orig, tex = map(Path, sys.argv[1:5]); por = defaultdict(set); usa = defaultdict(set)
    for h, v in json.loads(indice.read_text(encoding='utf-8')).items():
        if h in APARTE or any(f.startswith('Map/') for f, *_ in v): continue               # la usa también un mapa, y sus caras no se miran aquí
        for f, t, *_ in v: por[f.split('.')[0], t].add(h)
    A = [f for d in ('Npc', 'Player', 'MapObj', 'Train') for f in sorted((raiz / d).rglob('*')) if f.suffix in ('.bin', '.nsbmd', '.narc')]
    with ProcessPoolExecutor(cuantos(8, .3)) as ex:
        for r in ex.map(caras, [(raiz, f) for f in A], chunksize=8):
            for c, T in r.items():
                for h in por.get(c, ()): usa[h] |= T
        hd = {h: next((p for p in (tex / 'terreno' / f'{h}.png', tex / f'{h}.png') if p.exists()), None) for h in usa}
        R = [r for r in ex.map(arregla, [(h, sorted(T), orig / f'{h}.png', hd[h]) for h, T in sorted(usa.items()) if hd[h] and (orig / f'{h}.png').exists()], chunksize=4) if r[1]]
    print(len(R), 'texturas con tiras de color repasadas')
