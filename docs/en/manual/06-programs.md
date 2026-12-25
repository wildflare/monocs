# 6. Writing and running programs

[日本語](../../manual/06-programs.md) | English

Monocs contains a compiler (slimcc-a64) and **compiles and runs C source on the spot**. You do not need a Pi 5.
The details of how to write programs, the available functions and the pitfalls are in the [programming guide](../programming-guide.md). This chapter is the entry point to it.

## 6.1 Four ways to run a program

| Way | Example | Good for |
|---|---|---|
| `run` | `run hello.c a b`, `run DIR`, `run -` | Writing something small and trying it right away |
| By name | put `/root/apps/hello.c` and type `hello a b` | Using it as your own command |
| `make` | `make`, `make posix` | Sources that come with a Linux Makefile |
| `cc -o` | `cc -o hello hello.c && ./hello` | Making an executable (as on Linux) |

In every case, **from the second time the cached compile results** (`/var/cache/slimcc`) are used, so the program is only loaded. (Details in 6.8.)
When you change a source file or a header it reads, only the changed files are compiled again.

### run

```sh
run hello.c args…            # .c can be omitted (run hello)
run -std=c17 -DDEBUG -lgpio prog.c   # options go before the file
run /root/apps/mi file.txt   # for a folder, all the .c files in it (and its Makefile) together
run -                        # C typed at the keyboard (ends with a line containing only . or with Ctrl-D)
run -w prog.c                # run again every time the file is saved (end with Ctrl-C)
run -g prog.c                # also show local variables when it crashes (no optimization)
run -d prog.c [args]         # debugger (stop and step line by line while inspecting; no optimization)
```

No files are created (used like `tcc -run`).

`run -g` (2026-12-03) compiles without optimization, and when the program stops (an exception or Ctrl-C) it also shows the local variables of the function where it stopped and of its callers (11.2). It is slower because nothing is optimized, so use it only when investigating. It also works with `-w` (`run -w -g prog.c`). Writing `-g` in compile_flags.txt has the same effect. Variables of functions in the `/usr/lib` libraries are not shown.

`run -d` (2026-12-04) is a debugger. At the `(mdb)` prompt it accepts commands with the same names as Linux's gdb. Set breakpoints before starting the program, start it with `run`, and when it stops, look at variables or step line by line.

| Command | What it does |
|---|---|
| `break LOC` (b), `tbreak LOC` | Stop at LOC (tbreak only once). LOC is a function name, `FILE:LINE`, `LINE` or `*ADDRESS` |
| `delete [N]` (d), `disable [N]`, `enable [N]`, `info break` (i b) | Delete, disable, enable or list breakpoints |
| `run` (r), `start` | Start (start stops at the beginning of main) |
| `continue` (c) | Until the next stop |
| `next` (n), `step` (s) | To the next line (next does not stop inside called functions; step goes into them) |
| `finish` (fin) | Until the current function returns |
| `print EXPR` (p) | Print a value. `x`, `*p`, `p->x`, `s.a`, `a[3]`, `&x`, `p + 1`, `$pc`, `$sp`, `$x0` |
| `info locals` (i lo) | The local variables (and arguments) of the selected frame |
| `backtrace` (bt), `up`, `down`, `frame N` | The call stack and selecting a frame (print and info locals use that frame) |
| `list [LOC]` (l) | 10 lines of source |
| `quit` (q) | Stop the program and leave |

- Pressing Enter on an empty line repeats the previous `next`, `step`, `continue` or `list`.
- Ctrl-C while running stops at the next line (immediately if the application's code is running; inside an OS function such as printf or sleep, at the next line after it returns).
- When the program crashes with an exception, it also stops at that line (after inspecting, end with `continue` or `quit`; the exit status is 139).
- Commands can also be read from standard input (`run -d prog.c < cmds.txt`; when it is not a terminal, the commands are echoed too).
- Variables are read from a table made, as with `run -g`, by compiling without optimization (struct members, arrays and what pointers point to as well). Variables with the same name in inner blocks are not told apart (the one declared later is used).
- Only code running on main's core (core 0) stops. pthread and OpenMP threads (on other cores) pass breakpoints without stopping (they keep running).
- It does not stop inside nested applications (run with system()). It does not go into the `/usr/lib` libraries or OS functions (step skips over such functions).

`run -w` (2026-12-03) is for trying things out while editing in your PC's editor. Mount Monocs on the PC with `sshfs monocs:/ ~/monocs`, keep `run -w prog.c` running in a Monocs terminal (ssh or another), and every time you save on the PC, the program is compiled and run again.
- If you save while it is running, it is stopped and started again. After it ends, it waits for the next save.
- On a compile error, the error is shown and it waits for the next save.
- What is watched: for a file, that file and the headers (.h) in the same folder (and below); for a folder (`run -w DIR`), the .c, .h, Makefile and compile_flags.txt below it.
- Sending files with scp, sftp or HTTP works the same way. Only one application runs on Monocs at a time, so this cannot be used while editing with mi on Monocs itself (quit mi, then use `run`).

### By name

Anything on the `PATH` (`/root/apps:/usr/bin`) runs by its name alone.

- `/root/apps/NAME.c` (a single file), or `/root/apps/NAME/` (a folder with .c files, a Makefile and compile_flags.txt).
- The commands that come with Monocs (`/usr/bin/ls.c` and so on) work the same way: they run from source.

### make

If a folder has a Linux `Makefile`, it is read to decide which files to compile and with which options (the Makefile's commands are not run).

```sh
cd /root/apps/lua
make posix               # choose a target and variables (remembered in the folder's .monocs-make)
lua                      # run it by name (built the chosen way)
make clean               # forget the chosen way
make hello               # without a Makefile, just compile hello.c
```

`make` compiles to check for errors and fills the cache; it **does not create an executable**. Run the program by name or as `./prog`.

`make` (/usr/bin/make) writes what it read to the folder's `.monocs-plan`, which running by name, `./prog` and `run DIR` use. When you change the Makefile, it is rewritten automatically the next time you run the program (no need to type make again).

### cc

```sh
cc -o prog a.c b.c -lgpio      # an executable (in Monocs's own format; run it with ./prog)
cc -c x.c -o x.o               # a .o (used when building the Monocs kernel)
```

`-std=`, `-D`, `-U`, `-I`, `-lNAME`, `-fopenmp` and `-include` take effect. `-O2`, `-Wall`, `-g` and the like are silently ignored.
An executable stays the same when you change the source, so build it again.

## 6.2 Which folder to work in

For trying things out, **make a folder of your own under `/root`** (`/root` is home and is never touched by Monocs updates).

```sh
mkdir -p /root/work      # any name will do (proto, src …)
cd /root/work
mi test.c
run test.c               # compile and run on the spot
```

When it is finished and you want to call it by name as a command, move it to `/root/apps`.

```sh
mv /root/work/hello.c /root/apps/     # now runs as hello from anywhere
```

| Folder | Good for | Keep in mind |
|---|---|---|
| `/root/work` and the like (you create them) | Prototypes and experiments | Not on the PATH, so run things with `run` or `./prog` |
| `/root/apps` | Your own commands, called by name | Every `.c` and folder here becomes a command name (prototypes would show up in Tab completion and so on) |
| `/tmp` | One-off work | **Emptied at every boot** |
| Under `/usr` | Do not put things here | Replaced by Monocs updates |

To write in an editor on your PC, mount with `sshfs monocs:/ ~/monocs` and open `~/monocs/root/work` like a local folder. Keep `run -w FILE.c` running on Monocs and the program runs again every time you save.

## 6.3 Your first program

```c
#include <stdio.h>

int main(int argc, char **argv)
{
    printf("Hello, Monocs!\n");
    for (int i = 0; i < argc; i++)
        printf("argv[%d] = %s\n", i, argv[i]);
    return 0;
}
```

Write it with the editor `nano` on Monocs (`nano /root/apps/hello.c`) and run it with `hello a b`. If you wrote it on a Pi 5,
use `python3 tools/uart/nos.py run hello.c a b` (send, build and run).

## 6.4 Things to know

- **The default standard is gnu23** (C23 with GNU extensions). Calling an undeclared function is an error (not a warning).
- Most of C23 is available. `_Complex` (`<complex.h>`), `_Thread_local` (in applications and services), `<endian.h>` and `<byteswap.h>` (`be32toh`, `bswap_32` and so on) and OpenMP (`-fopenmp`) work as on Linux. What is missing (C++, some `long double` arithmetic and so on) is listed in [chapter 14](14-appendix.md).
- **Compile errors** look like GCC's (`FILE:LINE:COL: error: …`, the line with its number and a `^` marker), and compiling stops at the first one. A missing ";" points at the end of the previous line, a misspelled name gets `did you mean`, and a forgotten `#include` gets a hint about the missing header.
- **Only the functions in the OS function table (`os/api/api.def`, about 1,030 functions) can be used.** Anything else fails when you run the program with
  something like `link error: undefined symbol 'fork'`.
- Only one program runs at a time. There is no `fork` or `exec`, but `system()` and `popen()` work (they run nested).
- `dup`, `dup2` and `dup3` work as on Linux (since 2026-12-11). Use `dup2(fd, 1)` to send standard output to a file or socket, and `saved = dup(1)` to restore it later. Re-pointing 0–2 lasts only while the application runs; afterwards the shell's redirections are back.
- **When an application ends, the OS cleans up**: open files and sockets are closed, and all malloc'ed memory is thrown away, including what was never freed.
- Static variables start from their initial values every time you run the program.
- Keyboard input works like a Linux terminal (one line per Enter; to read one character at a time, turn off ICANON with `tcsetattr`).
- NULL dereferences, stack overflows and writes to OS code stop the program with an exception; the function where it stopped is shown and you are back at the shell.

## 6.5 Shared libraries

They are kept as C source in `/usr/lib/NAME/`; adding `-lNAME` compiles them in with your program.

| Library | Contents |
|---|---|
| `-lgpio` | GPIO ([chapter 9](09-hardware.md)) |
| `-li2c`, `-lspi`, `-lsoftuart`, `-lpwm` | I2C, SPI, a software UART, PWM |
| `-ltls` | Connecting over TLS (HTTPS); based on BearSSL |
| `-linflate` | Decompressing gzip and zlib |
| `-lz` | zlib 1.4 (compression and decompression; as on Linux) |
| `-llzma` | liblzma from XZ Utils 5.8.5 (compressing and decompressing .xz and .lzma; `#include <lzma.h>`; as on Linux) |
| `-lzstd` | Zstandard 1.6.0 (`#include <zstd.h>`; as on Linux) |
| `-lpcap` | libpcap 1.11.1 (packet capture; `#include <pcap/pcap.h>`; as on Linux) |
| `-lcurl` | libcurl 8.24.0 (with mbedTLS for HTTPS and nghttp2 for HTTP/2; as on Linux) |
| `-lnghttp2` | nghttp2 1.72.0 (HTTP/2; as on Linux) |
| `-lmd4c` | MD4C 0.6.0 (parse Markdown, convert it to HTML; `#include <md4c.h>`, `<md4c-html.h>`; as on Linux) |
| `-lstb_image` | stb_image 2.34 (load PNG, JPEG, GIF, BMP and other pictures; just `#include <stb_image.h>`, without `STB_IMAGE_IMPLEMENTATION`) |
| `-levent` | libevent 2.1.12 ([chapter 8](08-network.md), 8.5) |
| `-lncursesw` | ncurses 6.6 (the real one: windows, scrolling and everything; `-lncurses` and `-ltinfo` work too). Without it you get Monocs's small curses (stdscr only) |
| `-lqpu` | An assembler for the GPU (QPU) and running programs on it (functions specific to the Zero 2 W; [chapter 9](09-hardware.md), 9.7) |

If you forget `-lNAME` and `#include` a library's header (such as `monocs_pwm.h`), below "'monocs_pwm.h' file not found" you get the hint
`note: monocs_pwm.h is in the library /usr/lib/pwm; add -lpwm …` (the library is not linked automatically, so that it behaves like gcc on Linux).

To make your own, put .c and .h files in `/usr/lib/NAME/`, options (one per line) in `compile_flags.txt` if needed, and files to leave out in `.runignore`.

## 6.6 Multicore

- **pthreads**: while free cores remain, each thread gets a whole core (with services running, that means cores 1 and 2). If you create more, they take turns on cores 1 and 2 (when they wait and every 10 ms; up to 64 threads).
- **OpenMP**: `-fopenmp`. `#pragma omp parallel for` and the like work. A loop marked `#pragma omp target teams distribute parallel for` runs on the GPU when it has enough computation (Zero 2 W; 9.7).
- **Monocs's own functions**: `monocs_core_start(core, function, argument)` and `monocs_core_wait(core)`.

Examples: `/usr/share/samples/primes_pthread.c`, `primes_omp.c` and `primes_mc.c` (on the board, 1155, 714 and 497 ms with 1, 2 and 3 cores).

## 6.7 Running Linux software

The goal is to run Linux sources and Makefiles unchanged by putting the whole folder in `/root/apps/NAME/`.
These run today (mi, fd and nano come with the release image; the others are only on the developer's board):

| Software | How to run | Notes |
|---|---|---|
| mi (editor) | `mi FILE` | By the author of Monocs |
| fd (file manager) | `fd [DIR]` | By the author of Monocs |
| Lua 5.4.9 | `make posix`, then `lua` | Passes the official tests |
| SQLite 3.54.1 | `sqlite3 FILE.db` | The first compile takes about 12 s |
| vim 9.2 | `vim FILE` | The first compile takes tens of seconds (progress is shown) |
| QuickJS | `qjs FILE.js` | Passes most of the official tests |
| GNU nano 9.3 | `nano FILE` | Uses ncurses (`-lncursesw`). Built with `tools/port/nano.sh`. The first compile takes about 20 s |
| Telescope 0.11 (a Gemini and Gopher browser) | `telescope [URL]` | A small patch (third_party/patches/telescope: threads instead of fork and exec). TLS through the libtls-style API (`-ltls`). Built with `tools/port/telescope.sh` |

To send a folder from a Pi 5, use `sh tools/apps/push.sh ~/dev/tools/NAME` (with `-a`, the whole folder is sent, documents and tests included, so the contents match the local copy; the code is copied unchanged).
When a function is missing, it is added to the OS (how each program was ported is recorded in `CLAUDE.md`, Japanese).
For software that uses configure, run it on a Pi 5 as a cross build with `--host=aarch64-none-elf` and `CC=` set to `tools/port/monocs-cc`
(a stand-in compiler that runs slimcc with Monocs's headers and, when linking, only checks that no functions are missing; `sh tools/port/sysroot.sh`
collects the headers in build/monocs-root). Examples: `tools/port/nano.sh`, `tools/ncurses/mkncurses.sh`.

## 6.8 The compile cache

`run`, running by name and `make` all **run from the cache from the second time** (also when using libraries, as in `run -lpwm servo.c`).

- **The first time**: the program's .c files and the libraries it uses (the .c files in `/usr/lib/pwm` and so on) are compiled, and the results are kept in `/var/cache/slimcc` (they survive power-off).
- **From the second time**: if the sources, the headers they read and the options are unchanged, nothing is compiled; the results are only loaded. The previously linked result is also kept in memory,
  so within the same boot it is used as is, which is even faster.

Things are compiled again only in these cases:

| What changed | What happens |
|---|---|
| A .c file or a header it reads was edited | Only the changed files are compiled again (the libraries' parts stay as they are) |
| The options changed (for example, `-DDEBUG` added) | It is compiled again as a separate entry |
| The kernel was replaced and its compiler changed | Everything is rebuilt (only the first time) |

- Libraries are compiled with their own options, so their cache is shared with other programs that use the same library.
- `cache` shows the size and the hit count; `time run …` lets you compare speeds. To delete, use `cache clear NAME` (that program only) or `cache clear` (everything).

## 6.9 Speed compared with GCC

Code produced by Monocs's compiler (slimcc) can be slower than GCC's (-O2). How much depends a lot on the kind of program.
The gap is largest for floating-point computation and for programs with many large, complex functions (measured on 2026-11-27).

| Program | What it does | slimcc ÷ GCC |
|---|---|---|
| primes (Pi 5) | Integer loops and arrays | about 1.02× |
| strhash (Pi 5) | String hashing | about 1.02× |
| nbody (Pi 5) | Floating-point computation | about 1.31× |
| The compiler inside the kernel (on the board) | Many large, complex functions | about 1.27–1.32× |
| QuickJS (an interpreter) | One huge function | more |

- **Little difference**: simple loops, arrays and string processing (about 2%). **Programs that spend most of their time waiting**, such as servos and sensors
  (`servo.c` spends almost all its time waiting, so it behaves the same either way). Programs centered on files or the network (limited by the SD card or the network).
- **Larger differences**: heavy floating-point computation (GCC makes good use of vectorization and fused multiply-add). Large functions with many variables
  (values that do not fit in registers are spilled to memory).

For electronics and small tools, you do not need to worry. If you notice it in heavy computation, measure with `time`. The work on closing the gap is recorded in `docs/slimcc-codegen.md` (Japanese).

## 6.10 Speed guide (on the board)

| Task | Time |
|---|---|
| First compile of one small .c file | about 0.1 s |
| First run of mi (38 files) | about 1.2 s (shared across 3 cores) |
| A small command run from the cache | 0.01–0.03 s |
| `primes.c` (a sieve) | 44 ms |

To look into speed, use the shell's `time command`, `perf command` and `perf record command` (which functions) ([chapter 11](11-troubleshooting.md)).
