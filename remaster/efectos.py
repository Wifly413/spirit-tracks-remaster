"""efectos.py <textures> [indice.json]: las imágenes propias de los efectos del motor (textures/fx) y qué material es cada textura.

agua.png    R la malla de luz, G su resplandor, B y A la pendiente de las olas; se repite en los dos sentidos
brotes.png  4 x 2 matas y flores que el motor reparte por los prados
materiales.txt  huella y material: 1 hierba, 2 agua, 3 hierba junto a otra cosa, 4 arena, 5 personaje, 6 cielo, 7 espuma de la orilla, 8 nieve (en el tren), 9 luz, 10 hierba sobre arena, 11 nieve junto a otra cosa
suelo.png   pendiente de la arena (R, G) y de la nieve (B, A), para el relieve que dibuja el motor"""
import sys, json, re, math
from pathlib import Path
from collections import defaultdict
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

def agua(n=1024):
    r = np.random.default_rng(21); s = []
    while len(s) < 11:                                  # celdas grandes y desiguales, como la malla original
        p = r.uniform(0, 1, 2)
        if all(np.hypot(*((np.abs(p - q) + .5) % 1 - .5)) > .215 for q in s): s.append(p)
        elif r.random() < .0004: s = []
    y, x = (np.mgrid[:n, :n] + .5) / n
    def onda(k, seed):
        g = np.random.default_rng(seed); o = np.zeros((n, n)); dx = o.copy(); dy = o.copy()
        for _ in range(26):
            a, b = g.integers(-k, k + 1, 2)
            if not (a or b): continue
            f, m = g.uniform(0, 6.28), 1 / math.hypot(a, b); q = 6.2832 * (a * x + b * y) + f
            o += m * np.sin(q); dx += m * a * np.cos(q); dy += m * b * np.cos(q)
        return o / o.std(), dx / dx.std(), dy / dy.std()
    u = x + onda(5, 1)[0] * .010; v = y + onda(5, 2)[0] * .010
    D = np.stack([np.hypot((np.abs(u - a) + .5) % 1 - .5 if 0 else ((u - a + .5) % 1 - .5), (v - b + .5) % 1 - .5) for a, b in s]); D.sort(0)
    e = 1 / 46; suma = np.exp(-(D[1:5] - D[0]) / e).sum(0)     # alta en las juntas, más donde se juntan tres: nudos redondeados
    paso = lambda a, b, t: np.clip((t - a) / (b - a), 0, 1) ** 2 * (3 - 2 * np.clip((t - a) / (b - a), 0, 1))
    grueso = .50 + .10 * onda(4, 3)[0]
    malla = paso(grueso, grueso + .16, suma); brillo = paso(.02, .9, suma)
    _, gx, gy = onda(6, 4)
    c = lambda a: np.clip(a * 255 + .5, 0, 255).astype(np.uint8)
    return Image.fromarray(np.stack([c(malla), c(brillo), c(.5 + gx * .16), c(.5 + gy * .16)], -1), 'RGBA')

def brotes(t=256, ss=4):
    T = t * ss; hoja = Image.new('RGBA', (t * 4, t * 2)); r = np.random.default_rng(5)
    def brizna(d, x, y, ang, largo, ancho, c, luz):
        P = []; I = []
        for i in range(13):
            k = i / 12; a = ang + (ang - math.pi / 2) * -.55 * k; px = x + math.cos(a) * largo * k; py = y - math.sin(a) * largo * k
            w = ancho * (1 - k) ** .8 * (.55 + .9 * k if k < .5 else 1); nx, ny = math.sin(a) * w, math.cos(a) * w
            P.append((px - nx, py - ny)); I.append((px + nx, py + ny))
        M = [((a[0] + b[0]) / 2, (a[1] + b[1]) / 2) for a, b in zip(P, I)]
        d.polygon(P + I[::-1], fill=c + (255,)); d.polygon(P + M[::-1], fill=luz + (255,))
    verdes = [((88, 152, 34), (128, 190, 48)), ((104, 172, 38), (158, 216, 66)), ((76, 138, 36), (112, 176, 46)), ((122, 188, 44), (190, 234, 92))]
    def mata(d, cx, cy, n, alto):
        base = Image.new('L', (T, T)); ImageDraw.Draw(base).ellipse((cx - alto * .5, cy - alto * .13, cx + alto * .5, cy + alto * .16), fill=110)
        for a in sorted(r.uniform(.5, 2.64, n), key=lambda a: -abs(a - 1.57)):
            c, l = verdes[r.integers(4)]; brizna(d, cx + (math.cos(a)) * alto * .16 + r.uniform(-.06, .06) * alto, cy + r.uniform(-.03, .06) * alto, a, alto * r.uniform(.6, 1.05), alto * .052, c, l)
        return base
    def flor(d, x, y, R, pet, cen, n=5):
        g = r.uniform(0, 6.28)
        for k in range(n):
            a = g + k * 6.2832 / n; qx, qy = x + math.cos(a) * R * .62, y + math.sin(a) * R * .55
            d.ellipse((qx - R * .5, qy - R * .40 + R * .10, qx + R * .5, qy + R * .40 + R * .10), fill=tuple(int(v * .78) for v in pet) + (255,))
            d.ellipse((qx - R * .46, qy - R * .38, qx + R * .46, qy + R * .34), fill=pet + (255,))
        d.ellipse((x - R * .34, y - R * .30, x + R * .34, y + R * .30), fill=cen + (255,))
    for k in range(8):
        im = Image.new('RGBA', (T, T)); d = ImageDraw.Draw(im); som = Image.new('L', (T, T)); m = T * .5
        def pon(b): som.paste(Image.composite(b, som, b))
        if k < 3: pon(mata(d, m, T * (.70 + .02 * k), [11, 8, 15][k], T * [.46, .38, .52][k]))
        elif k == 3:
            for x, y, a in ((.30, .46, .24), (.66, .40, .20), (.50, .78, .30)): pon(mata(d, T * x, T * y, 6, T * a))
        elif k == 4:                                    # tréboles
            for _ in range(9):
                x, y, R = r.uniform(.24, .76) * T, r.uniform(.26, .76) * T, r.uniform(.050, .070) * T; g = r.uniform(0, 6.28); c, l = verdes[r.integers(3)]
                for j in range(3):
                    a = g + j * 2.094; d.ellipse((x + math.cos(a) * R - R * .86, y + math.sin(a) * R - R * .80, x + math.cos(a) * R + R * .86, y + math.sin(a) * R + R * .80), fill=c + (255,))
                    d.ellipse((x + math.cos(a) * R - R * .74, y + math.sin(a) * R - R * .72, x + math.cos(a) * R + R * .70, y + math.sin(a) * R + R * .58), fill=l + (255,))
        else:
            pet, cen = [((255, 253, 244), (250, 200, 56)), ((255, 222, 84), (226, 138, 34)), ((214, 190, 250), (255, 232, 130))][k - 5]
            pon(mata(d, m, T * .72, 7, T * .30))
            for x, y in ((.34, .42), (.60, .33), (.70, .60), (.44, .66))[:4 - (k == 6)]: flor(d, x * T, y * T, T * .072, pet, cen)
        sombra = Image.new('RGBA', (T, T), (62, 116, 30, 0)); sombra.putalpha(som.filter(ImageFilter.GaussianBlur(T * .025)))
        # el color bajo el borde transparente es el del propio dibujo: sin halos al alejarse
        out = Image.alpha_composite(sombra, im); hoja.paste(out.resize((t, t), Image.LANCZOS), (k % 4 * t, k // 4 * t))
    return hoja

# --- suelo.png: ruido filtrado por frecuencias; las ondas de la arena salen con bifurcaciones, como las hace el viento
def ruido(n,f,seed):
    r=np.random.default_rng(seed); F=np.fft.fft2(r.standard_normal((n,n))); k=np.fft.fftfreq(n)*n; ky,kx=np.meshgrid(k,k,indexing='ij')
    z=np.fft.ifft2(F*f(kx,ky)).real; return z/z.std()
def banda(k0,ang,dk,da):
    def f(kx,ky):
        k=np.hypot(kx,ky); a=np.arctan2(ky,kx)-ang; a=(a+np.pi/2)%np.pi-np.pi/2
        return np.exp(-((k-k0)/dk)**2-(a/da)**2)
    return f
def baja(k0): return lambda kx,ky: np.exp(-(np.hypot(kx,ky)/k0)**2)*(np.hypot(kx,ky)>0)
def pend(h,fza):
    gx=(np.roll(h,-1,1)-np.roll(h,1,1))/2; gy=(np.roll(h,-1,0)-np.roll(h,1,0))/2
    s=np.sqrt((gx**2+gy**2).mean()); return -gx/s*fza,-gy/s*fza
def suelo(n=1024):
    A=ruido(n,banda(19,.42,3.2,.30),3); env=np.clip(.75+.45*ruido(n,baja(3),4),.15,1.6)
    A=np.tanh(A*1.1); A=A-.28*A**2                                    # crestas finas y valles anchos
    ha=A*env+.55*ruido(n,baja(5),5)+.05*ruido(n,banda(90,0,40,9),6)
    B=ruido(n,banda(7,.25,3.5,.55),7); B=-np.abs(B)**.8                # ventisqueros: crestas suaves alargadas
    hn=B*1.0+1.5*ruido(n,baja(4),8)+.10*ruido(n,banda(34,.25,14,.5),9)
    k=np.fft.fftfreq(n)*n; suav=np.exp(-(np.hypot(*np.meshgrid(k,k))/60)**2); hn=np.fft.ifft2(np.fft.fft2(hn)*suav).real
    c=lambda v: np.clip(v*255+127.5+.5,0,255).astype(np.uint8)
    return Image.fromarray(np.stack([c(np.tanh(v)*.5) for v in (*pend(ha,.55),*pend(hn,.42))],-1),'RGBA')

AIRE = {'f_hyral/map04', 'f_flame/map02', 'f_flame/map03', 'f_flame2/map03', 'f_flame3/map01', 'f_forest2/map01', 'f_forest3/map02', 'f_kakushi1/map10', 'f_sand/map02', 'f_snow2/map02',
        'f_trnnpc/map01', 'f_trnnpc/map02', 'f_trnnpc/map03', 'f_water2/map02', 'f_water2/map04', 'f_water3/map10'}
def techada(a):     # casas y cuevas de las aldeas: sus salas menos la 0 y las de AIRE (la misma lista que under_roof en assist_st.c)
    m = re.match(r'Map/((f_\w+)/map(\d+))', a)
    return bool(m) and (m[2] in ('f_ajito2', 'f_passenger', 'f_pirate', 'f_kakushi4') or int(m[3]) > 0 and m[1] not in AIRE)

def materiales(ix):
    uso = defaultdict(set); arch = defaultdict(set)
    for h, v in ix.items():
        for a, t, *_ in v: uso[h].add((a, t)); arch[a].add(t)
    salas = {a for a in arch if a.startswith(('Npc/RM', 'Npc/RB'))}
    gente = {a for a, ts in arch.items() if a.startswith('Npc/') and a not in salas and any(re.search(r'eye|face|mouth|kuti|kao|hair|body', t, re.I) for t in ts)}
    M = {}
    for h, U in uso.items():
        T = {t for _, t in U}; A = {a for a, _ in U}
        # el cielo no recibe luz por caras (se verían cuñas oscuras). También los que comparte con una escena: sunny, cloudy36...
        if any(a.startswith('VrBox/') for a in A) or T & {'kumo', 'kumori', 'sunnyOP', 'sunny256b', 'sunny512b', 'cloudy36', 'cloudyB', 'cloudyB_top', 'pl_bg', 'docksea', 'vr_rbfr'} or U & {('Npc/DMFR.nsbtx', 'sky00')}: m = 6
        elif T & {'SeaA', 'SeaB', 'SeaGrad', 'ocean6'}: m = 2
        elif T & {'field1_f0_0', 'mt_kusa_s', 'mt_kusa', 'k_siba01'}: m = 1
        # las que llevan un borde o tierra nunca van en 1: el motor las mezcla con una copia movida y el borde saldría donde no es
        elif T & {'SunaKiwa', 'mt_suna', 'field1_g1', 'field1_g2', 'field1_g3', 'fu_rdf_0', 'fu_rdf_a', 'fu_rdf_ab'}: m = 10     # hierba sobre arena
        elif T & {'field1_f1_0', 'field1_f2_0', 'field1_f3_0', 'field1_f4_0', 'field1_f6_0', 'field1_f6', 'mt_kusatuti_s', 'mt_kusatuti', 'k_siba02', 'KusaKiwa', 'k_siba03', 'mt_kusakabe', 'mt_grnmtn_s', 'tf_cliff', 'field1_c0'} or any(t.startswith(('fr_rdf_', 'fu_plf', 'fu_pls')) for t in T): m = 3
        elif T == {'Nami'}: m = 7
        elif T & {'suna00', 'field1_g0', 'Suna'}: m = 4
        elif T & {'mt_snow_s', 'tf_snow00'}: m = 8
        elif T & {'mt_tunagi', 'tf_ss00', 'tf_yuki_cliff', 'mt_karekusa', 'mt_karekusa_s', 'karekusa'}: m = 11   # nieve junto a hierba o roca
        # luz pura (el haz de las salidas, los resplandores del suelo): no recibe sombras
        elif any(x.startswith('MapObj/EXIT') and y == 'approach' for x, y in U) or any(x.startswith('sad_') for x in T): m = 9
        elif A - salas and all(a.startswith(('Player/link', 'Player/zelda', 'Train/driver')) or a in gente for a in A - salas): m = 5
        elif any(re.match(r'Map/(d_|tekiya)', a) or techada(a) for a in A) or not A - salas: m = 12     # paredes y suelos de cueva, templo, casa o sala de jefe: no dan sombra de sol
        else: continue
        M[h] = m
    M['335228448446ca90'] = 2   # SeaB, el fondo del mar de la aldea
    return M

# la cara de Zelda en forma de espíritu: el juego le anima la paleta, y cada ojo, ceja y boca se reconoce por su dibujo sin colores
# (gl3d.c, tex_shape): 'forma huella' de zeld_eye.*, zeld_mayu*.* y zeld_mouth.*
FORMAS = """
a0d3cc86ed6bf78d e8938c8ffaa36c46  a3c38e32fcd38ab6 2f8c816912c5f26e  18702ab37415c57a 0118bfea1900f1d3  29fede9dc0240772 5aae25ec68fe2ce4
a27a87e94e13e056 9340675b3da21a04  e900086c3f671f1b e8737b44355a3ec3  26d79b943dddbd70 ca34c9ae9f8e132e  83407bb68a2212ec 53e74569a76c306f
75ba3e134b2d8dff 4f15b3493f7fc83c  5b8298edbe75c834 adf9e8d84d2f7595  1934c4fc4081f30a dae737db2bcfb077  62082de1b8788e3a 2933787b1c47f284
7bf3d8435a4dbfc5 c309621664c56929  5d5ee8418285b7ca d465ed16cb8e7957  7c67c55c2340c473 995d3d2cc9afe716  8ff57fd5bf70eb9b cc783c26a032a2cf
430a4a29b2a6f65d 2e8a1afbc895d186  dae4313f34e846a5 cfae9ead8caae574  9f664ed2e4be8fc9 492b8444957056f1  2106af831b53ccd5 6d4a772e6d4ebb2e
9d24eed2a85f21bb 9851e91e7563575e  7a5f324bd0535b94 76bf5bfc9c60e56b  8e19d192d8a03a72 552a7a2c300da5f0  47ec55f819f15251 6e139c666f791056
2819586e30ad407a 38b3bdf7210ecf52  35365bc10ebcdd8f 841eba4ac1450760  b7920039104a46b8 eb8a65c38edff9a5
""".split()

if __name__ == '__main__':
    fx = Path(sys.argv[1]) / 'fx'; fx.mkdir(exist_ok=True)
    agua().save(fx / 'agua.png'); brotes().save(fx / 'brotes.png'); suelo().save(fx / 'suelo.png')
    M = materiales(json.load(open(sys.argv[2] if len(sys.argv) > 2 else 'D:/STBuild/tex/indice.json')))
    # dibujos a los que el juego les anima la paleta: el motor usa el HD y lo tiñe (Zelda en forma de espíritu)
    (fx / 'tintes.txt').write_text('0d481d540362b03a\nc698db4885e8bc1f\n')
    (fx / 'formas.txt').write_text(''.join(f'{a} {b}\n' for a, b in zip(FORMAS[::2], FORMAS[1::2])))
    (fx / 'materiales.txt').write_text(''.join(f'{h} {m}\n' for h, m in sorted(M.items())))
    from collections import Counter; print(Counter(M.values()), '->', fx)
