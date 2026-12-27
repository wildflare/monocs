# Playing Quake

[日本語](../quake.md) | English

*This page is a translation of the Japanese one. If they differ, the Japanese page is newer.*

Quake, a 3D game, runs inside a terminal connected over ssh. As with [DOOM](doom.md), the picture is Sixel (or colored characters on terminals without it). The sound is the simple tones a terminal can play.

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
| Mouse | Aim at the pointer. Move it toward an edge of the picture to turn that way (up and down too) |
| ← → | Turn |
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
- Shots go to the mouse pointer (the "+" in the picture). A terminal program cannot hide the pointer or move it back to the center, so this keeps the pointer and the aim together. You turn only while the pointer is in the outer half of the picture, and turning stops after 2 seconds without movement. After turning with the arrow keys, the aim is the center until you move the mouse again. For the usual style, where you turn by the distance the mouse moves, run `quake -relative`.
- The sound effects are converted to simple terminal tones, one at a time, from their pitch and loudness. Windows Terminal plays them. There are no continuous sounds such as water or wind, and no music. Windows Terminal does not draw while a tone plays, so constant shooting lowers the rate to about 50 frames per second. `quake -nosound` turns the sound off.
- Terminals that do not report key releases work as in [DOOM](doom.md).
- To use Quake data you own, put `id1/pak0.pak` (and `pak1.pak`) in a folder and run `QUAKEDIR=FOLDER quake` (not tested with the commercial data).
