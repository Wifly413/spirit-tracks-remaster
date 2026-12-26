"""nsbmd.py: lee los modelos del juego (LZ10 > NARC > NSBMD) en su postura de reposo. Lo usan modelos.py y tiras.py."""
import struct
import numpy as np

U8 = lambda b, o: b[o]
U16 = lambda b, o: struct.unpack_from('<H', b, o)[0]
U32 = lambda b, o: struct.unpack_from('<I', b, o)[0]
S32 = lambda b, o: struct.unpack_from('<i', b, o)[0]
fx32 = lambda b, o, n: np.array(struct.unpack_from(f'<{n}i', b, o)) / 4096
fx16 = lambda b, o, n: np.array(struct.unpack_from(f'<{n}h', b, o)) / 4096


def lz10(b):
    if b[0] != 0x10: return b
    n = U32(b, 0) >> 8; o = bytearray(); i = 4
    while len(o) < n:
        f = b[i]; i += 1
        for k in range(8):
            if len(o) >= n: break
            if f & 0x80 >> k:
                v = b[i] << 8 | b[i + 1]; i += 2; d = (v & 0xFFF) + 1
                for _ in range((v >> 12) + 3): o.append(o[-d])
            else: o.append(b[i]); i += 1
    return bytes(o[:n])


def narc(b):
    """los archivos que lleva dentro, en orden"""
    assert b[:4] == b'NARC', b[:4]
    o = U16(b, 12); n = U16(b, o + 8); t = [struct.unpack_from('<II', b, o + 12 + 8 * i) for i in range(n)]
    p = o + U32(b, o + 4); p += U32(b, p + 4)
    return [b[p + 8 + a:p + 8 + z] for a, z in t]


def dicc(b, o):
    n = b[o + 1]; e = o + U16(b, o + 6); u, nom = U16(b, e), U16(b, e + 2)
    return [(b[e + nom + 16 * i:e + nom + 16 * i + 16].rstrip(b'\0').decode('latin1'), e + 4 + u * i) for i in range(n)]


def _nodo(b, o):
    f = U16(b, o); a = U16(b, o + 2); a = (a - 65536 if a > 32767 else a) / 4096; p = o + 4
    M = np.eye(4)
    T = np.zeros(3)
    if not f & 1: T = fx32(b, p, 3); p += 12
    R = np.eye(3)
    if not f & 2:
        if f & 8:
            A, B = fx16(b, p, 2); p += 4; k = f >> 4 & 15; r, c = divmod(k, 3); R = np.zeros((3, 3)); R[r, c] = -1 if f & 0x100 else 1
            rr = [i for i in range(3) if i != r]; cc = [i for i in range(3) if i != c]
            R[rr[0], cc[0]] = A; R[rr[0], cc[1]] = B; R[rr[1], cc[0]] = -B if f & 0x200 else B; R[rr[1], cc[1]] = -A if f & 0x400 else A
        else: R = np.concatenate([[a], fx16(b, p, 8)]).reshape(3, 3); p += 16
    S = np.ones(3)
    if not f & 4: S = fx32(b, p, 3)
    M[:3, :3] = R.T * S; M[:3, 3] = T          # (las matrices del archivo son para vectores fila)
    return M


class Cara:
    __slots__ = ('p', 'uv', 'mat', 'm', 'orden')


def modelos(b):
    """[(nombre, caras, nombres de material)]; cara.p: n x 3 en reposo, cara.uv: n pares enteros en 1/16 de téxel"""
    assert b[:4] == b'BMD0'
    sal = []
    for i in range(U16(b, 14)):
        o = U32(b, 16 + 4 * i)
        if b[o:o + 4] != b'MDL0': continue
        for nombre, d in dicc(b, o + 8): sal.append((nombre, *_modelo(b, o + U32(b, d))))
    return sal


def pares(b, nombre):
    """{(textura, paleta)} de los materiales del modelo"""
    r = set()
    if b[:4] != b'BMD0': return r
    for i in range(U16(b, 14)):
        o = U32(b, 16 + 4 * i)
        if b[o:o + 4] != b'MDL0': continue
        for n, d in dicc(b, o + 8):
            if n != nombre: continue
            m = o + U32(b, d); mt = m + U32(b, m + 8); T, P = {}, {}
            for D, k in ((T, 0), (P, 2)):
                for t, x in dicc(b, mt + U16(b, mt + k)): D.update({b[mt + U16(b, x) + j]: t for j in range(b[x + 2])})
            r |= {(T[j], P.get(j)) for j in T}
    return r


def telas(b):
    """{modelo: {número de material: (textura, si se repite y si se refleja: bits 0-1 y 2-3 para s y t)}}"""
    r = {}
    for i in range(U16(b, 14)):
        o = U32(b, 16 + 4 * i)
        if b[o:o + 4] != b'MDL0': continue
        for n, d in dicc(b, o + 8):
            m = o + U32(b, d); mt = m + U32(b, m + 8); T = {}
            for t, x in dicc(b, mt + U16(b, mt)): T.update({b[mt + U16(b, x) + j]: t for j in range(b[x + 2])})
            r[n] = {j: (T[j], U32(b, mt + U32(b, x) + 0x14) >> 16 & 15) for j, (_, x) in enumerate(dicc(b, mt + 4)) if j in T}
    return r


def _modelo(b, m):
    sbc, mat, shp, evp = m + U32(b, m + 4), m + U32(b, m + 8), m + U32(b, m + 12), m + U32(b, m + 16)
    esc = S32(b, m + 0x1C) / 4096
    nodos = [_nodo(b, m + 0x40 + U32(b, d)) for _, d in dicc(b, m + 0x40)]
    mats = [n for n, _ in dicc(b, mat + 4)]
    formas = [shp + U32(b, d) for _, d in dicc(b, shp)]
    pila = {}; cur = np.eye(4); mundo = {}; caras = []; matid = 0; p = sbc
    while True:
        op = b[p]; c, f = op & 31, op >> 5; p += 1
        if c == 1: break
        if c == 0: pass
        elif c == 2: p += 2
        elif c == 3: cur = pila[b[p]]; p += 1
        elif c == 4: matid = b[p]; p += 1
        elif c == 5: caras += _forma(b, formas[b[p]], dict(pila), cur, matid); p += 1
        elif c in (6, 7, 8):
            if c == 6: n, pa = b[p], b[p + 1]; p += 3
            else: n = b[p]; p += 1
            dst = b[p] if f & 1 else None; p += f & 1
            src = b[p] if f & 2 else None; p += f >> 1 & 1
            if src is not None: cur = pila[src]
            if c == 6: cur = cur @ nodos[n]
            if dst is not None: pila[dst] = cur
        elif c == 9:
            dst, k = b[p], b[p + 1]; p += 2; M = np.zeros((4, 4))
            for _ in range(k):
                s, n, r = b[p], b[p + 1], b[p + 2] / 256; p += 3
                I = np.eye(4); I[:3, :] = fx32(b, evp + 84 * n, 12).reshape(4, 3).T
                M += r * (pila[s] @ I)
            pila[dst] = cur = M
        elif c == 10: p += 8
        elif c == 11: E = np.diag([*(3 * [esc if f == 0 else 1 / esc]), 1]); cur = cur @ E
        elif c in (12, 13): p += 2
        else: raise ValueError(f'orden {op:02x}')
    return caras, mats


_N = {0x10: 1, 0x11: 0, 0x12: 1, 0x13: 1, 0x14: 1, 0x15: 0, 0x16: 16, 0x17: 12, 0x18: 16, 0x19: 12, 0x1A: 9, 0x1B: 3, 0x1C: 3, 0x20: 1, 0x21: 1, 0x22: 1, 0x23: 2, 0x24: 1, 0x25: 1,
      0x26: 1, 0x27: 1, 0x28: 1, 0x29: 1, 0x2A: 1, 0x2B: 1, 0x30: 1, 0x31: 1, 0x32: 1, 0x33: 1, 0x34: 32, 0x40: 1, 0x41: 0, 0x50: 1, 0x60: 1, 0x70: 3, 0x71: 2, 0x72: 1, 0: 0}


def _forma(b, o, pila, cur, matid):
    p = o + U32(b, o + 8); fin = p + U32(b, o + 12); M = cur; v = np.zeros(3); uv = (0, 0); sal = []; lista = []; tipo = 0
    s10 = lambda x: ((x & 1023) ^ 512) - 512
    s16 = lambda x: ((x & 65535) ^ 32768) - 32768
    idm = -1

    def cierra():
        t = [lista[i:i + 3] for i in range(0, len(lista) - 2, 3)] if tipo == 0 else [lista[i:i + 4] for i in range(0, len(lista) - 3, 4)] if tipo == 1 else \
            [[lista[i], lista[i + 1], lista[i + 2]] if i % 2 == 0 else [lista[i + 1], lista[i], lista[i + 2]] for i in range(len(lista) - 2)] if tipo == 2 else \
            [[lista[i], lista[i + 1], lista[i + 3], lista[i + 2]] for i in range(0, len(lista) - 3, 2)]
        for c in t:
            k = Cara(); k.p = np.array([x[0] for x in c]); k.uv = [x[1] for x in c]; k.mat = matid; k.m = [x[2] for x in c]; k.orden = 0; sal.append(k)

    while p < fin:
        ops = b[p:p + 4]; p += 4
        for op in ops:
            n = _N[op]; a = struct.unpack_from(f'<{n}I', b, p) if n else (); p += 4 * n
            if op == 0x14: M = pila[a[0] & 31]; idm = a[0] & 31
            elif op == 0x1B: M = M @ np.diag([*(np.array([x - (1 << 32) if x >> 31 else x for x in a]) / 4096), 1])
            elif op == 0x22: uv = (s16(a[0]), s16(a[0] >> 16))
            elif op == 0x40: tipo = a[0] & 3; lista = []
            elif op == 0x41: cierra(); lista = []
            elif 0x23 <= op <= 0x28:
                v = v.copy()
                if op == 0x23: v[:] = s16(a[0]), s16(a[0] >> 16), s16(a[1])
                elif op == 0x24: v[:] = [s10(a[0] >> 10 * i) * 64 for i in range(3)]
                elif op == 0x25: v[0], v[1] = s16(a[0]), s16(a[0] >> 16)
                elif op == 0x26: v[0], v[2] = s16(a[0]), s16(a[0] >> 16)
                elif op == 0x27: v[1], v[2] = s16(a[0]), s16(a[0] >> 16)
                else: v += [s10(a[0] >> 10 * i) for i in range(3)]
                lista.append(((M @ [*(v / 4096), 1])[:3], uv, idm))
    return sal


def de_archivo(ruta):
    b = lz10(open(ruta, 'rb').read()); sal = []
    for q in (narc(b) if b[:4] == b'NARC' else [b]):
        q = lz10(q) if q[:1] == b'\x10' else q
        if q[:4] == b'BMD0': sal += modelos(q)
    return sal
