"""sueltas.py saca <carpeta files> <salida>: las texturas que no van dentro de un modelo y extraer.py no ve.

Rupias, corazones y objetos que caen, avisos, logo del titulo, vias del tren y vidrieras (archivos .ntft/.ntfp/.ntfi, que no dicen
su forma: esta en datos/sueltas.json) y el humo, las chispas y demas particulas ( APS). Deja orig/<huella>.png e indice.json, como extraer.py,
y las listas para figuras.py (lo recortado) y detalle.py (vias y piedra).

sueltas.py remata <sueltas> <figuras.py> <via HD> <salida>: los redondeles de las caras, en ovalo limpio, y la via sellada, igual que la buena pero azul."""
import json, os, sys
from collections import defaultdict
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw
from scipy import ndimage as nd
from extraer import M, PR, fnv, lz
R5 = lambda x: (x & 31, x >> 5 & 31, x >> 10 & 31)
u = lambda b, o, n=4: int.from_bytes(b[o:o + n], 'little')
BITS = (0, 8, 2, 4, 8, 2, 8, 16); DATOS = Path(__file__).with_name('datos') / 'sueltas.json'
VIA, SELLADA = '70fd1d0a0e140df2', '1a33a409a5cc663a'


def mezcla(a, b, m, n, s): return sum(((x * m + y * n) >> s) << 5 * k for k, (x, y) in enumerate(zip(R5(a), R5(b))))


def textura(t, p, i, f, w, h, c0):
    """(huella, imagen) de unos texeles, su paleta y, en el formato 5, sus bloques: las mismas cuentas que hace el motor"""
    P = np.frombuffer(p[:len(p) // 2 * 2], '<u2') & 0x7FFF; col = lambda k: int(P[k]) if k < len(P) else 0
    hh = fnv(0xCBF29CE484222325 ^ f << 32 ^ w << 40 ^ h << 48 ^ c0 << 56 & M, t); al = np.full(w * h, 31)
    if f == 5:
        G = np.zeros((h, w), int); A = np.full((h, w), 31)
        for k, v in enumerate(np.frombuffer(i, '<u2').tolist()):
            m = v >> 14; a = (v & 0x3FFF) * 2; hh = ((hh ^ m) * PR) & M; q = [col(a + j) for j in range((3, 2, 4, 2)[m])]
            for x in q: hh = ((hh ^ x) * PR) & M
            if m == 0: q += [0]
            elif m == 1: q += [mezcla(*q, 1, 1, 1), 0]
            elif m == 3: q += [mezcla(*q, 5, 3, 3), mezcla(*q, 3, 5, 3)]
            y, x = k // (w // 4) * 4, k % (w // 4) * 4
            for yy in range(4):
                for xx in range(4):
                    n = t[k * 4 + yy] >> xx * 2 & 3; G[y + yy, x + xx] = q[n]
                    if m < 2 and n == 3: A[y + yy, x + xx] = 0
        rgb, al = G.ravel(), A.ravel()
    elif f == 7: px = np.frombuffer(t, '<u2'); al = np.where(px >> 15, 31, 0); rgb = px & 0x7FFF
    else:
        A = np.frombuffer(t, np.uint8)
        if f == 2: ix = np.stack([A >> s & 3 for s in (0, 2, 4, 6)], 1).ravel()
        elif f == 3: ix = np.stack([A & 15, A >> 4], 1).ravel()
        elif f == 1: ix = A & 31; al = (A >> 5).astype(int); al = (al << 2) + (al >> 1)
        elif f == 6: ix = A & 7; al = (A >> 3).astype(int)
        else: ix = A
        for k in np.unique(ix).tolist():
            if k or not c0: hh = ((hh ^ col(k)) * PR) & M
        rgb = np.array([col(k) for k in range(256)])[ix]
        if c0: al = np.where(ix == 0, 0, 31)
    im = np.stack([rgb & 31, rgb >> 5 & 31, rgb >> 10 & 31], 1).astype(int); im = im << 3 | im >> 2
    return f'{hh:016x}', np.concatenate([im, (al * 255 // 31)[:, None]], 1).astype(np.uint8).reshape(h, w, 4)


def narc(b):
    q = 16 + u(b, 20); img = q + u(b, q + 4) + 8; base = q + 8; N = {}
    def carpeta(d, ruta):
        s = base + u(b, base + (d & 4095) * 8); i = u(b, base + (d & 4095) * 8 + 4, 2)
        while b[s]:
            L = b[s] & 127; nm = b[s + 1:s + 1 + L].decode('latin1')
            if b[s] & 128: carpeta(u(b, s + 1 + L, 2), ruta + nm + '/'); s += L + 3
            else: N[i] = ruta + nm; i += 1; s += L + 1
    carpeta(0xF000, '')
    return [(N.get(k, str(k)), b[img + u(b, 28 + k * 8):img + u(b, 28 + k * 8 + 4)]) for k in range(u(b, 24))]


def anda(n, b, ntf, aps):
    """reparte lo que hay en un archivo, tambien dentro de paquetes: trozos .ntf y archivos de particulas"""
    if b[:1] in (b'\x10', b'\x11') and len(b) > 16 and ('.ntf' not in n or len(b) % 8): b = lz(b) or b
    if b[:4] == b'NARC':
        for m, x in narc(b): anda(f'{n}/{m}', x, ntf, aps)
    elif b[:4] == b' APS': aps.append((n, b))
    elif '.ntf' in n: ntf[n[:-5]][n[-1]] = b


def particulas(b):
    """las texturas de un archivo de particulas; cada una lleva su cabecera ( TPS)"""
    o = 0
    while (o := b.find(b' TPS', o)) >= 0:
        pr, ts, po, ps, io, si, tot = (u(b, o + 4 + 4 * k) for k in range(7)); f = pr & 15
        yield f, 8 << (pr >> 4 & 15), 8 << (pr >> 8 & 15), pr >> 16 & 1, b[o + 32:o + 32 + ts], b[o + po:o + po + ps], b[o + io:o + io + si] if f == 5 else None
        o += max(tot, 32)


def saca(src, sal):
    src, sal = Path(src), Path(sal); (sal / 'orig').mkdir(parents=True, exist_ok=True); idx = defaultdict(list); ntf = defaultdict(dict); aps = []
    D = json.loads(DATOS.read_text())
    for p in sorted(src.rglob('*')):
        if p.is_file() and ('.ntf' in p.name or p.suffix in ('.bin', '.spa', '.narc')):
            with open(p, 'rb') as f: ini = f.read(5)
            if '.ntf' in p.name or ini[:4] in (b'NARC', b' APS') or ini[:1] in (b'\x10', b'\x11'):
                try: anda(p.relative_to(src).as_posix(), p.read_bytes(), ntf, aps)
                except (IndexError, UnicodeDecodeError): pass      # no era un paquete
    def pon(z, im, *q):
        if z not in idx: Image.fromarray(im).save(sal / 'orig' / f'{z}.png')
        idx[z].append(q)
    for g, x in ntf.items():
        n = g.split('/')[-1]; x.setdefault('t', ntf.get(g[:-1] + '0', {}).get('t'))      # las cuatro rupias comparten dibujo
        if 'p' not in x or not x['t'] or 'Kamishibai' not in g and n not in D['formas']: continue
        t = x['t']; f, w, h = D['formas'].get(n, (4, 256, 256)); t += bytes(max(0, w * h * BITS[f] // 8 - len(t)))      # las vidrieras: 192 filas, el resto a cero
        if len(t) != w * h * BITS[f] // 8: continue
        for c0 in (1, 0) if f in (2, 3, 4) and 'Kamishibai' not in g else (0,): z, im = textura(t, x['p'], x.get('i'), f, w, h, c0); pon(D['cola'].get(n, z), im, g, n, '', f)
    for g, b in aps:
        for k, (f, w, h, c0, t, p, i) in enumerate(particulas(b)):
            for c in (c0, 1 - c0) if f in (2, 3, 4) else (0,): z, im = textura(t, p, i, f, w, h, c); pon(z, im, g, f'particula{k}', '', f)
    (sal / 'indice.json').write_text(json.dumps(idx)); figuras, detalle, repite = {}, {}, {}
    for z, v in idx.items():
        g, n, _, f = v[0]; a = np.asarray(Image.open(sal / 'orig' / f'{z}.png'))[..., 3]
        if n in D['detalle']: repite[z] = D['detalle'][n]; detalle[z] = {}
        elif f in (2, 3, 4, 5) and not a.all() and a.any() and n not in D['tal_cual']: figuras[z] = {'m': 'v' if n in D['modelo_v'] else 'a', 'c': 1}
    for v in (VIA, SELLADA): detalle.pop(v)                               # la primera es de terreno.py; la otra sale de ella
    for n, x in (('figuras', figuras), ('detalle', detalle), ('repite', repite)): (sal / f'{n}.json').write_text(json.dumps(x))
    print(len(idx), 'texturas sueltas')


def ovalo(o, hd):
    """una cara dentro de un redondel: el redondel de la DS tenia escalones; se traza el ovalo que ocupa, con su borde de un punto"""
    m = o[..., 3] > 0; y, x = np.nonzero(m); cy, cx, ry, rx = (y.min() + y.max() + 1) / 2, (x.min() + x.max() + 1) / 2, (y.max() - y.min() + 1) / 2, (x.max() - x.min() + 1) / 2
    n = np.pad(m, 1); filo = m & ~(n[:-2, 1:-1] & n[2:, 1:-1] & n[1:-1, :-2] & n[1:-1, 2:]); borde = np.median(o[filo][:, :3], 0); H, W = hd.shape[:2]
    Y, X = np.mgrid[:H, :W]; Y, X = (Y + .5) * o.shape[0] / H - cy, (X + .5) * o.shape[1] / W - cx; r = np.hypot(Y / ry, X / rx) + 1e-6; d = (1 - r) * np.hypot(Y, X) / r      # puntos de la DS hasta el filo
    c = hd[..., :3].astype(float); blanco = np.median(c[(d > 2) & (d < 3)], 0); c = np.where((d < 3)[..., None], blanco, c); k = np.clip((1.1 - d) * 4 + .5, 0, 1)[..., None]
    return np.dstack([c * (1 - k) + borde * k, np.clip(d * 2 + .5, 0, 1) * 255]).round().clip(0, 255).astype(np.uint8)


def sella(via, o):
    """el mismo camino con los railes azules: el tono sale de la via sellada de la DS, y la luz, de la buena"""
    a = np.asarray(via.convert('RGBA')).astype(float); r, g, b = a[..., 0], a[..., 1], a[..., 2]; k = np.clip(((r - b > 70) & (r > 150) & (a[..., 3] > 200)).mean(1) * 5 - 3.6, 0, 1)
    H = len(a); y = np.arange(H) * 64 / H; k = (k * ((abs(y - 20) < 5) | (abs(y - 44) < 5)))[:, None, None]      # solo las filas de los dos railes
    v = o[18:22].reshape(-1, 4)[:, :3].astype(float); osc, cla = v[v.sum(1).argmin()], v[v.sum(1).argmax()]; l = np.clip((g - 95) / 140, 0, 1)[..., None]; l = l * l
    a[..., :3] = a[..., :3] * (1 - k) + (osc * np.clip(.55 + l * 3, 0, 1) + (cla - osc) * l) * k; return a.round().astype(np.uint8)


def letras(o, hd):
    """THE LEGEND OF y TM, en su sitio del logo: son trazos de un punto y el recorte redondo se los come, asi que se trazan (medidas en puntos de la DS)"""
    K = 32; H, W = o.shape[:2]; im = Image.new('L', (W * K, H * K)); d = ImageDraw.Draw(im); A, B = 22.05, 28.95; g, f = 1.3, .62      # alto de la letra; palo grueso y fino
    R = lambda x0, y0, x1, y1, c=255: d.rectangle((x0 * K, y0 * K, x1 * K - 1, y1 * K - 1), fill=c); P = lambda *p: d.polygon([(x * K, y * K) for x, y in p], fill=255)
    def palo(x, a=1.35, b=1.35, w=g): R(x - w / 2, A, x + w / 2, B); [R(x - a, y, x + b, y + f) for y in (A, B - f) if a]
    def punta(x, y, h, s=1): P((x, y), (x - .5, y), (x - .95 * s, y), (x - .35, y + h), (x, y + h))      # remate de un brazo
    def E(x, fin, pie=True):
        palo(x, 1.3, 1.3); R(x, A, fin, A + f); punta(fin, A, 2.1); R(x, 25.2, fin - 1.5, 25.2 + f); R(fin - 1.75, 24.5, fin - 1.3, 26.5)
        if pie: R(x, B - f, fin + .2, B); punta(fin + .2, B, -2.2)
    def aro(x0, x1, w): d.ellipse((x0 * K, (A - .1) * K, x1 * K, (B + .1) * K), fill=255); d.ellipse(((x0 + w) * K, (A + .45) * K, (x1 - w) * K, (B - .45) * K), fill=0)
    palo(93.5, 0, 0); R(92.3, B - f, 94.7, B); R(90.2, A, 96.8, A + f); P((90.2, A), (91.1, A), (90.55, A + 2.1), (90.2, A + 2.1)); punta(96.8, A, 2.1)      # T
    palo(98.6, 1.2, 1.2); palo(102.5, 1.2, 1.1); R(98.6, 25.2, 102.5, 25.2 + f)                                                                        # H
    E(105.6, 109.6); palo(115.5); R(115.5, B - f, 119.4, B); punta(119.4, B, -2.4); E(121.6, 125.6)                                                     # E, L, E
    aro(126.9, 133.4, 1.45); R(131.5, 23.6, 133.6, 25.6, 0); punta(132.9, A + .1, 2.1); R(130.3, 25.4, 133.9, 25.4 + f); R(131.7, 25.4, 133, 28.4)          # G
    E(135.6, 139.6); palo(142, 1.2, .2, .7); palo(147, 1., 1., .7); P((141.6, A), (143, A), (147.35, B), (146.2, B))                                    # E, N
    aro(147.4, 155.3, 1.45); R(147, A - .3, 150.4, B + .3, 0); palo(150.4, 1.2, 1.3); palo(147, 1., .9, .7)                                                # D (y repasa la N)
    aro(159.1, 167, 1.6); E(169.6, 174, False)                                                                                    # repasa la N; O, F
    R(179, 35, 182, 35.7); R(180.1, 35, 180.9, 39); R(183.1, 35, 183.8, 39); R(187.2, 35, 187.9, 39); P((183.1, 35), (184, 35), (185.9, 38), (185.1, 38)); P((187.9, 35), (187, 35), (185.1, 38), (185.9, 38))
    a = np.asarray(im.resize((W * 4, H * 4), Image.BOX)).astype(float); r = hd.astype(float); t = np.array([222, 0, 16.])
    for y0, y1, x0, x1 in ((20, 30, 88, 176), (34, 40, 179, 188)):                                                                                       # solo donde esta el rotulo: lo demas del logo no se toca
        z = np.s_[y0 * 4:y1 * 4, x0 * 4:x1 * 4]; q, m = r[z], a[z]; rojo = (q[..., 0] > 170) & (q[..., 1] < 75); q[..., 3] = np.where(rojo, 0, q[..., 3]) if y0 > 30 else 0
        q[..., :3] = np.where((m > 0)[..., None], np.where((q[..., 3:] > 0) & ~rojo[..., None], q[..., :3] + (t - q[..., :3]) * m[..., None] / 255, t), q[..., :3]); q[..., 3] = np.maximum(q[..., 3], m)
        if y0 < 30: q[..., :3] = t
    return r.round().astype(np.uint8)


def remata(tex, fig, via, sal):
    tex, fig, sal = Path(tex), Path(fig), Path(sal); D = json.loads(DATOS.read_text()); I = json.loads((tex / 'indice.json').read_text()); lee = lambda p: np.asarray(Image.open(p).convert('RGBA')); F = json.loads((tex / 'figuras.json').read_text())
    for z in F:
        if I[z][0][1] == 'title': Image.fromarray(letras(lee(tex / 'orig' / f'{z}.png'), lee(fig / f'{z}.png'))).save(sal / f'{z}.png')
        if I[z][0][1] in D['redondas']: Image.fromarray(ovalo(lee(tex / 'orig' / f'{z}.png'), lee(fig / f'{z}.png'))).save(sal / f'{z}.png')
    Image.fromarray(sella(Image.open(via), lee(tex / 'orig' / f'{SELLADA}.png'))).save(sal / f'{SELLADA}.png')


if __name__ == '__main__': {'saca': saca, 'remata': remata}[sys.argv[1]](*sys.argv[2:])
