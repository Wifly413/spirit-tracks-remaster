"""cuantos(tope, gb): cuantos procesos a la vez caben en la memoria libre, si cada uno pide esos GB (y deja uno de margen)."""
import ctypes, os


def libre():
    """GB de memoria libre, o None si no se sabe"""
    class Estado(ctypes.Structure):
        _fields_ = [('largo', ctypes.c_ulong), ('uso', ctypes.c_ulong)] + [(n, ctypes.c_ulonglong) for n in ('total', 'libre', 'ptotal', 'plibre', 'vtotal', 'vlibre', 'extra')]
    if os.name != 'nt': return None
    e = Estado(); e.largo = ctypes.sizeof(e)
    return min(e.libre, e.plibre) / 2 ** 30 if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(e)) else None


def cuantos(tope, gb):
    m = libre(); n = min(tope, os.cpu_count() or 1)
    return max(1, n if m is None else min(n, int((m - 1) / gb)))
