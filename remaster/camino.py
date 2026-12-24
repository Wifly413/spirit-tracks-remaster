"""camino.py <texturas/terreno> [salida]: el camino empedrado de la aldea (fr_rdf_*), once piezas pintadas como un conjunto.

Las piezas comparten un empedrado que continúa de una a otra, el bordillo entra y sale siempre por el mismo sitio y
la hierba es la del paquete (cde56b1bd1b0e686), así que no quedan cortes entre ellas. La forma y el orden de los
colores siguen al original. Unidades: las 32 de la textura de la DS."""
import sys
from multiprocessing import Pool
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw
from scipy import ndimage as nd
from hilos import cuantos

N, SS, M = 512, 2, 4                     # lado final, sobremuestreo, margen (unidades)
K = N * SS // 32                         # puntos por unidad al pintar
W = (32 + 2 * M) * K
MOR, AZU, AMA, VER, NAR, MAR = [np.array(c, float) for c in
    ((180, 128, 178), (88, 138, 206), (232, 184, 74), (146, 184, 74), (216, 112, 58), (152, 118, 72))]
# cada pieza: huella, un punto de hierba, cortes del bordillo (exterior, interior), colores y esquinas extra {tramo: (lado, punto)}
P = {
 'a':  ('b3b80f1f60f4b7e1', (.5, 16), [((6.5,0),(13.5,0)), ((4.8,8),(12.4,8)), ((4.6,16),(12.4,16)), ((6.6,21),(13.8,21)), ((7.6,26),(14.6,26)), ((6.5,32),(13.5,32))], [MOR,AZU,AMA,VER,NAR], {}),
 'b':  ('a18e70de1d91460d', (16, 31.5), [((0,27.5),(0,20)), ((8,27.6),(8,20.8)), ((12.6,29),(12.6,21.3)), ((19.5,29),(19.5,20.6)), ((25,27.2),(25,19.4)), ((32,27.5),(32,20))], [AZU,MOR,VER,NAR,AMA], {}),
 'c':  ('8da429cd512fc4ab', (31.5, 16), [((28,0),(20.5,0)), ((26.8,8),(18.6,8)), ((27.2,15.6),(18.6,16)), ((29,21),(21.6,22)), ((28,32),(20.5,32))], [MOR,NAR,AMA,AZU], {}),
 'd':  ('682cc2ad4d2d8d41', (16, .5), [((0,4.5),(0,11.5)), ((9,2.7),(9.4,11.2)), ((16,1.9),(16,9.8)), ((21,2.1),(21,9.5)), ((25.4,3),(25.4,10.4)), ((32,4.5),(32,11.5))], [MOR,AZU,AMA,NAR,VER], {}),
 'ab': ('22138feff0e44935', (.5, 31.5), [((6.5,0),(13.5,0)), ((5.5,4),(13.5,4)), ((4.5,11),(14,10.5)), ((5.5,20),(14.8,17)), ((14.5,28.3),(18,20)), ((22.5,28.8),(22.5,20.4)), ((28.4,28),(28.4,20)), ((32,27.5),(32,20))], [NAR,AMA,AZU,MOR,VER,AMA,NAR], {3:(0,(8.8,25))}),
 'bc': ('55babe07073693a6', (31.5, 31.5), [((28,0),(20.5,0)), ((28.2,7),(20.4,7)), ((29,13),(19.4,12.4)), ((23.5,26.8),(15.5,16.8)), ((13,28.4),(11.6,19.6)), ((4,28),(4,20.2)), ((0,27.5),(0,20))], [NAR,AMA,MOR,AZU,VER,NAR], {2:(0,(29.2,21))}),
 'cd': ('86a784a809de20f0', (31.5, .5), [((0,4.5),(0,11.5)), ((7,3.6),(7.4,10.9)), ((11.6,2.2),(11.4,10.9)), ((19,3.8),(15.4,12.6)), ((25.6,12.6),(18.8,16.8)), ((27.4,18),(20.2,20.6)), ((28.2,28),(20.4,28)), ((28,32),(20.5,32))], [NAR,VER,MAR,MOR,AMA,AZU,MAR], {}),
 'da': ('f7b92c4839e190b1', (.5, .5), [((32,4.5),(32,11.5)), ((24,3.5),(24,11.3)), ((16.2,2),(16.6,10.9)), ((4.9,7.6),(13.8,12.4)), ((4,15),(12.9,15.6)), ((4.9,25),(13.4,25)), ((6.5,32),(13.5,32))], [AMA,VER,NAR,MAR,MOR,AZU], {2:(0,(7.2,2.6))}),
 'i0': ('35411e48af6b89bd', (.5, .5), [((6.5,0),(13.5,0)), ((6.2,3.5),(14.2,7)), ((4.4,4.5),(5,12.2)), ((0,4.5),(0,11.5))], [MAR,MOR,AMA], {1:(1,(12.2,11.9))}),
 'i1': ('2b84f4f7d9e2b103', (31.5, 31.5), [((28,32),(20.5,32)), ((27.8,28.4),(20,25.6)), ((29,27.5),(27.5,19.5)), ((32,27.5),(32,20))], [NAR,AZU,AMA], {1:(1,(21.3,20))}),
 'i2': ('b0f2f4a80316be86', (31.5, .5), [((28,0),(20.5,0)), ((27.8,3.7),(19.8,7.6)), ((29.2,4.5),(27.6,12.1)), ((32,4.5),(32,11.5))], [NAR,MOR,AZU], {1:(1,(21.2,12))}),
}
rng = np.random.default_rng(7)
yy, xx = (np.mgrid[:W, :W] + .5) / K - M

def suave(a, b, v): t = np.clip((v - a) / (b - a), 0, 1); return t * t * (3 - 2 * t)
def ruido(s, seed, ani=(1, 1)):
    """Ruido que se repite cada pieza, en unidades: media 0, desviación 1."""
    n = 32 * K; r = np.random.default_rng(seed).standard_normal((n // 4, n // 4))
    r = nd.gaussian_filter(r, (s * K / 4 * ani[1], s * K / 4 * ani[0]), mode='wrap'); r /= r.std()
    i = ((yy * K).astype(int) % n) // 4; j = ((xx * K).astype(int) % n) // 4
    return nd.gaussian_filter(r[i, j], 2)
GRAN, GRUE, TRAZO, TEMB = ruido(.22, 1), ruido(1.6, 2), ruido(.16, 3, (6, 1)), ruido(.8, 4)
LX, LY = -.6, -.8                        # luz desde arriba a la izquierda, como en las demás
def relieve(h): g = np.gradient(h); return -(g[1] * LX + g[0] * LY)

def semillas(r, base=None):
    """Piedras repartidas con separación mínima, en un plano que se repite; con base, solo cambia las del centro."""
    s = [p for p in base if min(p[0], p[1], 32 - p[0], 32 - p[1]) < 9.2] if base is not None else []
    for _ in range(6000):
        p = r.uniform(0, 32, 2)
        if base is not None and min(p[0], p[1], 32 - p[0], 32 - p[1]) < 9.2: continue
        if all(np.hypot(*((np.abs(p - q) + 16) % 32 - 16) * (.86, 1.12)) > 5.9 for q in s): s.append(p)
    return np.array(s)
def celdas(s):
    """(dueña, distancia a la junta) de cada punto."""
    n = len(s); q = np.concatenate([s + (i, j) for i in (-32, 0, 32) for j in (-32, 0, 32)]); ident = np.tile(np.arange(n), 9)
    x, y = xx + TEMB * .22, yy + GRUE * .22
    cerca = np.where((q > -M - 8).all(1) & (q < 40 + M).all(1))[0]; q, ident = q[cerca], ident[cerca]
    d = np.full((2,) + x.shape, np.inf, np.float32); i1 = np.zeros(x.shape, np.int16); i2 = i1.copy()   # las dos piedras mas cercanas; una a una, que todas juntas no caben en un PC con poca memoria
    for k, (a, b) in enumerate(q):
        m = np.hypot((x - a) * .86, (y - b) * 1.12).astype(np.float32); u = m < d[0]; v = ~u & (m < d[1])
        i2 = np.where(u, i1, np.where(v, k, i2)).astype(np.int16); d[1] = np.where(u, d[0], np.where(v, m, d[1])); i1[u] = k; d[0][u] = m[u]
    sep = np.hypot(*((q[i1] - q[i2]) * (.86, 1.12)).transpose(2, 0, 1))
    return ident[i1], np.abs(d[1] ** 2 - d[0] ** 2) / (2 * sep), q[i1]
BASE = semillas(rng)
BORDE = celdas(BASE)
def franja(): return (np.minimum(np.abs(xx), np.abs(xx - 32)) < .1) | (np.minimum(np.abs(yy), np.abs(yy - 32)) < .1)
def empedrado(k):
    """El empedrado de una pieza: en los bordes es siempre el mismo; las piedras del centro cambian."""
    f = franja() & (xx > -.1) & (xx < 32.1) & (yy > -.1) & (yy < 32.1)
    for t in range(40):
        s = semillas(np.random.default_rng(100 * k + t), BASE) if k else BASE
        c = celdas(s)
        if np.abs(c[1] - BORDE[1])[f].max() < 1e-3: break
    else: s, c = BASE, BORDE
    ident, junta, centro = c; r = np.random.default_rng(55)
    # tono por piedra, según su sitio en el plano que se repite: las del borde coinciden en todas las piezas
    h = np.modf(np.abs(np.sin(np.round(centro[..., 0] % 32, 2) * 12.99 + np.round(centro[..., 1] % 32, 2) * 78.23) * 43758.5))[0]
    h2 = np.modf(h * 91.7)[0]
    alto = suave(.28, 1.75, junta)
    dx, dy = xx - centro[..., 0], yy - centro[..., 1]
    ang = h * 6.28; plano = np.tanh((dx * np.cos(ang) + dy * np.sin(ang) + (h2 - .5) * 1.6) * 3)   # una faceta ancha por piedra
    luz = relieve(nd.gaussian_filter(alto, K * .16)) * K
    piedra = np.array([224, 222, 217.]) + (h[..., None] - .5) * (22, 22, 26) + (h2[..., None] - .5) * (8, 0, -10)
    piedra = piedra + (plano * 4 + TRAZO * 2.2 + GRUE * 2.6 + GRAN * 1.3)[..., None]
    piedra = piedra + (np.clip(luz, 0, 1.1) * 21)[..., None] - (np.clip(-luz, 0, 1.1) * 30)[..., None] * (1, 1.02, .9)
    mortero = np.array([160, 150, 143.]) + (GRAN * 4 + GRUE * 5)[..., None]
    m = suave(.16, .42, junta + GRAN * .03)[..., None]
    return mortero + (piedra - mortero) * m
def poligono(p):
    im = Image.new('L', (W, W)); ImageDraw.Draw(im).polygon([((x + M) * K, (y + M) * K) for x, y in p], fill=255); return np.asarray(im) > 127

def pieza(k, nombre, hierba):
    _, pt, cortes, col, extra = P[nombre]
    tramos = []
    for i, c in enumerate(col):
        (e0, i0), (e1, i1) = cortes[i], cortes[i + 1]
        p = [e0] + ([extra[i][1]] if i in extra and extra[i][0] == 0 else []) + [e1, i1] + ([extra[i][1]] if i in extra and extra[i][0] == 1 else []) + [i0]
        tramos.append((p, c))
    for (e, i), v in ((cortes[0], col[-1]), (cortes[-1], col[0])):      # lo que sigue fuera: la pieza vecina
        d = (0, -M - 1) if e[1] == 0 else (0, M + 1) if e[1] == 32 else (-M - 1, 0) if e[0] == 0 else (M + 1, 0)
        q = [e, (e[0] + d[0], e[1] + d[1]), (i[0] + d[0], i[1] + d[1]), i]
        tramos.append((q, v))
    tira = np.zeros((W, W), bool)
    for p, _ in tramos: tira |= poligono(p)
    tira = nd.binary_closing(np.pad(tira, 8, mode='edge'), iterations=3)[8:-8, 8:-8]
    lab, _ = nd.label(~tira); verde = lab == lab[int((pt[1] + M) * K), int((pt[0] + M) * K)]
    bloque = np.zeros((W, W)); color = np.zeros((W, W, 3)); dist = np.zeros((W, W))
    for p, c in tramos:                                                 # cada loseta, con las esquinas redondeadas
        m = nd.distance_transform_edt(poligono(p)) / K
        m = nd.gaussian_filter(np.minimum(m, 1.2), K * .62); red = m > .36
        d = nd.distance_transform_edt(red) / K
        w = red & (d > dist); dist[w] = d[w]; color[w] = c
    d = dist + (TEMB * .05 + GRAN * .02) * (dist > 0)
    alto = suave(0, 1.9, d) ; luz = relieve(nd.gaussian_filter(alto, K * .2)) * K
    loseta = color * (1 + (TRAZO * .025 + GRUE * .045 + GRAN * .012))[..., None]
    loseta = loseta + (np.clip(luz, 0, 1)[..., None]) * (255 - loseta) * .42 - np.clip(-luz, 0, 1)[..., None] * loseta * .36
    brillo = suave(.9, 1.5, d) * suave(.35, 1.1, GRUE + TRAZO * .35)      # esmalte: un reflejo suelto, pintado
    loseta = loseta + brillo[..., None] * (255 - loseta) * .24
    hondo = np.array([92, 78, 70.]) + (GRAN * 4)[..., None]
    loseta = hondo + (loseta - hondo) * suave(.02, .16, d)[..., None]
    cerca = nd.distance_transform_edt(~(tira)) / K                      # hacia la hierba y hacia las piedras
    i = ((yy * K).astype(int) % (32 * K)); j = ((xx * K).astype(int) % (32 * K))
    cesped = hierba[i, j]; lum = cesped.mean(2); lum = (lum - nd.gaussian_filter(lum, K * .6)) / 14
    cesped = cesped * (1 - .40 * (1 - suave(0, 1.5, cerca + lum * .10)))[..., None] * (1, 1, .97)
    piso = empedrado(k) * (1 - .26 * (1 - suave(0, 1.5, cerca)))[..., None]
    fondo = np.where(verde[..., None], cesped, piso)
    # la junta bajo el bordillo: oscura, y mordida por briznas en el lado de la hierba
    muerde = suave(.35, 1.1, lum + TEMB * .5) * (nd.distance_transform_edt(~verde) / K < .75)
    junto = hondo * np.where(verde[..., None], (.8, 1.0, .6), 1.)
    pie = (1 - suave(0, .28, cerca))[..., None]
    out = fondo + (junto - fondo) * pie * .75
    sobre = suave(.0, .10, dist)[..., None]
    out = out * (1 - sobre) + loseta * sobre
    out = np.where(tira[..., None] & (dist == 0)[..., None], hondo * .95, out)
    out = out + (cesped * .92 - out) * muerde[..., None] * .9
    a, b = M * K, (M + 32) * K
    out = out[a:b, a:b].reshape(N, SS, N, SS, 3).mean((1, 3))
    return np.clip(out + .5, 0, 255).astype(np.uint8)

def hacer(k, n, h): return n, pieza(k, n, h)
def main():
    terreno = Path(sys.argv[1]); salida = Path(sys.argv[2]) if len(sys.argv) > 2 else terreno
    h = Image.open(terreno / 'cde56b1bd1b0e686.png').convert('RGB').resize((32 * K, 32 * K), Image.BICUBIC)
    h = np.asarray(h).astype(float)
    with Pool(cuantos(6, 1.6)) as pool:
        for n, im in pool.starmap(hacer, [(k, n, h) for k, n in enumerate(P)], 1):
            Image.fromarray(im).convert('RGBA').save(salida / (P[n][0] + '.png'))
    print(len(P), 'piezas del camino en', salida)
if __name__ == '__main__': main()
