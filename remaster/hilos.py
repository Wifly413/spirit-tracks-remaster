"""cuantos(tope, gb): cuantos procesos a la vez caben en la memoria libre, si cada uno pide esos GB (y deja uno de margen).
ST_MEMORIA_GB hace como si solo hubiera esos GB libres (para probar lo que haria un PC con menos memoria); ST_PARTE, la parte de la libre que toca, si se hacen dos cosas a la vez.
tarjeta(): un turno para la tarjeta grafica, que no siempre tiene memoria para dos."""
import contextlib, ctypes, os, tempfile, time


def libre():
    """GB de memoria libre, o None si no se sabe"""
    if os.environ.get('ST_MEMORIA_GB'): return float(os.environ['ST_MEMORIA_GB'])
    class Estado(ctypes.Structure):
        _fields_ = [('largo', ctypes.c_ulong), ('uso', ctypes.c_ulong)] + [(n, ctypes.c_ulonglong) for n in ('total', 'libre', 'ptotal', 'plibre', 'vtotal', 'vlibre', 'extra')]
    if os.name != 'nt': return None
    e = Estado(); e.largo = ctypes.sizeof(e)
    return min(e.libre, e.plibre) / 2 ** 30 if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(e)) else None


def cuantos(tope, gb):
    m = libre(); m = m and m * float(os.environ.get('ST_PARTE') or 1); n = min(tope, max(1, (os.cpu_count() or 4) - 2))
    return max(1, n if m is None else min(n, int((m - 1) / gb)))


@contextlib.contextmanager
def tarjeta():
    """espera a que ningun otro proceso este agrandando imagenes; si uno se cierra de golpe, Windows suelta su turno"""
    if os.name != 'nt': yield; return
    import msvcrt
    with open(os.path.join(tempfile.gettempdir(), 'st-remaster-tarjeta'), 'a+b') as f:
        while True:
            try: f.seek(0); msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1); break
            except OSError: time.sleep(.1)
        try: yield
        finally: f.seek(0); msvcrt.locking(f.fileno(), msvcrt.LK_UNLCK, 1)
