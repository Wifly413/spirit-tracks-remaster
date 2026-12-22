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
- Un lanzador que cree el remaster a partir de tu ROM.

## Cómo compilarlo

Por ahora las herramientas del remaster (`remaster/`) usan carpetas fijas del PC de desarrollo (`D:\STBuild`), así que no funcionan en otro equipo sin cambios. Con esas carpetas preparadas y la ROM en `..\rom\st-eur1.nds`:

```powershell
pwsh remaster\compilar.ps1 -Traducir
```

El programa queda en `dist\remaster\`.

### Crear las texturas desde la ROM

`remaster/receta/crear.py` crea con un solo comando todo lo que el remaster añade al juego: las 3.022 texturas a más resolución, las 2.404 rehechas con más calidad, los modelos suavizados, el agua y la hierba, los menús, los mapas y los iconos.

```powershell
python remaster\receta\crear.py --rom juego.nds --trabajo carpeta_vacia --herramientas carpeta_de_programas --materiales carpeta_de_laminas
```

Hace falta:

- Windows, una tarjeta gráfica con Vulkan y tu propia ROM europea (Rev 1).
- Python con `numpy`, `scipy`, `Pillow` y `resvg_py`.
- En `--herramientas`: `dl\dsd.exe`, `esrgan\x\realesrgan-ncnn-vulkan.exe` con su carpeta `models` y, para que tarde mucho menos, `gcc\mingw64\bin\gcc.exe`.
- En `--materiales`: 13 láminas pintadas de hierba, piedra, madera y nieve. No salen de la ROM y todavía no están en el repositorio.

El resultado queda en `carpeta_vacia\textures`. Compilar el juego sigue siendo un paso aparte.

Los controles están en [docs/CONTROLS.txt](docs/CONTROLS.txt).

## Licencia

El código es [GPL-2.0-or-later](LICENSE), igual que el proyecto original. Las partes de otros autores están en [THIRD-PARTY.md](THIRD-PARTY.md). «The Legend of Zelda» y «Spirit Tracks» son marcas de Nintendo.
