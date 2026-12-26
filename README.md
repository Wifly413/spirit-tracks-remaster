<div align="center">

# Spirit Tracks Remaster

**The Nintendo DS game on Windows, with the same artwork and the same colors, now in HD.**

[![Download: Beta 1](https://img.shields.io/badge/download-Beta_1-e0a030?style=flat-square)](https://github.com/Wifly413/spirit-tracks-remaster/releases/latest)
![Windows 10 and 11](https://img.shields.io/badge/Windows-10_and_11-2f7fd1?style=flat-square)
![ROM: Europe, Rev 1](https://img.shields.io/badge/ROM-Europe_Rev_1-5a6472?style=flat-square)
[![License: GPL-2.0-or-later](https://img.shields.io/badge/license-GPL--2.0--or--later-23714a?style=flat-square)](LICENSE)

<img src="docs/images/remaster/portada.webp" width="100%" alt="A wipe from the original graphics to the remaster in five scenes: Link and a Phantom, a village, a boss, a farm and a flower-filled town">

**[Before and after](#before-and-after)** · **[What changes](#what-changes)** · **[Build it](#build-it-on-your-pc)** · **[Status](#status)** · [Español](README.es.md)

</div>

This remaster builds on **[ST-PC-Recomp](https://github.com/LinkFarore/ST-PC-Recomp)**, LinkFarore's PC port of *The Legend of Zelda: Spirit Tracks*.

> [!IMPORTANT]
> **The remaster is playable but unfinished.** No one has tested a full playthrough yet. The download doesn't include the game. You'll need your own unmodified European Rev 1 ROM to build it on your PC.

## Before and after

Each picture is a single moment of the game, with the original on the left and the remaster on the right.

<table>
<tr>
<td width="50%"><img src="docs/images/remaster/tren.jpg" alt="The train in the Forest Realm, half original and half remaster"><br><b>Riding the train.</b> Mountains, grass, tracks and controls.</td>
<td width="50%"><img src="docs/images/remaster/dialogo.jpg" alt="A conversation beside the train, half original and half remaster"><br><b>Talking to people.</b> Clean lettering, rounder characters, real shadows.</td>
</tr>
<tr>
<td><img src="docs/images/remaster/casa.jpg" alt="A house in the snow village, half original and half remaster"><br><b>Homes.</b> Furniture, fabrics, stained glass and rugs.</td>
<td><img src="docs/images/remaster/tienda.jpg" alt="A shop, half original and half remaster"><br><b>Shops.</b> Bottles, chests and brickwork.</td>
</tr>
<tr>
<td><img src="docs/images/remaster/nieve.jpg" alt="The train in the Snow Realm, half original and half remaster"><br><b>Snow.</b> Look for the ridges in the snow beside the tracks.</td>
<td><img src="docs/images/remaster/final.jpg" alt="A story scene with a purple sky, half original and half remaster"><br><b>Story scenes.</b> Skies and effects without the blocks.</td>
</tr>
</table>

### Up close

<img src="docs/images/remaster/lupa.webp" width="100%" alt="Six enlarged details, original above and remaster below: Link's face, a Phantom's helmet, a boss, a character, the Menu button and the train lever">

> "Original" means the DS graphics running in this same program at PC resolution. On the console they look a good deal rougher. Press <kbd>F3</kbd> while you play to switch between the two.

## What changes

| | Original | Remaster |
|---|---|---|
| **Places, characters and objects** | Small textures with visible pixels | Over 2,500 textures redrawn from the original artwork |
| **Menus, maps and icons** | Made for a 256 × 192 screen | 9,988 pieces and 374 backgrounds in high resolution |
| **Models** | Angular shapes | 364 rounded models |
| **Light** | A round blob under each character | Sun shadows and lights that glow |
| **Water, grass, sand and snow** | Flat | More surface detail |

The rule is **better, not different**. The shapes, colors and style of the DS artwork stay as they were.

## Build it on your PC

### What you need

| | |
|---|---|
| **Game** | Your own unmodified ROM, Europe (Rev 1). Other versions won't work |
| **System** | 64-bit Windows 10 or 11 |
| **Graphics card** | With Vulkan support |
| **Disk** | 7 GB free on your Windows drive while it builds. The finished game takes 1.7 GB |
| **Internet** | About 280 MB the first time, the download included. Another 110 MB if you don't have PowerShell 7 |

### Steps

1. **[Download Spirit-Tracks-Remaster.zip](https://github.com/Wifly413/spirit-tracks-remaster/releases/latest/download/Spirit-Tracks-Remaster.zip)** and extract all of it.
2. Double-click **`CREAR-REMASTER.bat`**. This window opens:

   <img src="docs/images/remaster/creator.png" width="100%" alt="The build window. 1: Browse, pick your .nds file. 2: Change, choose where the game goes, optional. 3: Build remaster, start the build">

3. Click **Browse…** and select your `.nds` file. To save the game somewhere else, click **Change…**.
4. Click **Build remaster** and let it work. When it finishes, click **Play**.

The window is in Spanish if your Windows is, and in English otherwise.

It took about **15 minutes** on the PC it was tested on, and about 25 with little free memory. Everything happens on your PC and your ROM is never sent anywhere.

The game runs in English, French, German, Italian or Spanish. It follows your Windows language, and you can change it in the settings menu (<kbd>Esc</kbd>). The [controls guide](docs/CONTROLS.txt) was written for the original port, so skip its first section about starting the game.

To play again, run `st-remaster.exe` in `dist\remaster` or in the output folder you chose. **Keep the build private.** It contains code and artwork from your copy.

<details>
<summary><b>What the tool does with your ROM</b></summary>

```mermaid
flowchart LR
    A["Your ROM"] --> B["Compile the game"]
    A --> C["Extract its graphics"]
    C --> D["High-resolution textures"]
    C --> E["Rounded models"]
    C --> F["Menus, maps and icons"]
    B --> G["Spirit Tracks Remaster"]
    D --> G
    E --> G
    F --> G
```

</details>

<details>
<summary><b>If something goes wrong</b></summary>

- **The tool rejects my ROM.** In PowerShell, run `Get-FileHash -Algorithm SHA1 -LiteralPath "C:\Games\Spirit Tracks.nds"` with the full path to your file. The hash should match `dcb221a89acb894503a461c2c7d4cfdad9a06b68` (ignore capitalization).
- **It stopped halfway.** Run it again: it won't download the tools twice.
- **Windows warns you about the file.** That's because it comes from the internet and isn't signed.
- **Where things go.** Tools and intermediate files are kept in `C:\STRemaster`. You can delete that folder when it finishes. Nothing gets installed.

</details>

<details>
<summary><b>From the command line, or one part at a time</b></summary>

Open PowerShell 7 in the folder containing `CREAR-REMASTER.bat`. Replace the example path below with the path to your ROM. Use `-Salida` to change the output folder or `-Work` to change the working folder. The `-Work` path must contain only ASCII characters and no spaces.

```powershell
pwsh remaster\crear.ps1 -Rom "C:\path\to\game.nds"
```

- `remaster\compilar.ps1` only compiles. Use it after changing the code, once you have built the remaster and still have the working folder. `-Rom` tells it where your game is.
- `remaster\receta\crear.py` only makes the textures, models, menus, maps and icons. Its first lines explain each step.
- `BUILD-WINDOWS.bat` and [docs/BUILDING.md](docs/BUILDING.md) belong to the original port and don't build the remaster.

</details>

## Status

- [x] Overworld, dungeons, houses, characters, bosses and story scenes
- [x] Menus, maps, icons and lettering
- [x] One tool that builds everything from the ROM
- [ ] Play it from start to finish
- [ ] Test the build on PCs other than the development machine
- [ ] Test a multiplayer match. So far, only the individual maps have been checked.

**Spotted something odd? [Tell me about it](https://github.com/Wifly413/spirit-tracks-remaster/issues/new/choose).** A screenshot and where you were in the game help a lot.

## Credits and license

**LinkFarore** made [ST-PC-Recomp](https://github.com/LinkFarore/ST-PC-Recomp), the PC port this is based on (version 0.9.7). Its original guide is in [docs/README-ST-PC-Recomp.md](docs/README-ST-PC-Recomp.md).

The code is [GPL-2.0-or-later](LICENSE), like the original project. Work by other authors is listed in [THIRD-PARTY.md](THIRD-PARTY.md).

This repository contains no ROM and no textures, sound or text extracted from the game; the only images of the game are screenshots. It is a fan project with no connection to Nintendo. "The Legend of Zelda" and "Spirit Tracks" are trademarks of Nintendo.
