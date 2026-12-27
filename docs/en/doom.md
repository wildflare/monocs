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
| ← → / move the mouse sideways | Turn |
| A D / `,` `.` | Step sideways |
| Ctrl / F / J / left click | Fire |
| Space / E / right click | Open doors, press switches |
| Shift | Run |
| 1–7 / wheel | Choose a weapon |
| Esc / Enter | Menu, select (with the mouse: move up and down to choose, left click to select, right click to go back) |
| Ctrl-C | Quit at once |

Saved games and settings are kept in `~/.local/share/doom`.

- On terminals that report key releases (such as Windows Terminal), you move only while a key is down and can hold several keys. On others, a key counts as released after 0.15 seconds without input.
- A terminal only reports the mouse inside its window. To turn further, move to the edge of the window: you keep turning there for up to 2 seconds. To bring the pointer back without turning, go around outside the window and enter from the other side. The speed is under Options → Mouse sensitivity in the menu.
- The picture is 1 or 2 times 320×240, depending on the window. `DOOM_SCALE=1 doom` makes it small, for slow connections.
- The sounds are the ones made for the old PC speaker. Windows Terminal plays them. There is no music.
- To use a WAD file you own: `doom -iwad FILE.wad`.
