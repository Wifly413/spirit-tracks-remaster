"""escenario_c.py <base 4x> <terreno> [nucleo.dll]: escenario.py entero (casas, plantas, piedras, playa, bordes), con las cuentas pesadas en C y mas procesos."""
import os, sys
for v in ('OPENBLAS_NUM_THREADS', 'OMP_NUM_THREADS'): os.environ.setdefault(v, '1')
sys.path[:0] = [os.path.dirname(os.path.dirname(os.path.abspath(__file__))), os.path.dirname(os.path.abspath(__file__))]
from pathlib import Path
from multiprocessing import Pool
import escenario as E, detalle


def arranca(dll):
    if dll: E.toma, E.a_lo_largo = detalle.nucleo(dll)


if __name__ == '__main__':
    a, sal = Path(sys.argv[1]), Path(sys.argv[2]); dll = Path(sys.argv[3]).resolve() if len(sys.argv) > 3 else None
    L = [(h, a, sal, c) for d in E.T.values() for h, c in d.items()] + [(h, a, sal, None) for g in (E.PL, E.PLAYA, E.BORDE, E.LOSAS, [E.BOLA]) for h in g]
    with Pool(max(1, min(9, (os.cpu_count() or 4) - 2)), arranca, (dll,)) as P: print(sum(1 for _ in P.imap_unordered(E.una, L)), 'texturas en', sal)
