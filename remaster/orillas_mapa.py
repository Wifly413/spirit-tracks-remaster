"""orillas_mapa.py <textures> <originales> <indice.json> <repite.json> <salida>: quita de la base 4x de mapas y objetos el color que el
escalado trajo del borde contrario. Solo en los ejes que el juego no repite (repite.py lo lee de los modelos), y solo el color: el dibujo se queda."""
import sys, os, json
from pathlib import Path
from multiprocessing import Pool
import numpy as np
from PIL import Image
from scipy import ndimage as nd
from hilos import cuantos

def limpia(n, o, ejes):
    """n: textura 4x; o: original de la DS; ejes: los que no se repiten (0 horizontal, 1 vertical). Devuelve la nueva o None."""
    k = n.shape[0] // o.shape[0]; n = n.astype(np.float32).copy(); toca = False
    for eje in ejes:
        a, q = (n, o) if eje else (n.transpose(1, 0, 2), o.transpose(1, 0, 2)); q = q.astype(np.float32)
        for l in (1, -1):
            a_, q_ = a[::l], q[::l]; v = (q_[0, :, 3] > 250) & (q_[-1, :, 3] > 250)
            if v.sum() < 4: continue
            V = np.repeat(v, k); f = a_[:k, :, :3].reshape(k, -1, k, 3).mean((0, 2)); z = q_[-1, :, :3] - q_[0, :, :3]          # f: color medio de cada punto del borde
            if (np.abs(z[v]).mean() < 6): continue
            m = (a_[0, :, :3].reshape(-1, k, 3).mean(1)); mez = ((m - q_[0, :, :3])[v] * z[v]).sum() / (z[v] ** 2).sum(); d = np.abs(m - q_[0, :, :3])[v].mean()
            if mez < .12 or d < 2.5: continue
            toca = True; x = (np.arange(q.shape[1] * k) + .5) / k - .5
            for i in range(2 * k):                                       # fila a fila hacia dentro: lo que se desvía del original, suavizado a lo largo
                j = min(i // k, q_.shape[0] - 1); g = i / k - .5; j0, j1, t = (0, 0, 0) if g < 0 else (int(g), min(int(g) + 1, q_.shape[0] - 1), g - int(g)); r = q_[j0, :, :3] * (1 - t) + q_[j1, :, :3] * t
                w = np.repeat(v.astype(np.float32), k); dif = np.stack([np.interp(x, np.arange(len(v)), r[:, c]) for c in range(3)], 1) - a_[i, :, :3]
                s = nd.gaussian_filter1d(w, k * .6, mode='nearest') + 1e-4; dif = nd.gaussian_filter1d(dif * w[:, None], k * .6, axis=0, mode='nearest') / s[:, None]
                a_[i, :, :3] += dif * (V * min(1, 2 - i / k))[:, None]
    return np.clip(n + .5, 0, 255).astype(np.uint8) if toca else None

def una(t):
    h, tex, orig, sal, ejes = t; n, o = (np.asarray(Image.open(f'{d}/{h}.png').convert('RGBA')) for d in (tex, orig)); k = n.shape[0] // o.shape[0]
    if k < 2 or n.shape[0] != o.shape[0] * k or n.shape[1] != o.shape[1] * k: return None
    r = limpia(n, o, ejes)
    if r is None: return None
    Image.fromarray(r).save(f'{sal}/{h}.png'); return h

if __name__ == '__main__':
    tex, orig, ind, rep, sal = sys.argv[1:6]; ind, rep = json.load(open(ind)), json.load(open(rep)); Path(sal).mkdir(parents=True, exist_ok=True)
    L = [(h, tex, orig, sal, [e for e in (0, 1) if 'repite' not in u[e]]) for h, u in rep.items() if ind[h][0][0].split('/')[0] in ('Map', 'MapObj') and os.path.exists(f'{tex}/{h}.png')]
    with Pool(cuantos(4, .8)) as p: n = [h for h in p.imap_unordered(una, [t for t in L if t[4]], 8) if h]
    print(len(n), 'de', len(L), 'corregidas en', sal)
