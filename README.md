# Spirit Tracks Remaster (en desarrollo)

> **Sin terminar.** Se puede jugar, pero faltan texturas y pruebas, y puede tener fallos. Todavía no hay una descarga lista para jugar.

*The Legend of Zelda: Spirit Tracks* en PC con texturas, menús, luz y sombras mejoradas. La idea es que se vea como el juego de Nintendo DS, pero mejor: el mismo dibujo, los mismos colores y el mismo estilo.

Está hecho sobre [ST-PC-Recomp](https://github.com/LinkFarore/ST-PC-Recomp), de LinkFarore, que es quien llevó el juego a PC. Su guía original está en [docs/README-ST-PC-Recomp.md](docs/README-ST-PC-Recomp.md).

**Necesitas tu propia copia del juego.** Este repositorio no lleva la ROM, ni texturas, ni sonido, ni texto del juego. Todo eso se crea en tu PC a partir de tu ROM. No compartas lo que se cree: contiene material del juego. Este proyecto no tiene relación con Nintendo.

## Qué cambia

- Texturas en alta resolución para los escenarios, las mazmorras, las casas, los personajes, los enemigos y los objetos.
- Menús, iconos y letras en alta resolución.
- Sombras de sol, luz nueva, y agua, hierba, arena y nieve con relieve.
- Modelos con menos picos.
- Compatible con la versión europea (Rev 1), con los menús del programa en español.
- F3 cambia entre la imagen original y la mejorada mientras juegas.

## Qué falta

- Los cielos, los resplandores y parte del agua siguen con una calidad más baja.
- Quedan rayas finas en la roca del Templo del Fuego.
- Nadie ha jugado esta versión de principio a fin.
- La ROM americana no se ha probado con las texturas nuevas.
- Crearlo solo se ha probado en el PC de desarrollo.

## Cómo crearlo en tu PC

1. Descarga el proyecto (botón **Code**, **Download ZIP**) y descomprímelo entero.
2. Haz doble clic en `CREAR-REMASTER.bat`.
3. Elige tu juego y pulsa **Crear remaster**. Al terminar, pulsa **Jugar**.

En el PC de pruebas tardó unos 25 minutos. El juego queda en `dist\remaster\st-remaster.exe`, o en la carpeta que elijas. Lleva código e imágenes de tu copia: es solo para ti, no lo compartas.

Hace falta:

- Windows 10 u 11 de 64 bits y una tarjeta gráfica con Vulkan.
- Tu propia ROM europea (Rev 1), sin modificar.
- Internet la primera vez y 8 GB libres en el disco de Windows. Las herramientas y los archivos intermedios van a `C:\STRemaster`; al terminar puedes borrar esa carpeta. No se instala nada.

Si se corta, vuelve a lanzarlo: las herramientas no se descargan otra vez. Si Windows avisa de que el archivo viene de internet, es porque no está firmado.

Desde la consola, con PowerShell 7, hace lo mismo `pwsh remaster\crear.ps1 -Rom "C:\ruta\juego.nds"`; con `-Salida` y `-Work` eliges las carpetas.

### Por partes

- `remaster\compilar.ps1` solo compila; vale tras cambiar el código.
- `remaster\receta\crear.py` solo hace las texturas, los modelos, los menús, los mapas y los iconos. Al abrirlo, sus primeras líneas explican cada paso.

Los controles están en [docs/CONTROLS.txt](docs/CONTROLS.txt).

## Licencia

El código es [GPL-2.0-or-later](LICENSE), igual que el proyecto original. Las partes de otros autores están en [THIRD-PARTY.md](THIRD-PARTY.md). «The Legend of Zelda» y «Spirit Tracks» son marcas de Nintendo.
