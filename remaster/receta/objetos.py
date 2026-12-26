"""objetos.py <tex> <objetos.json> <carpeta con las de detalle.py> [huella ...]: los objetos pequenos de las casas, que van apretados en laminas de 128x128.

Cada objeto se dibuja una vez, por figuras y en puntos de la DS, y se pone en todas las laminas que lo llevan. Dentro de cada figura van los tonos que
la DS tiene ahi; lo unico nuevo es el contorno limpio. Cada figura tapa a las anteriores:
  [cx, cy, rx, ry]  elipse        [[x, y], ...]  curva cerrada ([x, y, 1] es una esquina)     "r" [x0, y0, x1, y1]  rectangulo
  "l" [[x, y], ...] con "a"  linea de ese grueso (abierta)     "h" [punta x, y, arranque x, y, ancho, curva]  hoja     "y" [figuras]  juntas
y en las que son un objeto: "s" suavidad (dos numeros: a lo ancho y a lo alto), "c" color si es de uno solo, "t" cuanto tapa, "queda" si ahi no se toca
"tela" pone un tejido de esa fuerza
Un objeto: {"en": {huella: [cuanto se corre a la derecha, y abajo]}, "caja": [x0, y0, x1, y1], "s": suavidad, "hueco": 1 si fuera de las figuras es transparente, "f": [figuras]}
"bordes" {huella: s}: antes de nada, el recorte de la lamina entera sin escalones ni halo"""
import json, sys
from pathlib import Path
from multiprocessing import Pool
import numpy as np
from PIL import Image, ImageDraw
sys.path[:0] = [str(Path(__file__).resolve().parent.parent)]
from hilos import cuantos
import escenario as E
from retoques import gauss

S = 3


def curva(P, cerrada=True):
    """Catmull-Rom; en las esquinas la curva empieza y acaba sin mirar al otro lado"""
    q = np.array([p[:2] for p in P], float); pico = [len(p) > 2 for p in P]; m = len(q); t = np.linspace(0, 1, 16, endpoint=False)[:, None]; L = []
    if not cerrada: pico[0] = pico[-1] = True
    for i in range(m if cerrada else m - 1):
        a, b, c, d = q[i - 1], q[i], q[(i + 1) % m], q[(i + 2) % m]; u = (c - b if pico[i] else (c - a) / 2); v = (c - b if pico[(i + 1) % m] else (d - b) / 2)
        L.append((2 * t ** 3 - 3 * t ** 2 + 1) * b + (t ** 3 - 2 * t ** 2 + t) * u + (3 * t ** 2 - 2 * t ** 3) * c + (t ** 3 - t ** 2) * v)
    return np.concatenate(L if cerrada else L + [q[-1:]])


def figura(P, caja, k):
    """la figura, rellena, en una mascara de la caja a k por punto"""
    x0, y0, x1, y1 = caja; W, H = (x1 - x0) * k, (y1 - y0) * k; im = Image.new('L', (W, H)); d = ImageDraw.Draw(im); en = lambda q: [tuple(p) for p in (np.asarray(q, float) - (x0, y0)) * k - .5]
    if isinstance(P, dict):
        if 'y' in P: return np.max([figura(p, caja, k) for p in P['y']], 0)
        if 'f' in P: return figura(P['f'], caja, k)
        if 'r' in P: a, b, c, e = P['r']; d.polygon(en([(a, b), (c, b), (c, e), (a, e)]), fill=1)
        elif 'h' in P:
            px, py, ax, ay, w, c = P['h']; p, a = np.array([px, py], float), np.array([ax, ay], float); v = p - a; n = np.array([-v[1], v[0]]); t = np.linspace(0, 1, 40)[:, None]
            eje = a + v * t + n * c * 4 * t * (1 - t) * .25; g = np.gradient(eje, axis=0); g = np.stack([-g[:, 1], g[:, 0]], 1) / np.maximum(np.hypot(*g.T), 1e-6)[:, None]; an = w / 2 * np.sin(np.pi * np.clip(t, 0, 1) ** .72) ** .8
            d.polygon(en(np.concatenate([eje + g * an, (eje - g * an)[::-1]])), fill=1)
        else:
            q = curva(P['l'], False); r = P['a'] / 2; g = np.gradient(q, axis=0); g = np.stack([-g[:, 1], g[:, 0]], 1) / np.maximum(np.hypot(*g.T), 1e-6)[:, None] * r; d.polygon(en(np.concatenate([q + g, (q - g)[::-1]])), fill=1)
            for x, y in q[[0, -1]]: d.ellipse(en([(x - r, y - r), (x + r, y + r)])[0] + en([(x - r, y - r), (x + r, y + r)])[1], fill=1)
        return np.asarray(im).astype(np.float32)
    if not isinstance(P[0], list):
        y, x = np.arange(H, dtype=np.float32)[:, None], np.arange(W, dtype=np.float32)[None]; return ((((x + .5) / k + x0 - P[0]) / P[2]) ** 2 + (((y + .5) / k + y0 - P[1]) / P[3]) ** 2 < 1).astype(np.float32)
    d.polygon(en(curva(P)), fill=1); return np.asarray(im).astype(np.float32)


def recorte(m, k, s):
    """el contorno de la DS (m) a k por punto, sin escalones. Los trazos de un punto no se pierden y las esquinas de lo recto no se redondean"""
    from scipy import ndimage as nd
    n = m.astype(np.float32); p = np.pad(m, 3, mode='edge'); fino = m & ~nd.binary_opening(p, np.ones((2, 2)))[3:-3, 3:-3]; sube = lambda v: v.repeat(k, 0).repeat(k, 1).astype(np.float64)
    g = gauss(sube(n), s * k)
    if fino.any(): g = np.maximum(g, gauss(sube((nd.binary_dilation(fino) & m)), .42 * k))
    dy, dx = np.gradient(g); a = np.clip((g - .5) / np.maximum(np.hypot(dy, dx), 1e-4) + .5, 0, 1); L = 6; H, W = m.shape; P = np.pad(m, L, mode='edge'); duro = np.zeros((H * k, W * k), bool)
    for y in range(H + 1):
        for x in range(W + 1):
            i, j = y + L, x + L; c = P[i - 1:i + 1, j - 1:j + 1]
            if c.sum() not in (1, 3): continue
            v = (c.sum() == 3) ^ c; f, h = np.argwhere(v)[0] if v.sum() == 1 else np.argwhere(~v)[0]; e = P[i - 1 + f, j - 1 + h]        # el punto que es distinto de los otros tres
            fila = P[i - 1 + f, j:j + L - 1] if h else P[i - 1 + f, j - L + 1:j]; otra = P[i - f, j:j + L - 1] if h else P[i - f, j - L + 1:j]; col = P[i:i + L - 1, j - 1 + h] if f else P[i - L + 1:i, j - 1 + h]; otro = P[i:i + L - 1, j - h] if f else P[i - L + 1:i, j - h]
            if (fila == e).all() and (otra != e).all() and (col == e).all() and (otro != e).all(): duro[max(0, y * k - 2 * k):y * k + 2 * k, max(0, x * k - 2 * k):x * k + 2 * k] = 1
    return np.where(duro, sube(n), a)


def nucleo(n, W, s): return np.exp(-.5 * (((np.arange(W) + .5) * n / W)[:, None] - np.arange(n) - .5) ** 2 / s ** 2)


def pinta(o, a, ob, dx, dy):
    """o: la DS; a: la lamina grande, que se cambia dentro de la caja"""
    x0, y0, x1, y1 = caja = ob['caja']; w, h = x1 - x0, y1 - y0; z = a.shape[0] // o.shape[0]; k = z * S; X, Y = x0 + dx, y0 + dy; o = o[Y:Y + h, X:X + w]; H0, W0 = o.shape[:2]; o = np.pad(o, ((0, h - H0), (0, w - W0), (0, 0)))   # lo que se salga de la lamina, no se pinta
    hay = (o[..., 3] > 127).astype(np.float32)
    def baja(m, v): return m.reshape(m.shape[0] // v, v, m.shape[1] // v, v).mean((1, 3))
    F = [f if isinstance(f, dict) else {'f': f} for f in ob['f']]; tapa = 1; V = [0] * len(F)
    for i in range(len(F) - 1, -1, -1):                                  # de cada figura solo se guarda lo que se ve, y recortado: enteras no caben en la memoria
        M = figura(F[i], caja, k) * F[i].get('t', 1); v = M * tapa; M = 1 - M; tapa = tapa * M; del M
        m = baja(v, S); c = baja(v, z * S)[..., None]; del v; y, x = np.nonzero(m.any(1))[0], np.nonzero(m.any(0))[0]
        if len(y): s = slice(y[0], y[-1] + 1), slice(x[0], x[-1] + 1); V[i] = c, s, m[s].copy()[..., None]
    del tapa
    r = np.zeros((h * z, w * z, 3)); suma = np.zeros((h * z, w * z, 1), np.float32); nuevo = suma.copy(); ya = np.zeros((h * z, w * z, 3), np.float32); ya[:H0 * z, :W0 * z] = a[Y * z:(Y + H0) * z, X * z:(X + W0) * z, :3]
    for f, v in zip(F, V):
        if not v: continue                                               # la tapan entera las de encima
        c, en, m = v
        if 'queda' in f: col = ya
        elif 'c' in f: col = np.array(f['c'], np.float32)
        else:
            s = f.get('s', ob.get('s', .62)); sx, sy = s if isinstance(s, list) else (s, s); p = (c[..., 0] ** 3 * hay + 1e-7 * hay)[..., None]; ky, kx = nucleo(h, h * z, sy), nucleo(w, w * z, sx)
            sube = lambda q: np.einsum('ai,bj,ijc->abc', ky, kx, q, optimize=True); col = sube(o[..., :3] * p) / np.maximum(sube(p), 1e-12)
        if 'tela' in f: i, j = np.mgrid[:h * z, :w * z] / z; col = col + (f['tela'] * np.sin(2 * np.pi * (j * .9 + i * .45)) * np.sin(2 * np.pi * i * 1.5))[..., None]
        r[en] += m * (col[en] if col.ndim == 3 else col); suma[en] += m
        if 'queda' not in f: nuevo[en] += m
    n = r.shape[:2]; v = E.ruido(*n, .5 * z / 8, 31) * .6 + E.ruido(*n, 1.6 * z / 8, 32) * .7; r = r + v[..., None] * 3.2 * nuevo      # el grano de las demas
    corta = lambda g: g[:H0 * z, :W0 * z]; q = a[Y * z:(Y + H0) * z, X * z:(X + W0) * z]; r, suma = corta(r), corta(suma); dentro = np.clip(suma, 0, 1); color = r / np.maximum(suma, 1e-3)
    if ob.get('hueco'):                                                  # el color sigue por fuera del recorte, para que el borde no coja otro tono
        from scipy import ndimage as nd
        i = nd.distance_transform_edt(suma[..., 0] < .5, return_distances=False, return_indices=True); q[..., :3] = np.where(suma > .5, color, color[i[0], i[1]]); q[..., 3] = 255 * dentro[..., 0]
    else: q[..., :3] = q[..., :3] * (1 - dentro) + color * dentro


def hace(x):
    h, L, borde, orig, sal = x
    o = np.asarray(Image.open(orig / f'{h}.png').convert('RGBA')).astype(np.float32); a = np.asarray(Image.open(sal / f'{h}.png').convert('RGBA')).astype(np.float32)
    if borde: a[..., 3] = 255 * recorte(o[..., 3] > 127, a.shape[0] // o.shape[0], borde)
    for ob in L: pinta(o, a, ob, *ob['en'][h])
    Image.fromarray(np.clip(a + .5, 0, 255).astype(np.uint8)).save(sal / f'{h}.png')


if __name__ == '__main__':
    orig, datos, sal = Path(sys.argv[1]) / 'orig', Path(sys.argv[2]), Path(sys.argv[3]); L = {}; D = json.loads(datos.read_text(encoding='utf-8'))
    for ob in D['objetos']:
        for h in ob['en']: L.setdefault(h, []).append(ob)
    for h in D['bordes']: L.setdefault(h, [])
    L = [(h, v, D['bordes'].get(h), orig, sal) for h, v in L.items() if len(sys.argv) < 5 or h in sys.argv[4:]]
    with Pool(cuantos(6, .8)) as P: P.map(hace, L, 1)
    print(len(L), 'laminas con objetos redibujados')
