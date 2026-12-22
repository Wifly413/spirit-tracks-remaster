"""orillas.py <textures> <originales> <indice.json> [--escribe]: devuelve su color a la última fila y columna de las texturas.

El escalado trataba cada textura como si se repitiera y mezclaba un borde con el contrario. En las que el juego no
repite sino que estira (la ceja de Link: piel abajo, pelo arriba) ese borde mezclado se extiende por media cara."""
import sys, os, json
import numpy as np
from PIL import Image

LIMITE = 14                                                              # diferencia media por canal para tocarla


def arregla(hd, o):
    """(imagen nueva o None, peor diferencia)"""
    H, W = hd.shape[:2]; h, w = o.shape[:2]; k = H // h
    if k < 2 or H != h * k or W != w * k: return None, 0
    n = hd.astype(np.float32).copy(); peor = 0
    ref = np.asarray(Image.fromarray(o).resize((W, H), Image.BICUBIC)).astype(np.float32)
    op = np.asarray(Image.fromarray(o[..., 3]).resize((W, H), Image.NEAREST)) > 250
    for eje in (0, 1):
        for lado in (0, 1):
            a = n if eje == 0 else n.transpose(1, 0, 2); r = ref if eje == 0 else ref.transpose(1, 0, 2); m = op if eje == 0 else op.T
            if lado: a, r, m = a[::-1], r[::-1], m[::-1]
            v = m[0] & (a[0, :, 3] > 250)
            if v.sum() < 4: continue
            d = np.abs(a[0, v, :3] - r[0, v, :3]).mean(); opu = np.abs(r[0, v, :3] - r[-1, v, :3]).mean()
            acerca = np.abs(a[0, v, :3] - r[-1, v, :3]).mean() < opu - 4      # se parece al borde contrario más de lo que debe
            if d < LIMITE or not acerca: continue
            peor = max(peor, d); t = k + k // 2
            for i in range(t): p = min(1, 1.5 - 1.5 * i / t); a[i, v, :3] += (r[i, v, :3] - a[i, v, :3]) * p
    return (np.clip(n + .5, 0, 255).astype(np.uint8), peor) if peor else (None, 0)


if __name__ == '__main__':
    tex, orig, ind = sys.argv[1:4]; ind = json.load(open(ind)); sal = []
    for h, v in ind.items():
        a, b = f'{tex}/{h}.png', f'{orig}/{h}.png'
        if not (os.path.exists(a) and os.path.exists(b)): continue
        n, d = arregla(np.asarray(Image.open(a).convert('RGBA')), np.asarray(Image.open(b).convert('RGBA')))
        if n is None: continue
        sal.append((d, h, v[0][0], v[0][1]))
        if '--escribe' in sys.argv: Image.fromarray(n).save(a)
    from collections import Counter
    print(len(sal), Counter(s[2].split('/')[0] for s in sal).most_common(12))
    for s in sorted(sal, reverse=True)[:14]: print(*s)
    if '--lista' in sys.argv: print(*[s[1] for s in sal])
