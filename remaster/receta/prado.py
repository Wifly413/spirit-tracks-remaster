"""prado.py <base 4x> <materiales> <salida.png>: la hierba del suelo, como la hace Terreno.cs: colores y manchas de la DS, briznas de la lamina pintada (prado.png)."""
import sys
from pathlib import Path
import numpy as np
from PIL import Image

HUELLA, N = 'cde56b1bd1b0e686', 512
S = lambda a, b, v: (lambda t: t * t * (3 - 2 * t))(np.clip((v - a) / (b - a), 0, 1))
entero = lambda a: np.clip(np.floor(a + .5), 0, 255)


def cose(a, eje):
    """los dos bordes opuestos acaban en el mismo color, para que se repita sin raya"""
    a = np.swapaxes(a, 0, eje).copy(); n = len(a); b = n // 32; t = .5 * (1 - S(0, b, np.arange(b)))[:, None, None]; p, q = a[:b].copy(), a[n - b:][::-1].copy()
    a[:b] = entero(p + (q - p) * t); a[n - b:] = entero(q + (p - q) * t)[::-1]; return np.swapaxes(a, 0, eje)


def toma(a, u, v):
    h, w = a.shape[:2]; x, y = np.clip(u * w - .5, 0, w - 1)[None, :, None], np.clip(v * h - .5, 0, h - 1)[:, None, None]; i, j = x.astype(int), y.astype(int); k, l = np.minimum(i + 1, w - 1), np.minimum(j + 1, h - 1)
    g = lambda r, c: a[r[:, 0, 0]][:, c[0, :, 0]]; fx, fy = x - i, y - j
    return (g(j, i) * (1 - fx) + g(j, k) * fx) * (1 - fy) + (g(l, i) * (1 - fx) + g(l, k) * fx) * fy


if __name__ == '__main__':
    base, mat, sal = map(Path, sys.argv[1:4]); lee = lambda p: np.asarray(Image.open(p).convert('RGB')).astype(np.float64)
    m = lee(mat / 'prado.png'); media = m.mean((0, 1)); m = cose(cose(m, 1), 0); c = (np.arange(N) + .5) / N; d = .25 / N
    b = toma(lee(base / f'{HUELLA}.png'), c, c); pinta = sum(toma(m, c + i, c + j) for i in (-d, d) for j in (-d, d)) / 4
    hierba = S(4, 32, b[..., 1] - b[..., 0])[..., None]; k = (.54 * S(138, 208, b[..., 1]))[..., None]; bajo = b + (np.array([179, 219, 78]) - b) * k
    r = entero(b + (bajo + (pinta - media) * .85 + np.array([-8, -3, 1]) - b) * hierba)
    sal.parent.mkdir(parents=True, exist_ok=True); Image.fromarray(cose(cose(r, 1), 0).astype(np.uint8)).save(sal)
