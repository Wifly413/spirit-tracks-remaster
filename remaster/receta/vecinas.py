"""vecinas.py <base 4x> <tex> <terreno>: piezas que copian la hierba y la arena de las baldosas de al lado, ya hechas en <terreno>.

caminos: bordes de camino y de talud; hierba seca: la del tren, con briznas y el borde de la nieve nitido."""
import json, sys
from pathlib import Path
from multiprocessing import Pool
import numpy as np
from PIL import Image
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from hilos import cuantos

GRIS = [.3, .59, .11]; S = lambda a, b, x: (lambda t: t * t * (3 - 2 * t))(np.clip((x - a) / (b - a), 0, 1))
CAMINOS = [(t, 'field1_f0_0', 'field1_g0') for t in ('field1_g1', 'field1_g2', 'field1_g3')] + [(t, 'fu_plf', 'field1_g0') for t in ('fu_rdf_0', 'fu_rdf_a', 'fu_rdf_ab')] + [(t, 'fu_plf', None) for t in ('fu_plf_0', 'fu_plf_a', 'fu_plf_a2', 'fu_plf_ab', 'fu_plf_b', 'fu_plf_dab', 'fu_pls_012')]
SECAS = ('31131ca0458a25f4', '290699cd1ad43ab7', 'ac4e005839744f5c'); DOBLE = 'aeecb00e605a31fa'; CAMPO = '9f6318eee0ab870f'


def filtro(a, s, mx, my, r):
    k = np.exp(-.5 * (np.arange(-r, r + 1) / s) ** 2); k /= k.sum()
    for eje, m in ((1, mx), (0, my)): p = [(0, 0)] * a.ndim; p[eje] = (r, r); a = np.apply_along_axis(np.convolve, eje, np.pad(a, p, mode=m), k, 'valid')
    return a


def camino(t, cesped, arena):
    def lee(n, base=False): p = TER / f'{H[n]}.png'; return np.array(Image.open(p if p.exists() and not base else BASE / f'{H[n]}.png').convert('RGBA').resize((512, 512), Image.BICUBIC)).astype(np.float32)
    def blur(a, s):
        n = int(s * 3) + 1; k = np.exp(-.5 * (np.arange(-n, n + 1) / s) ** 2); k /= k.sum(); b = np.pad(a, ((n, n), (n, n)) + ((0, 0),) * (a.ndim - 2), mode='edge')
        for eje in (0, 1): b = np.apply_along_axis(np.convolve, eje, b, k, 'same')
        return b[n:-n, n:-n]
    q, base = lee(t), lee(t, True); r, g, b = q[..., 0], q[..., 1], q[..., 2]; verde = (S(-6, 22, g - r) * S(20, 60, g - b)).astype(np.float32); v = blur(verde, 2.0)
    c = lee(cesped)[..., :3]; cl = c @ GRIS; det = cl - blur(cl, 7); m = S(.38, .62, v + np.clip(det / 90, -.35, .35) * ((v > .06) & (v < .94)))      # las briznas asoman sobre el borde
    bajo = blur(base[..., :3] * verde[..., None], 26) / (blur(verde, 26) + 1e-3)[..., None]; raz = np.clip(bajo / lee(cesped, True)[..., :3].reshape(-1, 3).mean(0), .62, 1.12); hierba = np.clip(c * (raz * .75 + .25 * raz.mean(-1, keepdims=True)), 0, 255)
    s = q[..., :3]
    if arena: a = lee(arena)[..., :3]; al = a @ GRIS; s = s * np.clip(1 + (al - blur(al, 9)) / 170, .8, 1.2)[..., None]
    s = s * (1 - .20 * S(0, .5, blur(m.astype(np.float32), 5)) * (1 - m))[..., None]
    return H[t], np.dstack([hierba * m[..., None] + s * (1 - m[..., None]), q[..., 3]]).clip(0, 255).round()


def seca(a, vert=True):
    K = 1024 // a.shape[1]; des = lambda x, s, v: filtro(x, s, 'wrap', 'wrap' if v else 'symmetric', int(s * 3) + 1); a = a.astype(float); h, w = a.shape[:2]
    def amplia(x): q = np.pad(np.pad(x, ((0, 0), (4, 4), (0, 0)), 'wrap'), ((4, 4), (0, 0), (0, 0)), 'wrap' if vert else 'edge'); H_, W_ = q.shape[:2]; return np.stack([np.asarray(Image.fromarray(q[..., c].astype(np.float32)).resize((W_ * K, H_ * K), Image.BICUBIC)) for c in range(q.shape[2])], -1)[4 * K:-4 * K, 4 * K:-4 * K]
    L = np.asarray(Image.open(TER / f'{CAMPO}.png').convert('RGB')).astype(float) @ GRIS; L = L - des(L, 40, True); L /= L.std(); l = L[:h * K, :w * K]; f = np.roll(l, (311, 173), (0, 1))
    nieve = np.clip((a.min(-1) - 110) / 90, 0, 1); p = (1 - nieve)[..., None]; suelo = amplia(des(a * p, .8, vert) / np.maximum(des(p, .8, vert), 1e-3)); N = des(amplia(nieve[..., None])[..., 0], 5, vert)
    m = np.clip((N - .5 - .055 * l - .03 * f) / .05 + .5, 0, 1); m = m * m * (3 - 2 * m); base = suelo * (1 + .115 * np.clip(l, -2.4, 2.8))[..., None] + np.array([9, 8, 0]) * np.clip(f, 0, 2)[..., None]
    g = np.array([244, 246, 253.]) * (1 - .030 * des(np.clip(1.15 - N, 0, 1), 4, vert)[..., None] * np.array([2.4, 1.4, .3])); som = np.clip((np.roll(m, (7, 5), (0, 1)) if vert else np.pad(m, ((7, 0), (0, 0)), 'edge')[:-7]) - m, 0, 1)
    return np.clip(base * (1 - .34 * des(som, 2, vert)[..., None]) * (1 - m[..., None]) + g * m[..., None], 0, 255)


def una(x):
    if isinstance(x, tuple): h, a = camino(*x)
    else: h = x; o = np.asarray(Image.open(TEX / f'orig/{h}.png').convert('RGB')); n = len(o) // 2; a = np.concatenate([seca(o[:n], False), seca(o[n:], False)]) if h == DOBLE else seca(o)
    return h, np.dstack([a, np.full(a.shape[:2], 255)]).astype(np.uint8) if a.shape[2] == 3 else a.astype(np.uint8)


def arranca(*a):
    global BASE, TEX, TER, H; BASE, TEX, TER = a; H = {}
    for h, v in json.loads((TEX / 'indice.json').read_text()).items():
        for f, t, *_ in v:
            if f.startswith('Map/f_'): H.setdefault(t, h)


if __name__ == '__main__':
    a = tuple(map(Path, sys.argv[1:4]))
    with Pool(cuantos(6, .5), arranca, a) as P: R = P.map(una, [*CAMINOS, *SECAS, DOBLE], chunksize=1)       # se guardan al final: unas leen a otras
    for h, x in R: Image.fromarray(x).save(a[2] / f'{h}.png')
    print(len(R), 'texturas en', a[2])
