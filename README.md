# Rayman Recompiled

Builds a native Windows version of the PlayStation game **Rayman (USA, SLUS-00005)** from your own disc, with true widescreen and frame interpolation. It uses the [PSXRecomp](https://github.com/mstan/psxrecomp) static recompiler.

**No game is included.** The download has the tools and the engine; the game itself is built on your PC from your own copy of Rayman (USA), as a `.cue`/`.bin` disc image. A built game contains code from the disc, so keep it for yourself.

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

![The build window](docs/build-window.png)

## Features

- **Widescreen**: levels show more of the map, up to 21:9, with nothing stretched. Parallax backgrounds, weather and the score display are extended to match. Menus, the world map, videos and rooms only one screen wide stay 4:3.
- **Smooth motion**: extra images between the game's own 60 per second, for displays faster than 60 Hz. Game speed and physics do not change. Needs OpenGL.
- **Launcher and in-game menu**: press F10, or Select + left stick click, to change both while playing.
- **Rewind**: hold F8, or Select + right stick click, and the level runs backwards like a tape; let go to play on from there. Switch it on in Settings.
- **Fast loading**: a disc drive eight times as fast as the original. Music and videos keep their speed.
- **Settings in RecompLauncher**: screen, widescreen, smooth motion, volume, loading, Rewind and keyboard.
- **The game's own look**: the logo and lettering of the menus are made from your disc when the game is built. None of it is in this repository.
- Nearest-neighbour scaling, memory cards, controllers and quick saves.

## Set it up

You need 64-bit Windows 10 or 11 and about 1 GB of free space. Nothing else has to be installed.

1. Download **RaymanRecomp-...-Windows-x64.zip** from [Releases](../../releases/latest) and unpack it.
2. Double-click **`RaymanRecomp.exe`**.
3. Choose your disc's `.cue` file and press **BUILD**. This happens once and usually takes under a minute; an old or busy PC may need a minute or two.
4. Press **PLAY**.

Everything stays inside the folder.

## Build everything from source

The release's `kit` folder holds the engine ready-made. To build that too, get this source, [git](https://git-scm.com/) and [Python 3.11+](https://www.python.org/), then:

```powershell
powershell -ExecutionPolicy Bypass -File build.ps1 -Disc "D:\Rayman (USA)\Rayman (USA).cue"
```

It fetches PSXRecomp and recomp-ui at fixed versions, applies the changes in `patches`, downloads the PSXRecomp compiler package and builds. The first time can take up to an hour; `-Jobs 2` is easier on a slow PC. `packaging/makekit.py` then makes the kit from that build, and `src/setup/setup.cpp` is the source of `RaymanRecomp.exe`.

## Known limits

- Only the USA version works.
- In-between images are only drawn while the game itself runs at a full 60 per second, so a busy PC shows fewer of them.
- Boss fights have had little testing in widescreen.
- Quick saves may stop loading after a rebuild. Use the memory card for progress you want to keep.

## What is here

| Path | Contents |
|---|---|
| `src/mods` | Widescreen, frame interpolation and menu code |
| `src/setup` | The build program, and what makes the logo and lettering from the disc (`look.cpp`) |
| `patches` | Changes to PSXRecomp, recomp-image-core and recomp-ui |
| `game.toml`, `title.toml`, `seeds` | Settings and function addresses for the recompiler |
| `launcher/theme.ini` | Launcher colours. Your own `logo.tga` and `rayman.ttf` can go beside it |
| `launcher/text` | The build window's lettering, as pictures drawn with the fan-made *Rayman 2* font (the font is not included) |
| `src/setup` | `RaymanRecomp.exe`: reads the disc, builds the game with the kit, starts it |
| `recomplauncher.json` | Setup in RecompLauncher |
| `Build Rayman.bat`, `launcher.ps1`, `launcher-art.ps1` | The build window and its original artwork |
| `build.ps1` | The build from source |

## Licence and credits

- Everything here is under the [PolyForm Noncommercial License 1.0.0](LICENSE), like PSXRecomp, which it builds on. `patches/recomp-ui.patch` changes MIT-licensed code; see `licenses`.
- [PSXRecomp](https://github.com/mstan/psxrecomp), copyright (c) 2026 Matthew Stanley, and its [additional permissions](licenses/PSXRecomp-PERMISSIONS.md).
- [recomp-ui](https://github.com/RetroPortingToolKit/recomp-ui), MIT licence.
- TombaRecomp, a reference for drawing in-between images with PSXRecomp.
- Written with the help of Claude Code.

Rayman is a trademark of Ubisoft. This is an unofficial fan project, not made or endorsed by Ubisoft. It must stay free of charge.
