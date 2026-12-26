# Rayman Recompiled

Builds a native Windows version of the PlayStation game **Rayman (USA, SLUS-00005)** from your own disc, with true widescreen and frame interpolation. It uses the [PSXRecomp](https://github.com/mstan/psxrecomp) static recompiler.

**No game is included.** There is no ready-made download here, and there cannot be one: a built game contains code from the original disc. You need your own copy of Rayman (USA) as a `.cue`/`.bin` image.

![The build window](docs/build-window.png)

## Features

- **Widescreen**: levels show more of the map, up to 21:9, with nothing stretched. Parallax backgrounds, weather and the score display are extended to match. Menus, the world map, videos and rooms only one screen wide stay 4:3.
- **Smooth motion**: extra images between the game's own 60 per second, for displays faster than 60 Hz. Game speed and physics do not change. Needs OpenGL.
- **Launcher and in-game menu**: press F10, or Select + left stick click, to change both while playing.
- Nearest-neighbour scaling, memory cards, controllers and quick saves.

## Build

You need Windows 10 or 11 (64-bit), [git](https://git-scm.com/), [Python 3.11+](https://www.python.org/) (tick "Add python.exe to PATH") and several GB of free space.

1. Press **Code > Download ZIP** at the top of this page and unpack it.
2. Double-click **`Build Rayman.bat`**.
3. Choose your disc's `.cue` file and press **BUILD**. The first build can take a long time.
4. Press **PLAY**.

Next time, open the same window to play, or start `game\Rayman.exe`. If git or Python is missing, the window says so and opens the download page.

It fetches PSXRecomp and recomp-ui at fixed versions, applies the changes in `patches`, downloads the PSXRecomp compiler package, and builds. No Sony BIOS is needed; the free OpenBIOS is used.

To build from a command line instead:

```powershell
powershell -ExecutionPolicy Bypass -File build.ps1 -Disc "D:\Rayman (USA)\Rayman (USA).cue"
```

Everything stays inside the folder. Use `-Jobs 2` on a slow PC.

## Known limits

- Only the USA version works.
- In-between images are only drawn while the game itself runs at a full 60 per second, so a busy PC shows fewer of them.
- Boss fights have had little testing in widescreen.
- Quick saves may stop loading after a rebuild. Use the memory card for progress you want to keep.

## What is here

| Path | Contents |
|---|---|
| `src/mods` | Widescreen, frame interpolation and menu code |
| `patches` | Changes to PSXRecomp, recomp-image-core and recomp-ui |
| `game.toml`, `title.toml`, `seeds` | Settings and function addresses for the recompiler |
| `launcher/theme.ini` | Launcher colours. Your own `logo.tga` and `rayman.ttf` can go beside it |
| `launcher/text` | The build window's lettering, as pictures drawn with the fan-made *Rayman 2* font (the font is not included) |
| `Build Rayman.bat`, `launcher.ps1`, `launcher-art.ps1` | The build window and its original artwork |
| `build.ps1` | The build itself, also usable on its own |

## Licence and credits

- Everything here is under the [PolyForm Noncommercial License 1.0.0](LICENSE), like PSXRecomp, which it builds on. `patches/recomp-ui.patch` changes MIT-licensed code; see `licenses`.
- [PSXRecomp](https://github.com/mstan/psxrecomp), copyright (c) 2026 Matthew Stanley, and its [additional permissions](licenses/PSXRecomp-PERMISSIONS.md).
- [recomp-ui](https://github.com/RetroPortingToolKit/recomp-ui), MIT licence.
- TombaRecomp, a reference for drawing in-between images with PSXRecomp.
- Written with the help of Claude Code.

Rayman is a trademark of Ubisoft. This is an unofficial fan project, not made or endorsed by Ubisoft. It must stay free of charge.
