"""repite.py <archivos extraídos> <indice.json> <salida.json>: cómo usa el juego cada textura en sus bordes, leído de los modelos.

Salida: {huella: [horizontal, vertical]} con 'repite', 'refleja', 'estira' y 'dentro', unidos con + si unos modelos
hacen una cosa y otros otra. 'dentro': está marcada para repetir pero ningún modelo pasa del borde (y la textura no se desplaza).
Las que no aparecen en ningún material (las de animación por cambio de textura, por ejemplo) no salen: no se sabe."""
import sys, json, struct
from pathlib import Path
from multiprocessing import Pool
from nsbmd import lz10, narc, dicc, U16, U32
from hilos import cuantos


def modelos(b):
    """los NSBMD que hay dentro de un archivo, esté comprimido o empaquetado"""
    if len(b) > 8 and b[0] == 0x10 and b[4:8] != b'': 
        try: b = lz10(b)
        except IndexError: return
    if b[:4] == b'BMD0': yield b
    elif b[:4] == b'NARC':
        for x in narc(b): yield from modelos(x)


N = {0x16: 16, 0x17: 12, 0x18: 16, 0x19: 12, 0x1A: 9, 0x1B: 3, 0x1C: 3, 0x23: 2, 0x34: 32, 0x70: 3, 0x71: 2, 0: 0, 0x11: 0, 0x15: 0, 0x41: 0}
def rangos(b, mo):
    """{material: [u menor, v menor, u mayor, v mayor]} en 1/16 de punto, de las coordenadas que usan sus formas"""
    p, shp = mo + U32(b, mo + 4), mo + U32(b, mo + 12); formas = [shp + U32(b, x) for _, x in dicc(b, shp)]; mat = 0; sal = {}
    while True:
        op = b[p]; c, f = op & 31, op >> 5; p += 1
        if c == 1: return sal
        if c == 4: mat = b[p]; p += 1
        elif c == 5:
            o = formas[b[p]]; p += 1; q = o + U32(b, o + 8); fin = q + U32(b, o + 12); w = sal.setdefault(mat, [1 << 20, 1 << 20, -1 << 20, -1 << 20]); uv = None
            while q < fin:
                ops = b[q:q + 4]; q += 4
                for x in ops:
                    if x == 0x22: uv = struct.unpack_from('<hh', b, q)
                    elif 0x23 <= x <= 0x28 and uv: w[:] = min(w[0], uv[0]), min(w[1], uv[1]), max(w[2], uv[0]), max(w[3], uv[1])
                    q += 4 * N.get(x, 1)
        elif c in (2, 12, 13): p += 2
        elif c == 3: p += 1
        elif c in (6, 7, 8): p += (3 if c == 6 else 1) + (f & 1) + (f >> 1 & 1)
        elif c == 9: p += 2 + 3 * b[p + 1]
        elif c == 10: p += 8


def materiales(b):
    """(textura, modo de los bordes, se sale en horizontal, se sale en vertical) de cada material con textura"""
    for i in range(U16(b, 14)):
        m = U32(b, 16 + 4 * i)
        if b[m:m + 4] != b'MDL0': continue
        for _, e in dicc(b, m + 8):
            mo = m + U32(b, e); ma = mo + U32(b, mo + 8); mats = [ma + U32(b, x) for _, x in dicc(b, ma + 4)]; ran = rangos(b, mo)
            for nom, x in dicc(b, ma + U16(b, ma)):
                for k in range(b[x + 2]):
                    j = b[ma + U16(b, x) + k]; q = mats[j]; v = U32(b, q + 0x14); w = ran.get(j); t = U16(b, q + 0x20) * 16, U16(b, q + 0x22) * 16
                    fijo = v >> 30 == 0 and w is not None                # con matriz de textura puede desplazarse: no se descarta nada
                    yield nom, v >> 16 & 15, *(not (fijo and w[e] >= -8 and w[e + 2] <= t[e] + 8) for e in (0, 1))


def clave(p): return '/'.join(p.parts[-3:-1]) if 'Map' in p.parts else f'{p.parts[-2]}/{p.stem}'          # escena, o archivo del objeto
def archivo(a):
    raiz, p = a; sal = []
    for b in modelos(Path(p).read_bytes()): sal += [(clave(Path(p).relative_to(raiz)), n, v) for n, *v in materiales(b)]
    return sal


def main():
    raiz, ind, dest = sys.argv[1:4]; ind = json.load(open(ind)); uso = {}
    L = [(raiz, str(p)) for p in Path(raiz).rglob('*') if p.suffix in ('.bin', '.nsbmd', '.narc')]
    with Pool(cuantos(4, .4)) as pool:
        for r in pool.imap_unordered(archivo, L, 8):
            for c, n, v in r: uso.setdefault((c, n), set()).add(tuple(v))
    modo = lambda v, eje: 'estira' if not v[0] >> eje & 1 else 'dentro' if not v[1 + eje] else 'refleja' if v[0] >> 2 + eje & 1 else 'repite'; sal = {}; justas = 0
    for h, vv in ind.items():
        s = set()
        for f, n, *_ in vv: s |= uso.get((clave(Path(f)), n), set())
        justas += bool(s)
        if s: t = [{modo(v, e) for v in s} for e in (0, 1)]; sal[h] = ['+'.join(sorted(x)) for x in t]
    json.dump(sal, open(dest, 'w'), indent=0); print(len(L), 'archivos;', len(uso), 'usos;', justas, 'de', len(ind), 'texturas con modelo')


if __name__ == '__main__': main()
