"""modelos.py: curvas para los modelos de pocos polígonos (textures/fx/modelos.bin, lo lee gl3d.c).

Cada polígono del modelo se reparte en 16 triángulos que siguen una curva que pasa por las mismas esquinas: no cambia
ni la pose ni la proporción, solo deja de verse a facetas. Lo que se guarda es cuánto se aparta cada punto del
triángulo plano, en los ejes del propio triángulo, así que vale con cualquier animación.
Los datos salen de la ROM del usuario: no van al repositorio.

uso: python modelos.py <carpeta files de la ROM> <textures/fx>"""
import struct, sys, os
from collections import defaultdict
import numpy as np
import nsbmd

N = 4                                                                     # trozos por lado
REJILLA = [(i, j, N - i - j) for i in range(N + 1) for j in range(N + 1 - i)]   # pesos de las esquinas 0, 1, 2
ARISTA = 95                                                               # grados: más cerrado que esto es un canto

# (archivo, modelo, materiales que se dejan planos: los ojos van pegados delante de la cara)
# con ~ delante: láminas enteras pegadas sobre el cuerpo (brillos); siguen la curva de lo que tapan, o quedarían medio enterradas
MODELOS = [('Player/link/loco.bin', 'link_L_model', ('eye', 'mayu', 'sheath')),
           ('Player/link/green.bin', 'link_model', ('eye', 'mayu', 'sheath')),
           ('Player/link/battle.bin', None, ('eye', 'mayu', 'sheath')),
           ('Player/zelda/common.bin', 'zeld', ('eye', 'mayu')),
           ('Npc/SIRO.bin', 'siro', ('eye',)),
           ('Npc/NICO.bin', 'nico', ('eye',)),
           ('Npc/NCCA.bin', 'npc_c_a', ()),
           ('Npc/NCCB.bin', 'NCCB', ()),
           ('Npc/NCMB.bin', 'NCMB', ()),
           ('Npc/NCWA.bin', 'ncwa', ()),
           # Ciudadela de Hyrule
           ('Npc/CAMA.bin', 'cama', ()),
           ('Npc/CAMB.bin', 'camb', ()),
           ('Npc/CAMY.bin', 'camy', ()),
           ('Npc/CAWA.bin', 'cawa', ()),
           ('Npc/CAWB.bin', 'cawb', ()),
           ('Npc/JOLN.bin', 'joln', ()),
           ('Npc/KOKO.bin', 'kokko', ()),
           # Castillo e historia (SOLT coincide con sold_a)
           ('Npc/SOLD.bin', 'sold_a', ()),
           ('Npc/SOLB.bin', 'sold_b', ()),
           ('Npc/SOLC.bin', 'sold_c', ()),
           ('Npc/COMM.bin', 'comm', ('eye',)),
           ('Npc/KIMA.bin', 'kima', ('eye',)),
           ('Npc/OLDM.bin', 'oldm', ()),
           ('Npc/DEAG.bin', 'deag', ('eye',)),
           # Aldea del Bosque (Whittleton)
           ('Npc/FOMA.bin', 'foma', ()),
           ('Npc/FOMB.bin', 'fomb', ()),
           ('Npc/FOMC.bin', 'fomc', ()),
           ('Npc/FOMD.bin', 'fomd', ()),
           ('Npc/FOMR.bin', 'fomr', ()),
           ('Npc/FOMY.bin', 'fomy', ()),
           # Aldea Nivea (Anouki; YUKY es subconjunto de yuki)
           ('Npc/YUKI.bin', 'yuki', ()),
           # Aldea Papuchia (Islas)
           ('Npc/WAMA.bin', 'wama', ()),
           ('Npc/WAWA.bin', 'wawa', ()),
           ('Npc/WAWB.bin', 'wawb', ()),
           ('Npc/WAWC.bin', 'wawc', ()),
           ('Npc/WAWY.bin', 'wawy', ()),
           # Aldea Goron (Fuego)
           ('Npc/GORK.bin', 'gork', ()),
           ('Npc/GORM.bin', 'gorm', ()),
           # Tanda 3 (Astra): Espectros, Lokomos, personajes, enemigos y jefes
           ('Npc/PHTM.bin', 'PMTA', ('eye',)),
           ('Npc/SYRN.bin', 'syrn', ('eye', 'mouth')),
           ('Npc/LBCK.bin', 'lbck', ('eye', 'mayu', 'mouth')),
           ('Npc/TERY.bin', 'tery', ()),
           ('Npc/CRFT.bin', 'crft', ()),
           ('Npc/WHMA.bin', 'WHMA', ()),
           ('Npc/BANI.bin', 'bani', ()),
           ('Npc/KETH.bin', 'keeth', ()),
           ('Npc/CROW.bin', 'crow', ()),
           ('Npc/OCTA.bin', 'octarock', ()),
           ('Npc/OCTG.bin', 'OCTG', ()),
           ('Npc/PSEM.bin', 'p_blin', ()),
           ('Npc/SZRD.bin', 'SZRD', ()),
           ('Npc/FRBS.bin', 'kabuto', ()),
           ('Npc/ICBS.bin', 'ICBS', ()),
           ('Npc/WTBS.bin', 'WTBS', ('eye',)),
           ('Npc/FIMA.bin', 'FIMA', ()),
           # Extra (Astra): Ferrus y props/enemigos limpios
           ('Npc/TMNA.bin', 'tmna', ()),
           ('Npc/TMNC.bin', 'came', ()),
           ('Npc/GOKI.bin', 'goki', ()),
           ('Npc/BBLE.bin', 'bubble', ()),
           ('Npc/BAEY.bin', 'BAEY', ()),
           # Tanda 4 (Astra): carro/instrumentos Lokomo, jefes, NPCs, cañón y Link maquinista
           ('Npc/SYFO.bin', 'car', ()),
           ('Npc/SYFO.bin', 'cello', ()),
           ('Npc/SYSN.bin', 'biwa', ()),
           ('Npc/SYWA.bin', 'flute', ()),
           ('Npc/SYFI.bin', 'drum', ()),
           ('Npc/SYDE.bin', 'charamela', ()),
           ('Npc/IWTS.bin', 'iwts', ('eye', '~point_')),
           ('Npc/DSBN.bin', 'DSBN', ()),
           ('Npc/DSBN.bin', 'helmet', ()),
           ('Npc/MAOS.bin', 'MAOS', ('eye',)),
           ('Npc/PMTD.bin', 'RockRoll', ('mt_bomb1',)),
           ('Npc/FDKY.bin', 'FDKY_blue', ()),
           ('Npc/PSBS.bin', 'PSBS', ()),
           ('Npc/GOCA.bin', 'goca', ()),
           ('Npc/VCFT.bin', 'vcft', ('eye',)),
           ('Npc/VCCH.bin', 'vcch', ('mt_vcch_face',)),
           ('Npc/PTMN.bin', 'pstman', ('mt_letter',)),
           ('Npc/TREC.bin', 't_ship', ()),
           ('Train/cann/lord.bin', 'cann_lord', ()),
           ('Train/driver/green.bin', 'link_D_green', ('eye', 'sheath')),
           # Tanda 5 (Astra): Torbellino, fauna/globo del tren y enemigos de mazmorra
           ('Player/link/solo.bin', 'tornado', ()),
           ('Npc/TCOW.bin', 'TCOW', ()),
           ('Npc/DLPN.bin', 'dlpn', ()),
           ('Npc/TBRD.bin', 'TBRD', ()),
           ('Npc/RABI.bin', 'rabi', ()),
           ('Npc/SNMA.bin', 'SNMA', ()),
           ('Npc/CTFS.bin', 'CTFS', ()),
           ('Npc/TRSP.bin', 'trsp', ()),
           ('Npc/GYAM.bin', 'GYAM', ()),
           ('Npc/KMOS.bin', 'KMOS', ()),
           ('Npc/KURI.bin', 'kuri', ()),
           ('Npc/BGOK.bin', 'Bmusi', ()),
           ('Npc/FSST.bin', 'statue0', ()),
           ('Npc/CANS.bin', 'CANS', ()),
           ('Npc/SRST.bin', 'SRST', ()),
           ('Npc/SEFS.bin', 'sefs', ()),
           # Tanda 6 (Astra): roca volcánica (vale también para VLCR). TRER 'tf_rock00' y WBPS 'tar1' valen en teoría, sin ver en el juego
           ('Npc/LBRC.bin', 'volcanicrock', ())]


def uni(v): return v / (np.linalg.norm(v) + 1e-12)


def malla(caras, mats, fijos, corte=ARISTA):
    """[(uv, esquinas, puntos 15 x 3, fijo, números de las esquinas, material)] por triángulo"""
    ids = {}; pos = []; T = []
    def sigue(m): return any(k[0] == '~' and k[1:] in mats[m] for k in fijos)
    for c in caras:
        f = []
        for v in c.p:
            k = tuple(np.round(v * 4096 / 3).astype(int))
            if k not in ids: ids[k] = len(pos); pos.append(v)
            f.append(ids[k])
        fijo = any(k.lstrip('~') in mats[c.mat] for k in fijos) if fijos else False
        for t in ([(0, 1, 2)] if len(f) == 3 else [(0, 1, 2), (0, 2, 3)]):
            T.append(([f[i] for i in t], [c.uv[i] for i in t], fijo, c.mat))
    pos = np.array(pos); tri = [t[0] for t in T]
    nor = [np.cross(pos[b] - pos[a], pos[c] - pos[a]) for a, b, c in tri]; nor = [uni(n) for n in nor]
    E = defaultdict(list)
    for i, t in enumerate(tri):
        for k in range(3): E[tuple(sorted((t[k], t[(k + 1) % 3])))].append(i)
    # piezas sueltas pequeñas (ojos, medallas) pegadas justo delante de la malla: se dejan planas las caras de detrás
    adj = defaultdict(set)
    for i, t in enumerate(tri):
        for v in t: adj[v].add(i)
    csz = [0] * len(T); vis = set()
    for i in range(len(T)):
        if i in vis: continue
        q = [i]; vis.add(i); comp = []
        while q:
            u = q.pop(); comp.append(u)
            for v in tri[u]:
                for nb in adj[v]:
                    if nb not in vis: vis.add(nb); q.append(nb)
        for u in comp: csz[u] = len(comp)
    for i in range(len(T)):
        if csz[i] > 8 or sigue(T[i][3]): continue
        Pi = pos[tri[i]]; pts_i = (Pi[0], Pi[1], Pi[2], Pi.mean(0)); si = set(tri[i])
        for j in range(len(T)):
            if T[j][2] or i == j or csz[j] <= 8 or not si.isdisjoint(tri[j]) or nor[i] @ nor[j] < 0.6: continue
            a, b, c = pos[tri[j]]; v0, v1 = b - a, c - a
            d00, d01, d11 = v0 @ v0, v0 @ v1, v1 @ v1; den = d00 * d11 - d01 * d01
            if abs(den) < 1e-12: continue
            for pt in pts_i:
                h = float((pt - a) @ nor[j])
                if 1e-4 < h < 0.04:
                    v2 = (pt - h * nor[j]) - a; d20, d21 = v2 @ v0, v2 @ v1
                    u, v = (d11 * d20 - d01 * d21) / den, (d00 * d21 - d01 * d20) / den
                    if u >= -0.02 and v >= -0.02 and u + v <= 1.02:
                        T[j] = (T[j][0], T[j][1], True, T[j][3]); break
    cs = np.cos(np.radians(corte)); suave = {}; recto = set()
    for e, v in E.items():
        suave[e] = len(v) == 2 and nor[v[0]] @ nor[v[1]] > cs
        if any(T[i][2] for i in v): recto.add(e)
    # los cantos que pasan por un vértice: si son dos, el canto también es una curva
    can = defaultdict(list)
    for e, s in suave.items():
        if not s: can[e[0]].append(e[1]); can[e[1]].append(e[0])
    # la normal de cada esquina: las caras de alrededor a las que se llega sin cruzar un canto
    por = defaultdict(list)
    for i, t in enumerate(tri):
        for v in t: por[v].append(i)
    ang = {}
    for i, t in enumerate(tri):
        for k in range(3):
            a, b, c = pos[t[k]], pos[t[(k + 1) % 3]], pos[t[(k + 2) % 3]]
            ang[i, t[k]] = np.arccos(np.clip(uni(b - a) @ uni(c - a), -1, 1))
    nv = {}
    for v, fs in por.items():
        que = set(fs)
        while que:
            g = [que.pop()]; n = 0
            while n < len(g):
                i = g[n]; n += 1
                for w in tri[i]:
                    if w == v: continue
                    e = tuple(sorted((v, w)))
                    if suave[e]:
                        for j in E[e]:
                            if j in que: que.discard(j); g.append(j)
            s = uni(sum(nor[i] * ang[i, v] for i in g))
            for i in g: nv[i, v] = s

    def control(i, a, b):                                                  # el punto a un tercio de a hacia b
        A, B = pos[a], pos[b]; e = tuple(sorted((a, b)))
        if e in recto: return (2 * A + B) / 3
        if suave[e]:
            j = [x for x in E[e] if x != i][0]; n = nv[i, a]
            return (2 * A + B - ((B - A) @ n) * n) / 3
        if len(can[a]) == 2:
            o = [x for x in can[a] if x != b]
            if o:
                o = pos[o[0]]; u, w = uni(B - A), uni(A - o)
                if u @ w > 0.35:
                    t = uni(u / np.linalg.norm(B - A) + w / np.linalg.norm(A - o)) if 0 else uni(u + w)
                    return A + t * np.linalg.norm(B - A) / 3
        return (2 * A + B) / 3

    sal = []
    for i, (t, uv, fijo, mat) in enumerate(T):
        a, b, c = t; P = pos[[a, b, c]]
        c3 = {(3, 0, 0): P[0], (0, 3, 0): P[1], (0, 0, 3): P[2],
              (2, 1, 0): control(i, a, b), (1, 2, 0): control(i, b, a), (0, 2, 1): control(i, b, c),
              (0, 1, 2): control(i, c, b), (1, 0, 2): control(i, c, a), (2, 0, 1): control(i, a, c)}
        m = sum(v for k, v in c3.items() if 3 not in k) / 6
        c3[1, 1, 1] = m + (m - P.mean(0)) / 2
        if fijo:
            for k in c3: c3[k] = P.T @ (np.array(k) / 3)
        pts = []
        for g in REJILLA:
            u, v, w = np.array(g) / N
            f = {0: 1, 1: 1, 2: 2, 3: 6}
            pts.append(sum(6 / (f[k[0]] * f[k[1]] * f[k[2]]) * u**k[0] * v**k[1] * w**k[2] * q for k, q in c3.items()))
        sal.append((uv, P, np.array(pts), fijo, t, mat))
    return pega(sal, sigue)


def pega(sal, sigue):
    """cada punto de una lámina se mueve lo mismo que el punto del cuerpo que tiene justo debajo"""
    lam = [i for i, t in enumerate(sal) if sigue(t[5])]; cue = [t for t in sal if not sigue(t[5])]
    if not lam or not cue: return sal
    P = np.array([t[1] for t in cue]); Q = np.array([t[2] for t in cue]); num = {g: i for i, g in enumerate(REJILLA)}
    a, e1, e2 = P[:, 0], P[:, 1] - P[:, 0], P[:, 2] - P[:, 0]; nn = np.cross(e1, e2); nn /= np.maximum(np.linalg.norm(nn, axis=1), 1e-12)[:, None]
    d00, d01, d11 = (e1 * e1).sum(1), (e1 * e2).sum(1), (e2 * e2).sum(1); den = np.maximum(d00 * d11 - d01**2, 1e-14)
    for i in lam:
        uv, L, _, fijo, t, mat = sal[i]; n = uni(np.cross(L[1] - L[0], L[2] - L[0])); pts = np.array(REJILLA) / N @ L; nue = []
        for p in pts:
            w = p - a; d20, d21 = (w * e1).sum(1), (w * e2).sum(1); v = (d11 * d20 - d01 * d21) / den; u = (d00 * d21 - d01 * d20) / den
            B = np.clip(np.stack([1 - u - v, v, u], 1), 0, None); B /= B.sum(1)[:, None]      # pesos de las esquinas 0, 1, 2
            dis = np.linalg.norm((B[:, :, None] * P).sum(1) - p, axis=1) + 1e9 * (nn @ n < 0.3); j = int(dis.argmin())
            x = B[j] * N; ent = np.minimum(np.floor(x + 1e-9), N).astype(int); fr = x - ent; k = N - ent.sum()   # el trozo donde cae
            if k <= 0: q = Q[j][num[tuple(ent)]]
            elif k == 1: q = sum(fr[c] * Q[j][num[tuple(ent + np.eye(3, dtype=int)[c])]] for c in range(3))
            else: q = sum((1 - fr[c]) * Q[j][num[tuple(ent + 1 - np.eye(3, dtype=int)[c])]] for c in range(3))
            nue.append(p + (q - B[j] @ P[j] if dis[j] < 1e8 else 0))
        sal[i] = (uv, L, np.array(nue), fijo, t, mat)
    return sal


def ejes(P):
    x = uni(P[1] - P[0]); z = uni(np.cross(P[1] - P[0], P[2] - P[0])); return np.array([x, np.cross(z, x), z])


def escribe(raiz, sal):
    """'MOD3', n; por triángulo (la estructura Round de gl3d.c): s,t de las 3 esquinas (6 s16), sus números (3 u16), modelo y
    material (2 u8), los 3 lados y 15 x 3 desplazamientos (f32, en tamaño de reposo), si es plano (u32) y las 3 esquinas en reposo (9 f32)"""
    tri = []; vistos = {}
    for ar, nom, fijos in MODELOS:
        try: L = nsbmd.de_archivo(os.path.join(raiz, ar))
        except (OSError, AssertionError) as e: print(ar, repr(e)); continue
        for n, caras, mats in L:
            if n.endswith('_S') or (nom and n != nom): continue
            firma = b''.join(c.p.tobytes() + repr(c.uv).encode() for c in caras)
            if firma in vistos: print(ar, n, '=', vistos[firma]); continue
            num = len(vistos); vistos[firma] = n; k = 0
            assert num < 256
            for uv, P, Q, fijo, t, mat in malla(caras, mats, fijos):
                if np.linalg.norm(np.cross(P[1] - P[0], P[2] - P[0])) < 1e-7: continue
                pl = np.array(REJILLA) / N @ P; d = (Q - pl) @ ejes(P).T
                lad = [np.linalg.norm(P[(i + 1) % 3] - P[i]) for i in range(3)]
                assert max(t) < 1024
                tri.append(struct.pack('<6h', *[((x + 32768) & 65535) - 32768 for p in uv for x in p]) + struct.pack('<3H2B', *t, num, mat)
                           + struct.pack('<48f', *lad, *d.ravel()) + struct.pack('<I9f', int(fijo), *P.ravel())); k += 1
            print(ar, n, len(caras), 'caras ->', k)
    os.makedirs(sal, exist_ok=True)
    with open(os.path.join(sal, 'modelos.bin'), 'wb') as f: f.write(b'MOD3' + struct.pack('<I', len(tri)) + b''.join(tri))
    print(len(tri), 'triangulos')


if __name__ == '__main__': escribe(sys.argv[1], sys.argv[2])
