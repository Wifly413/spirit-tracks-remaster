"""cuantos(tope, gb): cuantos procesos a la vez caben en la memoria libre, si cada uno pide esos GB (y deja uno de margen).
ST_MEMORIA_GB hace como si solo hubiera esos GB libres (para probar lo que haria un PC con menos memoria)."""
import ctypes, os


def libre():
    """GB de memoria libre, o None si no se sabe"""
    if os.environ.get('ST_MEMORIA_GB'): return float(os.environ['ST_MEMORIA_GB'])
    class Estado(ctypes.Structure):
        _fields_ = [('largo', ctypes.c_ulong), ('uso', ctypes.c_ulong)] + [(n, ctypes.c_ulonglong) for n in ('total', 'libre', 'ptotal', 'plibre', 'vtotal', 'vlibre', 'extra')]
    if os.name != 'nt': return None
    e = Estado(); e.largo = ctypes.sizeof(e)
    return min(e.libre, e.plibre) / 2 ** 30 if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(e)) else None


def cuantos(tope, gb):
    m = libre(); n = min(tope, max(1, (os.cpu_count() or 4) - 2))
    return max(1, n if m is None else min(n, int((m - 1) / gb)))
