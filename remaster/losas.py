"""Losas talladas de la villa del bosque, calcadas del original en puntos de la DS. Lo usa escenario.py.

Cada losa es un mapa de alturas: cara lisa, surcos y canto gastado. El color de la cara, del surco y del canto sale del original por
separado (media solo entre puntos de la misma clase), así el musgo y las manchas quedan donde estaban y no se mezclan con el surco."""
import numpy as np
from scipy import ndimage as nd
from escenario import leer, reducir, ampliar, ruido, suave, LUM

def a_linea(X, Y, p):
    """Distancia a una línea quebrada."""
    d = np.full(X.shape, 1e9, np.float32)
    for (ax, ay), (bx, by) in zip(p, p[1:]):
        ux, uy = bx - ax, by - ay; t = np.clip(((X - ax) * ux + (Y - ay) * uy) / (ux * ux + uy * uy + 1e-9), 0, 1); d = np.minimum(d, np.hypot(X - ax - t * ux, Y - ay - t * uy))
    return d
def marco(X, Y, x0, y0, x1, y1, r):
    """Distancia con signo a un rectángulo de esquinas redondas (negativa dentro)."""
    qx, qy = np.abs(X - (x0 + x1) / 2) - (x1 - x0) / 2 + r, np.abs(Y - (y0 + y1) / 2) - (y1 - y0) / 2 + r
    return np.hypot(np.maximum(qx, 0), np.maximum(qy, 0)) + np.minimum(np.maximum(qx, qy), 0) - r
def rombo(X, Y, cx, cy, a, b, r):
    """Rombo de semiejes a y b con las puntas redondeadas (negativa dentro)."""
    s = a * b / np.hypot(a, b); return (np.sqrt(((X - cx) / a) ** 2 + r) + np.sqrt(((Y - cy) / b) ** 2 + r) - 1 - np.sqrt(r) * .6) * s

def cuadros(X, Y):                                                       # field1_b0: marco, cuadrado interior y gancho
    return [(np.abs(marco(X, Y, 6, 5.5, 26.9, 24.5, 2.6)), .62, 1.), (np.abs(marco(X, Y, 11.9, 11.7, 21.3, 19.5, 1.3)), .58, 1.),
            (a_linea(X, Y, [(15.6, 15.4), (18.6, 15.4), (18.9, 15.8), (18.9, 17.2)]), .56, 1.)]
def triangulos(X, Y):                                                    # field1_b1: la V grande, el triángulo colgado y los dos de las esquinas
    return [(a_linea(X, Y, [(3.2, 4.6), (7.6, 12.8), (12.4, 21.2), (16.7, 29)]), .55, 1.), (a_linea(X, Y, [(28.4, 5.6), (25.4, 10.8), (22.4, 17), (19.6, 23), (16.9, 28.6)]), .55, 1.),
            (a_linea(X, Y, [(9.6, 7.6), (22.2, 7.6), (16.6, 18.2), (9.6, 7.6)]), .48, .85),
            (a_linea(X, Y, [(5.6, 18.2), (10.9, 26.8), (5.8, 26.6), (5.6, 18.2)]), .48, .85), (a_linea(X, Y, [(27.2, 18.4), (21.6, 27.1), (27, 27), (27.2, 18.4)]), .48, .85)]

def losa(h, origen, k=16):
    p = reducir(leer(origen / f'{h}.png'), 4)[..., :3]; n = 32 * k; z = int(h[:4], 16) % 500 + 100; Y, X = (np.mgrid[:n, :n].astype(np.float32) + .5) / k
    X = X + ruido(n, n, 1.5 * k, z + 1) * .13 + ruido(n, n, .22 * k, z + 2) * .035; Y = Y + ruido(n, n, 1.5 * k, z + 3) * .13 + ruido(n, n, .22 * k, z + 4) * .035        # pulso de la talla
    if h == 'fa62bf955f193af5':                                          # f1_hnf: cuatro rombos con hueco y bandas alrededor
        R = [(16.3, 9, 7.3, 6.1), (7.6, 16.6, 6.6, 5.9), (24.4, 16.4, 6.6, 5.9), (16.1, 23.7, 7.3, 6.1)]; cara = np.min([rombo(X, Y, cx, cy, a, b, .012) for cx, cy, a, b in R], 0)
        hueco = np.min([rombo(X, Y, cx, cy, a * .42, b * .44, .02) for cx, cy, a, b in R], 0); L = np.abs(X - 16) + np.abs(Y - 16)
        banda = np.minimum(np.abs(L - 19.4) - 1.75, np.abs(L - 26.2) - 1.7) / 1.414; cara = np.minimum(cara, banda); hundido = np.maximum(suave(-.25, .35, cara), 1 - suave(-.35, .30, hueco)); canto = np.zeros_like(X)
        fondo_hueco = 1 - suave(-.35, .30, hueco); alto = 1 - suave(-1.0, .5, cara) * .9 - fondo_hueco * .75; hondo = .34
    else:
        hundido = np.zeros_like(X); alto = np.ones_like(X); desgaste = np.clip(1 + ruido(n, n, 1.1 * k, z + 5) * .22, .45, 1.4)
        for d, w, f in (cuadros if h == '4caef77058b4e772' else triangulos)(X, Y):
            s = (1 - suave(w * .55, w * 1.25, d / desgaste)) * f * np.clip(desgaste, 0, 1.1); hundido = np.maximum(hundido, s); alto -= .55 * np.exp(-(d / (w * 1.25)) ** 2) * f * np.clip(desgaste, .5, 1.1)
        b = marco(X, Y, .75, .75, 31.35, 31.25, 2.6) + ruido(n, n, .7 * k, z + 6) * .22; canto = suave(-.25, .3, b); alto = alto - suave(-1.5, .5, b) * .9; hondo = .42
    hundido = np.clip(hundido, 0, 1)
    # color de cada clase, sacado del original sin mezclarlas
    def clase(m, s):
        q = np.clip((reducir(m[..., None], k)[..., 0] - .30) / .5, 0, 1) ** 2 + 1e-4; lej = nd.gaussian_filter(q, 4) + 1e-6; cer = nd.gaussian_filter(q, s); c = nd.gaussian_filter(p * q[..., None], (s, s, 0)); cl = nd.gaussian_filter(p * q[..., None], (4, 4, 0))
        return ampliar(((c + cl * .06) / (cer + lej * .06)[..., None]).astype(np.float32), k)
    cara_, surco, rim = clase((1 - hundido) * (1 - canto), 1.15), clase(hundido * (1 - canto), 1.2), clase(canto, 1.1) if canto.any() else 0
    surco = surco * np.clip(1 - hondo * .55, .5, 1); c = cara_ + (surco - cara_) * hundido[..., None]
    if canto.any(): c = c + (rim * .74 - c) * canto[..., None]
    # relieve con la luz arriba a la izquierda, poros, vetas y algún desconchón
    alto = nd.gaussian_filter(alto, 1.1) + ruido(n, n, 5, z + 7) * .006 + ruido(n, n, 14, z + 8) * .012; gy, gx = np.gradient(alto); luz = np.clip(-(gx + gy) * k * .30, -1, 1) * -1
    c = c * (1 + luz * np.where(luz > 0, .22, .34))[..., None]
    poro = ruido(n, n, 1.0, z + 9); poro = np.minimum(poro + 1.5, 0) * 3.4 + np.maximum(poro - 2., 0) * 2; veta = ruido(n, n, 2.2, z + 10) * 1.7 + ruido(n, n, 7, z + 11) * 2.6 + ruido(n, n, .8, z + 12) * 1.4
    lasca = suave(2.05, 2.45, ruido(n, n, .34 * k, z + 13) + ruido(n, n, 1.6 * k, z + 14) * .55) * (1 - canto); borde_l = nd.gaussian_filter(lasca, 1.2); ly, lx = np.gradient(borde_l)
    c = c + (poro + veta)[..., None] * (1, .98, .86) * (c @ LUM[:3])[..., None] / 170 - lasca[..., None] * (13, 14, 14) + np.clip((lx + ly) * 130, -16, 16)[..., None] * -1
    # el musgo, donde el original verdea: cojines menudos en lugar de una mancha
    m = ampliar(nd.gaussian_filter(np.clip((p[..., 1] - p[..., 0] - 6) / 26, 0, 1), .8)[..., None], k)[..., 0]
    if m.max() > .25:
        v = np.clip(m + (hundido - .5) * .25 + ruido(n, n, 6, z + 15) * .13 + ruido(n, n, 2.4, z + 16) * .10, 0, 1); v = suave(.42, .62, v); vy, vx = np.gradient(nd.gaussian_filter(v + ruido(n, n, 2.4, z + 16) * .10 * v, 1.2))
        c = c + v[..., None] * ((ruido(n, n, 1.3, z + 17) * 5 + ruido(n, n, 2.8, z + 18) * 6)[..., None] * (.9, 1.1, .5) + (-4, 3, -12)) + np.clip((vx + vy) * 170, -24, 24)[..., None] * (.9, 1, .6) - (nd.gaussian_filter(v, 3) * (1 - v) * 24)[..., None]
    dif = nd.gaussian_filter(p - reducir(c, k), (.9, .9, 0), mode='nearest'); return c + ampliar(np.clip(dif, -20, 20).astype(np.float32), k) * .8
