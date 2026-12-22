"""a_mano.py <tex> <repite.json> <esrgan> <temporal> <salida>: 17 texturas en las que ningun modelo respeto del todo el dibujo.

Se agrandan con varios modelos, se toma de cada uno la parte buena y lo que falta se copia o se dibuja sobre los puntos de la DS."""
import json, os, subprocess, sys
from pathlib import Path
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import numpy as np
from PIL import Image, ImageDraw, ImageFilter
import figuras as F
from figuras import baja, cerca, difumina, fiel, bordes

f32 = np.float32; im = lambda a: Image.fromarray(np.clip(a + .5, 0, 255).astype(np.uint8)); lee = lambda p: np.asarray(Image.open(p).convert('RGBA')).astype(f32)
OCTO, HACHA, FRBS, TELA, TELA1, METAL = '5e8be67a4ea3a780 0610fedaf494bee5 fff94bf291136389 c40a5a1cbf9323a9 a03c536c01ef454f 1d58298c117edebe'.split()
BOCAS = 'e568b5d1a312f192 dea8cc06242cfdf2 2caee710b350d890 d1e8dcee462f952a 5a963314ff5c0876'.split()
GUANTE, OJO2, OJO8, OJO10, SOLB, FALDA = 'bf18af7a29173304 e33360fe0a83495e 686ee4c088d231fe 3410c4bb859360b9 abb6edf55978ad82 679882e9d394fb9b'.split()


def tono(hd, o, r=4, sc=26.):
    """el color de la DS vuelve a las zonas lisas, promediado solo entre puntos de color parecido"""
    lo = baja(hd); d = o - lo; p = np.pad(o, ((1, 1), (1, 1), (0, 0)), 'edge'); h, w = o.shape[:2]; H, W = hd.shape[:2]
    g = np.maximum.reduce([np.abs(p[1:-1, 1:-1] - p[1 + a:p.shape[0] - 1 + a, 1 + b:p.shape[1] - 1 + b]).max(2) for a, b in ((0, 1), (0, -1), (1, 0), (-1, 0))])
    num = np.zeros_like(hd); den = np.full((H, W, 1), .02, f32); pl, pd, pw = [np.pad(x, ((r, r), (r, r)) + ((0, 0),) * (x.ndim - 2), 'edge') for x in (lo, d, 1 / (1 + (g / 10) ** 2))]
    for a in range(-r, r + 1):
        for b in range(-r, r + 1): s = lambda x: cerca(x[r + a:r + a + h, r + b:r + b + w]); k = (np.exp(-((hd - s(pl)) ** 2).sum(2) / (2 * sc * sc)) * s(pw) * np.exp(-(a * a + b * b) / 8.))[..., None]; num += k * s(pd); den += k
    return hd + num / den


def masc(rects, wh, blur=0):
    m = Image.new('L', wh, 0); d = ImageDraw.Draw(m)
    for x0, y0, x1, y1 in rects: d.rectangle((x0 * 4, y0 * 4, x1 * 4 - 1, y1 * 4 - 1), fill=255)
    return np.asarray(m.filter(ImageFilter.GaussianBlur(blur)) if blur else m).astype(f32)[..., None] / 255


def ojo_limpio(a): a = a.copy(); a[16, 14] = a[17, 14]; a[16, 15] = a[17, 18]; return a      # hueco claro de dos puntos sobre la pestana


def main():
    tex, rep, esr, tmp, sal = map(Path, sys.argv[1:6]); O = {h: lee(tex / f'orig/{h}.png') for h in [OCTO, HACHA, FRBS, TELA, TELA1, METAL, *BOCAS, GUANTE, OJO2, OJO8, OJO10, SOLB, FALDA]}; REP = json.loads(rep.read_text()); L = {}; R = {}; (tmp / 'orig').mkdir(parents=True, exist_ok=True)
    def pide(n, a, m, r): im(a - .5 if a.dtype == f32 else a).save(tmp / f'orig/{n}.png'); L[n] = {'m': m, 's': 1}; R[n] = r
    quieto = ['', '']; suyo = lambda h: REP.get(h, quieto)
    for h in (OCTO, FRBS, *BOCAS): pide(f'v-{h}', O[h], 'v', quieto)
    for h in (HACHA, METAL, *BOCAS): pide(f'x-{h}', O[h], 'x', quieto)
    pide(f'v-{TELA1}', O[TELA1], 'v', suyo(TELA1)); hueco = O[TELA][..., 3] < 128; y, x = np.where(hueco); y0, y1, x0 = y.min(), y.max() + 1, x.min()
    tela = O[TELA].copy(); tela[..., 3] = 255; tela[y0:y1, x0:, :3] = O[TELA][y0:y1, x0 - 1:x0, :3]; ojo = O[TELA][y0:y1, x0:].copy(); pide('tela', tela, TELA_M, quieto); pide('ojo', ojo, TELA_M, quieto)
    for h in (GUANTE, OJO8, SOLB, FALDA): pide(f'a-{h}', O[h], 'a', suyo(h))
    for h in (GUANTE, OJO8, SOLB): pide(f'v-{h}', O[h], 'v', suyo(h))
    for h in (OJO2, OJO10): pide(f'pa-{h}', ojo_limpio(O[h]), 'a', suyo(h)); pide(f'pv-{h}', ojo_limpio(O[h]), 'v', suyo(h))
    (tmp / 'l.json').write_text(json.dumps(L)); (tmp / 'r.json').write_text(json.dumps(R)); r = subprocess.run([sys.executable, Path(__file__).with_name('figuras.py'), tmp, tmp / 'r.json', tmp / 'l.json', esr, tmp / 'm', tmp / 'hd'], capture_output=True, text=True)
    if r.returncode: sys.exit(r.stderr[-1500:])
    HD = lambda n: lee(tmp / f'hd/{n}.png')[..., :3]; D = lambda h: O[h][..., :3]; S = {}
    # pulpo: el punto de la boca y las muestras planas del atlas, con los puntos de la DS
    o = D(OCTO); n = F.color(HD(f'v-{OCTO}'), o); n[76:100, 36:60] = fiel(HD(f'v-{OCTO}'), o)[76:100, 36:60]; g = cerca(o); n[:60, 68:] = g[:60, 68:]; n[60:, 104:] = g[60:, 104:]; S[OCTO] = n
    S[HACHA], S[FRBS], S[METAL] = F.color(HD(f'x-{HACHA}'), D(HACHA)), F.color(HD(f'v-{FRBS}'), D(FRBS)), F.color(HD(f'x-{METAL}'), D(METAL)); S[TELA1] = fiel(HD(f'v-{TELA1}'), D(TELA1))
    # tela con un ojo recortado: por separado, para que no se contagien
    q = lambda z: np.where(z[..., 3:] < 128, bordes.rellena(z[..., :3], z[..., 3] >= 128, 16), z[..., :3]); n, e = F.color(HD('tela'), q(tela)), F.color(HD('ojo'), q(ojo)); a = cerca(np.full(hueco.shape, 255., f32))
    v = bordes.gauss(bordes.gauss(F.sube(ojo[..., 3:])[..., 0], 3.2, 0, 'edge'), 2.2, 1, 'edge'); n[y0 * 4:y1 * 4, x0 * 4:] = e; a[y0 * 4:y1 * 4, x0 * 4:] = (v >= 128) * 255.; S[TELA] = np.dstack([bordes.rellena(n, a >= 128, 16), difumina(a, .8)])
    # boca de cinco fotogramas: el bigote y la perilla, iguales en todos
    oo = [D(h) for h in BOCAS]; base = F.color(HD(f'x-{BOCAS[0]}'), oo[0])
    for i, h in enumerate(BOCAS):
        c = lambda m: F.color(HD(f'{m}-{h}'), oo[i]); n = .5 * c('v') + .5 * c('x') if i == 1 else c('v' if i == 0 else 'x'); dif = np.any([np.abs(q - oo[0]).sum(2) > 0 for q in oo[1:4]], 0) if i == 0 else np.abs(oo[i] - oo[0]).sum(2) > 0
        z = np.clip(difumina(cerca(dif[..., None].astype(f32))[..., 0] * 255, 3) / 90, 0, 1)[..., None]; S[h] = n * z + base * (1 - z)
    # ojos de Kima: la pestana del modelo de dibujos, el resto del otro
    def ojos(ref, a, v): yy = np.mgrid[:32, :32][0]; m = Image.fromarray((((ref.max(2) < 75) & (yy >= 12)) * 255).astype(np.uint8)).resize((128, 128), 0).filter(ImageFilter.MaxFilter(13)).filter(ImageFilter.GaussianBlur(3)); m = np.asarray(m).astype(f32)[..., None] / 255; return tono(a * m + v * (1 - m), ref)
    S[OJO2] = tono(HD(f'pa-{OJO2}'), ojo_limpio(D(OJO2))); S[OJO8] = ojos(D(OJO8), HD(f'a-{OJO8}'), HD(f'v-{OJO8}')); S[OJO10] = ojos(ojo_limpio(D(OJO10)), HD(f'pa-{OJO10}'), HD(f'pv-{OJO10}'))
    for h in (OJO2, OJO10): ab = np.asarray(im(S[h]).filter(ImageFilter.MinFilter(9)).filter(ImageFilter.MaxFilter(9))).astype(f32); m = masc([(13, 15.5, 16.5, 19.6)], (128, 128), 1); S[h] = S[h] * (1 - m) + ab * m
    # falda: las rayas, por columnas de la DS
    o = D(FALDA); r = np.asarray(im(cerca(o)).filter(ImageFilter.GaussianBlur(.7))).astype(f32); m = masc([(51, 34, 64, 61)], (256, 256), .5); S[FALDA] = tono(HD(f'a-{FALDA}'), o) * (1 - m) + r * m
    # soldado: la bota del otro modelo y la oreja dibujada sobre los puntos de la DS
    o = D(SOLB); m = masc([(24.5, 44, 36.5, 62.5)], (256, 256), 1.2); a = tono(HD(f'a-{SOLB}') * (1 - m) + HD(f'v-{SOLB}') * m, o); m = masc([(38, 1, 45, 8)], (256, 256), 2); a = a * (1 - m) + np.array([255, 214, 156], f32) * m
    k = 32; q = Image.new('L', (1024, 384), 0); d = ImageDraw.Draw(q); P = np.array([(40.7, 7.0), (40.45, 5.8), (40.4, 4.6), (40.5, 3.4), (41.1, 2.6), (42.0, 2.35), (42.8, 2.8), (43.0, 3.7), (42.5, 4.6), (41.6, 5.0)]); pt = []
    for i in range(len(P) - 1):
        p0, p1, p2, p3 = P[max(i - 1, 0)], P[i], P[i + 1], P[min(i + 2, len(P) - 1)]; pt += [.5 * (2 * p1 + (p2 - p0) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t * t + (3 * p1 - p0 - 3 * p2 + p3) * t ** 3) for t in np.linspace(0, 1, 24)]
    for i, (x, y) in enumerate(pt): g = .36 * np.sin(np.pi * (.12 + .76 * i / len(pt))) ** .6; x -= 20; d.ellipse(((x - g) * k, (y - g) * k, (x + g) * k, (y + g) * k), fill=255)
    q = np.asarray(q.resize((128, 48), Image.BOX)).astype(f32)[..., None] / 255; z = a[:48, 80:208]; a[:48, 80:208] = z * (1 - q) + np.array([176, 124, 78], f32) * q; S[SOLB] = a
    # guantelete: bandas rectas, y la gema como un circulo partido por el espejo
    o = D(GUANTE); t = o.copy(); t[16, 1:4] = t[15, 1:4]; t[18, :4] = t[12, :4]; W, H = 64, 128; hor = cerca(np.asarray(im(np.pad(t[:, :10], ((0, 0), (0, 4), (0, 0)), 'edge')).resize((56, 32), Image.BICUBIC)).astype(f32))[:, ::4][:, :40]
    hor = np.asarray(im(np.pad(hor, ((4, 4), (0, 0), (0, 0)), 'edge')).filter(ImageFilter.GaussianBlur(.7))).astype(f32)[4:-4]; a = tono(HD(f'v-{GUANTE}'), o); m = masc([(10, 0, 16, 6), (0, 26, 10, 32)], (W, H), .6); a = a * (1 - m) + tono(HD(f'a-{GUANTE}'), o) * m
    m = masc([(0, 0, 10, 26)], (W, H), .6); m[:4, :38] = 1; a[:, :40] = a[:, :40] * (1 - m[:, :40]) + hor * m[:, :40]; a[124:, 40:] = np.asarray(im(o).resize((W, H), Image.BICUBIC)).astype(f32)[124:, 40:]; a[:3, 40:] = a[3, 40:]; a[124:, :40] = 189
    y, x = np.mgrid[:1024, :512]; rr = np.hypot((x + .5) / 32 - 16, (y + .5) / 32 - 13)
    for rad, col in ((3.0, (140, 33, 38)), (2.1, (181, 187, 187))): q = np.asarray(Image.fromarray(((rr < rad) * 255).astype(np.uint8)).resize((64, 128), Image.BOX)).astype(f32)[..., None] / 255; a = a * (1 - q) + np.array(col, f32) * q
    S[GUANTE] = a; sal.mkdir(parents=True, exist_ok=True)
    for h, n in S.items(): im(n if n.shape[2] == 4 else np.dstack([n, np.full(n.shape[:2], 255)])).save(sal / f'{h}.png')
    print(len(S), 'texturas en', sal)


TELA_M = 'v'
if __name__ == '__main__': main()
