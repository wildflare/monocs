# Playing DOOM

[日本語](../doom.md) | English

*This page is a translation of the Japanese one. If they differ, the Japanese page is newer.*

DOOM runs inside a terminal connected over ssh. The picture is Sixel (or colored characters on terminals without it), and the sound is the simple tones a terminal can play.

The game is Phase 1 of [Freedoom](https://freedoom.github.io/) 0.13.0, a freely distributable set of game data for DOOM. The program is [doomgeneric](https://github.com/ozkl/doomgeneric) (GPLv2, based on the published DOOM source). Neither is in the Monocs repository or the published image, so you install them yourself.

## Install

On a PC (such as a Raspberry Pi 5), from this repository:

```sh
sh tools/port/doom.sh                                    # downloads and collects everything in build/port/doom-monocs (about 30 MB)
python3 tools/uart/nos.py pushdir build/port/doom-monocs /root/apps/doom
```

## Play

```sh
ssh -t root@monocs.local doom       # or log in and type doom
```

The first run takes longer because it compiles the program. Use a window larger than 80×24. Windows Terminal shows it well, using Sixel.

| Key | What it does |
|---|---|
| ↑ ↓ / W S | Forward, back |
| ← → | Turn |
| A D / `,` `.` | Step sideways |
| Ctrl / F / J | Fire |
| Space / E | Open doors, press switches |
| Shift | Run |
| 1–7 | Choose a weapon |
| Esc / Enter | Menu, select |
| Ctrl-C | Quit at once |

Shots go to the mouse pointer. Otherwise the mouse works as in the original DOOM.

| Mouse | What it does |
|---|---|
| Move sideways | Aim at the pointer. Move it toward an edge of the picture to turn that way |
| Move forward or back | Walk forward or back |
| Left button | Fire |
| Right button | While held, sideways movement steps sideways. Press twice quickly to open doors and press switches |
| Middle button | Move forward |
| Wheel | Change weapons (not in the original) |
| In the menu | Move up and down to choose, left to select, right to go back |

`doom -modern` gives controls closer to today's shooters: moving the mouse forward does not walk, and the right button opens doors. `doom -relative` turns by the distance the mouse moves and shoots at the center, as in the original. You can use both together.

Saved games and settings are kept in `~/.local/share/doom`.

- On terminals that report key releases (such as Windows Terminal), you move only while a key is down and can hold several keys. On others, a key counts as released after 0.15 seconds without input.
- A terminal program cannot hide the pointer or move it back to the center, so shots go to the pointer to keep it and the aim together. You turn only while the pointer is in the outer half of the picture, and turning stops after 2 seconds without movement. After turning with the arrow keys, you shoot at the center until you move the mouse again. Walking with the mouse also continues for up to 2 seconds at the window edge. The speed is under Options → Mouse sensitivity in the menu.
- The picture (4:3) is as large as the window allows, and follows the window when you resize it while playing. `DOOM_SCALE=2 doom` limits it to that many times 320×240 (1.5 also works), for slow connections and slow terminals.
- Over Wi-Fi the picture may freeze for a moment now and then, while the game itself keeps running. The pictures take 2.5 to 3 MB per second, which leaves the Wi-Fi link little to spare. A smaller picture (`DOOM_SCALE`, or a smaller window) makes this rarer. To play with a large picture, connect over USB.
- Each sound is one to three short tones taken from the effects made for the old PC speaker. Windows Terminal plays them. They are short because it does not draw while a tone plays. There is no music.
- To use a WAD file you own: `doom -iwad FILE.wad`.
