"""crear.py --rom <juego.nds> --trabajo <carpeta> --herramientas <carpeta>: de la ROM a las texturas HD, sin nada mas.

Pasos hechos: 1 extraer la ROM, 2 sacar las texturas de la DS, 3 primera version 4x (textures/<huella>.png).
Por hacer: las texturas de mas calidad (textures/terreno), menus e iconos (ui2d.pak, bg2d.pak), modelos y efectos (textures/fx).
Lo que se crea sale del juego de cada uno: no se comparte ni va al repositorio.

En --herramientas: dl/dsd.exe y esrgan/x/realesrgan-ncnn-vulkan.exe con su carpeta models. Python con numpy, scipy y Pillow."""
import argparse, hashlib, json, os, shutil, subprocess, sys, time
from pathlib import Path

AQUI = Path(__file__).resolve().parent; REMASTER = AQUI.parent
ROMS = {}   # huella SHA-1 de las ROM probadas -> nombre
ROMS['dcb221a89acb894503a461c2c7d4cfdad9a06b68'] = 'Europa, Rev 1'
MEZCLA = (('realesrgan-x4plus-anime', .65), ('realesr-animevideov3', .35)); SUAVE = (('realesr-animevideov3', 1),)   # suave: donde el primer modelo inventaba trazos
HILOS = max(1, min(8, (os.cpu_count() or 4) - 2))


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


def base(a):
    t = a.trabajo; tex = t / 'tex'; esc = t / 'esc'; x = a.herramientas / 'esrgan/x'; sal = t / 'textures'
    L = sorted(p.stem for p in (tex / 'orig').glob('*.png')); (t / 'todas.txt').write_text('\n'.join(L))
    manda(sys.executable, AQUI / 'base4x.py', 'prep', tex, t / 'todas.txt', esc)
    for m, _ in MEZCLA:
        (esc / m).mkdir(exist_ok=True); manda(x / 'realesrgan-ncnn-vulkan.exe', '-i', esc / 'in', '-o', esc / m, '-n', m, '-s', '4', '-m', x / 'models')
        n = len(list((esc / m).glob('*.png')))
        if n != len(L): sys.exit(f'El agrandado {m} ha dejado {n} de {len(L)} texturas (hace falta una tarjeta grafica con Vulkan).')
    peso = lambda M: ','.join(f'{m}:{k}' for m, k in M)
    en_partes([sys.executable, AQUI / 'base4x.py', 'post', tex, esc, peso(MEZCLA), sal])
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
    print(len(list(sal.glob('*.png'))), 'texturas en', sal)


PASOS = (('Extraer la ROM', rom), ('Sacar las texturas de la DS', originales), ('Primera version 4x', base))
if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0]); p.add_argument('--rom', type=Path, required=True); p.add_argument('--trabajo', type=Path, required=True); p.add_argument('--herramientas', type=Path, required=True)
    a = p.parse_args(); a.trabajo = a.trabajo.resolve(); a.herramientas = a.herramientas.resolve()
    if a.trabajo.exists() and any(a.trabajo.iterdir()): sys.exit('La carpeta de trabajo tiene que estar vacia.')
    a.trabajo.mkdir(parents=True, exist_ok=True)
    for i, (n, f) in enumerate(PASOS, 1):
        t = time.time(); print(f'[{i}/{len(PASOS)}] {n}', flush=True); f(a); print(f'      {time.time() - t:.0f} s', flush=True)
