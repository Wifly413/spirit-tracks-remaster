"""escenario.py <textures> [salida] [huella o grupo ...]: decorado HD de la aldea y del recorrido en tren.

Dos caminos, siempre con el dibujo original como plantilla:
  trazo()   casas, piedras, plantas, madera y roca: se parte del paquete 4x y se repasa siguiendo sus propias líneas (alisado a
            lo largo del trazo y contraste a través de él), más el grano del material. No añade ni mueve formas.
  playa     el borde de hierba, la arena y la orilla se pintan con la misma hierba que el prado (cde56b1bd1b0e686).
El color medio de cada punto de la DS se conserva. El alfa es binario, menos en la espuma, que lo tenía suave."""
import sys
from multiprocessing import Pool
from pathlib import Path
import numpy as np
from PIL import Image
from scipy import ndimage as nd

# huella: (aumento, repite en x, repite en y, material, fuerza del grano). Si repite o no lo dice repite.py, que lo lee de los modelos
T = {
 'plantas': {'9925bfc78109af36': (8, 0, 0, 'trazo', 3)},
 'piedra': {'7fa087a643f2f486': (16, 0, 0, 'roca', 5), '0ced7b58b46595b0': (8, 0, 0, 'roca', 5)},
 'casas': {'81cc223203fb7505': (16, 1, 0, 'trazo', 3), 'f84c2e1d4bf5e5e3': (16, 1, 0, 'trazo', 3), 'bbc3ea872922998e': (8, 0, 1, 'roca', 3), '6c0cf43119cde5ab': (8, 1, 1, 'trazo', 2), '7ab06994bc151286': (16, 0, 0, 'trazo', 3)},
 'objetos': {'43b0d0862135ec13': (16, 0, 0, 'trazo', 4), 'c993dcf991fcb76b': (16, 0, 0, 'trazo', 3), '7b4b929894c19eb5': (16, 0, 0, 'trazo', 2), 'e180940c5e7d3c2b': (16, 0, 0, 'trazo', 3), 'feb9bd635732ddcc': (16, 0, 0, 'trazo', 3)},
 'tren': {'730a708b42f4bc60': (8, 1, 1, 'roca', 4), 'b0518574d88f6394': (8, 1, 0, 'trazo', 2), '0af46731c00e4c0e': (8, 0, 1, 'roca', 4), '4a8f935f0e975859': (8, 1, 1, 'trazo', 2), '28455bbb651e7754': (8, 0, 0, 'trazo', 2), 'ce1fddd803491111': (16, 1, 0, 'trazo', 3)},
 'orilla': {'572a22c4a7ddbcb4': (16, 1, 0, 'trazo', 2)},
 'villa': {'b59c1a0e3baea6df': (8, 0, 0, 'roca', 4), '6fab87545d469c91': (8, 0, 0, 'roca', 4), 'a186d4c7a80f6f74': (16, 0, 0, 'mota', 6), 'a99ad4e8c2b8c138': (16, 0, 0, 'trazo', 3), '4b8a68c699414a0d': (16, 0, 0, 'mota', 5),
  '9134df24e11e4bde': (16, 0, 0, 'roca', 4), 'dd761d7c3817a3be': (16, 0, 0, 'trazo', 3), '45353153331358fe': (16, 0, 0, 'trazo', 3), '50c9306cafa805bb': (16, 0, 1, 'roca', 4), '45bc38e0e67826f3': (16, 0, 1, 'roca', 4),
  'cc7c2810a7038c0f': (16, 1, 0, 'roca', 4), '984f9affd4c6e7e6': (16, 1, 1, 'roca', 4), '200c01b5ae7c75b3': (8, 0, 0, 'roca', 3), '13d69668c733adac': (16, 0, 0, 'roca', 4), 'd4affd8f36df33ec': (16, 0, 0, 'liston', 3), '2e1de7e8fc8d104d': (16, 0, 0, 'trazo', 3)},
 'bosque': {'78874777b09f74a8': (8, 0, 0, 'trazo', 3), '638abf39eea2057d': (8, 0, 0, 'trazo', 3)},
 'nieve': {'0d987d29869c7e54': (16, 1, 1, 'mota', 2), '952b5ec8bebdea26': (16, 0, 1, 'mota', 2), 'e1df7093f11ad930': (16, 0, 0, 'mota', 2), 'c284ef31d6666cd2': (16, 0, 0, 'mota', 2), '8850b4cfd712653f': (16, 1, 1, 'mota', 2),
  '47d6ac148cada29a': (16, 1, 1, 'roca', 4), 'c672815abc5fb9b7': (16, 1, 1, 'roca', 3), '4d02c1e006b34a2f': (16, 1, 0, 'roca', 3), '16c7b4f190d957da': (16, 1, 1, 'roca', 3), '9eed0e26d4d6e837': (16, 1, 0, 'roca', 3),
  '990ca1febcd114cf': (16, 1, 0, 'roca', 4), '9ceccf582e0187a4': (16, 0, 0, 'roca', 4), '14b305e1d4f99471': (8, 0, 0, 'trazo', 3), '94f6ea8b102dc61b': (8, 1, 0, 'trazo', 3), 'e4614c065f9b9f83': (8, 0, 0, 'roca', 4)},
 'islas': {'d427652c9ae87bf6': (16, 0, 1, 'trazo', 3), 'e2f7ff58bee191d9': (16, 1, 0, 'trazo', 3), '8873b1ee4926662d': (16, 1, 1, 'mota', 3), '094c8573b56e336a': (16, 0, 1, 'trazo', 3), '86c4d1f3d33fef65': (16, 1, 0, 'trazo', 3),
  '8a1094dc1bc306a8': (16, 1, 0, 'roca', 4), '086e2cfcbc866f1d': (8, 0, 0, 'trazo', 3), '6c1606c4f7c03c74': (8, 0, 0, 'trazo', 3), '22ce039916d41ced': (16, 0, 0, 'trazo', 3), 'd3aafed44de82240': (8, 0, 0, 'trazo', 3)},
 'fuego': {'83231d853602808d': (16, 1, 1, 'roca', 5), '8cfdae96fc3bbc20': (16, 0, 1, 'roca', 5), 'ed7d4843e73a1393': (16, 0, 0, 'roca', 5), '0a11cf7b3b3c7850': (16, 0, 0, 'roca', 5), '3e524fd034387702': (16, 1, 0, 'roca', 5),
  'af01f63352dd8a22': (16, 1, 0, 'roca', 4), 'c9d0c38f32658b04': (16, 1, 0, 'roca', 4), '0e39e3a8dd8a2eee': (16, 1, 1, 'roca', 4), 'e62e3f51e14166b2': (16, 1, 0, 'roca', 4),
  '71c1dcd6d1a852e9': (16, 1, 0, 'roca', 4), '073b802d1d2b0360': (16, 0, 0, 'roca', 4), 'fc275f01afe0253f': (16, 1, 0, 'roca', 4), '0ea4be697d512a4b': (8, 0, 0, 'roca', 4), '9303ea5c387b0a09': (8, 0, 0, 'roca', 4)},
}
LUM = np.array([.30, .59, .11, 0], np.float32)

def suave(a, b, v): t = np.clip((v - a) / (b - a), 0, 1); return t * t * (3 - 2 * t)
def leer(p): return np.asarray(Image.open(p).convert('RGBA')).astype(np.float32)
def ampliar(a, k):
    """Aumento entero con el centro de cada punto en su sitio."""
    h, w = a.shape[:2]; y = (np.arange(h * k) + .5) / k - .5; x = (np.arange(w * k) + .5) / k - .5
    yy, xx = np.meshgrid(y, x, indexing='ij')
    return np.stack([nd.map_coordinates(a[..., c], (yy, xx), order=3, mode='nearest') for c in range(a.shape[2])], -1).astype(np.float32)
def reducir(a, k): h, w = a.shape[:2]; return a.reshape(h // k, k, w // k, k, -1).mean((1, 3))
def g(a, s): return nd.gaussian_filter(a, (s, s) + (0,) * (a.ndim - 2), mode='nearest')
def toma(a, y, x):
    """Muestreo bilineal de todos los canales a la vez."""
    h, w = a.shape[:2]; y = np.clip(y, 0, h - 1.001); x = np.clip(x, 0, w - 1.001); j = y.astype(np.int32); i = x.astype(np.int32)
    fy = (y - j).astype(np.float32)[..., None]; fx = (x - i).astype(np.float32)[..., None]; q = a.reshape(h * w, -1); n = j * w + i
    return (q[n] * (1 - fx) + q[n + 1] * fx) * (1 - fy) + (q[n + w] * (1 - fx) + q[n + w + 1] * fx) * fy
def rellenar(rgb, hay):
    """El color de lo transparente: el del punto visible más cercano, para que no salga un halo."""
    i = nd.distance_transform_edt(~hay, return_distances=False, return_indices=True); return rgb[i[0], i[1]]

def direccion(a, s):
    """Dirección del trazo en cada punto (tangente unitaria) y cuánto trazo hay (0 a 1)."""
    xx = yy = xy = 0
    for c in range(a.shape[2]):
        gx, gy = nd.sobel(a[..., c], 1, mode='nearest'), nd.sobel(a[..., c], 0, mode='nearest'); xx = xx + gx * gx; yy = yy + gy * gy; xy = xy + gx * gy
    xx, yy, xy = (nd.gaussian_filter(v, s, mode='nearest') for v in (xx, yy, xy))
    d = np.sqrt((xx - yy) ** 2 + 4 * xy * xy) + 1e-6; ang = .5 * np.arctan2(2 * xy, xx - yy)
    return -np.sin(ang), np.cos(ang), (d / (xx + yy + 60))
def a_lo_largo(a, tx, ty, coh, largo, n=7):
    """Media siguiendo el trazo: alisa los dientes sin ensanchar la línea."""
    h, w = a.shape[:2]; Y, X = np.mgrid[:h, :w].astype(np.float32); d = largo / n; junto = np.dstack([a, tx, ty]).astype(np.float32); C = a.shape[2]; suma, peso = a.copy(), 1.
    for s in (1, -1):
        y, x = Y.copy(), X.copy(); dx, dy = tx * s, ty * s
        for k in range(1, n + 1):
            x += dx * coh * d; y += dy * coh * d; v = float(np.exp(-2. * (k / n) ** 2)); t = toma(junto, y, x); suma += t[..., :C] * v; peso += v
            m = np.where(t[..., C] * dx + t[..., C + 1] * dy < 0, -1, 1); l = np.hypot(t[..., C], t[..., C + 1]) + 1e-6; dx, dy = t[..., C] * m / l, t[..., C + 1] * m / l
    return suma / peso
def a_traves(a, tx, ty, s, paso, umbral):
    """Cada punto se va hacia el lado claro o el oscuro de su borde: la transición blanda queda nítida. Los degradados no se tocan."""
    h, w = a.shape[:2]; Y, X = np.mgrid[:h, :w].astype(np.float32); nx, ny = -ty, tx
    l = a @ LUM[:a.shape[2]] + (a[..., 3] * .8 if a.shape[2] > 3 else 0); l = nd.gaussian_filter(l, s, mode='nearest')[..., None].astype(np.float32)
    at = lambda k: toma(l, Y + ny * k, X + nx * k)[..., 0]
    p, q = at(paso), at(-paso); p2, q2 = at(2 * s), at(-2 * s); z = p2 + q2 - 2 * l[..., 0]
    f = suave(umbral, umbral * 3, np.abs(p2 - q2)) * suave(.2, 1.2, np.abs(z)); lado = np.where((z < 0) == (p > q), 1., -1.) * f * paso
    return toma(a, Y + ny * lado, X + nx * lado)

def ruido(h, w, s, semilla, wrap=True):
    r = nd.gaussian_filter(np.random.default_rng(semilla).standard_normal((h, w)), s, mode='wrap' if wrap else 'nearest'); return (r / r.std()).astype(np.float32)

def trazo(h, origen, k, rx, ry, material, grano):
    b = leer(origen / f'{h}.png'); f = k // 4; m = 12                      # m: margen, en puntos del 4x
    hay = b[..., 3] > 127; rgb = b[..., :3]
    if material == 'hoja':                                               # los restos beis del recorte pasan a ser hoja en sombra
        beis = hay & (rgb[..., 0] > rgb[..., 1] * .80); beis = nd.binary_dilation(beis, iterations=1) & hay & (rgb[..., 0] > rgb[..., 1] * .66)
        buena = hay & ~beis; r2 = rellenar(rgb, buena); rgb = np.where(beis[..., None], r2 * .80, rgb)
    if hay.any() and not hay.all(): rgb = rellenar(rgb, hay)
    a = np.concatenate([rgb, b[..., 3:]], -1)
    a = np.pad(a, ((0, 0), (m, m), (0, 0)), mode='wrap' if rx else 'symmetric'); a = np.pad(a, ((m, m), (0, 0), (0, 0)), mode='wrap' if ry else 'symmetric')
    if material == 'liston':                                             # un listón en diagonal: media larga a lo largo, que borra el punteado que deja el aumento
        Y, X = (np.mgrid[:a.shape[0], :a.shape[1]].astype(np.float32) - m + .5) / 4; uno = np.ones_like(X); l = a_lo_largo(a.astype(np.float32), uno * .7071, uno * -.7071, uno, 48, 24); a = l + (a - l) * suave(42, 45, X + Y)[..., None]
    def repasa(a, k, largo, umbral):
        tx, ty, coh = direccion(a, 2.2 * k / 8); a = a_lo_largo(a, tx, ty, np.clip(coh * 1.5, 0, 1), k * largo)
        return a_traves(a, tx, ty, max(1., 2.8 * k / 16), max(1., 2.2 * k / 16), umbral)
    um = {'roca': 5, 'hoja': 9, 'mota': 26}.get(material, 9); fino = k / 16; a = a.astype(np.float32)
    if f == 4:                                                           # lo grueso, a media resolución
        a = ampliar(a, 2)
        for i in range(3): a = repasa(a, 8, .75, um)
        a = ampliar(a, 2); a = repasa(repasa(a, 16, .5, um), 16, .4, um)
    else:
        a = ampliar(a, f)
        for i in range(4): a = repasa(a, k, .75 if i < 3 else .4, um)
    tx, ty, coh = direccion(a, 2.2 * k / 8); a = g(a_lo_largo(a, tx, ty, np.clip(coh * 1.5, 0, 1), k * .3), .55)
    H, W = a.shape[:2]; c, al = a[..., :3], a[..., 3]
    # la materia: pincelada que sigue el dibujo y, en la piedra, poros y vetas
    pincel = a_lo_largo(ruido(H, W, .9 * fino, 11)[..., None], tx, ty, np.clip(.35 + coh, 0, 1), k * .9, 9)[..., 0]; pincel /= pincel.std() + 1e-6
    v = pincel * .62 + ruido(H, W, 5 * fino, 12) * .5
    if material in ('roca', 'mota'):                                     # mota: piedra con musgo o mellada; solo se afilan los bordes claros, para no sacar manchas
        poro = ruido(H, W, 1.1 * fino, 13); poro = np.minimum(poro + 1.3, 0) * 1.7 + np.maximum(poro - 1.9, 0) * .9
        v = v * .75 + poro + ruido(H, W, 2.6 * fino, 14) * .35
    s = m * f; rec = (slice(s, H - s), slice(s, W - s)); c, al, v = c[rec], al[rec], v[rec]
    c = c + (c - g(c, k * .55)) * .22                                    # un poco más de cuerpo en los volúmenes
    c = c + v[..., None] * grano * (.45 + .55 * (c @ LUM[:3])[..., None] / 160)
    visto = al > 127
    o = reducir(np.concatenate([rgb, np.ones_like(rgb[..., :1])], -1), 4)[..., :3]; p = reducir(c, k)      # mismo color medio que la DS
    c = c + ampliar(np.clip(o - p, -26, 26), k) * (0 if material == 'liston' else .9)
    if visto.any() and not visto.all(): c = np.where(visto[..., None], c, rellenar(c, visto))
    return np.concatenate([np.clip(c, 0, 255), np.where(visto, 255., 0.)[..., None] if not hay.all() else np.full_like(al, 255)[..., None]], -1)

# --- plantas: cada hoja calcada del original, de atrás a delante. En puntos de la DS:
#     (punta x, y, arranque x, y, ancho, curva, tono 0 oscuro a 1 claro); curva > 0 comba hacia la derecha de la hoja
PL = {
 'a7cc5c68b6f5f3a9': ('tira', [(11.7, 1.6, 14.5, 22, 1.5, .5, .42), (22.6, 1.6, 17.5, 22, 1.5, -.5, .40), (1, 4.8, 14, 21, 1.7, 1.2, .62), (29.8, 5.8, 18, 21, 1.6, -1.2, .58), (31.9, 11, 18.5, 22, 1.5, -1, .46),
   (6.2, 10.5, 14, 24, 1.5, .8, .30), (26.3, 9.6, 18, 24, 1.5, -.8, .26), (16.6, .8, 16.2, 23, 1.7, 0, .52), (13.2, 8, 15.6, 25, 1.4, .4, .34), (20.4, 8, 16.8, 25, 1.4, -.4, .50),
   (.1, 15, 13.5, 24, 1.6, 1.1, .70), (31.8, 20.8, 18.5, 24.5, 1.6, -.9, .30), (28.6, 16.5, 18, 25, 1.5, -1, .66), (4, 19.6, 14, 25.5, 1.5, .8, .24), (1, 24.2, 13.8, 26, 1.7, .9, .50), (30, 23.6, 18, 26.5, 1.7, -.8, .22),
   (3.4, 27.2, 14, 27, 1.5, .8, .34), (26.5, 28.2, 18, 28, 1.5, -.6, .28), (8.6, 27.4, 15.6, 30.4, 2.1, 1., .74), (25, 26.8, 16.6, 30.6, 2.2, -1.1, .78)]),
 'f524b71999661df9': ('ancha', [(6, .6, 11.5, 16, 4.0, .9, .60), (21.3, .4, 18, 15, 4.0, -.6, .62), (14.5, 8, 15.5, 18, 2.6, 0, .10), (.2, 10.6, 12, 18.5, 4.0, 1.4, .62), (30.8, 6.8, 19.5, 19, 4.6, -1.4, .70), (5, 17.4, 13, 22, 2.6, .5, .16), (27.4, 18, 19, 22, 2.8, -.4, .14),
   (.2, 19.2, 13.5, 27, 4.2, 1.6, .66), (30, 21.4, 18, 29.5, 4.4, -1.5, .62), (7, 28.6, 15, 28.4, 2.2, .6, .20), (15.4, 10.6, 16, 25.5, 4.1, 0, .68)]),
 '3fa4da4d46562f7d': ('brizna', [(4.7, 2.8, 7, 17, 1.7, .3, .74), (9.6, .8, 11, 16, 2.0, .3, .78), (18.6, .8, 17.6, 16, 2.0, -.2, .78), (23.6, 2.8, 21.6, 16, 2.0, -.3, .76), (27.5, 3.8, 25.6, 17, 1.7, -.3, .72), (14, 5.4, 14.5, 17, 1.9, 0, .56), (7.4, 6.6, 9, 18, 1.6, .2, .52), (20.8, 6, 20, 18, 1.7, -.2, .54), (26, 8, 23.6, 19, 1.6, -.2, .50),
   (1.4, 10.4, 6, 24, 1.8, .5, .66), (30, 11, 26, 24, 1.8, -.5, .62), (12.6, 9.6, 13, 21, 1.8, 0, .28), (17, 9.8, 17, 21, 1.7, 0, .26), (7.2, 11, 8.6, 23, 1.6, .2, .24), (22.4, 10.8, 22, 22, 1.6, -.2, .26), (.3, 16, 6.6, 27, 1.9, .7, .58), (31, 15.4, 25.6, 27, 2.0, -.7, .64),
   (10.4, 12.4, 10.6, 27, 2.2, .1, .80), (24.2, 10.6, 23, 27, 2.3, -.2, .80), (5.2, 15.4, 8, 28, 1.9, .4, .64), (18.5, 13.4, 18, 27.5, 1.9, 0, .84), (28.2, 16.8, 24.6, 28.4, 1.8, -.5, .52), (14.4, 17.4, 14.6, 28.6, 1.9, 0, .66), (21, 18.4, 20.4, 29, 1.8, -.1, .58), (11.2, 20.4, 11.8, 29, 1.7, .2, .48), (7.4, 22, 9.6, 29.4, 1.6, .4, .30), (17, 22.4, 16.6, 29.8, 1.7, 0, .34), (25, 22.6, 22.6, 29.4, 1.6, -.4, .28)]),
 '66538434fdefc0a0': ('brizna', [(3.4, 3.2, 10, 19, 1.5, .5, .54), (10.4, 2.2, 12, 18, 1.6, .2, .66), (15.6, .2, 15.6, 18, 1.5, 0, .52), (21.4, 2.2, 19.4, 18, 1.7, -.2, .70), (26.6, 2.2, 22, 18, 1.5, -.3, .74), (29.6, 4, 23, 19, 1.5, -.6, .68),
   (1.4, 11.4, 9, 25, 1.7, .9, .60), (30.8, 12.6, 23, 26, 1.7, -.9, .72), (6, 7, 11, 22, 1.5, .4, .30), (18.6, 6.4, 17.4, 22, 1.6, 0, .28), (24.2, 8.6, 20.6, 23, 1.6, -.3, .22), (13, 7.6, 14, 23, 1.6, .1, .44), (3.2, 17.6, 10, 27, 1.7, .7, .52), (28.4, 19, 22.4, 28, 1.7, -.6, .40),
   (12.4, 13.6, 13.4, 28, 1.8, .1, .48), (21.6, 12.4, 19, 28, 1.8, -.2, .42), (26, 15, 21.4, 28.4, 1.6, -.4, .24), (10, 18, 12, 29.4, 1.7, .3, .20), (15.4, 18.6, 15.4, 30, 1.8, 0, .46), (7, 22.4, 11.4, 30, 1.6, .5, .40), (19.8, 19, 18, 30, 1.8, -.2, .30), (24.6, 22.4, 20.4, 30.4, 1.6, -.5, .34), (12.6, 21.4, 13.6, 30.6, 1.8, .2, .66), (17.6, 22.6, 16.6, 30.8, 1.8, 0, .56)]),
}
# flores de la mata: (x, y, radio, clase); la clase fija los colores de la punta y de dentro del pétalo y el del botón
FLOR = {'66538434fdefc0a0': [(15.4, 4.9, 2.9, 'r'), (7.5, 11.3, 2.7, 'a'), (25.5, 9.1, 2.6, 'a'), (17, 14.1, 3.1, 'a'), (8.5, 18.7, 2.9, 'a'), (23.8, 19, 3.4, 'r')]}
PETALO = {'a': ((255, 214, 62), (250, 250, 188), (250, 190, 40)), 'r': ((246, 206, 236), (255, 240, 246), (238, 200, 168))}
def flores(col, al, L, N):
    q = N / 32; Y, X = (np.mgrid[:N, :N].astype(np.float32) + .5) / q; r = np.random.default_rng(9)
    for x, y, R, cl in L:
        P = [np.array(v, np.float32) for v in PETALO[cl]]; dx, dy = X - x, (Y - y) * 1.06; d = np.hypot(dx, dy) / R; n = 6; a = np.arctan2(dy, dx) + r.uniform(0, 1)
        s = (a * n / (2 * np.pi)) % 1 - .5; lim = .80 + .22 * np.maximum(np.cos(s * np.pi), 0) ** .7; dentro = d < lim; som = suave(1.35, .85, np.hypot(dx - .35, dy - .55) / R); col *= (1 - .38 * som * ~dentro)[..., None]
        t = suave(.42, 1.0, d / lim); c = P[1] + (P[0] - P[1]) * t[..., None]; raya = 1 - suave(.0, .13, .5 - np.abs(s)) * 1.; c = c * (1 - .17 * raya * suave(.25, .6, d) - .05 * (np.sin(s * 40) > .6) * suave(.3, .7, d))[..., None]
        c = c * (1.02 - .10 * (dx + dy) / R)[..., None]; b = d < .24; c = np.where(b[..., None], P[2] * (1.06 - .5 * (dx + dy) / R)[..., None], c * (1 - .16 * (1 - suave(.24, .40, d)))[..., None])
        col[dentro] = np.clip(c, 0, 255)[dentro]; al |= dentro
    return col, al
VERDE = np.array([(6, 74, 0), (18, 104, 2), (36, 142, 4), (66, 182, 4), (112, 212, 12), (148, 244, 22), (190, 255, 84)], np.float32)
def verde(t): t = np.clip(t, 0, 1) * 5.999; i = t.astype(int); f = (t - i)[..., None]; return VERDE[i] * (1 - f) + VERDE[np.minimum(i + 1, 6)] * f
def planta(h, n=512, ss=2):
    clase, hojas = PL[h]; N = n * ss; q = N / 32; col = np.zeros((N, N, 3), np.float32); al = np.zeros((N, N), bool); som = np.ones((N, N), np.float32); r = np.random.default_rng(3)
    for tx, ty, bx, by, an, cu, tono in hojas:
        t = np.linspace(0, 1, 220); lx, ly = ty - by, -(tx - bx); L = np.hypot(lx, ly); L0 = L                     # eje: curva de segundo grado
        mx, my = (tx + bx) / 2 - lx / L * cu * 1.6, (ty + by) / 2 - ly / L * cu * 1.6
        px = (1 - t) ** 2 * bx + 2 * t * (1 - t) * mx + t * t * tx; py = (1 - t) ** 2 * by + 2 * t * (1 - t) * my + t * t * ty
        x0, x1 = int(max(0, (px.min() - an - .6) * q)), int(min(N, (px.max() + an + .6) * q)); y0, y1 = int(max(0, (py.min() - an - .6) * q)), int(min(N, (py.max() + an + .6) * q))
        Y, X = (np.mgrid[y0:y1, x0:x1].astype(np.float32) + .5) / q; d = np.full(X.shape, 1e9, np.float32); u = np.zeros_like(d); v = np.zeros_like(d)
        dx, dy = np.gradient(px), np.gradient(py); m = np.hypot(dx, dy); dx, dy = dx / m, dy / m
        for i in range(220):
            ax, ay = X - px[i], Y - py[i]; e = ax * ax + ay * ay; w = e < d; d[w] = e[w]; u[w] = (ax * dy[i] - ay * dx[i])[w] * -1; v[w] = t[i]
        d = np.sqrt(d)
        if clase == 'ancha': perfil = an * np.sin(np.pi * np.clip(v, 0, 1) ** .95 * .86 + .42) ** .8 * (1 - np.clip((v - .78) / .22, 0, 1) ** 2.2)
        elif clase == 'tira': perfil = an * (.55 + .75 * np.clip(v / .35, 0, 1)) * (1 - v) ** .55 * 1.05
        else: perfil = an * (.9 + .25 * np.sin(np.pi * np.clip(v, 0, 1))) * (1 - v) ** .62 * 1.15
        perfil = np.maximum(perfil, 0); dentro = (d < perfil) & (v < .995); c = np.clip(u / np.maximum(perfil, .05), -1, 1)         # c: de un borde (-1) al otro (1)
        if not dentro.any(): continue
        luz = tono - .06 * (clase == 'ancha') + (v - .55) * (.86 if clase == 'ancha' else .50) - .10 * c                                       # punta clara, arranque en sombra, un lado más claro que el otro
        if clase == 'tira': luz = luz + np.where(c > .06, -.17, .07) + .13 * np.exp(-((c - .02) / .10) ** 2)
        elif clase == 'ancha':
            nerv = np.exp(-(c / (.05 + .05 * (1 - v))) ** 2); lat = np.sin((v * L0 - np.abs(c) * perfil * .75) * 3.3); luz = luz - .13 * nerv * (v < .9) + .035 * suave(.45, .95, lat) * (np.abs(c) > .1) + .16 * suave(.72, .96, np.abs(c)) * suave(.15, .6, v) - .10 * (1 - np.abs(c)) * (1 - v)
        else: luz = luz + np.where(c > 0, -.08, .05) + .10 * np.exp(-((c + .28) / .22) ** 2) * v
        fib = nd.gaussian_filter1d(r.standard_normal(400), 2.2); luz = luz + np.interp(c * 190 + 200, np.arange(400), fib / fib.std()) * .016      # fibras a lo largo
        borde = suave(0, .16, perfil - d); cc = verde(luz) * (.72 + .28 * borde)[..., None]
        S = som[y0:y1, x0:x1]; A = al[y0:y1, x0:x1]; C = col[y0:y1, x0:x1]
        hueco = nd.gaussian_filter(dentro.astype(np.float32), q * .38); hueco = np.pad(hueco, ((int(q * .30), 0), (int(q * .12), 0)))[:hueco.shape[0], :hueco.shape[1]]        # sombra sobre las de detrás
        C *= (1 - .42 * hueco * ~dentro)[..., None]; C[dentro] = cc[dentro]; A |= dentro
    return col, al
def pinta_planta(h, origen):
    """Las hojas, sobre una base en sombra con la silueta del original."""
    b = leer(origen / f'{h}.png'); col, al = planta(h); N = al.shape[0]; n = N // 2; k = N // b.shape[0]
    if h in FLOR: pinta_f = lambda c, a: flores(c, a, FLOR[h], N)
    else: pinta_f = lambda c, a: (c, a)
    sil = ampliar(nd.gaussian_filter(b[..., 3:] / 255, (1.3, 1.3, 0)), k)[..., 0]; Y = np.mgrid[:N, :N][0] / N
    cerca = nd.distance_transform_edt(nd.distance_transform_edt(~al) < 1.5 * k) > 1.5 * k + 1               # solo los huecos entre hojas
    fondo = (sil > .5) & cerca; hoja = ruido(N, N, 14, 5) * .05 + .10 + .10 * (1 - Y)
    base = verde(hoja); col = np.where(al[..., None], col, base); todo = al | fondo; todo |= nd.binary_fill_holes(todo) & (sil > .5)          # sin agujeros por dentro si el original no los tiene
    col = col * (1 - .30 * suave(.80, 1., Y))[..., None]
    col, todo = pinta_f(col, todo); col = rellenar(col, todo) if not todo.all() else col
    c = reducir(col, 2); a = reducir(todo[..., None].astype(np.float32), 2)[..., 0] > .5
    return np.concatenate([c, np.where(a, 255., 0.)[..., None]], -1)

# --- pintar a briznas: el color y los bultos son los del original; cada brizna es una pincelada afilada
def briznas(guia, n, largo, ancho, sentido, semilla, rx=True, ry=True, cabe=None, k=16, fondo=None, caos=.45, contraste=1.35):
    """guia: original en puntos de la DS (h, w, 3). Devuelve (h*k, w*k, 3). sentido: ángulo de la punta (rad, 90º = arriba)."""
    from PIL import ImageDraw
    h, w = guia.shape[:2]; ss = 2; K = k * ss; r = np.random.default_rng(semilla)
    modo = ('wrap' if ry else 'nearest', 'wrap' if rx else 'nearest', 'nearest'); bajo = nd.gaussian_filter(guia, (2.2, 2.2, 0), mode=modo); det = bajo + (nd.gaussian_filter(guia, (.55, .55, 0), mode=modo) - bajo) * contraste
    suelo = ampliar(np.pad(det, ((4, 4), (4, 4), (0, 0)), mode='wrap'), K)[4 * K:-4 * K, 4 * K:-4 * K] * .90 if fondo is None else fondo
    im = Image.fromarray(np.clip(suelo, 0, 255).astype(np.uint8)); d = ImageDraw.Draw(im)
    P = np.stack([r.uniform(0, h, n), r.uniform(0, w, n)], 1); P = P[np.argsort(P[:, 0] * (1 if np.sin(sentido) > 0 else -1))]
    for y, x in P:
        ang = sentido + r.normal(0, caos); L = largo * r.uniform(.6, 1.25); A = ancho * r.uniform(.7, 1.2); ex, ey = x + np.cos(ang) * L, y - np.sin(ang) * L
        if cabe is not None and not cabe(x, y, ex, ey): continue
        c = det[int((y + (ey - y) * .55) % h) if ry else int(np.clip(y + (ey - y) * .55, 0, h - 1)), int((x + (ex - x) * .55) % w)] * r.uniform(.90, 1.13) + r.normal(0, 2, 3)
        com = r.normal(0, .18) * L; nx, ny = -np.sin(ang), -np.cos(ang); t = np.linspace(0, 1, 8)
        cx = x + (ex - x) * t + nx * com * np.sin(np.pi * t) * .6; cy = y + (ey - y) * t + ny * com * np.sin(np.pi * t) * .6; an = A * (1 - t) ** .75 * (.55 + .9 * np.minimum(t * 2.4, 1)) * .5
        der = [(a, b) for a, b in zip(cx + nx * an, cy + ny * an)]; izq = [(a, b) for a, b in zip(cx - nx * an, cy - ny * an)]; eje = [(a, b) for a, b in zip(cx, cy)]
        so = [(a + .10, b + .13) for a, b in der + izq[::-1]]
        for oy in ((-h, 0, h) if ry else (0,)):
            for ox in ((-w, 0, w) if rx else (0,)):
                if not (-largo * 1.6 < x + ox < w + largo * 1.6 and -largo * 1.6 < y + oy < h + largo * 1.6): continue
                e = lambda p: [((a + ox) * K, (b + oy) * K) for a, b in p]; z = lambda f: tuple(int(v) for v in np.clip(c * f, 0, 255))
                d.polygon(e(so), fill=z(.74)); d.polygon(e(der + izq[::-1]), fill=z(.93)); d.polygon(e(izq + eje[::-1]), fill=z(1.10))
    return reducir(np.asarray(im).astype(np.float32), ss)
def ajustar(c, guia, k, f=.85, tope=24):
    """Mismo color medio que el original en cada zona (no punto a punto: eso volvería a sacar los cuadros)."""
    dif = nd.gaussian_filter(guia - reducir(c, k), (1.1, 1.1, 0), mode='nearest'); return c + ampliar(np.clip(dif, -tope, tope), k) * f
def arena(h, w, semilla, k=16):
    """Relieve de la arena, en niveles de color: grano fino, ondulación muy leve y alguna piedrecita."""
    H, W = h * k, w * k; v = ruido(H, W, .8, semilla) * 2.4 + ruido(H, W, 2.2, semilla + 1) * 1.6 + nd.gaussian_filter(np.random.default_rng(semilla + 2).standard_normal((H, W)), (3, 16), mode='wrap') * 60 * .9
    o = np.repeat(v[..., None], 3, 2) * (1, .95, 1.1); r = np.random.default_rng(semilla + 3); Y, X = np.mgrid[:H, :W]
    for _ in range(int(h * w * .045)):
        y, x, R, a = r.uniform(0, H), r.uniform(0, W), r.uniform(.10, .24) * k, r.uniform(0, 3.14); dy = (Y - y + H / 2) % H - H / 2; dx = (X - x + W / 2) % W - W / 2
        s = (slice(None), slice(None)); e = np.hypot((dx * np.cos(a) + dy * np.sin(a)) / R, (dy * np.cos(a) - dx * np.sin(a)) / (R * .7)); m = 1 - suave(.8, 1.1, e); so = (1 - suave(.7, 1.5, np.hypot((dx - R * .3) / R, (dy - R * .5) / R))) * (1 - m)
        c = np.array([(6, 4, 40), (-10, -42, -2), (-30, -6, 10), (4, 2, 60)][r.integers(4)], np.float32) * .8; o = o + m[..., None] * (c + (np.clip(-dy / R, -1, 1) * 10)[..., None]) - so[..., None] * (22, 24, 20)
    return o.astype(np.float32)

def playa(h, origen):
    b = leer(origen / f'{h}.png'); p = reducir(b, 4); gu = p[..., :3]; H, W = gu.shape[:2]; k = 16 if h != '860faa07e25b1fdd' else 32
    if h == '2ccdb996ca0ff3ea':                                          # KusaKiwa: el talud de hierba, matas que suben
        c = briznas(gu, 1500, 3.0, .62, np.pi / 2, 31); return ajustar(c, gu, k), None
    if h == 'bd662e23403e2a6a':                                          # la ladera lejana: mata corta y tumbada
        c = briznas(gu, 1700, 2.2, .60, np.pi / 2, 33, caos=.6); return ajustar(c, gu, k), None
    if h == '5a3caafc44dbb92a':                                          # SunaKiwa: hierba que cuelga, tierra en sombra y arena
        ve = suave(.0, 14., gu[..., 1] - gu[..., 0]); ve[19:] = 0; alto = nd.gaussian_filter1d(ve.sum(0), 1.0, mode='wrap')         # hasta dónde baja la hierba en cada columna
        X = (np.arange(W * k) + .5) / k; borde = np.interp(X, np.arange(W) + .5, alto, period=W); fila = np.arange(H)[:, None]
        tierra = np.where(ve[..., None] > .35, np.nan, gu); lim = np.stack([np.interp(np.arange(H), np.where(~np.isnan(tierra[:, x, 0]))[0], tierra[~np.isnan(tierra[:, x, 0]), x, q]) for x in range(W) for q in range(3)]).reshape(W, 3, H).transpose(2, 0, 1)
        lim = nd.gaussian_filter(lim, (.7, 1.1, 0), mode=('nearest', 'wrap', 'nearest')); suelo = ampliar(np.pad(lim, ((0, 0), (4, 4), (0, 0)), mode='wrap'), k)[:, 4 * k:-4 * k]; suelo = suelo + arena(H, W, 41)
        Y = (np.arange(H * k) + .5)[:, None] / k; bajo = Y - borde[None]; suelo = suelo * (1 - .30 * np.exp(-np.clip(bajo - .2, 0, None) / 1.1) * (bajo > -2))[..., None]
        hg = np.where(ve[..., None] > .35, gu, np.nan); hierba = np.stack([np.interp(np.arange(H), np.where(~np.isnan(hg[:, x, 0]))[0], hg[~np.isnan(hg[:, x, 0]), x, q]) for x in range(W) for q in range(3)]).reshape(W, 3, H).transpose(2, 0, 1)
        fondo = np.repeat(np.repeat(suelo, 2, 0), 2, 1); ver = ampliar(np.pad(nd.gaussian_filter(hierba, (1, 1, 0), mode=('nearest', 'wrap', 'nearest')), ((0, 0), (4, 4), (0, 0)), mode='wrap'), 2 * k)[:, 8 * k:-8 * k] * .88
        Y2 = (np.arange(H * 2 * k) + .5)[:, None] / (2 * k); m = suave(.9, .3, Y2 - np.repeat(borde, 2)[None] + 1.4) if False else 1 - suave(-1.7, -1.1, Y2 - np.repeat(borde, 2)[None]); fondo = fondo + (ver - fondo) * m[..., None]
        al = lambda x: np.interp(x % W, np.arange(W) + .5, alto, period=W)
        c = briznas(hierba, 2300, 3.0, .66, -np.pi / 2, 32, ry=False, fondo=fondo, caos=.42, cabe=lambda x, y, ex, ey: y < al(x) - 1.2 and ey < al(ex) + .75); return c, None
    if h == '5cdeeed0996949ef':                                          # Suna: de seca (arriba) a húmeda (abajo)
        l = nd.gaussian_filter(gu, (2.5, 3, 0), mode=('nearest', 'wrap', 'nearest')); l = l.mean(1, keepdims=True) * .6 + l * .4; c = ampliar(np.pad(l, ((0, 0), (4, 4), (0, 0)), mode='wrap'), k)[:, 4 * k:-4 * k]; return c + arena(H, W, 42), None
    if h == '860faa07e25b1fdd':                                          # NureSuna: arena mojada, con el borde que deja el agua
        a = ampliar(np.pad(nd.gaussian_filter(p[..., 3:] / 255, (.75, .75, 0), mode=('nearest', 'wrap', 'nearest')), ((0, 0), (4, 4), (0, 0)), mode='wrap'), k)[:, 4 * k:-4 * k, 0]; v = a > .5
        c0 = rellenar(gu, p[..., 3] > 200); l = nd.gaussian_filter(c0, (2, 2, 0), mode=('nearest', 'wrap', 'nearest')); c = ampliar(np.pad(l, ((0, 0), (4, 4), (0, 0)), mode='wrap'), k)[:, 4 * k:-4 * k]
        dentro = nd.distance_transform_edt(np.pad(v, ((0, 0), (64, 64)), mode='wrap'))[:, 64:-64] / k; c = c + arena(H, W, 43, k) * .8 + (np.exp(-((dentro - .22) / .16) ** 2) * 14)[..., None]; return c, np.where(v, 255., 0.)
    if h == '93ff080e0880775f':                                          # Nami: la espuma, con burbujas menudas en la cresta; el alfa suave del original
        p = np.dstack([rellenar(gu, p[..., 3] > 70), p[..., 3]])          # bajo lo casi transparente, el mismo blanco azulado: si no, salen rayas oscuras
        a = ampliar(np.pad(nd.gaussian_filter(p, (.6, .9, 0), mode=('nearest', 'wrap', 'nearest')), ((0, 0), (4, 4), (0, 0)), mode='wrap'), k)[:, 4 * k:-4 * k]; n = W * k
        r = np.random.default_rng(44); S = r.uniform(0, 1, (330, 2)); Y, X = np.mgrid[:n, :n] / n; X = X + ruido(n, n, 12, 45) * .006; Y = Y + ruido(n, n, 12, 46) * .006; D = np.full((2, n, n), 9.)
        for y, x in S: d = np.hypot((X - x + .5) % 1 - .5, ((Y - y + .5) % 1 - .5) * 1.3); D = np.stack([np.minimum(D[0], d), np.where(d < D[0], D[0], np.minimum(D[1], d))])
        red = 1 - suave(.002, .016, D[1] - D[0]); red = nd.gaussian_filter(red, 1.2, mode='wrap'); blanco = suave(130, 205, a[..., 0]); grumo = ruido(n, n, 9, 47)
        c = a[..., :3] + ((red * 26 - 7 + grumo * 4) * blanco)[..., None] * (1, .7, .3); return c, np.minimum(a[..., 3] * (1 + ((red - .28) * .22 + grumo * .05) * suave(20, 90, a[..., 3])), 244)          # 248 o más es opaco para el motor, y le pondría contorno
# --- borde del acantilado: la hierba del prado tal cual, y matas en sombra donde el original oscurece. Así casa con el prado sin cortes
BORDE = {'573190ff8a3d977a': True, '68496d4bad5a879d': False, 'aa3a256fa8a6f008': False, '442bc6b1b6bae489': False, '46d024a8b45d83e4': True}      # huella: se repite en vertical
def borde(h, origen):
    k = 16; gu = reducir(leer(origen / f'{h}.png'), 4)[..., :3]; g0 = reducir(leer(origen / 'cde56b1bd1b0e686.png'), 4)[..., :3]; ry = BORDE[h]
    hd = np.asarray(Image.open(origen / 'terreno' / 'cde56b1bd1b0e686.png').convert('RGB').resize((512, 512), Image.LANCZOS)).astype(np.float32)
    tierra = gu[..., 0] > gu[..., 1] * 1.02; tierra = nd.binary_opening(tierra) if tierra.sum() > 40 else np.zeros_like(tierra)
    modo = ('wrap' if ry else 'nearest', 'nearest', 'nearest'); verde_ = rellenar(gu, ~nd.binary_dilation(tierra, iterations=1)) if tierra.any() else gu
    b1, b0 = nd.gaussian_filter(verde_, (1.5, 1.5, 0), mode=modo), nd.gaussian_filter(g0, (1.5, 1.5, 0), mode='wrap'); falta = (b0 - b1) @ LUM[:3]; claro = h == '46d024a8b45d83e4'      # claro: también aclara donde el original lo hace
    sombra = np.clip((falta - 5) / 34, 0, 1); pad = lambda v: np.pad(v, ((4, 4), (4, 4), (0, 0)), mode='wrap' if ry else 'edge'); sube = lambda v: ampliar(pad(v), k)[4 * k:-4 * k, 4 * k:-4 * k]
    razon = sube(np.clip(b1 / np.maximum(b0, 1), .55, 1.32 if claro else 1.06)); peso = 1. if claro else sube(suave(2, 16, falta)[..., None]); suelo = hd * (1 + (razon - 1) * peso)
    tv = None
    if tierra.any():
        t = nd.gaussian_filter(tierra.astype(np.float32), .9, mode='nearest'); t = sube(t[..., None])[..., 0] + ruido(512, 512, 10, 51) * .035; tv = t > .5
        c = rellenar(gu, tierra); c = sube(nd.gaussian_filter(c, (1.2, 1.2, 0), mode='nearest')) + arena(32, 32, 52) * .8; lejos = nd.distance_transform_edt(tv) / k
        suelo = np.where(tv[..., None], c * (1 - .34 * np.exp(-lejos / .9))[..., None], suelo)
    r = np.random.default_rng(53); lado = nd.distance_transform_edt(~tv) / k if tv is not None else None
    def cabe(x, y, ex, ey):
        j, i = min(int(y), 31), min(int(x), 31); m, n = min(int(y * k), 511), min(int(x * k), 511)
        if tv is not None:
            if tv[m, n]: return False
            if lado[m, n] < 1.6: return True
        return r.random() < sombra[j, i] ** .8 * .95 + .015
    c = np.repeat(np.repeat(suelo, 2, 0), 2, 1); return briznas(nd.gaussian_filter(verde_, (.5, .5, 0), mode='nearest'), 2300, 2.3, .56, np.pi / 2, 54, rx=False, ry=ry, cabe=cabe, fondo=c, caos=1.0, contraste=1.2)

BOLA = '9c4cf1c50e02eae4'
def bola(origen, k=16):
    """La bola del interruptor: aro gris, cristal y brillo, cada uno con su color original sin escalones."""
    b = reducir(leer(origen / f'{BOLA}.png'), 4); p = rellenar(b[..., :3], b[..., 3] > 200); n = 32 * k; Y, X = (np.mgrid[:n, :n].astype(np.float32) + .5) / k; y, x = np.mgrid[:32, :32] + .5
    R, r = np.hypot(X - 16, Y - 16), np.hypot(x - 16, y - 16); br = lambda x, y: np.hypot((x - 10.2) * .80 + (y - 9.9) * .60, ((y - 9.9) * .80 - (x - 10.2) * .60) * 1.12)
    def capa(m, s): m = m.astype(np.float32) + 1e-5; return ampliar(np.dstack([nd.gaussian_filter(p[..., c] * m, s) / nd.gaussian_filter(m, s) for c in range(3)]), k)
    aro, dentro, luz = capa(r > 13.2, 1.5), capa((r < 12.6) & (br(x, y) > 4.4), 1.25), capa(br(x, y) < 2.8, 1.2); m = suave(13.15, 12.85, R); c = aro * (1.05 - .16 * suave(13, 15, R))[..., None]; c = c + (dentro - c) * m[..., None]
    c = c * (1 - .45 * np.exp(-((R - 12.95) / .28) ** 2))[..., None]; h = suave(3.75, 3.2, br(X, Y)); c = c + (np.minimum(luz * 1.04, 255) - c) * h[..., None]
    filo = np.exp(-((R - 11.9) / .45) ** 2) * suave(-.2, .9, ((X - 16) * .55 + (Y - 16) * .83) / np.maximum(R, 1)); c = c + filo[..., None] * (42, 34, 44)           # la luz que recoge el canto de abajo
    return np.dstack([c, np.where(R < 15.1, 255., 0.)])
LOSAS = ['4caef77058b4e772', 'dc9b0d857314af1f', 'fa62bf955f193af5']      # las talla losas.py
PLAYA = ['2ccdb996ca0ff3ea', '5a3caafc44dbb92a', '5cdeeed0996949ef', '860faa07e25b1fdd', '93ff080e0880775f', 'bd662e23403e2a6a']

def guardar(p, a): Image.fromarray((np.clip(a, 0, 255) + .5).astype(np.uint8)).save(p)
def una(t):
    h, origen, sal, cfg = t
    if h in PL: a = pinta_planta(h, origen)
    elif h in BORDE: c = borde(h, origen); a = np.dstack([c, np.full(c.shape[:2], 255.)])
    elif h == BOLA: a = bola(origen)
    elif h in LOSAS: import losas; a = losas.losa(h, origen); a = np.dstack([a, np.full(a.shape[:2], 255.)])
    elif h in PLAYA: c, al = playa(h, origen); a = np.dstack([c, np.full(c.shape[:2], 255.) if al is None else al])
    else: a = trazo(h, origen, *cfg)
    guardar(sal / f'{h}.png', a); return h

def main():
    origen = Path(sys.argv[1]); sal = Path(sys.argv[2]) if len(sys.argv) > 2 else origen / 'terreno'; sal.mkdir(parents=True, exist_ok=True); pide = set(sys.argv[3:])
    tareas = [(h, origen, sal, c) for gr, d in T.items() for h, c in d.items() if not pide or gr in pide or h in pide]
    tareas += [(h, origen, sal, None) for gr, L in (('hojas', PL), ('playa', PLAYA), ('borde', BORDE), ('losas', LOSAS), ('villa', [BOLA])) for h in L if not pide or gr in pide or h in pide]
    with Pool(4) as pool: n = len(list(pool.imap_unordered(una, tareas)))
    print(n, 'texturas de escenario en', sal)
if __name__ == '__main__': main()
