"""tr('texto', 'text'): lo que lee quien crea el remaster, en el idioma que dice ST_IDIOMA (lo pone idioma.ps1)."""
import os

EN = os.environ.get('ST_IDIOMA') == 'en'
CUENTAS = (('texturas distintas', 'different textures'), ('texturas sueltas', 'loose textures'), ('de ellas repasadas', 'of them touched up'), ('texturas en', 'textures in'), ('fondos', 'backgrounds'), ('baldosas', 'tiles'), ('piezas', 'pieces'))


def tr(es, en): return en if EN else es


def cuenta(*a):
    """una linea de recuento, de aqui o de otro programa"""
    s = ' '.join(map(str, a))
    for es, en in CUENTAS if EN else (): s = s.replace(es, en)
    return s
