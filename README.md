# Panes 95 — a Windows 95-style desktop for the Nintendo 3DS

A homebrew app (`.3dsx`) that turns your 3DS into a 90s-style desktop.

## What it has
- **Boot sequence**: BIOS-style memory test, a splash screen with a moving progress bar, and a startup chime
- **Bottom screen desktop**: icons, windows you can drag, minimize and close, a taskbar with a clock and battery, and a Start menu with a Programs submenu
- **Top screen**: a System Monitor (clock, date, battery, Wi-Fi, SD space, uptime), plus a 2× zoom of Paint and a large-text view of Notepad while either one is the active window
- **Apps**: My Computer, Explorer (browse your SD card), Notepad (uses the 3DS keyboard and saves .txt files), Calculator, Mines, Paint (saves .bmp files), Date/Time with an analog clock and calendar, Display Properties (wallpaper color and 24-hour clock), Recycle Bin, Welcome tips, About
- **Shut Down**: shut down (shows the "safe to turn off" screen), restart (back to the boot sequence), or return to the HOME Menu

## Controls
| Input | Action |
|---|---|
| Stylus | Point and click; double-tap icons to open them |
| Circle Pad / D-Pad | Move the mouse pointer |
| A | Click at the pointer |
| START | Open or close the Start menu |
| B | Close the menu or message box |
| L / R (held) | Place flags in Mines |

Files are saved in `sdmc:/panes95/`.

## Install
1. You need a 3DS with custom firmware and the Homebrew Launcher.
2. Download [`panes95.3dsx`](panes95.3dsx) from this repository and copy it to `sdmc:/3ds/` on your SD card.
3. Open it from the Homebrew Launcher.

Sounds need `sdmc:/3ds/dspfirm.cdc`, which DSP1 creates. Without it the app works, just with no sound.

## Build
Use devkitPro (devkitARM, libctru, citro2d):
```bash
make
```
Or with Docker:
```bash
docker run --rm -v $PWD:/src -w /src devkitpro/devkitarm make
```
All graphics and sounds are generated in code (`source/main.c`), so the build needs no assets.
