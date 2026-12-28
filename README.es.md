<div align="center">

# Spirit Tracks Remaster

**El mismo juego de Nintendo DS, con el mismo dibujo y los mismos colores, en alta resolución y en tu PC.**

[![Descargar la beta 3](https://img.shields.io/badge/descargar-beta_3-e0a030?style=flat-square)](https://github.com/Wifly413/spirit-tracks-remaster/releases/latest)
![Windows 10 y 11](https://img.shields.io/badge/Windows-10_y_11-2f7fd1?style=flat-square)
![ROM europea Rev 1](https://img.shields.io/badge/ROM-Europa_Rev_1-5a6472?style=flat-square)
[![Licencia GPL-2.0-or-later](https://img.shields.io/badge/licencia-GPL--2.0--or--later-23714a?style=flat-square)](LICENSE)

<img src="docs/images/remaster/portada.webp" width="100%" alt="Barrido entre la imagen original y la del remaster en cinco escenas: Link y un espectro, Canalias, un jefe, la Granja Conejera y la Aldea Floral">

**[Antes y después](#antes-y-después)** · **[Qué mejora](#qué-mejora)** · **[Cómo crearlo](#cómo-crearlo-en-tu-pc)** · **[Qué falta](#qué-falta)** · [English](README.md)

</div>

> [!IMPORTANT]
> **Está sin terminar y necesitas tu propia copia del juego.** Se puede jugar, pero nadie lo ha probado de principio a fin. La descarga no trae el juego: un programa crea el remaster en tu PC a partir de tu ROM.

## Antes y después

Cada imagen es un solo instante del juego: a la izquierda, el original; a la derecha, el remaster.

<table>
<tr>
<td width="50%"><img src="docs/images/remaster/tren.jpg" alt="El tren en la Región de los Bosques, mitad original y mitad remaster"><br><b>El viaje en tren.</b> Montañas, prado, vías y mandos.</td>
<td width="50%"><img src="docs/images/remaster/dialogo.jpg" alt="Una conversación junto al tren, mitad original y mitad remaster"><br><b>Las conversaciones.</b> Letras limpias, personajes con menos picos y sombras.</td>
</tr>
<tr>
<td><img src="docs/images/remaster/casa.jpg" alt="Una casa de la Aldea Niveosita, mitad original y mitad remaster"><br><b>Las casas.</b> Muebles, telas, vidrieras y alfombras.</td>
<td><img src="docs/images/remaster/tienda.jpg" alt="La tienda de Puentebajo, mitad original y mitad remaster"><br><b>Las tiendas.</b> Botellas, cofres y ladrillos.</td>
</tr>
<tr>
<td><img src="docs/images/remaster/nieve.jpg" alt="El tren en la Región de las Nieves, mitad original y mitad remaster"><br><b>La nieve.</b> Ya no es una mancha blanca: tiene relieve.</td>
<td><img src="docs/images/remaster/final.jpg" alt="Una escena de la batalla final, mitad original y mitad remaster"><br><b>Las escenas de la historia.</b> Cielos y efectos sin cuadrados.</td>
</tr>
</table>

### De cerca

<img src="docs/images/remaster/lupa.webp" width="100%" alt="Seis detalles ampliados, arriba el original y abajo el remaster: la cara de Link, el casco de un espectro, un jefe, un personaje, el botón Menú y la palanca del tren">

> «Original» son los gráficos de la DS en este mismo programa, a la resolución del PC. En la consola se ven con bastante menos resolución. Mientras juegas, <kbd>F3</kbd> cambia entre las dos versiones.

## Qué mejora

| | Original | Remaster |
|---|---|---|
| **Escenarios, personajes y objetos** | Texturas pequeñas, con los píxeles a la vista | Más de 2.500 texturas rehechas sobre el dibujo original |
| **Menús, mapas e iconos** | Pensados para una pantalla de 256 × 192 | 9.988 piezas y 374 fondos en alta resolución |
| **Modelos** | Formas con muchos picos | 364 modelos redondeados |
| **Luz** | Una mancha redonda bajo cada personaje | Sombras de sol y luces con resplandor |
| **Agua, hierba, arena y nieve** | Planas | Con relieve |

Los menús del propio programa también están en español.

La regla del proyecto es **que se note mejor, no distinto**. Si algo cambia la forma, el color o el estilo del original, se corrige.

## Cómo crearlo en tu PC

1. **[Descarga Spirit-Tracks-Remaster.zip](https://github.com/Wifly413/spirit-tracks-remaster/releases/latest/download/Spirit-Tracks-Remaster.zip)** y descomprímelo entero.
2. Haz doble clic en **`CREAR-REMASTER.bat`**.
3. **Elige tu juego** y pulsa **Crear remaster**. Al terminar, pulsa **Jugar**.

```mermaid
flowchart LR
    A["Tu ROM"] --> B["Se compila el juego"]
    A --> C["Se sacan sus gráficos"]
    C --> D["Texturas en alta resolución"]
    C --> E["Modelos redondeados"]
    C --> F["Menús, mapas e iconos"]
    B --> G["Spirit Tracks Remaster"]
    D --> G
    E --> G
    F --> G
```

Todo ocurre en tu PC y tu ROM no se envía a ningún sitio. En el de pruebas tarda unos **15 minutos**; con poca memoria libre, unos 25.

| Hace falta | |
|---|---|
| **Sistema** | Windows 10 u 11 de 64 bits |
| **Gráfica** | Compatible con Vulkan |
| **Juego** | Tu propia ROM europea (Rev 1), sin modificar |
| **Internet** | La primera vez, unos 280 MB contando la descarga, y unos 110 MB más si no tienes PowerShell 7 |
| **Disco** | 7 GB libres en el disco de Windows mientras se crea. El juego terminado ocupa 1,7 GB |

El juego queda en `dist\remaster\st-remaster.exe`, o en la carpeta que elijas. **No lo compartas:** lleva código e imágenes de tu copia.

<details>
<summary><b>Si algo falla, y dónde se guarda cada cosa</b></summary>

- Si se corta, vuelve a lanzarlo: las herramientas no se descargan otra vez.
- Si Windows avisa de que el archivo viene de internet, es porque no está firmado.
- Las herramientas y los archivos intermedios van a `C:\STRemaster`. Al terminar puedes borrar esa carpeta. No se instala nada.

</details>

<details>
<summary><b>Desde la consola y por partes</b></summary>

Con PowerShell 7, esto hace lo mismo que la ventana; con `-Salida` y `-Work` eliges las carpetas:

```powershell
pwsh remaster\crear.ps1 -Rom "C:\ruta\juego.nds"
```

- `remaster\compilar.ps1` solo compila. Vale tras cambiar el código, cuando ya has creado el remaster una vez y conservas la carpeta de trabajo. Con `-Rom` le dices dónde está tu juego.
- `remaster\receta\crear.py` solo hace las texturas, los modelos, los menús, los mapas y los iconos. Sus primeras líneas explican cada paso.
- `BUILD-WINDOWS.bat` y [docs/BUILDING.md](docs/BUILDING.md) son del proyecto original y no crean el remaster.

</details>

Los controles están en [docs/CONTROLES.txt](docs/CONTROLES.txt).

## Qué falta

- [x] Escenarios, mazmorras, casas, personajes, jefes y escenas de la historia
- [x] Menús, mapas, iconos y letras
- [x] Un programa que lo crea todo desde la ROM
- [ ] Jugarlo de principio a fin
- [ ] Probar a crearlo en más PC: de momento solo se ha hecho en el de desarrollo
- [ ] Jugar una partida del modo multijugador: sus escenarios solo se han mirado uno a uno

Solo funciona con la ROM europea (Rev 1) y en Windows. Si ves algo raro, **[cuéntalo aquí](https://github.com/Wifly413/spirit-tracks-remaster/issues/new/choose)**; una captura ayuda mucho.

## Créditos y licencia

Está hecho sobre **[ST-PC-Recomp](https://github.com/LinkFarore/ST-PC-Recomp)** 0.9.8, de LinkFarore, que es quien llevó el juego a PC. Su guía original está en [docs/README-ST-PC-Recomp.md](docs/README-ST-PC-Recomp.md).

El código es [GPL-2.0-or-later](LICENSE), igual que el proyecto original. Las partes de otros autores están en [THIRD-PARTY.md](THIRD-PARTY.md).

Este repositorio no lleva la ROM ni texturas, sonido o texto extraídos del juego; las únicas imágenes del juego son capturas de pantalla. Es un proyecto de aficionados, sin relación con Nintendo. «The Legend of Zelda» y «Spirit Tracks» son marcas de Nintendo.
