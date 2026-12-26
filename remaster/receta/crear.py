"""crear.py --rom <juego.nds> --trabajo <carpeta> --herramientas <carpeta> --materiales <carpeta>: de la ROM a las texturas HD, sin nada mas.

Pasos hechos: 1 extraer la ROM, 2 sacar las texturas de la DS, 3 primera version 4x (textures/<huella>.png),
4 pueblos, campo y vias; 5 personajes y tren; 6 mazmorras, interiores, objetos y enemigos (textures/terreno/<huella>.png);
7 lo que no va en modelos: rupias, corazones, avisos, logo, vias, humo, chispas y vidrieras; 8 modelos suavizados, agua, hierba y materiales (textures/fx); 9 menus, mapas e iconos (textures/ui2d.pak y bg2d.pak).
Lo que se crea sale del juego de cada uno: no se comparte ni va al repositorio.

En --herramientas: dl/dsd.exe y esrgan/x/realesrgan-ncnn-vulkan.exe con su carpeta models; gcc/mingw64/bin/gcc.exe es opcional
(sin el, todo tarda varias veces mas). En --materiales, las laminas pintadas (hierba, piedra, madera, nieve): no salen de la ROM. Python con numpy, scipy, Pillow y resvg_py."""
import argparse, hashlib, json, os, shutil, subprocess, sys, time
from pathlib import Path

AQUI = Path(__file__).resolve().parent; REMASTER = AQUI.parent
ROMS = {}   # huella SHA-1 de las ROM probadas -> nombre
ROMS['dcb221a89acb894503a461c2c7d4cfdad9a06b68'] = 'Europa, Rev 1'
MEZCLA = (('realesrgan-x4plus-anime', .65), ('realesr-animevideov3', .35)); SUAVE = (('realesr-animevideov3', 1),)   # suave: donde el primer modelo inventaba trazos
PRADO = 'cde56b1bd1b0e686'; TERRENO = 2516; SUELTAS = 490; VIA = '70fd1d0a0e140df2'; ANDEN = 'a73ab235b4b648dc'
sys.path.insert(0, str(REMASTER)); from hilos import cuantos
HILOS = cuantos(8, .4)


def manda(*a, **k):
    r = subprocess.run([str(x) for x in a], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors='replace', **k)
    if r.returncode: sys.exit(f'Ha fallado {Path(str(a[1] if a[0] == sys.executable else a[0])).name}:\n{r.stdout[-1500:]}')
    return r.stdout


def en_partes(orden):
    env = [dict(os.environ, PARTE=f'{i}/{HILOS}', OMP_NUM_THREADS='1', OPENBLAS_NUM_THREADS='1') for i in range(HILOS)]
    P = [subprocess.Popen([str(x) for x in orden], env=e, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True) for e in env]
    for p in P:
        err = p.communicate()[1]
        if p.returncode: sys.exit('Ha fallado un paso:\n' + err[-1500:])


def rom(a):
    h = hashlib.sha1()
    with open(a.rom, 'rb') as f:
        while b := f.read(1 << 20): h.update(b)
    if h.hexdigest() not in ROMS: sys.exit('Esta ROM no es una de las probadas: ' + ', '.join(ROMS.values()) + '.')
    manda(a.herramientas / 'dl/dsd.exe', 'rom', 'extract', '--rom', a.rom, '--output-path', a.trabajo / 'rom')


def originales(a):
    print(manda(sys.executable, AQUI / 'extraer.py', a.trabajo / 'rom/files', a.trabajo / 'tex').strip().splitlines()[-1])
    print(manda(sys.executable, AQUI / 'sueltas.py', 'saca', a.trabajo / 'rom/files', a.trabajo / 'sueltas').strip().splitlines()[-1])


def agranda(a, de, a_donde):
    """las imagenes de una carpeta a 4x con los dos modelos"""
    x = a.herramientas / 'esrgan/x'; pide = len(list(de.glob('*.png')))
    for m, _ in MEZCLA:
        (a_donde / m).mkdir(exist_ok=True); manda(x / 'realesrgan-ncnn-vulkan.exe', '-i', de, '-o', a_donde / m, '-n', m, '-s', '4', '-m', x / 'models')
        n = len(list((a_donde / m).glob('*.png')))
        if n != pide: sys.exit(f'El agrandado {m} ha dejado {n} de {pide} imagenes (hace falta una tarjeta grafica con Vulkan).')


def borra(a, *que):
    """los archivos intermedios que ya no usa ningun paso: sin esto hacen falta 3,5 GB mas de disco"""
    if a.conserva: return
    for q in que: shutil.rmtree(a.trabajo / q, ignore_errors=True)


def peso(M): return ','.join(f'{m}:{k}' for m, k in M)


def cuatro(a, tex, esc, sal):
    """la version 4x de todas las imagenes de <tex>/orig"""
    lista = tex / 'todas.txt'; lista.write_text('\n'.join(sorted(p.stem for p in (tex / 'orig').glob('*.png'))))
    manda(sys.executable, AQUI / 'base4x.py', 'prep', tex, lista, esc); agranda(a, esc / 'in', esc)
    en_partes([sys.executable, AQUI / 'base4x.py', 'post', tex, esc, peso(MEZCLA), sal])


def base(a):
    t = a.trabajo; tex = t / 'tex'; esc = t / 'esc'; sal = t / 'textures'; cuatro(a, tex, esc, sal)
    modos = json.loads((esc / 'modos.json').read_text()); S = (AQUI / 'suaves.txt').read_text().split()
    (esc / 'modos_todas.json').write_text(json.dumps(modos)); (esc / 'modos.json').write_text(json.dumps({h: modos[h] for h in S if h in modos}))
    manda(sys.executable, AQUI / 'base4x.py', 'post', tex, esc, peso(SUAVE), sal); shutil.copyfile(esc / 'modos_todas.json', esc / 'modos.json')
    # el color que el agrandado trajo del borde contrario: personajes y objetos por un lado; mapas, segun los modelos los repitan o no
    I = json.loads((tex / 'indice.json').read_text()); mapa = lambda v: v[0][0].split('/')[0] in ('Map', 'MapObj')
    (t / 'sin_mapa.json').write_text(json.dumps({h: v for h, v in I.items() if not mapa(v)}))
    manda(sys.executable, REMASTER / 'repite.py', t / 'rom/files', tex / 'indice.json', t / 'repite.json')
    manda(sys.executable, REMASTER / 'orillas.py', sal, tex / 'orig', t / 'sin_mapa.json', '--escribe')
    manda(sys.executable, REMASTER / 'orillas_mapa.py', sal, tex / 'orig', tex / 'indice.json', t / 'repite.json', t / 'orillas')
    for f in (t / 'orillas').glob('*.png'): shutil.copyfile(f, sal / f.name)
    borra(a, 'esc', 'orillas'); print(len(list(sal.glob('*.png'))), 'texturas en', sal)


def nucleo(a):
    """las cuentas mas pesadas, en C; sin gcc se hacen en Python, varias veces mas despacio"""
    gcc = a.herramientas / 'gcc/mingw64/bin/gcc.exe'; d = a.trabajo / 'nucleo.dll'
    if d.exists(): return [d]
    if not gcc.exists(): print('      sin gcc: va a tardar mucho mas'); return []
    manda(gcc, '-O3', '-msse4.1', '-fno-math-errno', '-shared', '-static', '-o', d, AQUI / 'nucleo.c', env=dict(os.environ, PATH=f"{gcc.parent}{os.pathsep}{os.environ['PATH']}")); return [d]


def escenario(a):
    t = a.trabajo; B = t / 'textures'; sal = B / 'terreno'; D = AQUI / 'datos'; py = lambda p, *r: manda(sys.executable, p, *r)
    py(AQUI / 'terreno.py', B, a.materiales, sal); py(AQUI / 'vias.py', sal, t / f'tex/orig/{ANDEN}.png', t / f'sueltas/orig/{VIA}.png'); py(REMASTER / 'camino.py', sal); py(AQUI / 'escenario_c.py', B, sal, *nucleo(a))
    py(AQUI / 'laminas.py', B, t / 'repite.json', D / 'laminas.json', a.materiales, sal); py(AQUI / 'vecinas.py', B, t / 'tex', sal); print(len(list(sal.glob('*.png'))), 'texturas en', sal)


def personajes(a):
    t = a.trabajo; B = t / 'textures'; sal = B / 'terreno'; D = AQUI / 'datos'; esr = a.herramientas / 'esrgan/x'; py = lambda p, *r, **k: manda(sys.executable, p, *r, **k)
    py(AQUI / 'figuras.py', t / 'tex', t / 'repite.json', D / 'figuras.json', esr, t / 'figuras', sal); py(AQUI / 'a_mano.py', t / 'tex', t / 'repite.json', esr, t / 'a_mano', sal)
    py(REMASTER / 'personajes.py', B, sal, D / 'principales.txt', env=dict(os.environ, ST_ORIGINALES=str(t / 'tex/orig'))); print(len(list(sal.glob('*.png'))), 'texturas en', sal)


def detalle(a):
    t = a.trabajo; B = t / 'textures'; sal = B / 'terreno'; D = AQUI / 'datos'; extra = ['--prado', sal / f'{PRADO}.png']; n = nucleo(a); extra += ['--nucleo', *n] if n else []
    for lista, donde in (('detalle.json', sal), ('calcos.json', t / 'calcos')): manda(sys.executable, AQUI / 'detalle.py', B, t / 'tex', t / 'repite.json', D / lista, donde, *extra)
    manda(sys.executable, AQUI / 'retoques.py', B, t / 'tex', t / 'repite.json', D, sal, t / 'calcos')
    manda(sys.executable, REMASTER / 'bordes.py', sal); manda(sys.executable, AQUI / 'halos.py', t / 'tex', t / 'repite.json', D / 'halos.json', sal); manda(sys.executable, AQUI / 'objetos.py', t / 'tex', D / 'objetos.json', sal); n = len(list(sal.glob('*.png')))
    if n != TERRENO: sys.exit(f'Han salido {n} texturas de {TERRENO}.')
    print(n, 'texturas en', sal)


def sueltas(a):
    t = a.trabajo; S = t / 'sueltas'; B = t / 'textures'; T = B / 'terreno'; hd = S / 'hd'; py = lambda p, *r: manda(sys.executable, p, *r); n = nucleo(a)
    cuatro(a, S, S / 'esc', S / 'x4'); py(AQUI / 'detalle.py', S / 'x4', S, S / 'repite.json', S / 'detalle.json', hd, *(['--nucleo', *n] if n else [])); py(REMASTER / 'bordes.py', hd)
    py(AQUI / 'figuras.py', S, S / 'repite.json', S / 'figuras.json', a.herramientas / 'esrgan/x', S / 'figuras', hd); py(AQUI / 'sueltas.py', 'remata', S, hd, T / f'{VIA}.png', hd)
    L = list((S / 'x4').glob('*.png')); H = list(hd.glob('*.png'))
    if len(L) != SUELTAS: sys.exit(f'Han salido {len(L)} texturas sueltas de {SUELTAS}.')
    for f in L:
        if not (B / f.name).exists(): shutil.copyfile(f, B / f.name)
    for f in H: shutil.copyfile(f, T / f.name)
    borra(a, 'sueltas', 'figuras', 'a_mano', 'calcos'); print(len(L), 'texturas sueltas,', len(H), 'de ellas repasadas')


def efectos(a):
    t = a.trabajo; B = t / 'textures'; manda(sys.executable, REMASTER / 'tiras.py', t / 'rom/files', t / 'tex/indice.json', t / 'tex/orig', B); manda(sys.executable, REMASTER / 'efectos.py', B, t / 'tex/indice.json'); manda(sys.executable, REMASTER / 'modelos.py', t / 'rom/files', B / 'fx', t / 'tex/indice.json'); print(', '.join(sorted(p.name for p in (B / 'fx').iterdir())))


def pantallas(a):
    t = a.trabajo; D = t / 'pantallas'; env = dict(os.environ, OMP_NUM_THREADS='1', OPENBLAS_NUM_THREADS='1'); py = lambda p, *r: manda(sys.executable, p, *r, env=env)
    py(AQUI / 'pantallas_ds.py', t / 'rom/files', D)
    for que, datos in (('bg', 'bg.pkl'), ('ui', 'celdas.pkl')):   # los fondos se empaquetan y se borran antes de empezar con los iconos
        d = D / que; d.mkdir(); shutil.copyfile(D / datos, d / datos); py(AQUI / 'pantallas4x.py', 'prep', que, d); agranda(a, d / 'in', d); print(py(AQUI / 'pantallas4x.py', 'post', que, d).strip().splitlines()[-1], flush=True)
        if que == 'bg': shutil.copyfile(d / 'bg2d.pak', t / 'textures/bg2d.pak'); borra(a, 'pantallas/bg')
    py(AQUI / 'iconos.py', D / 'celdas.pkl', D / 'ui/ui2d.pak', t / 'textures/ui2d.pak'); borra(a, 'pantallas', 'tex', 'rom')


PASOS = (('Extraer la ROM', rom), ('Sacar las texturas de la DS', originales), ('Primera version 4x', base), ('Pueblos, campo y vias', escenario), ('Personajes y tren', personajes), ('Mazmorras, interiores, objetos y enemigos', detalle), ('Rupias, corazones, vias, humo y vidrieras', sueltas), ('Modelos suavizados y efectos', efectos), ('Menus, mapas e iconos', pantallas))
if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0]); p.add_argument('--rom', type=Path, required=True); p.add_argument('--trabajo', type=Path, required=True); p.add_argument('--herramientas', type=Path, required=True); p.add_argument('--materiales', type=Path, required=True)
    p.add_argument('--conserva', action='store_true', help='no borra los archivos intermedios')
    a = p.parse_args(); a.trabajo = a.trabajo.resolve(); a.herramientas = a.herramientas.resolve(); a.materiales = a.materiales.resolve()
    if a.trabajo.exists() and any(a.trabajo.iterdir()): sys.exit('La carpeta de trabajo tiene que estar vacia.')
    a.trabajo.mkdir(parents=True, exist_ok=True)
    for i, (n, f) in enumerate(PASOS, 1):
        t = time.time(); print(f'[{i}/{len(PASOS)}] {n}', flush=True); f(a); print(f'      {time.time() - t:.0f} s', flush=True)
