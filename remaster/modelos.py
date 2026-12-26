"""modelos.py: curvas para los modelos de pocos polígonos (textures/fx/modelos.bin, lo lee gl3d.c).

Cada polígono del modelo se reparte en 16 triángulos que siguen una curva que pasa por las mismas esquinas: no cambia
ni la pose ni la proporción, solo deja de verse a facetas. Lo que se guarda es cuánto se aparta cada punto del
triángulo plano, en los ejes del propio triángulo, así que vale con cualquier animación.
Los datos salen de la ROM del usuario: no van al repositorio.

uso: python modelos.py <carpeta files de la ROM> <textures/fx> <indice.json de extraer.py>"""
import json, struct, sys, os
from collections import defaultdict
from concurrent.futures import ProcessPoolExecutor
import numpy as np
import nsbmd
from hilos import cuantos

N = 4                                                                     # trozos por lado
REJILLA = [(i, j, N - i - j) for i in range(N + 1) for j in range(N + 1 - i)]   # pesos de las esquinas 0, 1, 2
ARISTA = 95                                                               # grados: más cerrado que esto es un canto
PICO = .64                                                                # la punta de un cono: todas sus caras caen más de 50 grados
RUEDA = ('wheel', 'whl', 'tire')                                          # las ruedas son hexágonos: aquí todo el contorno es curvo
HINCHA = 'hincha'                                                         # el juego lo infla: sus caras se buscan por la textura, sin mirar cuánto han crecido
OBJETO = 62                                                               # en lo fabricado: un tubo de seis lados es redondo; una caja, no

# (archivo, modelo, materiales que se dejan planos: los ojos van pegados delante de la cara)
# con ~ delante: láminas enteras pegadas sobre el cuerpo (brillos); siguen la curva de lo que tapan, o quedarían medio enterradas; con =, lo que tapan se queda plano: un dibujo que no admite ni un pliegue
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
           ('Npc/ICBS.bin', 'ICBS', (), ARISTA, HINCHA),                  # Alentor: la barriga crece varias veces
           ('Npc/WTBS.bin', 'WTBS', ('eye',)),
           ('Npc/FIMA.bin', 'FIMA', ()),
           # Extra (Astra): Ferrus y props/enemigos limpios
           ('Npc/TMNA.bin', 'tmna', ()),
           ('Npc/TMNC.bin', 'came', (), OBJETO),
           ('Npc/GOKI.bin', 'goki', ()),
           ('Npc/BBLE.bin', 'bubble', ()),
           ('Npc/BAEY.bin', 'BAEY', ()),
           # Tanda 4 (Astra): carro/instrumentos Lokomo, jefes, NPCs, cañón y Link maquinista
           ('Npc/SYFO.bin', 'car', ()),
           ('Npc/SYFO.bin', 'cello', ()),
           ('Npc/SYSN.bin', 'biwa', ()),
           ('Npc/SYWA.bin', 'flute', ()),
           ('Npc/SYFI.bin', 'drum', ()),
           ('Npc/SYDE.bin', 'charamela', (), OBJETO),
           ('Npc/IWTS.bin', 'iwts', ('eye', '~point_')),
           ('Npc/DSBN.bin', 'DSBN', ()),
           ('Npc/DSBN.bin', 'helmet', ()),
           ('Npc/MAOS.bin', 'MAOS', ('eye',)),
           ('Npc/PMTD.bin', 'RockRoll', ('mt_bomb1',)),
           ('Npc/FDKY.bin', 'FDKY_blue', (), OBJETO),
           ('Npc/PSBS.bin', 'PSBS', ()),
           ('Npc/GOCA.bin', 'goca', ()),
           ('Npc/VCFT.bin', 'vcft', ('eye',)),
           ('Npc/VCCH.bin', 'vcch', ('mt_vcch_face',)),
           ('Npc/PTMN.bin', 'pstman', ('mt_letter',)),
           ('Npc/TREC.bin', 't_ship', ()),
           ('Train/cann/lord.bin', 'cann_lord', (), OBJETO),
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
           ('Npc/KMOS.bin', 'KMOS', (), OBJETO),
           ('Npc/KURI.bin', 'kuri', ()),
           ('Npc/BGOK.bin', 'Bmusi', ()),
           ('Npc/FSST.bin', 'statue0', ()),
           ('Npc/CANS.bin', 'CANS', ()),
           ('Npc/SRST.bin', 'SRST', ()),
           ('Npc/SEFS.bin', 'sefs', ()),
           # Tanda 6 (Astra): roca volcánica (vale también para VLCR). TRER 'tf_rock00' y WBPS 'tar1' valen en teoría, sin ver en el juego
           ('Npc/LBRC.bin', 'volcanicrock', ())]
# Tanda 16: el tren. Aquí las caras son casi todas de cuatro lados
MODELOS += [(f'Train/{v}/{j}.bin', None, ('light',), OBJETO) for v in ('loco', 'cann', 'pass', 'flat') for j in ('wood', 'iron', 'bone', 'cute', 'euro', 'fest', 'gold', 'lord')]
MODELOS += [(f'Train/mat/{m}.bin', None, (), OBJETO) for m in ('jar', 'ore', 'ice', 'kokko')]
# y el resto de personajes, enemigos y objetos con formas redondas. No están los que son angulosos a propósito: rupias, cristales, tablas
# de piedra, bloques, placas cuadradas, escudos y hojas de espada
MODELOS += [(f'Npc/{a}.bin', n, ('eye', 'mayu'), OBJETO) for a, _, n in (x.partition(':') for x in """
    ASYU:gamosu BAPH:BAPH BDEA:BDEA BDEM:BDEM BEEH:beehive BLJF:b_fish BMOC:ef_bubble BSKM:BSKM BTIR:BTIR CAGE:CAGE CASE:CASE CHUC:chuc CLMG:npc_m_a DKTR:DKTR
    DSBH:head DSBH:helmet DTGF:god_gate1 DTGM:god_gate4 DTGS:god_gate2 DTGW:god_gate3 DTRG:loco_lord DTRG:pass_lord DTRW:loco_wood ELVT:elvt FBBH:FBBH FBRD:FBRD
    FIBB:FIBB FIML:FIML FIRB:FIRB FKTR:KLTR FKTR:nltr FMLS:FIML_s GHOS:GHOS GORS:gors HAMN:bosn IWTS:iwts_head KEYB:bosskey KEYN:key KGDB:KGDB KIMB:kimb LIKE:likelike
    LTAG:deadeye LVBD:iceblock MABC:MABC MAOU:maou MARG:MARG MATR:MATR_loco_1 MBCC:MBCC MDYG:MDYG MRDO:MRDO OCTW:OCTW OLDS:olds PLSR:PLSR PMTB:PMTB PMTC:PMTC PMTD:PMTD
    PRSP:PRSP PSBL:bellblock_l PSBL:bellblock_m PSBL:bellblock_s RAT0:rat RCMS:chucrock RLST:RockRoll RNTN:RLTN_a RNTN:RLTN_b SNMB:SNMB SPID:spider STLF:stalfosA
    STLW:stalfosB STTG:target_goron STTG:target_high STTG:target_low STTG:target_ghigh STTG:target_glow STWH:stl_headB SYDE:syde SYFI:syfi SYFI:car SYFO:syfo SYRN:car SYSN:sysn SYWA:sywa
    SZKL:szkl SZKU:SZKU TEKT:tektight TGTZ:target_tarzan TPDO:torpedo TRBC:seabarrel TRER:tf_rock00 TRTG:target_s_high TRTG:target_s_low TRTT:tektightT TTKB:TTKB VCRC:sango00
    VLCR:volcanicrock WBPS:tar1 WDBA:ino WDRD:rd WPBD:wpbd WWFS:WWFS YUKY:yuky ZLBS:ZLBS""".split())]
MODELOS += [(f'MapObj/{a}.narc', n, (), OBJETO) for a, _, n in (x.partition(':') for x in """
    ACDS:ACDS ACFR:ACFR ACVC:ACVC CLMN:column CTPT:base CTPT:hammer ETNL:rockl_tunnel ETNM:rockl_tunnel ETNS:ETNS ETSD:b_door_open ETSD:between_door ETSW:b_door_open
    ETSW:between_door ETTV:mount_door ETWP:rockl_tunnel GATE:entrance_2 GSST:GSST GTRB:GTRB GTRK:GTRK GTTN:GTTN HOF0:hof0 HOF1:hof1 HOL0:HOL0 HOL1:HOL1 HOL2:HOL2_demo
    HOL2:HOL2 HOLB:HOLB HOS0:hos0 HOS1:hos1 HOST:HOST HOUS:house HOV0:hov0 HOV1:hov1 HOW0:HOW0 HOW1:HOW1 ICEB:iceblock LTRW:LTRW LVCM:burn LVVT:LVVT MTGT:god_gate1
    MTGT:god_gate2 MTGT:god_gate3 MTGT:god_gate4 MTIC:MTIC MTJR:MTJR MTOR:MTOR NPST:tmna OJTH:OJTH PLFR:PLFR_a PLFR:PLFR_b PLFR:PLFR_c PRSH:PRSH_base PRSH:PRSH_wing
    SBDE:sea_gate00 SKDI:sd STAT:statue0 STDE:statue0 SWEY:eye_switch SWRA:SWRA SWSW:ms_base SWSW:muchi_sword SWSW:muchi_ring SWWN:switch_wind TATZ:target_tarzan
    TCBT:dcannon TMWT:sea_templeA TRBL:item_barrel TRBM:TRBM TRBR:TRBR TREE:tree TREE:tree_low TREP:TREP TRES:box TRFO:TRFO TRFV:first_village TRGW:whistle_sign TRH1:TRH1
    TRH2:TRH2 TRH3:TRH3 TRPI:TRPI TRRD:TRRD TRSD:slow_sign TRSH:TRSH TRSN:TRSN TRSS:TRSS TWGS:worp_gate00 WDST:WDST WHSW:fish_switch ZDPF:gd_pflt""".split())]
MODELOS += [(f'Player/get/{n}.nsbmd', None, (), OBJETO) for n in """apdL apdM arst beee bmbL bmbM bmrn bmst bomb bowA bowl cloA cloB crwn gdpf hrtu jade keyB keyN makA mons
    mrrn pflt prlA prlB ptmL rbnt revP ring shdA shdB srod stlb swdA swdB szku trnd whip zola""".split()]
MODELOS += [('Player/link/solo.bin', n, (), OBJETO) for n in ('rev_bin', 'whiptop_open', 'whiptop', 'SrodB', 'bowA')]
# dibujos pegados que el cuerpo curvado tapaba: el sello de la espalda de Mallard (donde hay que golpear), barbas, rótulos y adornos
PEGADAS = {'MRDO': ('=seal',), 'yuki': ('~hige',), 'mount_door': ('~ft_sign',), 'gd_revP': ('~binP4',)}
MODELOS = [(a, n, (*f, *PEGADAS.get(n, PEGADAS.get('gd_' + a[11:-6], ()) if a.startswith('Player/get') else ())), *c) for a, n, f, *c in MODELOS]


def uni(v): return v / (np.linalg.norm(v) + 1e-12)


def malla(caras, mats, fijos, corte=ARISTA):  # corte: a partir de cuántos grados un canto se deja como canto
    """[(uv, esquinas, puntos 15 x 3, fijo, números de las esquinas, material)] por triángulo"""
    ids = {}; pos = []; T = []
    def sigue(m, c='~'): return any(k[0] == c and k[1:] in mats[m] for k in fijos)
    for c in caras:
        f = []
        for v in c.p:
            k = tuple(np.round(v * 4096 / 3).astype(int))
            if k not in ids: ids[k] = len(pos); pos.append(v)
            f.append(ids[k])
        fijo = any(k.lstrip('~=') in mats[c.mat] for k in fijos) if fijos else False
        for t in ([(0, 1, 2)] if len(f) == 3 else [(0, 1, 2), (0, 2, 3)]):
            T.append(([f[i] for i in t], [c.uv[i] for i in t], fijo, c.mat, len(f) == 4))   # (una cara de cuatro lados es de algo fabricado: un palo no se hincha)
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
        liso = sigue(T[i][3], '=')
        if csz[i] > 8 and not liso or sigue(T[i][3]): continue
        Pi = pos[tri[i]]; pts_i = np.array(REJILLA) / N @ Pi if liso else (Pi[0], Pi[1], Pi[2], Pi.mean(0)); si = set(tri[i])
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
                        T[j] = (*T[j][:2], True, *T[j][3:]); break
    cs = np.cos(np.radians(corte)); co = max(cs, np.cos(np.radians(OBJETO))); giro = max(.35, cs); suave = {}; recto = set()
    for e, v in E.items():
        suave[e] = len(v) == 2 and nor[v[0]] @ nor[v[1]] > (co if T[v[0]][4] or T[v[1]][4] else cs)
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
    nv = {}; pico = set()                                                  # pico: la punta de un cono; sus lados salen rectos, o quedaría roma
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
            if corte <= OBJETO and len(g) > 2 and max(nor[i] @ s for i in g) < PICO: pico |= {(i, v) for i in g}

    def control(i, a, b):                                                  # el punto a un tercio de a hacia b
        A, B = pos[a], pos[b]; e = tuple(sorted((a, b)))
        if e in recto: return (2 * A + B) / 3
        if suave[e]:
            if (i, a) in pico: return (2 * A + B) / 3
            j = [x for x in E[e] if x != i][0]; n = nv[i, a]
            return (2 * A + B - ((B - A) @ n) * n) / 3
        if len(can[a]) == 2:
            o = [x for x in can[a] if x != b]
            if o:
                o = pos[o[0]]; u, w = uni(B - A), uni(A - o)
                x, y = sorted((np.linalg.norm(B - A), np.linalg.norm(A - o)))
                if u @ w > (.25 if any(k in mats[T[i][3]] for k in RUEDA) else giro) and (corte > OBJETO or x > .6 * y):         # en lo fabricado, solo los aros: tramos parejos, no una esquina recortada
                    t = uni(u / np.linalg.norm(B - A) + w / np.linalg.norm(A - o)) if 0 else uni(u + w)
                    return A + t * np.linalg.norm(B - A) / 3
        return (2 * A + B) / 3

    sal = []
    for i, (t, uv, fijo, mat, _) in enumerate(T):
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
        alza = n * .015 * np.linalg.norm(L[1] - L[0])                      # una pizca más fuera que el cuerpo, o asoma por las juntas
        for p in pts:
            w = p - a; d20, d21 = (w * e1).sum(1), (w * e2).sum(1); v = (d11 * d20 - d01 * d21) / den; u = (d00 * d21 - d01 * d20) / den
            B = np.clip(np.stack([1 - u - v, v, u], 1), 0, None); B /= B.sum(1)[:, None]      # pesos de las esquinas 0, 1, 2
            dis = np.linalg.norm((B[:, :, None] * P).sum(1) - p, axis=1) + 1e9 * (nn @ n < 0.3); j = int(dis.argmin())
            x = B[j] * N; ent = np.minimum(np.floor(x + 1e-9), N).astype(int); fr = x - ent; k = N - ent.sum()   # el trozo donde cae
            if k <= 0: q = Q[j][num[tuple(ent)]]
            elif k == 1: q = sum(fr[c] * Q[j][num[tuple(ent + np.eye(3, dtype=int)[c])]] for c in range(3))
            else: q = sum((1 - fr[c]) * Q[j][num[tuple(ent + 1 - np.eye(3, dtype=int)[c])]] for c in range(3))
            nue.append(p + (q - B[j] @ P[j] if dis[j] < 1e8 else 0) + alza * (np.linalg.norm(L - p, axis=1).min() > 1e-6))
        sal[i] = (uv, L, np.array(nue), fijo, t, mat)
    return sal


def ejes(P):
    x = uni(P[1] - P[0]); z = uni(np.cross(P[1] - P[0], P[2] - P[0])); return np.array([x, np.cross(z, x), z])


def texturas(indice, ar, b, n, de=('',)):
    """las huellas de las texturas que lleva el modelo n (o solo las que se llaman como de): el motor solo curva lo que las lleva"""
    par = set()
    for q in (nsbmd.narc(b) if b[:4] == b'NARC' else [b]): par |= nsbmd.pares(nsbmd.lz10(q) if q[:1] == b'\x10' else q, n)
    raiz = os.path.splitext(ar)[0]; return sorted({int(h, 16) for h, v in indice.items() for f, t, p, _ in v if f.startswith((raiz + '.', raiz + '/')) and (t, p) in par and any(k in t for k in de)})


def uno(tarea):
    """los triángulos de un modelo, como van en el archivo"""
    _, _, num, caras, mats, fijos, corte = tarea; tri = []
    for uv, P, Q, fijo, t, mat in malla(caras, mats, fijos, *corte[:1]):
        if np.linalg.norm(np.cross(P[1] - P[0], P[2] - P[0])) < 1e-7: continue
        pl = np.array(REJILLA) / N @ P; d = (Q - pl) @ ejes(P).T
        lad = [np.linalg.norm(P[(i + 1) % 3] - P[i]) for i in range(3)]
        tri.append(struct.pack('<6h', *[((x + 32768) & 65535) - 32768 for p in uv for x in p]) + struct.pack('<4H', *t, num)
                   + struct.pack('<48f', *lad, *d.ravel()) + struct.pack('<2H9f', int(fijo) | 2 * any(k in mats[mat] for k in RUEDA), mat, *P.ravel()))
    return tri


def escribe(raiz, sal, indice):
    """'MOD4', n; por triángulo (la estructura Round de gl3d.c): s,t de las 3 esquinas (6 s16), sus números (3 u16) y el modelo (u16),
    los 3 lados y 15 x 3 desplazamientos (f32, en tamaño de reposo), si es plano (1) o de una rueda (2) y el material (2 u16) y las 3 esquinas en reposo (9 f32);
    después, cuántas texturas y, de cada una, su huella (u64) y el modelo que la lleva (u32, con 65536 más si es la de sus ruedas, y 1 si el juego lo infla), en orden"""
    tri = []; vistos = {}; tex = []; tarea = []; hincha = set()
    for ar, nom, fijos, *corte in MODELOS:
        ruta = os.path.join(raiz, ar)
        try: L = nsbmd.de_archivo(ruta)
        except (OSError, AssertionError) as e: print(ar, repr(e)); continue
        for n, caras, mats in L:
            if n.endswith('_S') or (nom and n != nom): continue
            firma = b''.join(c.p.tobytes() + repr(c.uv).encode() for c in caras)
            if firma in vistos:                                               # la misma forma con otro dibujo: vale la que hay
                otro, num = vistos[firma]; print(ar, n, '=', otro)
                if any(m == num for _, m in tex): tex += [(h, num) for h in texturas(indice, ar, nsbmd.lz10(open(ruta, 'rb').read()), n)]
                continue
            if len({tuple(np.round(v * 4096 / 3).astype(int)) for c in caras for v in c.p}) > 1024: print('AVISO: demasiadas esquinas', ar, n); continue
            num = len(vistos); vistos[firma] = n, num; assert num < 1024
            if corte and (ar.startswith('MapObj') or len(caras) < 60 or HINCHA in corte):          # (las figuras grandes no se confunden, y algunas cambian de color)
                T = texturas(indice, ar, nsbmd.lz10(open(ruta, 'rb').read()), n); tex += [(h, num) for h in T]
                if not T: print('AVISO: sin texturas', ar, n)
            tex += [(h, 65536 + num) for h in texturas(indice, ar, nsbmd.lz10(open(ruta, 'rb').read()), n, RUEDA)] if any(k in m for m in mats for k in RUEDA) else []
            if HINCHA in corte: hincha.add(num)
            tarea.append((ar, n, num, caras, mats, fijos, corte))
    with ProcessPoolExecutor(cuantos(8, .5)) as ex:
        for (ar, n, _, caras, *_), t in zip(tarea, ex.map(uno, tarea)): tri += t; print(ar, n, len(caras), 'caras ->', len(t))
    os.makedirs(sal, exist_ok=True)
    with open(os.path.join(sal, 'modelos.bin'), 'wb') as f:
        f.write(b'MOD4' + struct.pack('<I', len(tri)) + b''.join(tri) + struct.pack('<I', len(set(tex))) + b''.join(struct.pack('<QII', h, m, m in hincha) for h, m in sorted(set(tex))))
    print(len(vistos), 'modelos,', len(tri), 'triangulos')


if __name__ == '__main__': escribe(sys.argv[1], sys.argv[2], json.load(open(sys.argv[3], encoding='utf-8')))
