# Panes 95 — a Windows 95-style desktop for the Nintendo 3DS

A homebrew app (`.3dsx`) that turns your 3DS into a 90s-style desktop.

## What it has
- **Boot sequence**: BIOS-style memory test, a sky-and-clouds splash screen with a waving four-pane window logo and a moving progress bar, and an ambient startup sound (plus a matching shutdown sound)
- **Top screen: the desktop**: icons, windows you can drag, minimize and close, a taskbar with a clock and battery, and a Start menu with a Programs submenu, all driven by a mouse pointer you move with the Circle Pad
- **Bottom screen: touch panel**: the active program, enlarged so it's easy to use with the stylus, with its own title bar, taskbar and Start menu. With nothing open it shows a launcher with every program
- **Web Explorer**: a pretend 90s web browser with a small made-up World Wide Web, with Back, Forward, Stop, Refresh, Home, Search and Favorites buttons, an address bar, loading pages and a status bar. Sites include a home page, the Searchy! search engine (searches every site), The Daily Byte news, WeatherNow (with your real battery and Wi-Fi level), a chat room you can type in, a joke site, a games page that launches the games, and PixelPal's home page with a guestbook you can sign. It's all offline and stored in the app
- **Task Manager**: lists running programs (End Task, Switch To, New Task) and shows a CPU graph, free memory, battery and up time
- **Apps**: My Computer, Explorer (browse your SD card), Notepad (uses the 3DS keyboard and saves .txt files), Calculator, Mines, Paint (saves .bmp files), Date/Time with an analog clock and calendar, Display Properties (wallpaper color and 24-hour clock), Recycle Bin, Welcome tips, About
- **Shut Down**: shut down (shows the "safe to turn off" screen), restart (back to the boot sequence), or return to the HOME Menu

## Controls
| Input | Action |
|---|---|
| Stylus (bottom screen) | Use the active program, switch programs on the taskbar, open programs from the launcher |
| Circle Pad / D-Pad | Move the mouse pointer on the top-screen desktop |
| A | Click at the pointer (double-click icons to open them) |
| START | Open or close the Start menu |
| SELECT | Open the Task Manager |
| B | Close the menu or message box |
| L / R (held) | Place flags in Mines |

Files are saved in `sdmc:/panes95/` (including the guestbook you sign in Web Explorer).

## Install
1. You need a 3DS with custom firmware and the Homebrew Launcher.
2. Download [`panes95.3dsx`](panes95.3dsx) from this repository and copy it to `sdmc:/3ds/` on your SD card.
3. Open it from the Homebrew Launcher.

Sounds need `sdmc:/3ds/dspfirm.cdc`, which DSP1 creates. Without it the app works, just with no sound.

## Themes (use your own boot screens, icons and sounds)
Put files in `sdmc:/panes95/theme/` on your SD card and Panes 95 uses them in place of its built-in ones. Every file is optional.

| File | What it replaces |
|---|---|
| `name.txt` | The system name shown everywhere (first line, e.g. `My OS 98`) |
| `browser.txt` | The web browser's name (first line, e.g. `Super Surfer`) |
| `bios.txt` | The BIOS boot text (see below) |
| `bios_logo.png` | Logo in the top-right corner of the BIOS screen |
| `bios_badge.png` | Small logo next to the first two BIOS lines |
| `boot.png` | The splash screen (shown stretched to 400×240, with the moving bar on top) |
| `shutdown.png` | The "please wait while your computer shuts down" screen |
| `safe.png` | The "safe to turn off" screen |
| `startup.wav`, `shutdown.wav`, `ding.wav`, `tada.wav` | Startup, shutdown, error and Mines win sounds |
| `icons/<name>.png` | An icon (32×32 works best); `icons/<name>_16.png` is used for small 16×16 spots |

Images can be PNG, BMP, JPG or GIF (first frame). WAVs can be 8- or 16-bit PCM, mono or stereo, any sample rate, up to 30 seconds.

Icon names: `computer`, `recycle`, `notepad`, `paint`, `mines`, `calc`, `clock`, `folder`, `file`, `textfile`, `drive`, `floppy`, `start`, `shutdown`, `settings`, `help`, `programs`, `documents`, `pencil`, `brush`, `eraser`, `bucket`, `flag`, `printer`, `browser`, `taskmgr`.

In `bios.txt`, each line is shown one after another in a fixed-width font. These tokens are filled in:
`{MEM}` (a counting memory test), `{CPU}`, `{DATE}`, `{SD}` and `{NAME}`. Lines after a line that reads `--bottom--` are pinned to the bottom of the screen.

Theme files stay on your SD card. To bake a theme into your own copy of the app, put it in a `romfs/theme/` folder and build with `make ROMFS=romfs`; files on the SD card still take priority. Don't commit copyrighted artwork or sounds to this repository.

## Build
Use devkitPro (devkitARM, libctru, citro2d):
```bash
make
```
Or with Docker:
```bash
docker run --rm -v $PWD:/src -w /src devkitpro/devkitarm make
```
All default graphics are drawn in code (`source/main.c`). The startup and shutdown sounds are original pieces composed by `tools/gen_sounds.py` (`python3 tools/gen_sounds.py` rebuilds `data/*.bin`), so the build needs no other assets. Image loading uses the public-domain [stb_image](https://github.com/nothings/stb) (`include/stb_image.h`).
