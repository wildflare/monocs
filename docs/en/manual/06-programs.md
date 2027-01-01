# 6. Writing and running programs

[日本語](../../manual/06-programs.md) | English

Programs run directly from their C sources. From the second time on, a cache makes them start at once. A large application takes a while to compile the first time (about 13 seconds for `nano`; the progress is shown).

```c
#include <stdio.h>

int main(void)
{
    printf("Hello, Monocs!\n");
}
```

```sh
mkdir -p /root/work; cd /root/work
nano hello.c
run hello.c
```

## Ways to run

| Way | Use it to |
|---|---|
| `run FILE.c [ARGS]`, `run DIR` | Try something quickly |
| Put it in `/root/apps/NAME.c` or `/root/apps/NAME/` | Make your own command (runs by its name) |
| `make`, then `./prog` | Use sources that have a Linux Makefile |
| `cc -o prog a.c b.c` | Make an executable (rebuild it after changing the source) |

| `run` option | Meaning |
|---|---|
| `-lNAME` | Use a library |
| `-w` | Run again every time you save |
| `-n` | Compile only, without running (the next run starts at once) |
| `-g` | Also show the variables when it crashes |
| `-d` | Debugger |
| `-fopenmp`, `-std=c17`, `-D`, `-I` | Same as GCC |

In a program folder, `compile_flags.txt` holds the options, one per line, and `.runignore` the files to leave out.

## Good to know

- The default is C23 (gnu23). Compile errors look like GCC's and stop at the first one.
- There is no `fork` or `exec`. `system()` and `popen()` work.
- When a program ends, the OS closes its files and frees its memory.
- If you forget `-l`, a hint such as "add -lgpio" appears below the error.

## Repairing mistakes, and finding out why code is fast or slow

```sh
cfix hello.c                     # adds a missing ; or ), corrects misspelled names, adds missing #include lines
run -n -fopt-info-all hello.c    # which loops were made fast, and why the others were not
optcheck hello.c                 # is the result the same with and without optimization?
```

- `cfix` lists each repair and keeps the old file as `hello.c.orig`. With `-n` it only says what it would do.
- If `optcheck` finds a difference, the cause is usually a mistake in the program (an uninitialized variable, going past the end of an array). The program is run several times.

## Libraries

| Name | Contents |
|---|---|
| `-lgpio` `-li2c` `-lspi` `-lsoftuart` `-lpwm` | Electronics ([chapter 9](09-hardware.md)) |
| `-lqpu` | GPU |
| `-lncursesw` | Terminal screens (ncurses) |
| `-lcurl` `-lnghttp2` `-lmbedtls` `-ltls` | HTTP, TLS |
| `-liconv` | Converting character sets (SJIS, EUC-JP and so on) |
| `-lz` `-llzma` `-lzstd` `-linflate` | Compression |
| `-levent` `-lpcap` | libevent, libpcap |
| `-lmd4c` `-lstb_image` | Markdown, reading images |
| `-lraylib` | Graphics, 3D, games (below) |

To make your own library, just put .c and .h files in `/usr/lib/NAME/`.

## Graphics and 3D (raylib)

The real raylib 6.2 draws inside the terminal you are connected from over ssh. The functions are those in [raylib's list](https://www.raylib.com/cheatsheet/cheatsheet.html).

```c
#include "raylib.h"

int main(void)
{
    InitWindow(640, 400, "hello");
    SetTargetFPS(60);
    while (!WindowShouldClose()) {
        BeginDrawing();
        ClearBackground(DARKBLUE);
        DrawText("Hello!", 200, 170, 48, RAYWHITE);
        DrawCircleV(GetMousePosition(), 20, GOLD);
        EndDrawing();
    }
    CloseWindow();
}
```

```sh
run -lraylib hello.c
run -lraylib /usr/share/samples/raylib/bricks.c     # also block (a brick game with sound), cube (3D), paint (mouse) and hello
```

- It looks best in a terminal that shows Sixel (such as Windows Terminal). Others get a coarse picture made of colored characters.
- ESC or Ctrl-C ends the program.
- Sound, shaders and gamepads are not available.

## The debugger (run -d)

The commands have the same names as in gdb.

| Command | Meaning |
|---|---|
| `b FUNCTION`, `b FILE:LINE` | Choose where to stop |
| `r`, `c` | Start, continue |
| `n`, `s`, `fin` | Next line, step in, return from the function |
| `p EXPR`, `i lo` | A value, the local variables |
| `bt`, `l`, `q` | Callers, source, quit |

Only core 0 (main) stops.

## Several cores

pthread and OpenMP (`-fopenmp`) work as on Linux. Each thread takes a free core; when there are more threads than cores, they take turns. See `/usr/share/samples/primes_*.c`.

## Linux software

Put the sources and Makefile in `/root/apps/NAME/`, run `make`, and start it by its name. Lua (`make posix`), SQLite, vim, QuickJS and others run. `mi` (editor), `nano`, `fd` (file manager) and `micropython` ([Running MicroPython](../micropython.md)) are in the Release image.

## The cache

When a source, header or option changes, only what is affected is compiled again. If something looks wrong, use `cache clear NAME`.

For more, see the [programming guide](../programming-guide.md).
