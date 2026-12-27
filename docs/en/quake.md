# Playing Quake

[日本語](../quake.md) | English

*This page is a translation of the Japanese one. If they differ, the Japanese page is newer.*

Quake, a 3D game, runs inside a terminal connected over ssh. As with [DOOM](doom.md), the picture is Sixel (or colored characters on terminals without it). There is no sound yet.

The game is the lite edition of [LibreQuake](https://github.com/lavenderdotpet/LibreQuake) v0.09-beta, a freely distributable set of game data for Quake. The program is [quakegeneric](https://github.com/erysdren/quakegeneric) (GPLv2, based on the published Quake source). Neither is in the Monocs repository or the published image, so you install them yourself.

## Install

On a PC (such as a Raspberry Pi 5), from this repository:

```sh
sh tools/port/quake.sh                                   # downloads and collects everything in build/port/quake-monocs (about 50 MB)
python3 tools/uart/nos.py pushdir build/port/quake-monocs /root/apps/quake
```

## Play

```sh
ssh -t root@monocs.local quake      # or log in and type quake
```

The first run takes longer because it compiles the program. A demo plays first; choose Esc → SOLO → NEW GAME.

| Key or mouse | What it does |
|---|---|
| W S / ↑ ↓ | Forward, back |
| A D | Step sideways |
| ← → / move the mouse sideways | Turn |
| Move the mouse up or down | Look up, down |
| Left button / F / Ctrl | Fire |
| Space / right button | Jump (swim up in water) |
| E / C | Swim up, down |
| Shift | Run |
| 1–8 / Q / wheel | Choose or change weapons |
| Tab | Kills and secrets |
| F6 / F9 | Quick save, quick load |
| Esc / Enter | Menu, select |
| `` ` `` | Console (type commands) |
| Ctrl-C | Quit at once |

Doors open as you approach; press switches by walking into them or shooting them. Saved games and settings are kept in `~/.local/share/quake`.

- The picture is shown at the largest 4:3 size that fits the window. On terminals that can stretch Sixel vertically, such as Windows Terminal, the number of points computed follows the window (320×240 or slightly finer); on others it is 320×240. `quake -width 640` sets the width (320 to 1280). `QUAKE_SCALE=2 quake` limits the enlargement to that many times 320×240.
- On a Zero 2 W connected over USB, a 50-line window gets about 70 frames per second (Quake itself stops at 72). Terminals that cannot stretch Sixel get about 40; a smaller window is faster. Over Wi-Fi the speed of the connection decides. `quake +timedemo demo1 | cat` measures the speed without drawing (about 140).
- The mouse at the window edge and terminals that do not report key releases work as in [DOOM](doom.md).
- To use Quake data you own, put `id1/pak0.pak` (and `pak1.pak`) in a folder and run `QUAKEDIR=FOLDER quake` (not tested with the commercial data).
