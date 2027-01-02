# A guide to writing programs for Monocs

[日本語](../programming-guide.md) | English

This is a guide for people and AIs writing programs that run on Monocs (a simple bare-metal OS for the Raspberry Pi Zero 2 W, written in C).
It gathers in one place where Monocs differs from ordinary Linux (its quirks and pitfalls), why, and what to do about it.
It has been written up since 2026-11-12, and what it describes has been checked on the real board and in QEMU. When the OS changes, this guide is changed too. The detailed history of how things came to be is in `CLAUDE.md` in the repository (Japanese).

This English version is a translation of the Japanese guide, which is the original. When the two differ, the Japanese version is the newer one. The dates in parentheses say when a feature was added or changed. Comments in the source code, including the headers, are in Japanese; this guide describes what you need from them.

---

## 0. The 15 things to know first

1. **Programs run from source.** Put the C source on the board and `run hello.c`, or run it by name alone (a `NAME.c` or a `NAME/` folder in `/root/apps` or `/usr/bin` on the PATH); it is compiled on the spot and run. From the second time on, the compile cache (`/var/cache/slimcc`) makes it fast. The bundled commands and services are source too. As on Linux, you can also build an executable with `cc -o` and run it with `./hello` (since 2026-11-17). The compiler runs on Monocs itself (no Pi 5 needed). Executables are in a Monocs-specific format and are linked with the OS functions every time they run (they do not need rebuilding when the kernel is replaced).
2. **Only one program runs at a time** (single-tasking). There are no processes, no fork or exec, and no pipes running two programs at once. But `system("command")` can run another program and wait for it to finish (→ 6.4), and signals work within the program (→ 6.5).
3. **The OS and applications share one privilege level (EL1) and one address space.** Applications can touch the hardware and the OS's memory. A bug can damage the OS, but the common accidents (NULL, writing to kernel code, stack overflow) stop with an exception and return to the shell.
4. **The only C library functions you can use are those in the "OS API table" (`os/api/api.def`).** Even if a header (picolibc) declares a function, if it is not in the table you get `link error: undefined symbol 'NAME'` when building or running. `fork` and `exec` are there only as stubs that always fail (→ 5).
5. **Calling an undeclared function is an error** (not a warning, because the default standard is C23). Always `#include` the headers you need (for example, `isatty` is in `<unistd.h>`).
6. **Keyboard input works like a Linux terminal.** By default, typed characters are echoed, Backspace edits, and Enter delivers a line ending in `'\n'` (`fgets` and `scanf` work as they are). To receive keys one at a time, clear `ICANON` and `ECHO` with `tcsetattr`, as on Linux (→ 8.2). The screen size is `ioctl(1, TIOCGWINSZ, &ws)`.
7. **Ctrl-C stops the application and returns to the shell.** (While curses is in `raw()` mode or termios has `ISIG` cleared, Ctrl-C arrives as a key and Ctrl-\ stops the program. If you register `signal(SIGINT, handler)`, Ctrl-C calls the handler instead of stopping (→ 6.5). Ctrl-\ always stops.) When stopped by Ctrl-C, functions registered with `atexit` are not called.
8. **When an application ends, the OS cleans up**: open files and TCP/UDP connections are closed, and memory from malloc (including what was never freed) is thrown away in one go. Static variables start from their initial values the next time the program runs.
9. **Static and global variables use `-fno-common`.** Writing `int x;` in two files is a link error (the same as GCC 10 and later).
10. **`_Thread_local` (`thread_local`, `__thread`) variables can be used** (in applications since 2026-12-11, in services since 2026-12-18; each thread has its own value, starting from the initial value). The C library's state, such as errno, is kept per thread by the OS.
11. **The file system is FAT32** (the SD card). Case is not distinguished, there are no permissions or owners, and up to 253 files can be open at once, including sockets and pipes (fd 3–255). Writes reach the SD card up to about 1 s later (if the power is cut in that time, they are lost).
12. **There is no clock (RTC).** The time is set over the network (the SNTP service, from the Pi 5 or pool.ntp.org) or by nos.py each time it connects, and the last known time is saved to the SD card (`/etc/fake-hwclock.data`). Until it is set, time counts as if the boot was at 2026-01-01 00:00 UTC.
13. **The network reaches the Pi 5 connected over USB (192.168.7.1) and, through the built-in Wi-Fi, the LAN and the Internet** (Monocs is 192.168.7.2 on USB; Wi-Fi uses DHCP). IPv6 works too (→ chapter 11). With Wi-Fi connected, names (DNS, and `NAME.local` by mDNS) and HTTPS (`curl`, libcurl `-lcurl`; chapter 11) work. Both Linux-style sockets (`socket`, `connect`, `select`, `getaddrinfo` and so on) and Monocs's own waiting API (`monocs_tcp_*`, `monocs_udp_*`) can be used.
14. **Multicore means pthreads (one thread per free core; when cores run out, threads take turns on cores 1 and 2) or handing a function to a core** (`monocs_core_start`). You can create more threads than cores (since 2026-12-04; → 10). When services are running, core 3 belongs to them and applications see 3 cores.
15. **The compiler is Monocs's own slimcc-a64** (not GCC). It optimizes reasonably, but vectorizes only simple loops (4.2). To investigate speed, measure on the real board with the shell's `perf` and `perf record`.

---

## 1. Monocs at a glance

| Item | Monocs | Ordinary Linux |
|---|---|---|
| Program format | C source (compiled when run, with a cache). `cc -o` can also make a Monocs-specific executable | ELF executables |
| How to run | `run FILE.c`, a name alone (PATH), `./a.out` | `./a.out` |
| What runs at once | One application + background services (core 3) | Many processes |
| Protection | None (EL1, one address space). Only the common accidents are caught by exceptions | Each process isolated |
| C library | picolibc (built into the OS). Only the functions in the table can be used | glibc and others |
| Compiler | slimcc-a64 (built into the OS) | gcc, clang |
| Terminal | USB serial, UART, telnet, ssh (an xterm-compatible terminal program) | tty |
| Files | FAT32 on the SD card | ext4 and others |

The hardware is 4 × Cortex-A53 (1 GHz, ARMv8.0-A, no LSE atomic instructions) with 512 MB of RAM (about 400 MB of heap available to applications). The L1 data cache is 32 KB per core, and the L2 is a shared 512 KB.

---

## 2. Your first program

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

- In the Monocs shell: `run /usr/share/samples/hello.c a b`, or `cc -o hello /usr/share/samples/hello.c && ./hello a b` (`argv[0]` is what you typed (`./hello`; for programs run by a PATH name, just the name, as on Linux), and the arguments start at `argv[1]`). `make hello` (from hello.c in the current folder) also works.
- To send it from a Pi 5 and run it: `python3 tools/uart/nos.py run hello.c a b` (sends it to `/tmp`, then builds and runs it).
- To send only: `nos.py push LOCAL /tmp/hello.c`; a whole folder: `nos.py pushdir DIR /root/apps/NAME` (anything in /root/apps runs by name). Over ssh, `scp` and `sftp` work too.
- To write directly on Monocs: the editors `nano` and `mi` (`nano /root/apps/hello.c`).
- The return value of `main` (or the argument of `exit`) becomes the exit status, usable with the shell's `&&` and `||`.

---

## 3. Where programs go and how to run them

### 3.1 What the folders are for

| Folder | Contents |
|---|---|
| `/root/apps` | Applications you made or installed. They run by name alone (searched before `/usr/bin`) |
| `/usr/bin` | Applications that come with Monocs (ls, cat, cp, less, grep, curl, tar, top, gpio and more; as C source). Replaced by updates |
| `/usr/lib` | Shared libraries (as C source; 3.6) |
| `/usr/sbin` | Background programs (chapter 13; as C source). Those started at boot are listed in `/etc/services.txt` |
| `/usr/include`, `/usr/lib/slimcc/include` | Headers for applications (picolibc, `monocs.h`, slimcc's standard headers; curses is in /usr/lib/ncursesw) |
| `/etc` | Settings (`services.txt`, `wpa_supplicant.conf`, `htdigest`, `hostname`, `ssh/`, `ssl/certs/`) |
| `/boot` | The kernel and boot files (do not touch; nor `bootcode.bin`, `start.elf`, `fixup.dat` and `config.txt` at the root) |
| `/usr/share/samples` | Samples |
| `/usr/src/kernel` | The complete source of Monocs itself (for rebuilding the kernel on Monocs) |
| `/tmp` | Scratch space (nos.py's run puts files here too). Emptied at every boot |

### 3.2 Running by name (PATH)

A name that is not a built-in command is looked up in the directories of the PATH environment variable (default `/root/apps:/usr/bin`), in order, as `DIR/NAME` (an executable, or a source folder) or `DIR/NAME.c`, and run (source is compiled on the spot; from the second time, the cache is used). For example, if `/root/apps/mi/` (a folder) exists, `mi file.txt` works. Built-in commands (cd, run, cc, svc, perf and so on; `help` lists them) come first, and applications with the same name are hidden. `which NAME` tells you which one runs.

A name containing `/` (`./fd`, `/root/apps/mi`) is not looked up in PATH; the executable, folder application or .c there is run. Even if there is nothing there, if the name matches the program built by the Makefile of the parent folder, that folder is run (the same as typing `./mi` after make on Linux).

How to write shell commands (the same as bash and POSIX sh where they overlap):
- Syntax: `;`, newline, `&&`, `||`, `|`, `!`, `if COND; then …; elif …; then …; else …; fi`, `for NAME in WORD…; do …; done`, `while COND; do …; done`, `until`, `case WORD in PAT|PAT) …;; esac`, `break [N]`, `continue [N]`, `{ …; }`, `( … )` (variables, cd and so on inside do not remain outside), functions `NAME() { …; }` and `function NAME { …; }` (`local`, `return`, `$1`…, `$#`, `$@`), here documents `<<WORD`, `<<-WORD`, `<<'WORD'`, and `# comments`. Script files run with `sh FILE [args]` (as a separate shell), `source FILE` and `. FILE` (in the current shell). if, for and so on can also be stages of redirections and pipes (`for f in *.c; do …; done > list.txt`). Interactively, after an unfinished line (in the middle of if or for, an open quote, a `\`, `|` or `&&` at the end of the line), `> ` is shown and the rest is read. `/root/.profile` and strings passed to system() can span several lines too.
- Expansion: `$NAME`, `${NAME}`, `$?`, `$1`–`$9`, `${10}`, `$#`, `$@`, `$*`, `$0` (sh), `$$` (always 1), `${NAME:-WORD}`, `${NAME-WORD}`, `:=`, `=`, `:+`, `+`, `:?`, `?`, `${#NAME}` (number of characters), `${NAME#PAT}`, `##`, `%`, `%%`, `${NAME/PAT/REPL}`, `//`, `/#`, `/%`, `${NAME:POS:LEN}`, `{a,b}`, `{1..5}`, `{a..e}`, `{01..10..2}`, `~` and `~/…` ($HOME), `$(...)` and `` `...` `` (the standard output of the inner line, minus trailing newlines; cd, export and assignments inside do not remain outside), `$((EXPR))` (integers: + - * / % ( ), comparisons, && ||, bit operations, ? :; names stand for their values). Expansion happens outside quotes and inside `"..."`; `'...'` and `\$` are left as they are. A command is expanded just before it runs (`false; echo $?` prints 1).
- Values expanded outside quotes are split again into words at whitespace (space, tab, newline) (`X="a b"; prog $X` gives two arguments, `"$X"` one). After that, `*`, `?` and `[...]` outside quotes are expanded to file names (in name order; names starting with `.` match only patterns that start with `.`; if nothing matches, the word is left as it is). The values of assignment words and redirection targets are neither split nor expanded to file names.
- Assignments: `NAME=VALUE command` makes it an environment variable just for that command. `NAME=VALUE` alone makes a shell variable (not visible to applications or system() children until you `export NAME`).
- Built-in commands: `:`, `set -- ARGS…` (positional parameters; `set` alone lists variables; there are no options such as `-e`), `shift [N]`, `local`, `return [N]`, `unset -f NAME`, `eval STRING…` (joins its arguments and runs them as a statement of the current shell; break, return and exit inside act on the outside), `test` and `[` (-e -f -d -s -n -z -r -w -x, = != < >, -eq -ne -lt -le -gt -ge, -nt -ot, ! -a -o ( )), `unset NAME`, `true`, `false`, `timeout [-s SIG] [-k SECS] [--preserve-status] SECS COMMAND` (when time runs out, SIG (default TERM) is delivered: if a handler is registered it is called (at a point where core 0 waits); with the default action the program stops. With `-s KILL`, or after the `-k` time, it is always stopped. 124 when time runs out. Built-in commands are not stopped), `dmesg` (the kernel log; also readable with HTTP `GET /.log`).
- Ctrl-S and Ctrl-Q pause and resume flowing output (the same as IXON on a Linux terminal). While paused, the application keeps running and waits when it tries to output. Ctrl-C also resumes and stops the application. curses applications (raw) and applications that cleared IXON in termios receive them as ordinary keys (Ctrl-S in an editor still saves).
- Ctrl-C: if an application is running, it is stopped and the rest of the line (after `;`, further loop iterations) is not run. Loops of built-in commands only (`while true; do true; done`) are stopped too (`$?` is 130).
- Missing: `&` (running in the background; Monocs runs one program at a time, so writing it is an error), options such as `set -e`, assignments such as `$((i++))` and `$((x=1))`, `<<<`, `[[ … ]]`, arrays, `trap`, `~NAME`, and the built-ins `exec` and `read` (`printf` exists as `/usr/bin/printf`). A line (with its continuation lines joined) can be up to 8192 characters.

### 3.2.1 Trying things quickly (run)

- `run FILE.c [args]` (the `.c` can be left out: `run hello`), `run DIR [args]`, `run -` (C typed in; ends with a line containing only `.` or Ctrl-D): compile and run on the spot. No file is created (used like Linux's `tcc -run`). Options go before the file (`run -std=c17 -DDEBUG -lgpio prog.c`). `run -n` only compiles, without running (it takes the same options, and the result stays in the cache).
- The compile result is kept in `/var/cache/slimcc`; next time, if the source, the headers it read and the options are the same, it is only loaded (compared by contents; if the size and FAT date are the same as before, the contents are not even read. If this misses a change — for example after setting the clock back and rewriting a file with the same size — use `cache clear NAME`). `cache` shows the amount, `cache clear` deletes everything. `cache clear vim` (looked up the same way the shell finds what to run), `cache clear /root/apps/vim` or `cache clear hello.c` deletes only that program's source files' entries (the shared libraries in /usr/lib are kept). Clearing also throws away the linked results remembered in memory, so the next run compiles again.
- From the second run, the previously linked result is reused as it is (vim starts in 0.01–0.4 s instead of about 2 s). Global and static variables are reset to their initial values every time, the same as starting a new process on Linux. It is rebuilt when a source or header changed, files were added to or removed from the folder, or the options differ.
- **Reasons for optimizations**: `run -n -fopt-info-all prog.c` shows, line by line, which loops were vectorized or unrolled and which functions were inlined, and why the others were not (the same format as GCC's `-fopt-info`). `-fopt-info` shows only what was done, `-fopt-info-missed` only what was not. It works with both `cc` and `run`. While it is given the cache is not used; the generated code does not change.
- **Repairing mistakes**: `cfix prog.c` repairs, one at a time, the mistakes for which the compiler can suggest a fix (a missing `;` or `)`, misspelled names, a missing `#include` of a standard header), and keeps the old file as `prog.c.orig`. `-n` only prints, without writing. A missing `}` is not repaired. Once it compiles, read it to check that it means what you wanted. If you only want the suggestions, use `-fdiagnostics-parseable-fixits` (`fix-it:` lines in GCC's format).
- **Does optimization change the result?**: `optcheck [options] prog.c [args]` runs the program without optimization (`run -g`) and with it, and compares standard output and the exit status. If they differ, it looks for the optimization that makes them equal when turned off and names the likely cause. Exit status: 0 the same, 1 different, 2 cannot be compared. The program is run 2 to 9 times, so do not use it on programs that rewrite files or move hardware.
- Use run to write something quickly and try it; use make or cc -o (below) for things you build and keep or use by name.

### 3.3 One file, several files (cc)

- `cc -o PROG FILE.c... [-std=…] [-D…] [-U…] [-I…] [-lNAME] [-fopenmp …]`: compile several .c files into one executable (the same syntax as gcc; without `-o`, `a.out`; the work is shared across the available cores). `-O2`, `-Wall`, `-g` and the like are ignored.
- `cc -c FILE.c [-o FILE.o]`: write a .o (for building the Monocs kernel on Monocs; executables cannot be made from .o files).
- The linking rules are the same as GNU ld: `static` is local to its file, globals are one for the whole program, two strong definitions are an error, and weak definitions (`__attribute__((weak))`) lose to strong ones. Missing functions give `link error: undefined symbol 'X'` when building.

### 3.4 Using Linux Makefiles as they are

If a folder has a `Makefile` (or `GNUmakefile` or `makefile`), what to compile is decided from the same Makefile as on Linux. You can put a project for Linux on the board and run it without changing either the source or the Makefile.

- Starting from the default goal (`all` and so on), the rules are followed, and the first target with .c or .o prerequisites becomes the program. Only those .c prerequisites are compiled (for a .o, the .c with the same name; `build/x.o` also looks for `x.c`). Files with a test main are not included unless the Makefile lists them.
- Options are `-std=`, `-D`, `-U`, `-I` and `-include` from `$(CPPFLAGS) $(CFLAGS)`. Others (`-Wall`, `-O2` and so on) are silently not used. `-lNAME` in `$(LDFLAGS) $(LDLIBS) $(LIBS)` is linked only if `/usr/lib/NAME` exists (`-lm` and the like are provided by Monocs itself).
- What is read is GNU make syntax (assignments `=`, `:=`, `+=`, `?=`; `ifeq`, `ifneq`, `ifdef`, `else`, `endif`; `define`; functions such as `addprefix`, `patsubst`, `wildcard`, `filter`, `foreach`, `call`; substitutions `$(SRCS:.c=.o)`). Rule commands are not run. `$(shell ...)` is empty (so `ifneq ($(findstring mingw,$(shell $(CC) -dumpmachine)),)` and the like take the same branch as on Linux). `include` is read (missing files are skipped). The .c for a .o is the prerequisite of that .o's rule (`objects/x.o: src/x.c`), otherwise a pattern rule (`%.o: %.c`) or the .c with the same name. Options are taken from the command line that builds the .o (or `$(CPPFLAGS) $(CFLAGS)` if there is none).
- Without a Makefile, `make NAME` builds from NAME.c (GNU make's implicit rule).
- `sh tools/make/test.sh` checks that the expansion is the same as Linux's GNU make.

### 3.4.0 make (choosing how to build)

- **Your own applications**: put the source folder (or `NAME.c`) in /root/apps and it runs by name alone (PATH is /root/apps:/usr/bin; compiled on the spot, cached). From a Pi 5 folder: `sh tools/apps/push.sh DIR`.
- **/usr/bin and services**: the commands in /usr/bin and the services in /usr/sbin are C source too (compiled when run by name, cached). From a Pi 5, replace them with `sh tools/update_bin.sh`. In /etc/services.txt, write the source name (`/usr/sbin/httpd.c`, or `/usr/sbin/sshd` for a folder).
- **make** does not create an executable. `make` (the Makefile's program), `make posix` and the like (choosing a target or `VAR=VALUE`), and `make hello` (hello.c when there is no Makefile; GNU make's implicit rule) remember how to build in the folder's `.monocs-make`, compile to check for errors, and put the result in the cache. You still run it by name, `./prog` or `run` (from source; fast thanks to the cache). `make clean` forgets the chosen way of building. When you want an executable, use `cc -o PROG FILE.c...` (Monocs's own format; runs with `./PROG`; stays old until rebuilt, even if you change the source).
- Monocs does not run Makefile commands (it reads the Makefile and only decides the program, its .c files and options). Where on Linux you would choose a target or `VAR=VALUE` as in `make posix`, use `make` in that folder (`/usr/bin/make` since 2026-12-15; what it read is written to the folder's `.monocs-plan`, which is rewritten automatically before running if the Makefile or anything else it depends on changes): `make posix`, `make MYCFLAGS=-DX=1`, `make -C /root/apps/lua posix`. The choice is remembered in the folder's `.monocs-make` and compiling is done right away (errors show here; if it fails, the previous choice stays). After that, running it by name or `./lua` runs what was compiled that way (from the cache). `make clean` forgets the choice (`make` alone goes back to the default).
- If no program is found from a target's prerequisites, `$(MAKE) TARGET VAR=VALUE`, `cd DIR && $(MAKE) …` and `make -C DIR …` in the commands of that target (or of its prerequisite targets) are read and followed (up to 4 levels). With plain `make` (no target chosen), `all` is tried if nothing is found.
- `$(shell uname)` and `` `uname` `` give `Monocs` (not Linux: claiming Linux would select builds that need dlopen and the like), `uname -m` gives `aarch64`. Other shell commands give nothing.
- Example: Lua 5.4 (lua.org's src put unchanged in /root/apps/lua) builds as generic C with plain `make`, and with `make posix` io.popen and others work too. `make linux` fails because there is no dlopen (`dlfcn.h` exists, but dlopen always fails).

### 3.4.1 Options (compile_flags.txt)

- Library folders in /usr/lib read `compile_flags.txt` (the same format as clangd: one option per line) (3.6). Application options go on the `cc` command line or in the Makefile's `CFLAGS`. Usable options: `-std=`, `-DNAME[=VALUE]`, `-UNAME`, `-IDIR` (relative paths are from the folder), `-lNAME`, `-include FILE`, `-fopenmp`, `-fno-schedule-insns2`, `-fno-unroll-loops`, `-fno-tree-vectorize`, `-fno-strict-aliasing`, `-ffp-contract=off`, `-fopt-info[-missed|-all]` (3.2.1). Other options (`-O2`, `-Wall` and so on) are reported as "unknown option (ignored)" and ignored.
- The same options can be given on the `cc` command line: `cc -o prog -std=c17 -DDEBUG -I/usr/lib/x prog.c`.
- The default standard is `gnu23`. `-std=c17`, `c11`, `c99`, `gnu17` and others can be chosen (also the names used before a standard was published, such as `c2x` and `gnu2x`).
- `_POSIX_MONOTONIC_CLOCK` is defined for applications (so that `CLOCK_MONOTONIC` can be used).
- Declarations of POSIX functions (`strdup`, `strcasecmp`, `localtime_r`, `getline` and so on) may be hidden in picolibc's headers depending on the standard. If needed, add `-D_DEFAULT_SOURCE` or `-D_GNU_SOURCE`.

### 3.5 Excluding files (.runignore)

(Used in library folders in /usr/lib, and in folders without a Makefile.) List files you do not want included, such as files with a test main, one per line in the folder's `.runignore` (the same idea as .gitignore; `*`, `?` and `[]` can be used).

```
# for tests (they have a main)
test_buffer.c
*_test.c
tests/
/tools/*.c
```

Names without `/` match in any subfolder; names with `/` are compared by position from the folder. A trailing `/` matches folders only, and a leading `/` matches only directly in that folder. This is not written in `compile_flags.txt` because clangd would read every line there as an option.

### 3.6 Shared libraries (/usr/lib)

- Put C source and headers in `/usr/lib/NAME/` (subfolders and `.runignore` can be used).
- Adding `-lNAME` to `run` or `cc` (or `LDLIBS` in a Makefile) compiles the library's .c files too and links them in (the same as static linking). `-I/usr/lib/NAME` is added as well, so you can write `#include <NAME.h>`.
- A library is **compiled with its own folder's Makefile or `compile_flags.txt` (or the default gnu23)**. Application options do not apply to the library, and library options do not apply to the application.
- A library can use other libraries with `-lOTHER` in its `compile_flags.txt` (each only once, cycles are fine, up to 16).
- They are linked as separate files, so `static` names may clash between the library and the application without problems. Global names that clash are an error.
- If you forget `-lNAME`, the "file not found" error for the library's header comes with a hint saying which `-l` to add.

### 3.7 Speed guide (real board)

- First run (compiling): mi (38 files) takes about 1.2 s on 3 cores, Lua (33 files) about 2 s. A single file takes around 0.1 s.
- Later runs: only loading from the cache and linking with the OS functions. The previously linked result is remembered too, so small programs (ls and so on) start in about 0.01 s, and even vim in under 0.4 s.

---

## 4. Characteristics of the compiler (slimcc-a64)

### 4.1 Types and predefined macros (values checked on the board)

| Item | Value |
|---|---|
| `__STDC_VERSION__` | 202311 (the default gnu23) |
| `char` | **Unsigned** (the AArch64 convention; `(char)-1 < 0` is false) |
| `int` / `long` / pointers / `long long` | 4 / 8 / 8 / 8 bytes (LP64) |
| `long double` | 16 bytes (binary128; computed in software, so slow) |
| `wchar_t` | 4 bytes, unsigned |
| Defined | `__aarch64__`, `__unix__`, `__ELF__`, `__MONOCS__`, `__GNUC__`=4, `__GNUC_MINOR__`=2, `__GNUC_PATCHLEVEL__`=1 (for picolibc; newer GCC features are not there) |
| Not defined | `__linux__`, `__SIZEOF_INT128__`, `__ARM_NEON`, `__STDC_NO_COMPLEX__` (complex numbers are supported) |

To tell whether you are on Monocs, use `#ifdef __MONOCS__`.

### 4.2 What is missing or different

- **`_Complex` (complex numbers)**: supported (since 2026-12-11). `_Complex` with `float`, `double` and `long double`, `<complex.h>` (`I`, `CMPLX`, and 69 functions such as `cexp`, `csqrt`, `cpow`; from picolibc), `__real__` and `__imag__` (also as lvalues), `~z` (conjugate; a GNU extension), imaginary constants (`2.0i`, `1.5fi`). Argument, return value and variadic passing (`va_arg(ap, double complex)`), and the results of `*` and `/` between two complex values (with Annex G's inf and NaN handling), are the same as GCC. Integer complex types (`_Complex int`) and `_Imaginary` are not supported. `*` and `/` between complex values in initializers of global and static variables are computed by the compiler, so the last bit may differ from GCC.
- **`_Thread_local`**: usable in applications (since 2026-12-11; as on Linux, every thread starts from the initial value, including pthreads, OpenMP and cores from `monocs_core_start`). Using another file's variable with `extern _Thread_local` is fine. The TLS of one thread can be up to about 900 KB in total over the system() nesting. Alignment up to 64 bytes. **Services** can use it too (since 2026-12-18; all services run in one thread on core 3, so each service has one set of values; they are set to their initial values before `service_start`, and again when the service is stopped and started. Up to about 900 KB in total over the running services).
- **NEON intrinsics (`arm_neon.h`)**: not supported. NEON instructions can be written in inline assembly.
- **`__int128`**: treated as `_BitInt(128)` (usable, but `__SIZEOF_INT128__` is not defined).
- **Calling undeclared functions**: an error (`implicit declaration of function 'NAME'`; for commonly used standard functions, the missing `#include` is suggested).
- **Warnings**: hardly any. Mistakes GCC would warn about may pass silently.
- **Optimization levels**: there is no `-O` (the same optimization is always applied).
- **Loop optimizations**: computations that do not change inside a loop (addresses of global arrays, constants and combinations of them) and reads of locations not written in the loop (global variables, members through pointers and so on) are moved out; for and while loops are turned into "check once before, once after" form (except when the condition reads memory); loops of the form `for (i = a; i < n; i += s)` (a signed integer i, a small body without loops) are unrolled twice (`-fno-unroll-loops` disables this). Array-sum loops became about 3 times faster and nbody about 1.5 times. Compiling is a few % slower.
- **Loop vectorization**: in loops of the form `for (i = a; i < n; i++)` whose body only reads and writes consecutive elements of integer (`char`, `short`, `int` and their `unsigned` forms), `float` or `double` arrays and computes with `+`, `-`, `*`, `&`, `|`, `^`, `~`, shifts by constants, integer sums (`s += x[i]`, also of products), integer maximums and minimums (`x > y ? x : y`), values selected by comparisons (`?:`, `if (x[i] > 0) s += x[i];`, `if (s[i] == c) k++;`), and conversions between integer sizes and between `int` and `float`, one instruction handles 16 bytes (16 elements of `unsigned char`, 4 of `int` or `float`, 2 of `double`) at a time (about 3 times faster for adding arrays, about 5 times for `y[i] += a * x[i]`, about 10 times for averaging or xoring `unsigned char`). The results do not change: whether the arrays overlap is checked at run time. The inner loop of a matrix multiplication (`c[i][j] += a[i][k] * b[k][j]` looping over j) is about 5 times faster, and the usual i-j-k order (`s += a[i][k] * b[k][j]`) is about 4 times faster by advancing several values of j at once (when the body has one inner counting loop whose trip count does not depend on the outer variable; convolutions too). Layouts that advance 2 to 4 elements per iteration (RGB pixels such as `s[i * 3 + 1]`, `p[i].x`, loops with `i += 3`) are vectorized as well (about 4 to 6 times faster), but when writing, every element of the layout must be written (leaving only the A of RGBA untouched is not vectorized). Not vectorized: bodies with function calls or division, array writes only inside an `if` (`if (x[i] < 0) x[i] = 0;`; written as `x[i] = x[i] < 0 ? 0 : x[i];` it is), arrays read only inside an `if`, sums of `float` or `double` (the order of additions changes the result; the form above that advances the outer loop is the exception), addresses with gaps of 5 or more elements or of the form `a[b[i]]`, and arrays of structures whose members have different sizes. `-fno-tree-vectorize` disables this.
- **Type-based alias analysis** (strict aliasing; the same as `-O2` in GCC and clang): reads and writes of different types (for example writing an `int` and reading a pointer, `float` and `int`) are assumed not to be the same location, and reads may be combined or moved out of loops. As the C rules say, accesses through `char` and `unsigned char` may alias anything, integers differing only in signedness alias each other, and reinterpreting through union members is fine. Code that breaks the rules (reading a float's bits with `*(int *)&f` and so on) may not work correctly, as with GCC on Linux. Rewrite such code with `memcpy`, or add `-fno-strict-aliasing` (`run`, compile_flags.txt, `CFLAGS` in a Makefile, the shell's `cc`).
- **Instruction scheduling**: the instructions in blocks inside loops are reordered to reduce stalls on the Cortex-A53 (the same name as GCC's `-fschedule-insns2`; floating-point loops get about 10% faster; loops with lots of integer work and branches hardly change). To disable it, use `-fno-schedule-insns2`. Not moved: inline assembly, volatile and atomic reads and writes (neither among themselves nor relative to other reads and writes).
- **Floating-point fused multiply-add**: with the GNU standards (the default), `a*b+c` becomes fmadd (rounded once). With the ISO standards (`-std=c17` and so on), it does not. The last digit of a result may differ from GCC's `-O0`. `-ffp-contract=off` turns it off.
- **printf precision**: double prints digits beyond the 17th as 0, long double beyond the 34th (within the standard).

### 4.3 What works

- C23 features (`nullptr`, `constexpr`, `typeof`, `auto`, attributes such as `[[maybe_unused]]`, `_BitInt`, `#embed` and others), VLAs, statement expressions `({ ... })`, `__attribute__((weak/aligned/packed/always_inline/mode/...))`, the main `__builtin_*` functions, C11 atomics (`<stdatomic.h>`; implemented as ldaxr/stlxr loops rather than LSE), GCC's `__atomic_*` and `__sync_*` (the same as C11 atomics inside; the memory-order argument is ignored and seq_cst is always used; the nand forms are missing), the math built-ins `__builtin_ceil`, `floor`, `trunc`, `round`, `fabs`, `sqrt` (and the `f` forms), `__builtin_memcpy`, `memmove`, `memset`, `strlen` (calling the functions of the same name), `__builtin_bswap16/32/64`, `__builtin_prefetch` (does nothing). All checked to work.
- Inline assembly (constraints r, w, m, i, Z, g, X, digits; modifiers w, x, s, d, q and others). Condition-flag outputs (`=@cc…`) and outputs to bit-fields are not supported.

### 4.4 Reading errors

```
/root/p1.c:4:14: error: expected ',' or ';' before 'printf'
    4 |     int x = 3
      |              ^
      |              ;
```

Compile errors have the same form as GCC: "FILE:LINE:COLUMN: error: message", the line (with its line number) and a position marker (`^~~`). If there is a suggested fix, the characters to add are shown below (a ";" in the example).
- A missing ";", ")" or "}" points at where it is missing (the end of the previous line). A missing final "}" gives `expected '}' at end of input`.
- Misspelled names get a suggestion of a similar name (`'cuont' undeclared; did you mean 'count'?`; also for struct members and functions).
- Standard functions used without their `#include` (printf, malloc, strlen, sqrt and so on) give `did you forget '#include <stdio.h>'?`.
- Wrong numbers of arguments name the function and how many it takes (`too few arguments to function 'f' (it takes 2)`).
- Compiling stops at the first error (GCC keeps looking). For errors inside macros, `note: in expansion of macro` and the place of use follow.

Link errors are `link error: undefined symbol 'NAME'` (a function not in the table, or a definition you forgot to write) and `multiple definition of 'NAME'` (the same global twice).

---

## 5. Available functions (the OS API table)

Applications can only call the functions and use the variables in `os/api/api.def` (picolibc and Monocs's own functions, built into the OS). **Even if a header declares something, if it is not in the table you get a link error.** For the exact list, see api.def.

### 5.1 Available (main ones)

- **stdio**: the printf family (`printf`, `fprintf`, `sprintf`, `snprintf` and the v versions), the scanf family, `puts`, `fputs`, `putchar`, `fputc`, `getchar`, `fgetc`, `fgets`, `ungetc`, `fopen`, `fdopen`, `freopen`, `fclose`, `fread`, `fwrite`, `fflush`, `fseek`, `ftell`, `rewind`, `fgetpos`, `fsetpos`, `feof`, `ferror`, `clearerr`, `fileno`, `remove`, `rename`, `perror`, `setvbuf`, `setbuf`, `getline`, `getdelim`
- **stdlib**: `malloc`, `calloc`, `realloc`, `free`, `aligned_alloc`, `posix_memalign`, the atoi family, `strto*` (up to `strtold`), the abs family, the div family, `qsort`, `bsearch`, `rand`, `srand`, `exit`, `_Exit`, `abort`, `atexit` (up to 32), `quick_exit`, `at_quick_exit`, `getenv`
- **string**: `mem*`, `str*` (including `strdup`, `strndup`, `strcasecmp`, `strtok_r`)
- **ctype**, **math** (every function in the C standard, for double, float and long double, plus extensions such as `sincos`, `exp10`, `j0` and `lgamma_r`; the functions C23 added (`roundeven`, `sinpi`, `fmaximum` and so on) with the default standard (gnu23) or `_GNU_SOURCE`; the narrowing ones (`fadd`, `fmul` and so on) are declared only with `-std=c23` or `_GNU_SOURCE`; `<tgmath.h>` picks the function by the argument type), **bit operations** (C23's `<stdbit.h>`: `stdc_count_ones`, `stdc_bit_width`, `stdc_bit_ceil` and so on), macros such as `isnan`
- **fenv**: the rounding direction (`fesetround`), exception flags (`fetestexcept`), `feholdexcept` and so on. A thread inherits the direction of the thread that created it, and everything is reset when the application ends. `feenableexcept` always fails, because the CPU cannot trap. `printf` and `strtod` ignore the rounding direction and always round to nearest (glibc follows it)
- **time**: `time`, `clock`, `difftime`, `localtime(_r)`, `gmtime(_r)`, `mktime`, `tzset`, `strftime`, `gettimeofday`, `clock_gettime`, `clock_getres`, `clock_settime`, `settimeofday`, `nanosleep`, `clock_nanosleep`, `times`
- **Files**: `open`, `close`, `read`, `write`, `pread`, `pwrite`, `lseek`, `unlink`, `rmdir`, `mkdir`, `chdir`, `getcwd`, `stat`, `lstat` (the same as `stat`; there are no symbolic links), `fstat`, `isatty`, `access`, `realpath`, `utime`, `utimes`, `statvfs`, `ftruncate`, `truncate`, `fsync`, `fdatasync`; record locks with `fcntl` (`F_SETLK` and so on; always granted → 9.1); `chmod`, `fchmod`, `chown`, `fchown` (do nothing → 9.1); `readlink` (always EINVAL); `symlink`, `link` (EPERM); `opendir`, `readdir`, `closedir` (as on Linux, readdir returns `.` and `..` first); `nftw`, `ftw` (`<ftw.h>`; the same as glibc); `fstatat` (from a `dirfd` value or `AT_FDCWD`; `dirfd` values can be used only with the `*at` functions); `futimens`, `utimensat` (FAT keeps only the modification time); `lchown` (does nothing); `mkfifo` (EPERM); `scandir`, `alphasort`, `versionsort`; folders can be opened with `open(DIR, O_RDONLY)` (as on Linux; usable as the base for fstat, fsync, fchdir, `openat` and so on; read gives EISDIR, opening for writing gives EISDIR, and `O_DIRECTORY` on something that is not a folder gives ENOTDIR); `mkdirat`; `unlinkat` (`AT_REMOVEDIR`; without it, a folder gives EISDIR; Monocs's `unlink` and `rmdir` both delete either files or folders); `getpriority`, `setpriority` (only remembered)
- **Running programs**: `system`, `popen`, `pclose` (→ 6.4)
- **Stubs**: `getpid` (a number that changes each time a program runs), `kill` (can only send to the current application; → 6.5), `getpgrp`, `getsid`, `tcgetpgrp` (your own number), `setsid` (EPERM: a program is already a session leader, as when a shell starts it on Linux)
- **Signals**: `signal`, `sigaction`, `raise`, `sigprocmask`, `sigpending`, `sigsuspend`, `pause`, `psignal`, `alarm`, `sigemptyset` and the like (→ 6.5)
- **Locale**: `setlocale` (see the `%ls` notes below). The accepted names are `C`, `POSIX` and those whose character type is UTF-8 (`C.UTF-8`, `ja_JP.UTF-8` and so on; all with the decimal point and so on of C); others return NULL (the same as Linux when that language's locale is not installed). `nl_langinfo(CODESET)` is the same as glibc.
- **Terminal**: `ioctl(fd, TIOCGWINSZ, &ws)` (`<sys/ioctl.h>` alone gives `struct winsize` too, as on Linux), `tcgetattr`, `tcsetattr`, `tcflush`, `tcdrain`, `tcflow`, `tcsendbreak`, `tcgetsid`, `tcgetwinsize`, `tcsetwinsize`, `cfget/setispeed`, `cfget/setospeed`. There is no `cfmakeraw` (clear the flags yourself). `/dev/tty` is the terminal itself.
- **Characters (UTF-8)**: `wcwidth`, `mbrtowc`, `mbrlen`, `mbtowc`, `mblen`, `wcrtomb`, `wctomb`, `mbstowcs`, `wcstombs`, `mbsinit`, `mbsrtowcs`, `mbrtoc32`, `c32rtomb`, `MB_CUR_MAX` (4). The same as a UTF-8 locale on Linux (RFC 3629; values above U+10FFFF are errors)
- **Other**: `setjmp`, `longjmp`, `errno`, `assert`, `strcasestr`, `basename`, `dirname`, `err`, `errx`, `warn`, `warnx` and the v versions (`<err.h>`; the same form as BSD and glibc), `error` (`<error.h>`), `getrandom` (`<sys/random.h>`), `syslog` (written to dmesg), `if_nametoindex` and friends (`<net/if.h>`; usb0, wlan0)
- **Terminal types (termcap)**: `tgetent`, `tgetflag`, `tgetnum`, `tgetstr`, `tgoto`, `tputs`, `tparm`, `tiparm` (`<termcap.h>`). Every terminal is treated as xterm; any name gives the xterm-256color values (the same as the Pi 5's ncurses; strings are in terminfo form). The `TERM` environment variable defaults to `xterm-256color`
- **Process functions (stubs)**: `fork`, `vfork`, `execv`, `execvp`, `execve`, `execl` and friends always return -1 (ENOSYS), and `wait` and `waitpid` return -1 (ECHILD). They are there so that Linux programs link. Run other programs with `system` and `popen`
- **dup**: `dup`, `dup2`, `dup3`, and `fcntl`'s `F_DUPFD`, `F_DUPFD_CLOEXEC`, `F_GETFD`, `F_SETFD`. As on Linux, dup'ed fds share the read/write position and `O_NONBLOCK`, and the object is closed when the last fd is closed (files, sockets, pipes, epoll, timerfd, /dev/null). `dup2(fd, 1)` redirects standard output, including printf, and `saved = dup(1); … dup2(saved, 1)` puts it back (the same for 0 and 2; `close(0); dup(fd)` and `close(0); open(…)` return 0). Rewiring 0–2 lasts only while the application runs (just as a child process's dup2 does not affect its parent on Linux, they return to the shell's targets at the end; `system()` children of the application inherit them). FD_CLOEXEC is only remembered (there is no exec). Differences from Linux: while a dup remains, the closed original number is not reused by the next open (Linux reuses it), `dup2` onto that number gives EBUSY, and `fopen` and the like inside the kernel never return 0–2. Check: `sh tools/test/dup/run.sh`
- **socketpair**: `socketpair(AF_UNIX, SOCK_STREAM, 0, sv)` is a two-way channel within the same program (between threads) (two pipes inside, 64 KB each). `send`, `recv`, `sendmsg`, `recvmsg` (`MSG_DONTWAIT`, `MSG_NOSIGNAL`), `shutdown`, `poll`, `select`, `epoll`, `fstat` gives `S_IFSOCK`, `SOCK_NONBLOCK`, `SOCK_CLOEXEC`. fds can be passed with `SCM_RIGHTS` in `sendmsg` (the receiver gets a new, dup'ed number; as on Linux, one read stops at a message carrying fds; fds read without being received, or that did not fit, are closed and `MSG_CTRUNC` is set). Missing: `SOCK_DGRAM`, `SOCK_SEQPACKET` (EOPNOTSUPP), `MSG_PEEK`, `SCM_CREDENTIALS`. Check: `sh tools/test/sockpair/run.sh`
- **Named AF_UNIX sockets** (2026-12-18): `socket(AF_UNIX, SOCK_STREAM, 0)` with `bind`, `listen`, `accept`, `accept4`, `connect` (`struct sockaddr_un`, `<sys/un.h>`). Connected sockets work like socketpair (all the functions above can be used). They work between threads of the same program and between an application and a service (core 3) (a service waits on `/tmp/x.sock` and an application connects). Same as Linux: a path name creates a file at `bind`, which remains after closing (binding again gives EADDRINUSE, so `unlink` first; /tmp is emptied at every boot); `connect` gives ENOENT if the file does not exist and ECONNREFUSED if nobody listens; names starting with `\0` (abstract names) create no file; `bind` without a name gives `\0` and 5 hex characters; `listen(fd, n)` queues up to n + 1, and a non-blocking `connect` beyond that gives EAGAIN; the form and length from `getsockname` and `getpeername`; before connecting, `read` gives EINVAL and `write` ENOTCONN. Different: the file is an ordinary file (`stat` does not show `S_IFSOCK`). Check: `sh tools/test/unix/run.sh` (34 lines identical to Linux)
- **pipe**: `pipe` and `pipe2` are pipes within the same program (to itself, between pthreads; for example the self-pipe used to wake oneself while waiting in poll). 64 KB, blocking or `O_NONBLOCK`; when the write end is gone, reading gives 0 (poll shows only `POLLHUP`); when the read end is gone, writing gives `EPIPE` and `SIGPIPE`; `fstat` gives `S_IFIFO`; `FIONREAD`. They do not connect to other programs (there are no processes; → 6.4). Up to 128
- **Number of fds**: files, sockets and pipes share fd 3–255 (`sysconf(_SC_OPEN_MAX)` and `RLIMIT_NOFILE` are 256). The `fd_set` for `select` has `FD_SETSIZE` 1024, the same as Linux (Monocs passes `-DFD_SETSIZE=1024` to applications; picolibc's default is 64)
- **`tm_gmtoff` and `tm_zone` in struct tm**: the same as glibc (filled in by `localtime`, `gmtime`, `mktime`, `timegm`; `gmtime` gives 0 and "GMT")
- **Declared with `_GNU_SOURCE`, as in glibc**: `environ` (`<unistd.h>`), `malloc_usable_size` (also in `<stdlib.h>`; glibc has it only in `<malloc.h>`). `setuid` and `setgid` (only 0 succeeds)
- **Others**: `umask` (only remembered), `getgrgid`, `getgrnam` (root only), `setitimer`, `getitimer` (ITIMER_REAL only; like alarm, delivered where the application waits), `environ`, `_exit`, `utime` from `<utime.h>`. `struct winsize` has the same form as Linux (`ws_xpixel` and `ws_ypixel` are 0). `SSIZE_MAX` can be used in `#if`
- **Used by SQLite and others**:
  - `mmap`, `munmap`, `msync`, `mprotect`, `madvise`: `MAP_ANONYMOUS` gives zero-filled memory. A file mapping is allocated memory with the file's contents read into it (with `MAP_SHARED` and `PROT_WRITE`, it is written back at `msync` and `munmap`; writes do not appear in the file immediately, and mapping the same place twice gives two separate copies). There is no `MAP_FIXED`. Mappings disappear when the application ends (without being written back). To run machine code you generate, add `PROT_EXEC` (or use `mprotect`), and call `__builtin___clear_cache` after writing it; since 2026-12-26 data cannot be executed otherwise
  - `getrusage` (`ru_utime` is the CPU time of the application's cores since it started; `ru_maxrss` is the application heap; `<sys/resource.h>` has the same form as Linux), `getrlimit`, `setrlimit` (256 open files, 8 MB stack, no limit for the rest)
  - Users: `getuid`, `geteuid`, `getgid`, `getegid` (always 0), `getpwuid`, `getpwnam` (root only; home is /root), `getpwent`. `struct passwd` has picolibc's form (no `pw_gecos` or `pw_passwd`)
  - `dlopen`, `dlsym`, `dlclose`, `dlerror` (`<dlfcn.h>`): there are no shared libraries, so `dlopen` always returns NULL, with the reason from `dlerror` (programs take their "could not load" path)
  - GCC's `__atomic_*` and `__sync_*` built-ins (compiler; → 4.3)
- **Often used by Linux programs**:
  - Arguments: `getopt`, `getopt_long`, `getopt_long_only` (`optind` starts at 1, as on Linux, and is reset for each application; a lone "-" is not an option, as in glibc), `getsubopt`
  - Environment variables: `setenv`, `unsetenv`, `putenv` (restored when the application ends, just as a child process's changes do not remain in its parent on Linux; `putenv` stores a copy of the string; services cannot change them: `EPERM`)
  - Waiting: `sleep`, `usleep`
  - Strings: `strsep`, `stpcpy`, `stpncpy`, `strlcpy`, `strlcat`, `memmem`, `memrchr`, `rawmemchr`, `mempcpy`, `strchrnul`, `strverscmp`, `strsignal`, `strerror_r` (GNU and POSIX versions), `explicit_bzero`, `bzero`, `bcopy`, `index`, `rindex`, `ffs`
  - Formatting and streams: `asprintf`, `vasprintf`, `dprintf`, `vdprintf`, `open_memstream`, `fmemopen`
  - Others: `qsort_r` (GNU and BSD versions), `reallocarray`, `mkstemp`, `mkstemps`, `random`, `srandom`, `rand_r`, `drand48`, `srand48`, `lrand48`, `ctime(_r)`, `asctime(_r)`, `timegm`, `strptime`, `tsearch` and friends
  - Patterns: `fnmatch`, `glob`, `globfree` (a `glob.h` of the same form as Linux; results identical to glibc), `regcomp`, `regexec`, `regerror`, `regfree` (POSIX BRE and ERE; characters are UTF-8, so `.` and `[^a]` match one Japanese character; `\|`, `\w`, `\<`, `\b` and `\1` in ERE work as in GNU. Checked against glibc (a leading `*` and a `{` that is not a count are accepted in ERE, as in GNU `grep -E`). To walk a directory tree: `ftw`, `nftw`, and `fts_open`, `fts_read`, `fts_children`, `fts_set`, `fts_close` (`<fts.h>`; the current directory is never changed). Ranges such as `[あ-ん]` also work, which glibc refuses in C.UTF-8)
  - Wide characters: string functions such as `wcslen`, `wcsto*`, `wmem*`, `swprintf`, `swscanf`, I/O such as `fgetwc` and `fputws` (UTF-8 in files; unlike glibc, printf and fputws may be mixed on the same stream), `isw*`, `towupper`, `towlower` (the same tables as glibc's C.UTF-8, including Japanese and Latin letters), `wcswidth`
  - printf's `%ls` and `%lc`: as on Linux, Japanese and other characters are output in UTF-8 only when the locale is UTF-8 (only ASCII in the "C" locale). Applications start in "C", as on Linux, and `setlocale(LC_ALL, "")` chooses from the environment variables `LC_ALL`, `LC_CTYPE` and `LANG`, in that order. Monocs's default is `LANG=C.UTF-8`. `mbrtowc`, `wcrtomb`, `fputws` and the like ignore the locale and always use UTF-8
  - Character-set conversion with `iconv_open`, `iconv` and `iconv_close` needs `-liconv`, unlike Linux (`LDLIBS = -liconv` in a Makefile; a note reminds you if you forget it; moved out of the kernel into `/usr/lib/iconv` on 2026-12-26): UTF-8, UTF-16, UTF-32, UCS-2, UCS-4, WCHAR_T, ASCII, ISO-8859-1 to 16, CP1250–1254, 1256, 1257, KOI8-R and U, IBM437, 850, 866, SJIS (Shift_JIS), CP932 (Windows-31J), EUC-JP, ISO-2022-JP. Names and aliases (`utf8`, `SHIFT_JIS`, `latin1` and so on), error positions and errno, BOMs and `//IGNORE` are the same as glibc (compared over every character: `sh tools/libc/test_iconv.sh`). Different: `//TRANSLIT` only turns unrepresentable characters into `?` (glibc turns "€" into "EUR" and so on). Chinese and Korean encodings, CP1255, CP1258 and UTF-7 are missing
  - The behavior is compared with Linux (glibc): `sh tools/test/linuxapi.sh`
- **curses** (`-lncursesw`; 8.4), **Monocs's own** (`monocs.h`; 5.3 below)

### 5.2 Missing (commonly used but not there)

`ualarm`, real `fork` and `exec*` (stubs; → 5.1), `memalign`, Chinese and Korean encodings in `iconv`, loading shared libraries (`dlopen` is a stub; → 5.1), AF_UNIX `SOCK_DGRAM` and `SOCK_SEQPACKET` (→ 11.1).

What to do: write small things yourself. If something really must be in the OS, add it to the kernel's `os/api/api.def` and rebuild the kernel (one line if picolibc has it; it is a change to the OS, so discuss it first).

### 5.3 Monocs's own functions (`#include <monocs.h>`)

| Category | Functions |
|---|---|
| Time | `timer_ticks()` (100 Hz), `timer_now_us()`, `timer_delay_us(us)` |
| LED | `led_set(on)` (the OS's blinking stops and comes back when the application ends) |
| Terminal | `monocs_term_size(&rows, &cols)`, `monocs_term_cols()`, `uart_putc`, `uart_getc`, `uart_has_input` |
| TCP and UDP | `monocs_tcp_listen/listen_addr/accept/connect/send/recv/close/netif/peer`, `monocs_resolve` (name to IP address), `monocs_udp_open/sendto/recvfrom/close` (chapter 11) |
| Date and time | `monocs_set_timezone(minutes)`, `monocs_clock_known()` |
| Multicore | `monocs_cores()`, `monocs_core_start(core, fn, arg)`, `monocs_core_wait(core)`, `monocs_mutex`, `MONOCS_MUTEX_INIT`, `monocs_mutex_lock/unlock` (chapter 10) |
| SD card | `monocs_disk_read/write/sync/discard`, `monocs_reboot` (can damage the file system; not normally used) |
| Console tap | `monocs_console_open/close/read/input/set_size` (for the telnet and ssh services) |
| System state | `monocs_sysstat` (per-core idle time, interrupt counts and state, memory, per-service time, temperature; used by `/usr/bin/top`) |
| Running a shell line | `monocs_rexec_start/read/write/write_eof/status/release`, or `monocs_rexec_start_tty/set_size` with a terminal (for sshd's exec. The shell runs the line while it waits at its prompt; output and input are passed through rings) |
| Compiler | `monocs_cc(argc, argv)`, `monocs_ld(argc, argv)` (the same as the shell's cc and ld; for self-hosted builds), `monocs_cc_cache(on)` (while on, headers already read are reused between `monocs_cc` calls; for compiling many .c files. Do not modify the headers meanwhile), `monocs_cc_load(name, text, flags)`, `monocs_cc_symbol(handle, symbol)`, `monocs_cc_unload(handle)` (compile C source on the spot and load it into the running program; used by `/usr/bin/basic`. Call from main. The loaded C can call OS functions by name, but functions and variables of the calling program must be passed as addresses. `_Thread_local` variables are not available) |

---

## 6. How programs run and end

### 6.1 How it runs

1. The shell compiles the source (or only loads it from the cache), or loads an executable, and links it with the OS functions in memory (outside names are looked up in the OS API table).
2. `main(argc, argv)` is called on core 0. The application uses the same stack as the kernel (8 MB).
3. When it ends (any of the ways in 6.2), control returns to the shell.

### 6.2 How it ends

| How | What happens |
|---|---|
| Return from `main` / `exit(n)` | The exit status is the return value / n |
| Exception (NULL, a bad address, stack overflow and so on) | `*** program stopped by exception: CAUSE (address ADDR)` is shown on standard error, followed by the function and source line where it stopped. The exit status is 139 (the same as SIGSEGV in a Linux shell). The register values (ESR, ELR, FAR, x0 to x30) stay in `dmesg` |
| Ctrl-C | It stops and shows where (Ctrl-C is noticed by the timer interrupt, every 10 ms; an infinite loop with interrupts disabled cannot be stopped). The exit status is 130 (131 for Ctrl-\) |
| The deadline of the shell's `timeout SECS command` | SIGTERM (changeable with `-s`) is delivered. Without a handler, the program stops silently (the same mechanism as Ctrl-C). Handlers are called where core 0 waits (sleep, input, socket waits and so on). With `-k SECS`, it is always stopped after that time. The exit status of `timeout` is 124 |
| While curses is in `raw()` mode or termios has `ISIG` cleared | Ctrl-C arrives as a key. Use Ctrl-\ to stop |

Stopping is postponed while an OS or C library lock is held (inside malloc or a file operation) and during compiling called from the application (`monocs_cc`). It stops as soon as those finish.

### 6.3 What the OS does when an application ends

- Stops the functions it ran on other cores.
- Closes the files, directories and TCP/UDP connections left open (not those of services).
- Puts the terminal modes (alternate screen, mouse and so on) back as they were when the application started (even if it ended without calling endwin).
- **Throws away the whole application heap** (7.2).

Functions registered with `atexit` are called in reverse order of registration when returning from `main` or calling `exit` (up to 32). They are not called when stopped by an exception or Ctrl-C, or with `_Exit` or `abort`.

On return from `main` and on `exit`, the contents of FILEs you did not `fclose` are written out (as on Linux; since 2026-12-24). They are not when the program is stopped by an exception or Ctrl-C, or ends with `_exit` or `abort`. `fflush(NULL)` also writes out every open FILE.

What it does not do: writing to the SD card is not waited for (it happens about 1 s later; → 9.3).

### 6.4 Consequences of having no processes

- `fork` and `exec` cannot be used.
- `popen("command", "r")` and `popen("command", "w")`: like Monocs's pipes, they use a temporary file in memory (`/dev/tmp/.popenN`). `"r"` runs the command to the end right away and then reads its output (it does not run at the same time). `"w"` runs the command at `pclose`, with what you wrote as its standard input. `pclose` returns an exit status in the same form as `system()`.
- `system("command")` runs a shell line (`ls -l`, `less +g -- 'FILE'`, `a | b`, `&&`, redirections and so on) with `/usr/bin/sh -c` and waits until it finishes. The return value has the same form as on Linux (`WEXITSTATUS(r)` gives the exit value; 127 when the command does not exist). Like Linux (dash), if `./prog` run through it ends by a signal, the inner shell still ends normally, so WIFEXITED with 128 + the number; when the shell itself ends by a signal (`kill -TERM $$`) or the inner command is stopped with Ctrl-C or Ctrl-\, WIFSIGNALED and WTERMSIG. `system(NULL)` is 1.
  - The program it runs (the child) runs nested inside the calling application (the parent). The parent's malloc'ed memory, open files, curses screen, terminal settings and current directory remain and come back when the child ends (the child's chdir does not remain in the parent). The child's memory, files and connections are thrown away when it ends. Nesting goes up to 8 levels.
  - curses applications hand over the screen and come back the same way as with ncurses: `def_prog_mode(); endwin(); system(...); reset_prog_mode(); refresh();`.
  - Ctrl-C stops only the child (the parent returns from system and continues). While the shell parses and compiles before the child starts, Ctrl-C waits until the child starts.
  - The child's `cd`, `export` and `setenv` do not remain in the parent.
  - Only from applications on core 0 (from work on other cores or from services, -1 with errno ENOSYS).
- Even if an application calls `chdir`, the shell's current directory goes back when it ends (the same as Linux).
- A shell pipe (`a | b`) runs a to the end, writing to a temporary file in memory (`/dev/tmp`; only what exceeds 16 MB goes to `/tmp` on the SD card), which b then reads (the same as MS-DOS). They do not run at the same time.
- Environment variables changed by an application with `setenv` and the like are restored when it ends (they do not remain in the shell; the same as Linux). The current ones include `PATH` (`/root/apps:/usr/bin`), `HOME` (`/root`), `TZ` (for example `JST-9`), `LANG` (`C.UTF-8`) and `TERM` (`xterm-256color`). `TZ` is always set in POSIX form (`JST-9`) (Linux usually has no `TZ` and uses /etc/localtime). Programs that read only IANA names (`Asia/Tokyo`) (QuickJS's Intl and others) take `TZ` as a name and get the wrong time, so run them with `env -u TZ` (UTC then). Change it with the shell's `export`; to keep it, write it in `/root/.profile`.
- An application's static and global variables start from their initial values every time it runs (values from the previous run do not remain). Write what you want to keep to a file.

### 6.5 Signals

- Handlers can be registered with `signal` and `sigaction`. Everything is `SIG_DFL` when an application starts (when a `system()` child ends, the parent's registrations come back).
- What arrives: Ctrl-C (SIGINT; when not raw), screen size changes (SIGWINCH; → 8.3), `raise` and `kill(getpid(), sig)` (on the spot), `alarm` and `setitimer` (SIGALRM), `timeout` (SIGTERM and so on). Child termination (SIGCHLD) and signals from elsewhere do not exist.
- **Handlers are called where the application waits** (keyboard input, `sleep`, network waits and so on), never from inside an interrupt. An application that computes without waiting does not receive Ctrl-C (stop it with Ctrl-\).
- Reads that were waiting (`read`, `getchar`, `fgets` and so on) continue after a handler registered with `signal()` or with SA_RESTART is called. With `sigaction` without SA_RESTART they return -1 with EINTR if nothing has been read (as on Linux). As on Linux, `sleep` and `nanosleep` return early with the remaining time when a handler is called (`nanosleep` returns -1 with EINTR).
- `SIG_IGN` ignores Ctrl-C. Ctrl-\ always stops the application, whatever is registered (the same as the default of SIGQUIT on Linux; an escape hatch).
- The default actions (`SIG_DFL`) are the same as Linux: SIGCHLD, SIGWINCH, SIGURG and SIGCONT are ignored; others end the application (the shell's $? is 128 + the number). Reports of stopping by an exception or Ctrl-C ("*** program stopped by exception" and the place) go to standard error (like "Segmentation fault" from a Linux shell, they do not get mixed into `> FILE`).
- Signal numbers are picolibc's (SIGINT 2, SIGTERM 15 and SIGWINCH 28 are the same as Linux; SIGUSR1 30, SIGUSR2 31 and SIGCHLD 20 differ). Using the names avoids problems.
- `SA_SIGINFO` (`si_signo`), `SA_RESETHAND` and `SA_NODEFER` in `sa_flags`, `sa_mask`, and temporary blocking with `sigprocmask` (signals arriving while blocked are delivered when unblocked) can be used.

---

## 7. Memory

### 7.1 Size

- The heap available to applications is about 370–390 MB at most on the real board (about 400 MB in total minus what the kernel uses). When it runs out, malloc returns NULL.
- Large static arrays come out of the same 400 MB or so, when the program starts. If there is not enough, it does not start: `link error: out of memory`.
- malloc is TLSF (O(1), fast). Alignment is 16 bytes.

### 7.2 The application heap (thrown away as a whole at the end)

- While an application runs (application work on cores 0–2), malloc takes memory from an "application heap" separate from the kernel's. It is thrown away as a whole when the application ends, so forgetting to free does not affect the next application.
- The thrown-away area is filled with zeros (between the end and the next application; about 0.65 ms per MB the application used, about 0.2 s for 300 MB).
- If the application heap runs short, memory is also taken from free space in the kernel heap (and released when the application ends).
- `free` works on memory from either heap (decided by address). Freeing an address from neither prints `free: invalid pointer ... (ignored)` and is ignored.
- Note: an application cannot create something that outlives it (such as data for a service).

### 7.3 Aligned allocation

`aligned_alloc` and `posix_memalign` are available (since 2026-12-04). `memalign` is not. Without them, allocate extra and align:

```c
void *raw = malloc(size + 63);
void *p = (void *)(((uintptr_t)raw + 63) & ~(uintptr_t)63);   // 64-byte boundary; free raw
```

### 7.4 The stack

- Applications have an 8 MB stack (shared with the kernel). The lowest 64 KB is a "guard page" that causes an exception when touched; recursion that goes too deep prints `*** stack overflow` and stops.
- **A local variable (array or VLA) larger than 64 KB may jump over the guard page and corrupt the memory below** (this is not caught). Use malloc or static for large things.
- Functions run on cores 1–3 also have an 8 MB stack each (also with guard pages).

### 7.5 What is protected and what is not

- Stopped by an exception: NULL (the page at address 0), writing to code and constants (the kernel's, and also a program's string literals and `const` data), running machine code placed in the heap, the stack or variables (`mprotect` with `PROT_EXEC` allows it), stack overflow (guard pages), the areas around a program's variables and most unused memory, addresses with no RAM on the board.
- Not protected: stray writes to kernel data and to heap memory in use, and running over into a neighboring variable or malloc block (they can corrupt things silently). Applications run at EL1, so on purpose they can do anything. If things go wrong, `reboot`.

---

## 8. Input, output and the console

### 8.1 Output

- `stdout` and `stderr` are unbuffered; what you write appears on the terminal at once (no `fflush` needed). `'\n'` is sent as `"\r\n"`.
- The terminal can be USB serial (`/dev/ttyACM0` on the PC), UART (3 Mbps), telnet or ssh, and the same output appears on all of them. Display uses xterm-compatible escape sequences (ANSI).
- Speed guide (real board): displaying 200 KB takes about 0.05 s over USB and about 0.5 s over UART. Printing a lot waits accordingly.
- Shell redirections (`>`, `>>`, `2>`, `2>&1`, `/dev/null`) and pipes send stdout to a file. `stderr` always goes to the screen unless redirected. `isatty(1)` tells you where output goes (`isatty(2)` for stderr; 0 with `2>`, `2>&1` and during ssh commands).
- Applications can open `/dev/null`, `/dev/zero` and `/dev/urandom` too (`/dev/random` is the same; the hardware generator, about 110 KB/s) (`fopen`, `open`; writes are discarded), and `/dev/tty` (the terminal itself, regardless of redirections). There is no other `/dev`.
- Output from several cores at the same time may be mixed character by character.

### 8.2 Input (the same as a Linux terminal; termios)

An application's stdin (when reading from the terminal) behaves like the default of a Linux terminal (POSIX termios; `os/libc/termios.c`).

- **Default (`ICANON`, `ECHO`, `ICRNL`, `ISIG`)**: typed characters are echoed and can be edited with Backspace (127; ^H too), Ctrl-U (erase the line) and Ctrl-W (erase a word). Enter completes a line, which arrives ending in `'\n'`. Ctrl-D at the start of a line is EOF (in the middle, what has been typed is passed without a newline). **`fgets`, `scanf` and `getline` work as they are.** Japanese (UTF-8) can be erased a character at a time (full-width characters take 2 columns). Arrow keys and the like are shown as `^[[A` and go into the line as they are (the same as Linux).
- **Receiving keys one at a time (games, TUIs and so on)**: clear `ICANON` and `ECHO`, as on Linux:

```c
#include <termios.h>
#include <unistd.h>

struct termios saved, raw;
tcgetattr(STDIN_FILENO, &saved);
raw = saved;
raw.c_lflag &= ~(tcflag_t)(ICANON | ECHO);   // one character at a time, no echo
raw.c_cc[VMIN] = 1;                          // wait until 1 character arrives (0 means do not wait)
raw.c_cc[VTIME] = 0;                         // with VMIN = 0, the time to wait (in 0.1 s)
tcsetattr(STDIN_FILENO, TCSANOW, &raw);
int c = getchar();                           // Enter is '\n' ('\r' if ICRNL is cleared); arrows are ESC [ A–D
tcsetattr(STDIN_FILENO, TCSANOW, &saved);    // restore (if you end without restoring, the OS restores the default)
```

- If you also clear `ISIG`, Ctrl-C arrives as a key (3), and Ctrl-\ becomes the way to stop the application.
- `VMIN` and `VTIME` mean the same as in POSIX (with `VMIN = 0, VTIME = 5`, wait 0.5 s, and if nothing arrives, `read` returns 0).
- The output flags `OPOST` and `ONLCR` (turning `'\n'` into `"\r\n"`; on by default) work too.
- Terminal settings return to the default when the application ends. Input left unread by the previous application (characters pushed back by `scanf` and so on) is not passed to the next one either.
- Key values: Enter is `'\n'` (`'\r'` with `ICRNL` cleared), Backspace is 127, Esc is 27, arrows are the 3 characters `ESC [ A`–`D`, and Japanese is a UTF-8 byte sequence.
- When stdin is a file through a shell redirection (`app < file`, a pipe), the file's contents arrive as they are, with EOF at the end. `isatty(0)` tells them apart (terminal settings do not apply; `tcgetattr` gives ENOTTY).
- While waiting for keys, core 0 sleeps (using no power). To check without waiting, use `uart_has_input()` or `VMIN = 0, VTIME = 0`.
- curses handles the terminal itself (`raw()`, `cbreak()`, `noecho()` and so on; separate from termios).

### 8.3 Terminal size

As on Linux, `ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws)` (`ws.ws_row`, `ws.ws_col`) or `tcgetwinsize`. Inside, it is the same as `monocs_term_size(&rows, &cols)`, which asks the terminal (`ESC [ 6 n`); without an answer, 24 rows and 80 columns and false. Over telnet and ssh, the size reported by the connected terminal (it changes when the window is resized, with SIGWINCH). Terminals on USB serial and UART do not report size changes, so while an application with a `SIGWINCH` handler waits for input, Monocs asks once a second (`ESC [ 18 t`) and delivers `SIGWINCH` if the size changed. It does not ask while the application keeps drawing, and it gives up after three unanswered questions.

### 8.4 curses (applications that draw on the terminal screen)

curses is only the real ncurses 6.6 (/usr/lib/ncursesw; since 2026-12-15 — the small ncurses-compatible curses that used to be in the kernel was removed). As on Linux, link it with `-lncursesw` (`-lncurses`, `-ltinfo` and `-ltinfow` work too; Makefile `LDLIBS`, `compile_flags.txt`, `run -lncursesw`). If you forget, the error saying `curses.h` cannot be found comes with a hint to add -lncursesw.
- `<curses.h>`, `<ncurses.h>`, `<ncursesw/curses.h>` and `<term.h>` can be used, with windows (`newwin`, `subwin`, `derwin`, pads), scrolling and everything else in ncurses except panel, menu and form (ncurses programs for Linux run as they are; for example GNU nano, mi, fd, less, top).
- While in `raw()`, Ctrl-C becomes a key and Ctrl-\ stops the application (the same as clearing ISIG in termios).
- Hand over the screen and come back with `def_prog_mode(); endwin(); system(...); reset_prog_mode(); refresh();` (→ 6.4).
- Even if the program ends without calling endwin (an exception, Ctrl-\, timeout), the OS puts the terminal modes (alternate screen, mouse, bracketed paste, keypad, cursor) back to what they were when the application started (term_modes_restore in os/kernel/contap.c).
- Examples: `samples/curses_demo.c`, `/usr/bin/less`, `/usr/bin/top`, the editor mi.
- When standard input is a pipe or file (`ls | less`), keys are read from `/dev/tty`, as on Linux (`newterm(NULL, stdout, fopen("/dev/tty", "r"))`).
- Only the xterm-256color terminal description is built into the library (Monocs has no terminfo database; whatever `TERM` says, it behaves as xterm-256color).
- The wide-character functions (`get_wch`, `add_wch`, `mvaddwstr` and so on) are declared, as in ncurses, when `_XOPEN_SOURCE_EXTENDED` (or `_XOPEN_SOURCE` 500 or higher, or `NCURSES_WIDECHAR`) is defined.
- The first use compiles ncurses's 162 files (ten-odd seconds on the board; cached after that).
- ncurses sets up the terminal through the fd of `fileno(stdout)`, so use it when standard input and output are the terminal (the same as Linux).

### 8.5 Graphics and 3D (raylib)

The real raylib 6.2 (`-lraylib`; /usr/lib/raylib). raylib's CPU renderer (rlsw) draws in memory, and only what changed is sent to the terminal. raylib's functions are unchanged, so raylib programs for Linux and Windows run as they are (unless they use what is listed below). Examples are in `samples/raylib/`.
- **Terminal**: the terminal is asked whether it can show Sixel; if not, the picture is made of "▀" characters with 24-bit colors (one character is 1 dot across and 2 down). The environment variable `RAYLIB_TERMINAL=sixel|blocks|none` decides it (none shows nothing). It also works over serial (USB, UART), but there a change of the screen size cannot be noticed.
- **Size**: the window appears in the middle of the terminal, and is shrunk if it does not fit. `InitWindow(0, 0, "")` fills the terminal; `FLAG_WINDOW_RESIZABLE` follows its size.
- **Speed**: `SetTargetFPS(60)` is fine. While the terminal cannot keep up, pictures are skipped and the program is not held up. On the board, a 640×400 picture takes about 2 ms with shapes and text about 5 ms with simple 3D and about 35 ms with 3D of some 30,000 faces (until it is sent; three cores are used). When photo-like pictures or textures move over the whole screen, one picture is about 300 KB, and the speed of ssh (about 1.6 MB/s) limits it to about 5 pictures a second. Only the parts that were drawn are cleared and compared, so drawing just what you need after `ClearBackground` is faster than covering the whole screen with a picture every time. A picture has up to 256 colors (beyond that, close colors and dithering).
- **Keys**: in a terminal that reports keys being released (Windows Terminal and postty; win32-input-mode), `IsKeyDown` and two keys at the same time work as they do elsewhere. Other terminals do not report it, so it is worked out from how keys arrive: a key held down seems to be released for a moment until the terminal starts repeating it (about 0.5 seconds), and two keys at the same time cannot be seen (a key combined with Shift, Ctrl or Alt can).
- **Ending**: ESC (change it with `SetExitKey`) or Ctrl-C makes `WindowShouldClose()` true. A program that does not look at it is ended by a second Ctrl-C.
- **Not available**: sound (the functions can be called but are silent; for short sounds, `printf` the DECPS sequence that makes the terminal play them: `samples/raylib/block.c`), shaders, gamepads, the clipboard. The built-in font has only Latin letters and digits (for Japanese, load a TTF with `LoadFontEx`).
- `printf` breaks the picture; use `TraceLog` (messages are kept while the picture is shown and go to standard error afterwards; WARNING and above by default).
- The first use compiles raylib (about 4 seconds on the board; cached after that).

### 8.6 Looking at results as a chart (mdv)

Print the results with `printf` as a ` ```mermaid ` block in Markdown and pipe them into `mdv` to see a chart.

````c
printf("```mermaid\nxychart-beta\n    x-axis [Jan, Feb, Mar]\n    bar [%d, %d, %d]\n```\n", a, b, c);
````

```sh
./myprog | mdv
```

- It draws pie charts (`pie`) and bar and line charts (`xychart-beta` with `bar` and `line`). See `/usr/share/samples/charts.md` for how to write them, and `samples/chart.c` for a program that does it (`run /usr/share/samples/chart.c | mdv`).
- `mdv` shows the page after the program has finished (it cannot redraw values while the program is running).

---

## 9. Files

### 9.1 Properties of FAT32

- **Case is not distinguished** (`/Hello.TXT` and `/hello.txt` are the same file). Names are shown as they were created.
- Long names (up to 255 characters) and Japanese names can be used. There are no permissions, owners, symbolic links or hard links. `st_mode` from `stat` is always 0644 (0755 for directories). `chmod` and `chown` succeed without doing anything if the file exists (the same as Linux's vfat with quiet; the read-only attribute is set with `fatattr`).
- `st_ino` from `stat` is a hash of the absolute path (lower-cased) (`st_dev` is 1). The same file gives the same number, and different files almost certainly different numbers (SQLite uses this to tell whether two files are the same). Renaming changes the number (unlike Linux).
- `lseek` beyond the end of a file does not change its size (the same as POSIX). A `write` there fills the gap with zeros. Areas extended with `ftruncate` are zero too.
- Record locks with `fcntl` (`F_SETLK`, `F_SETLKW`, `F_GETLK`) are always granted (`F_GETLK` gives `F_UNLCK`). POSIX locks belong to processes, and locks in the same process do not conflict. There is only one application on Monocs, so there is nothing to conflict with.
- `fsync` writes that file and the pending writes to the SD card before returning (without waiting the 1 s of 9.3). `sync()` writes out every file open for writing and all pending writes.
- When the card is full, `write`, `fflush` and `fclose` fail with `errno` set to `ENOSPC` (as on Linux). `fwrite` and `printf` may only fill a buffer and succeed, so **check the return value of `fclose` after saving**. If standard output goes to a file and a program is about to exit with 0 although it could not write, the kernel prints "NAME: write error: ..." and makes the exit status 1 (unlike Linux).
- When the power is cut suddenly (tested on the real board by pulling the power and by resets, including during writes, and by simulating every cut point on Linux; tools/test/power): what fsync returned for remains. A file replaced by "write PATH.tmp and rename" remains either entirely old or entirely new, with or without fsync. A new file that was not fsync'ed may be missing or remain with size 0. Data appended after fsync is lost (up to 1 s worth). Writing to the SD card goes in the order file contents → FAT (newly used clusters) → folders → FAT (freed clusters), so the FAT is never broken. What can remain only wastes space: clusters that belong to no file (`fsck.fat -n`'s "belong to no file (lost)"), a file's chain one cluster longer than its size ("has N clusters but its size needs M"; the contents read correctly up to the size; deleting or rewriting the file fixes it), and a slightly stale second FAT ("the FATs differ"; FatFs uses only the first). These can be fixed with `fsck.fat -a` (while running; file operations wait a few seconds while it repairs).
- Times have 2-second resolution and are in local time (TZ). Files written before the time is set get 2026-01-01 00:00 (or the time saved before the last shutdown, if it was saved).
- Up to 253 files can be open at once, including sockets and pipes (fd 3–255; as on Linux, the lowest free number is used; applications' FD_SETSIZE is 1024, the same as Linux), and 32 directories. Beyond that, opening fails (errno EMFILE).
- `rename` replaces the destination file, as in POSIX (to rewrite safely, "write PATH.tmp and `rename`").

### 9.2 The read cache

- **Files opened read-only (up to 4 MB) are read in full and kept in memory on the first open** (up to 64 MB in total). From the second time on, the SD card is not read. The first open takes the time to read the whole file.
- What is written through another fd is visible through fds opened read-only (the same as Linux; after write, close, fsync or ftruncate on the writing fd, the reader's next read, lseek or fstat re-reads). Opening for writing, deleting or renaming throws away that file's cache. fds opened before a delete or rename can still read the old contents.
- write on an fd opened with `O_APPEND` always writes at the end of the file (the same as POSIX).
- The results of looking for files that do not exist are remembered too (looking for the same thing repeatedly is fast).
- If you change the SD card on a PC, restart Monocs (the cache would stay stale).

### 9.3 Writing

- Writes are first collected in memory and written to the SD card together **about 1 s after the first write** (by the service core, in the background; programs do not wait for it), and at `sync` and `fsync`. **The end of an application does not wait for writing** (the same as Linux). **If the power is cut, what has not been written yet (up to about 1 s) is lost.** After writing something important, call `fsync` in the application (written the same way as on Linux; returns after writing out that file and the pending writes), or `sync` in the shell. Unwritten data of deleted files and replaced files (the destination of rename) is never written to the SD card (writing and deleting temporary files is cheap). To turn the power off, use `poweroff` in the shell (it writes everything and stops; turning the power off and on again boots it).
- Speed guide (real board): creating a small file takes about 0.1 ms each, and writing large files runs at a few MB/s.

### 9.3.1 When it stops or hangs

- When the kernel stops (an exception inside the kernel and so on), it restarts itself 5 s after the report. If interrupts stop and it hangs, the watchdog restarts it after about 16 s. Application exceptions and Ctrl-C still stop only the application.
- On the next boot, `dmesg` starts with "previous boot: …" (how the previous boot ended). If it did not end normally, the last log lines before it stopped are left in `/var/log/dmesg.crash` (what remained in RAM; lost if the power is turned off).
- If you want to look at the stopped state over UART or with a debugger, first run `watchdog off` in the shell.

### 9.4 The SD card directly

`monocs_disk_read/write` read and write the partition as it is (they can damage the FAT; they exist for the HTTP service's partition download and upload). Ordinary applications do not use them.

---

## 10. Multicore

```c
#include <stdio.h>
#include <monocs.h>

static void work(void *arg) { int *n = arg; *n = 42; }

int main(void)
{
    int result = 0;
    if (monocs_cores() > 1 && monocs_core_start(1, work, &result))
        monocs_core_wait(1);        // false on an exception or interruption
    printf("%d\n", result);
    return 0;
}
```

- `monocs_cores()` is the number of usable cores (including core 0). When services are running, core 3 belongs to them, so it is 3.
- `monocs_core_start(core, fn, arg)` hands a function to core 1–3, and `monocs_core_wait` waits for it. Asking a core that is still busy, or core 3 reserved for services, returns false at once (prepare an alternative, such as computing it yourself, for when it cannot be handed over).
- Functions on other cores can also call printf, malloc and file operations (the C library and the VFS are protected by locks inside). errno and the state of strtok, rand and so on are per core.
- To protect your own data, use `monocs_mutex` (`static monocs_mutex m = MONOCS_MUTEX_INIT;`, `monocs_mutex_lock(&m)`, `monocs_mutex_unlock(&m)`). C11 atomics (`<stdatomic.h>`) can be used too.
- When the application ends (also by Ctrl-C or an exception), functions on other cores are stopped.
- When an exception happens on another core, the details are shown and only that core stops; `monocs_core_wait` returns false.
- Two cores writing to the same 64-byte cache line slows things down (false sharing). Keep per-core data 64 bytes apart.
- Examples: `samples/primes_mc.c` (about 3.3 times faster on 4 cores), `samples/libc_mc.c`.

### 10.1 pthreads (`#include <pthread.h>`)

Free cores can be used, written the same way as on Linux. **When there is a free core, each thread gets a whole core** (no taking turns, so it keeps running without interruption).
- If you create more threads than there are free cores (2, cores 1 and 2, when services are running), the extra threads are added to the core with the fewest threads and take turns on it (since 2026-12-04; os/kernel/sched.c). Switching happens at waits (mutexes, condition variables, join, sleep, poll, epoll, socket waits, `sched_yield`) and on a 10 ms timer. If everyone is waiting, the core sleeps. There is no switching on main's core (core 0) or the service core (core 3). Up to 64 threads can be created (and as many as the heap allows).
- Extra threads get their stacks from the heap (the size from `pthread_attr_setstacksize`, by default 8 MB or 1/16 of the free memory, whichever is smaller; if that cannot be allocated, halved repeatedly down to 64 KB). Threads that own a whole core use the core's stack (8 MB), as before.
- A thread that takes turns stops while other threads run (up to 10 ms). Keep threads that need precise timing (tutorial chapter 5) within the number of free cores. `sysconf(_SC_NPROCESSORS_ONLN)` and `get_nprocs()` (`<sys/sysinfo.h>`) give the number of cores including core 0 (3), so "number of cores − 1 threads + main" fills them exactly (for example `samples/primes_pthread.c`: 494 ms with 3 threads on the board, the same as `primes_mc.c`).
- A thread that spins (keeps reading an atomic variable) does not progress until the timer switches (10 ms) if the thread it waits for is on the same core. Use mutexes or condition variables for waiting, or call `sched_yield()` in the loop.
- Available: `pthread_create`, `join`, `detach`, `exit`, `self`, `equal`, `setname_np`; attr (detachstate, stacksize (the stack of threads that take turns)); mutexes (NORMAL, RECURSIVE, ERRORCHECK, trylock, timedlock); condition variables (timedwait; CLOCK_REALTIME, CLOCK_MONOTONIC); `pthread_once`; keys (`pthread_key_create`, `setspecific`, with destructors at thread exit); `pthread_cleanup_push`, `pop`; read-write locks; barriers; spinlocks; semaphores (`<semaphore.h>`: `sem_init`, `sem_wait`, `sem_timedwait`, `sem_post` and so on; no named semaphores, `sem_open`); `sched_yield`; `pthread_sigmask`, `pthread_kill`; priorities (`pthread_setschedparam`, `sched_setscheduler` and so on: accepted and only remembered; threads that own a whole core are never interrupted, which is the same as always running at the highest priority, and threads that take turns go round in the same order; `mlockall` also does nothing). `pthread_cancel` (takes effect in functions that sleep, read or wait, and in `pthread_testcancel`; a thread set to `PTHREAD_CANCEL_ASYNCHRONOUS` stops even in the middle of a calculation, except main, which stops only where it waits). The same things are available through standard C's `<threads.h>` (`thrd_create`, `mtx_lock`, `cnd_wait`, `tss_create`, `call_once`). An application's `_Thread_local` and `__thread` variables are per thread (→ 4.2).
- Waiting functions (mutexes, condition variables, join and so on) put the core to sleep with wfe while waiting. A condition variable's signal wakes every waiter (the "spurious wakeups" POSIX allows).
- `exit()` or an exception (writing to NULL and so on) in a thread ends the whole application (the same as Linux; $? is 139 for an exception). Returning from main stops running threads. Signals (Ctrl-C and so on) are delivered to the main thread.
- system(), popen, curses and `monocs_core_start` cannot be used in threads (they belong to core 0). Services cannot create threads.
- The contents of the types differ from glibc (only source compatibility). `_POSIX_THREADS` is defined.

### 10.2 OpenMP (`-fopenmp`)

As with GCC, `#pragma omp` only takes effect with `-fopenmp`, which also defines `_OPENMP` (201511). How to add it: `cc -fopenmp -o PROG FILE.c`, `run -fopenmp FILE.c`, `-fopenmp` in a Makefile's `CFLAGS`. The functions are in `#include <omp.h>`.
- Inside, the compiler (slimcc) turns the statement of `#pragma omp parallel` into a function and runs it with a team made of pthreads (10.1). The team has up to "the number of free cores + 1" members (3 when services are running) (`omp_get_max_threads`; reduce with `OMP_NUM_THREADS`, `omp_set_num_threads` or `num_threads(n)`). Nested parallel regions get a team of one.
- Directives: `parallel`, `for`, `parallel for` (`simd` may be added), `critical`, `atomic` (both one lock), `barrier`, `single`, `master`, `masked`, `flush`, `task` (run on the spot), `taskwait`. `simd`, `declare` and `ordered` are ignored.
- Clauses: `num_threads`, `if`, `private`, `lastprivate` (the same as private), `firstprivate`, `shared`, `default` (variables are shared by default), `reduction` (+ - * & | ^ && || max min), `schedule(static[,n])`, `schedule(dynamic[,n])` (guided, auto and runtime are dynamic), `nowait`, `collapse` (only the outer loop is split, except for target loops below).
- `target` (2026-12-04): combinations such as `target` and `target teams distribute parallel for`, and `target data`, `target enter data`, `exit data` and `update`, are accepted. If there is a loop-splitting word (`distribute`, `for`, `loop`), it is split the same way as `parallel for`; otherwise the statement runs once on the CPU. Memory is shared with the CPU, so clauses such as `map` and `device` do nothing (writes to scalars inside target remain outside too).
  - **Runs on the GPU** (Zero 2 W): if a `target … for` loop has the form below, the compiler also produces GPU (QPU) machine code, and at run time Monocs decides whether the GPU or the CPU is faster (the "OpenMP target" section of [docs/en/qpu.md](qpu.md)). Form: `for (int i = LB; i < UB; i++)` (also `<=`, `++i`, `i += 1`); with `collapse(2)`, the inner loop is `for (int x = 0; x < W; x++)`. The body may contain declarations, assignments, if, else, for, while, do, break and continue (including loops whose iteration count differs per element). Reads and writes: `P[i + c]` on outside arrays and pointers (`P[y * W + x + c]` with `collapse(2)`; 4-byte float, int and unsigned), outside variables (read only), body variables, and `reduction` (+ * min max & | ^) and `private` variables. Arithmetic: float + - * / and unary -, `sqrtf`, `fabsf`, `fminf`, `fmaxf`; int and unsigned + - * / % & | ^ ~ << >> (with the same results as C); int ↔ float; comparisons, `!`, `&&`, `||`, `?:`. Reads and writes at scattered addresses (`P[k[i]]`, `P[j] = v` and so on; for pointers, give the range with `map(to: P[0:n])` or `map(tofrom: P[0:n])`; writes go one word at a time and are slow) work too. If an array that is only read overlaps an array that is written, it runs on the CPU. int/unsigned ↔ float conversions round as in C. Calls to other functions, switch and firstprivate are not supported yet (they run on the CPU). Macros in `#pragma omp` lines are expanded (`map(to: p[0:N])`).
  - **The GPU's float does not round correctly** (about 1 ulp per operation; measured on the board). Adding target is a marker meaning "a slightly different answer is acceptable". double calculations are not sent to the GPU (using a double constant such as `2.0` in a float expression is sent only when it is the single "compute in double and convert back to float" form).
  - How it chooses: the GPU is limited by memory speed, so with fewer than 8192 iterations, or fewer than 2 operations per array read or write, it uses the CPU (a write to a scattered address counts as 16). `OMP_TARGET_OFFLOAD=DISABLED` always uses the CPU; `MANDATORY` always uses the GPU (if the form matches; otherwise the program stops); `MONOCS_OMP_REPORT=1` reports to standard error where it ran and, for the CPU, why.
  - `omp_get_num_devices()` is 0 (the GPU shares memory with the CPU and only computes part of a loop on its behalf, so it is not counted as a device).
- The loop of `omp for` has the form `for (int i = A; i < B; i++)` (comparisons < <= > >= !=; increments ++ -- += -= `i = i + s`). The loop variable is an integer (not a pointer).
- Missing: `sections`, `threadprivate`, `copyin`, the contents of `ordered`, `task` dependencies, and using a VLA from a function outside the parallel region inside it.
- Example: `samples/primes_omp.c` (`#pragma omp parallel for reduction(+ : count) schedule(dynamic, 1000)`; 391 ms with 3 threads on the board, 3.0 times 1 thread, faster than the evenly split pthread version primes_pthread.c at 497 ms).

---

## 11. Network

- Monocs can talk to the Pi 5 connected over USB (192.168.7.1; Monocs is 192.168.7.2) and, through the built-in Wi-Fi (2.4 GHz, WPA2; address by DHCP), to the home LAN and the Internet. IPv4 only. With Wi-Fi connected, names (DNS) work too (below). Connections into Monocs are accepted as they are over USB and with a password check over Wi-Fi (the HTTP, telnet and SSH services; set the password with Monocs's `passwd`; until then, Wi-Fi connections are refused). SSH is encrypted; telnet and HTTP are not, so their contents travel through the Wi-Fi as they are.
- Linux-style sockets can be used (→ 11.1). Below is Monocs's own waiting API (`timeout_ms`: 0 = do not wait, negative = forever). It is short to write, which is handy for programs only for Monocs.

```c
int h = monocs_tcp_connect("192.168.7.1", 8000, 3000);     // connect (wait up to 3 s)
if (h >= 0) {
    const char *req = "GET / HTTP/1.0\r\n\r\n";
    monocs_tcp_send(h, req, (int)strlen(req), -1);         // do not write the length as a number (it goes wrong when the string changes)
    char buf[1024];
    int n;
    while ((n = monocs_tcp_recv(h, buf, sizeof buf, 5000)) > 0)   // 0 = the other side closed, -1 = timeout, -2 = error
        fwrite(buf, 1, n, stdout);
    monocs_tcp_close(h);
}
```

- TCP: up to 16 connections in total, each with a 64 KB receive buffer. To listen, `monocs_tcp_listen(port)` → `monocs_tcp_accept(l, timeout)`. `monocs_tcp_listen` accepts from both USB and Wi-Fi. **For servers without authentication, use `monocs_tcp_listen_addr("192.168.7.2", port)` (accepts only what arrives over USB).** Servers that also accept from Wi-Fi should look at `monocs_tcp_netif(h)` (`MONOCS_NETIF_USB`, `MONOCS_NETIF_WIFI`) for each accepted connection and check the password for those from Wi-Fi (`#include <monocs_auth.h>`: `monocs_auth_load` reads `/etc/htdigest`, `monocs_auth_ha1` makes the same value from what was typed, `monocs_auth_equal` compares, MD5; see the login in `services/telnetd.c` and the digest authentication in `services/httpd.c`). Services that connect to the console (`monocs_console_open` and so on) should, when `monocs_console_hangup()` returns true (`exit` was typed in the shell), finish sending the remaining output and then close the connection. The peer's address is `monocs_tcp_peer(h, ip, &port)`.
- Built-in Wi-Fi and names (DNS): if you write networks in `/etc/wpa_supplicant.conf` (the same format as Linux), the wifid service connects automatically at boot (about 10 s) and reconnects when disconnected. The shell's `wifi status` shows the state. Once connected, you can connect by name, as in `monocs_tcp_connect("example.com", 80, 5000)` (waiting up to the timeout). To look up a name only, `monocs_resolve(name, ip, sizeof ip, timeout_ms)` (0 on success; ip must be at least 16 bytes); in the shell, `host NAME`. Passing a name to `monocs_udp_sendto` does not wait (-1 if not resolved yet; once resolved it is remembered, so send again a little later; to wait, call `monocs_resolve` first). Over USB only (no Wi-Fi), names cannot be resolved.
- HTTP and HTTPS from applications: libcurl (the real curl 8.24.0; `-lcurl`, `#include <curl/curl.h>`; the same as Linux: the easy, multi and URL functions and all of `curl_easy_setopt`). TLS is mbedTLS 3.6 (TLS 1.2 and 1.3). The shell's `curl` is the real one too. HTTP/2 is used over https when the server supports it (nghttp2). gzip and deflate are decoded by zlib (`curl --compressed` works too). The first time takes about a minute to compile libcurl and mbedTLS. To use TLS and cryptography directly, use mbedTLS (`-lmbedtls`, `#include <mbedtls/ssl.h>`; random numbers from getentropy).
- HTTPS and TLS (a thin layer over BearSSL): from applications, the shared library `-ltls` (`cc -ltls`) with `#include <monocs_tls.h>`: `monocs_tls_connect(host, 443, timeout_ms)` (on NULL, `monocs_tls_error()`) → `monocs_tls_send`, `monocs_tls_recv` (return values as for `monocs_tcp_recv`) → `monocs_tls_close`. The peer's certificate is checked against `/etc/ssl/certs/ca-certificates.crt`, along with the name and validity period (the clock must be set). TLS 1.2 at most. Inside it is BearSSL (`/usr/lib/bearssl`; to use it directly, `-lbearssl` and `#include <inc/bearssl.h>`). Applications using it take 6–9 s to compile the library the first time, and then start in about 1 s.
- The libtls interface: the same function names and behavior as OpenBSD's libtls (LibreSSL) (`#include <tls.h>`, `-ltls`), built on BearSSL (`/usr/lib/tls/libtls.c`). Client only: `tls_init`, `tls_config_new`, `tls_config_set_*` (ca_file, protocols and ciphers are only accepted; keypair_file and keypair_mem for client certificates (RSA, EC; PEM)), `tls_config_insecure_noverifycert`, `noverifyname`, `noverifytime`, `tls_client`, `tls_configure`, `tls_connect`, `tls_connect_socket`, `tls_connect_fds`, `tls_connect_servername`, `tls_handshake`, `tls_read`, `tls_write` (with `TLS_WANT_POLLIN` and `TLS_WANT_POLLOUT` for non-blocking fds), `tls_close`, `tls_free`, `tls_error`, `tls_peer_cert_provided`, `tls_peer_cert_hash` ("SHA256:" and the SHA-256 of the certificate's DER; for TOFU), `tls_conn_version`, `tls_conn_cipher`, `tls_load_file`. TLS 1.2 at most; the server side (`tls_server`, `tls_accept_*`) is missing. Check: `sh tools/tls/libtls_test.sh` (Linux)
- The libevent event library: 2.1.12 is installed unchanged in `/usr/lib/event`. With `-levent` (Linux's `-levent_core`, `-levent_extra` and `-levent_pthreads` are the same thing), `#include <event2/event.h>`, `<event2/http.h>` and the old-style `<event.h>` and `<evhttp.h>` work as on Linux (for example `run -levent server.c`, or `LDLIBS = -levent` in a Makefile). The waiting mechanism is poll (not epoll). HTTP servers with evhttp, bufferevents, evbuffers, timers, pipe events and evdns work. IPv6 works too (`evhttp_bind_socket(h, "::", …)`). Missing: OpenSSL bufferevents. The first time, compiling the library (23 files) takes a while; after that the cache makes it fast (about 0.5 s to load).
- epoll, timerfd, SO_REUSEPORT: the same forms and values as Linux (`<sys/epoll.h>`, `<sys/timerfd.h>`). epoll can watch sockets, pipes, timerfds, other epolls and the terminal (ordinary files give EPERM, as on Linux). EPOLLET, EPOLLONESHOT and EPOLLRDHUP work too. SO_REUSEPORT allows several listeners on the same port, but an incoming connection goes to whichever accepts first (the kernel does not distribute them as on Linux). Linux servers that "create as many worker threads as there are cores" run as they are (beyond 2, the threads take turns on cores 1 and 2; 10.1). epoll, poll and socket waits in threads sleep (they do not use up the core).
- `/dev/null` can be opened as a file (`fopen("/dev/null", "w")`; writes are discarded, reads end at once).
- Compressed data: in the shell, `gunzip FILE.gz`, `zcat`, `tar xf FILE.tar.gz` (`tar tf` lists; `curl -sL URL | tar xz` works too), `curl --compressed`. `.tar.xz` and `.tar.zst` also with `tar xf` (decided from the contents). `xz` and `zstd` (`unxz`, `xzcat`, `unzstd`, `zstdcat`) are the real ones and can compress too (xz -9 needs about 674 MB, so up to -6). From applications: liblzma (`-llzma`, `#include <lzma.h>`) and Zstandard (`-lzstd`, `#include <zstd.h>`). zlib 1.4 is available too (`-lz`, `#include <zlib.h>`; compression, decompression and file functions such as gzopen, as on Linux). There is also the shared library `-linflate` with `#include <monocs_inflate.h>`: `monocs_inflate(MONOCS_INFLATE_GZIP, read_fn, ctx, write_fn, ctx, &err)` (gzip, zlib, raw DEFLATE, or automatic; input and output may come in small pieces). There is no gzip compression command and no tar creation (compression is possible with zlib, xz and zstd).
- Random numbers: for things that must not be guessable (keys, nonces), use `getentropy(buf, len)` (`<unistd.h>`; up to 256 bytes; the hardware random number generator) or `getrandom`. `rand()` can be guessed.
- UDP: 8 sockets, each holding up to 8 received but unread datagrams (more are dropped), each up to 1472 bytes.

### 11.1 Linux-style sockets

With `#include <sys/socket.h>`, `<netinet/in.h>`, `<netinet/tcp.h>`, `<arpa/inet.h>`, `<netdb.h>`, `<poll.h>` and `<sys/select.h>`, Linux network programs compile as they are (struct layouts and constant values are the same as Linux's glibc; inside, it is the Monocs API above).

- Available: `socket` (`AF_INET` `SOCK_STREAM` and `SOCK_DGRAM`, `SOCK_NONBLOCK`; `AF_UNIX` `SOCK_STREAM`, 5.1), `bind`, `listen`, `accept`, `accept4`, `connect`, `send`, `recv`, `sendto`, `recvfrom`, `sendmsg`, `recvmsg` (gather and scatter iovs; the only control information is `IP_TTL` with `IP_RECVTTL`), `shutdown`, `close`, `read`, `write`, `readv`, `writev`, `getsockname`, `getpeername`, `setsockopt`, `getsockopt` (`SO_RCVTIMEO` and `SO_SNDTIMEO` take effect; `SO_ERROR` and `SO_TYPE` are returned; `SO_REUSEADDR`, `TCP_NODELAY` and the like are only accepted), `fcntl(F_SETFL, O_NONBLOCK)`, `ioctl(FIONBIO / FIONREAD)`.
- Names and addresses: `getaddrinfo`, `freeaddrinfo`, `gai_strerror` (with `ai_socktype` 0, the three of TCP, UDP and RAW, as in glibc), `getnameinfo` (returns numbers without reverse lookup), `gethostbyname`, `getservbyname` (common services only), `gethostbyname2`, `inet_pton`, `inet_ntop`, `inet_aton`, `inet_addr`, `inet_ntoa`, `htons` and friends, `gethostname` (`/etc/hostname`, otherwise "monocs"). Names ending in `.local` are looked up with mDNS (`getaddrinfo("pi-5.local", …)`).
- Waiting on several things: `select`, `pselect`, `poll`. Keyboard input (fd 0), sockets and files can be waited on together (the core sleeps while waiting). fd 0 counts as "readable" as soon as one character arrives, even in termios line mode (ICANON) (on Linux it is not readable until the line ends).
- Socket fds are numbered in the same sequence as files (3–255, lowest free number first). Those an application forgets to close are closed when it ends.
- Loopback: traffic to `127.0.0.1` (`localhost`), any other 127.x.x.x, and Monocs's own addresses (192.168.7.2, the Wi-Fi address) is looped back inside Monocs (interface `lo`, as on Linux). Threads of the same application, and applications and services (`curl http://127.0.0.1/` to httpd and so on), can connect. Looped-back traffic (from programs on this machine) is trusted like USB (`monocs_tcp_netif` gives `MONOCS_NETIF_USB`; httpd, telnet and ssh do not ask for a password). It works in QEMU too (there is no USB device there, so the only interface is lo). Check: `sh tools/test/loopback/run.sh`
- `bind(INADDR_ANY)` accepts from USB, Wi-Fi and loopback (the same as Linux). **It opens to the Wi-Fi LAN without protection**, so servers that should accept only from USB should bind to `192.168.7.2`.
- Waiting operations in non-blocking form (`O_NONBLOCK`, `MSG_DONTWAIT`) give EAGAIN (connect always gives EINPROGRESS, also over loopback, as on Linux; get the result with poll and `SO_ERROR`). If a handler without SA_RESTART is called while waiting, EINTR. Sending on an unconnected TCP socket gives EPIPE and SIGPIPE (without `MSG_NOSIGNAL`; the same as Linux).
- `alarm` works too (SIGALRM; like other signals, delivered where the application waits).
- `uname` (`<sys/utsname.h>`): sysname "Monocs", nodename from `/etc/hostname` (otherwise "monocs"), release is the Monocs version (in the form `0.1.4` (semantic versioning); builds after a release are `0.1.4+17.g65295e4`), machine "aarch64". A Makefile's `$(shell uname)` gives Monocs.
- Ping sockets: `socket(AF_INET, SOCK_DGRAM, IPPROTO_ICMP)`. As on Linux, send an ICMP header (`struct icmphdr` from `<netinet/ip_icmp.h>`; the type must be `ICMP_ECHO`, others give EINVAL) and data with `sendto`, and receive echo replies with a matching identifier (the `sin_port` of `bind`, or a free number if not bound; visible with `getsockname`) with `recvfrom` or `recvmsg` (without the IP header). The socket fills in the identifier and checksum. `IP_TTL` sets the TTL sent, and `IP_RECVTTL` returns the received TTL (as control information of `recvmsg`). Example: `/usr/bin/ping.c`. Up to 4 at once.
- IPv6 (2026-12-22): `AF_INET6` TCP, UDP and ping (`IPPROTO_ICMPV6`, `<netinet/icmp6.h>`) work as on Linux (`::1`; `::` also accepts IPv4; `IPV6_V6ONLY`; `::ffff:a.b.c.d`; `fe80::1%wlan0` and `sin6_scope_id`; `IPV6_UNICAST_HOPS`; `IPV6_RECVHOPLIMIT`). The recommended way to write a client is to call `getaddrinfo` with `AF_UNSPEC` and **try every returned address in order** (`localhost` gives `::1` first, and servers listening on IPv4 only are then reached at 127.0.0.1, as on Linux). Without an IPv6 address that reaches the Internet, IPv4 comes first. The difference from Linux: new TCP connections from outside the LAN, and UDP from hosts you have not sent to within the last 3 minutes, do not arrive even when listening on `::` (net_ip6_filter in `os/net/net_ip6.c`). `monocs_tcp_listen` accepts both IPv4 and IPv6 (`monocs_tcp_peer` sets ip to "" for an IPv6 peer; use the socket functions `accept` or `getpeername` when you need the address). `monocs_tcp_connect` and `monocs_udp_*` also work with both (names give IPv4 first and IPv6 if there is none; the other way round when the Internet is not reachable over IPv4; `monocs_udp_recvfrom` sets ip to "" for an IPv6 sender). `monocs_resolve` is IPv4 only (its ip buffer is defined as 16 bytes). `monocs_netif6_list` (`<monocs_netinfo.h>`) lists the interface addresses.
- Missing: AF_UNIX `SOCK_DGRAM` and `SOCK_SEQPACKET`, `SOCK_RAW`, multicast sockets for applications. The limits are the same as the Monocs API above (16 TCP, 8 UDP; shared with services).
- `be32toh`, `htobe16` and so on from `<endian.h>`, and `bswap_32` and so on from `<byteswap.h>`, work as on Linux (slimcc's `__builtin_bswap16/32/64`; passing constants gives constant expressions, usable in `static` initializers and `case` labels).
- How to check: `sh tools/test/netapi.sh` (the parts that need no peer; compares the output with Linux on the real board), `python3 tools/test/sockets/run.py example.com` (with the Pi 5 as the peer: TCP, UDP, a select server, DNS and HTTP).
- Ports in use: 80 (the HTTP service), 23 (the telnet service), 22 (the SSH service: `ssh USER@ADDRESS`; no password from USB; from Wi-Fi, the `passwd` password or a public key in `/root/.ssh/authorized_keys` (ECDSA, RSA, Ed25519)), 5353 (mDNS), 7 (the kernel's TCP echo). 123 (SNTP) is used as a client.
- Connections left open are closed when the application ends.
- Speed guide (real board): TCP over USB about 15–18 MB/s one way.
- Examples: `samples/tcp_echo.c` (a server), `samples/http_get.c` (a client).

---

## 12. Time and waiting

- `time()` and `clock_gettime(CLOCK_REALTIME)` give the date and time. Until it is set, counting starts from 2026-01-01 00:00 UTC, or from the time saved on the SD card at the last shutdown (`monocs_clock_known()` tells you whether it has been set over the network). The time is set by the SNTP service (right after boot and every hour; it asks the Pi 5 and, without an answer, pool.ntp.org through Wi-Fi) and by nos.py each time it connects.
- `clock_gettime(CLOCK_MONOTONIC)` is the time since boot (with the 52 ns resolution of the clock; `clock_getres` gives 53 ns; never goes back). `timer_now_us()` gives microseconds. Use these to measure time.
- `localtime` uses TZ (JST by default; change it with `date -z +0900`).
- Waiting: `nanosleep`, `clock_nanosleep` (with `TIMER_ABSTIME`, until a fixed time; CLOCK_MONOTONIC, CLOCK_REALTIME), `timer_delay_us(us)`. `nanosleep` and the like sleep on every core until about 10 µs before the end (in short waits the core wakes about every 7 µs to look at the clock) and spin for the rest. `timer_delay_us` sleeps only on core 0, for the part longer than 10 ms, and spins otherwise.
- Wake-up precision (real board, 1 ms intervals for 30 s with `tools/timing/latency.c`): both pthreads (cores 1 and 2) and main (core 0) are late by less than 1 µs at most, even while the Pi 5 keeps sending with scp. That is because while an application runs, Wi-Fi receiving (reading from the chip and lwIP) is done by the service core (3) (when the shell is only waiting, it is done in core 0's interrupt). The price is that sending large files to Monocs while an application runs is slower (about a third, with scp). Core 0 still has the 10 ms timer (while an application runs, Wi-Fi receive interrupts do not go to core 0 either; instead the service core checks about every 0.85 ms, so noticing received data can be up to about 0.85 ms late; ping round trips grew by 0.3–0.7 ms on average). For a comparison with Linux on the same Zero 2 W, see [docs/en/timing.md](timing.md).
- The timer interrupt runs at 100 Hz (`timer_ticks()`).

---

## 13. Services (programs that keep running in the background)

Things that should keep running while applications run (such as HTTP servers) are written as services. Core 3 keeps calling all services in turn (cooperatively).

```c
#include <monocs.h>

int service_start(int argc, char **argv)   // when starting (0 means success; optional)
{
    return 0;
}

int service_poll(void)                     // called over and over; return at once without waiting; non-zero if it did work
{
    return 0;
}

void service_stop(void)                    // when stopping (optional)
{
}
```

- Write these three instead of `main`. Start with `svc start FILE.c [args]` (or a folder), stop with `svc stop NAME` (the file name without .c), list with `svc`. Services started at boot go in `/etc/services.txt`, one per line (such as `/usr/sbin/httpd.c`; arguments can be added; lines starting with `#` are skipped).
- **Do not wait inside `service_poll`** (the other services would stop). Use TCP and UDP with `timeout_ms` 0, and sockets with `O_NONBLOCK`.
- If a service function has not returned after 5 seconds, or an exception happens inside it, Monocs stops only that service (the place is recorded in `dmesg`). The other services keep running. It cannot be stopped while it holds a kernel lock (inside `printf`, file operations or `malloc`). How long it takes can be seen in the longest poll column of `svc`.
- A service's memory remains until it is stopped (it is not thrown away like an application's). If you forget to free, it keeps decreasing.
- Files and connections opened by a service are closed when that service is stopped (not when an application ends).
- Services can use `_Thread_local` variables (→ 4.2) but cannot create threads.
- A service's output (printf) appears on the screen but cuts into the shell's line, so normally do not print.
- Examples: `services/httpd.c`, `services/telnetd.c`, `services/sntp.c`, `services/wifid.c` (connects the built-in Wi-Fi automatically), `services/sshd/`.

---

## 14. Touching the hardware directly

- Applications run at EL1 too, so they can read and write peripheral registers (from `0x3F000000`; GPIO is at `0x3F200000`) directly. Access them 32 bits at a time through `volatile` pointers.
- Do not touch what the OS uses (UART, USB, SD, timer, interrupts, mailbox, LED). If you break something, `reboot` (or turn the power off and on if that does not work).
- For the LED, use `led_set(on)` (the OS's blinking comes back when the application ends).
- **Choose pins and buses by name** (the usual way): GPIO, I2C, SPI, softuart and PWM open pins and buses by name (`"GPIO17"`, `"i2c-1"`, `"spi0.0"`) and read and write through the returned handle (`gpio_line *` and so on; used like `FILE *`). If you move to Monocs on other hardware, the same program works by changing only the names (put the names in `#define`s at the top of the program, or take them as arguments). The functions below that take numbers are "the Zero 2 W way" and will be removed some day.
  - GPIO: `gpio_line *l = gpio_open("GPIO17", GPIO_OUTPUT)` (outputs start Low), `gpio_open("GPIO27", GPIO_INPUT | GPIO_PULL_UP)`, `gpio_set(l, 0/1)`, `gpio_get(l)`, `gpio_wait(l, GPIO_EDGE_FALLING, timeout_ms)`, `gpio_watch(l, edge)` and `gpio_watched(l)` (watch without waiting: has an edge occurred since the last call?), `gpio_close(l)` (back to input), `gpio_line_name(i)` (the list of usable names, ending with NULL). Failure gives NULL with errno ENOENT (unknown name), EBUSY (used by the OS) or EINVAL.
  - I2C: `i2c_device *d = i2c_device_open(NULL, 0x76, 400000)` (NULL is the board's usual bus; "i2c-1" on the Zero 2 W), `i2c_device_read_reg(d, reg)`, `i2c_device_read_regs(d, reg, buf, len)`, `i2c_device_write_reg`, `i2c_device_write_regs`, `i2c_device_write`, `i2c_device_read`, `i2c_device_close`, `i2c_bus_probe(bus, addr)`, `i2c_bus_name(i)`.
  - PWM: `pwm_channel *c = pwm_open("GPIO18")`, `pwm_set_period(c, period_ns, duty_ns)`, `pwm_servo_us(c, us)`, `pwm_close(c)` (stops).
  - Check: `tools/test/device/named.c` (on the real board with nothing connected; item 8 of compat_dev.sh).
- **GPIO** (the Zero 2 W way, with BCM numbers) uses the shared library `/usr/lib/gpio` (`-lgpio`, `#include <monocs_gpio.h>`):
  - `gpio_mode(pin, GPIO_IN / GPIO_OUT / GPIO_ALT0–5)`, `gpio_pull(pin, GPIO_PULL_OFF / DOWN / UP)`, `gpio_write(pin, 0/1)`, `gpio_read(pin)`, `gpio_toggle`, `gpio_read_all()` and `gpio_write_mask(mask, value)` (GPIO0–31 together), `gpio_get_mode`, `gpio_pin_ok`.
  - `gpio_wait_edge(pin, GPIO_EDGE_RISING / FALLING / BOTH, timeout_ms)`: the edge that occurred (RISING or FALLING) or 0 (timeout). Edges are caught by the pin's edge flags (GPEDS), so short pulses during the wait are not missed. It keeps using the CPU while waiting (Ctrl-C stops it). Interrupts are not used.
  - Numbers are BCM GPIO numbers (header pin 11 = GPIO17; `pinctrl -p get` shows the mapping). Changeable: GPIO0–27 except the console UART (14, 15) (others give -1 with errno EBUSY or EINVAL). Any of 0–53 can be read.
  - Settings remain after the application ends (the same as Linux's pinctrl and pigpio). Pulls cannot be read back (the BCM2837 has no means to). At power-on everything is an input, with pull-ups on GPIO0–8 and pull-downs on 9–27.
  - Example: `samples/gpio_blink.c` (`cc -o blink -lgpio /usr/share/samples/gpio_blink.c && ./blink`; blinks an LED, stopped by a button). 3.3 V, up to 16 mA per pin. Do not connect 5 V.
  - The shell command **`pinctrl`** (/usr/bin; the same syntax as pinctrl on Raspberry Pi OS): `pinctrl get [GPIO]`, `pinctrl set 17 op dh`, `pinctrl set 27 ip pu`, `pinctrl lev 27`, `pinctrl funcs 18`, `pinctrl poll 27` (one line per change), `-p` (header pin numbers), `-e` (show the state after set). The pull column is always `--`. From a Pi 5: `nos.py cmd 'pinctrl set 17 op dh'`. `gpio readall` (WiringPi's syntax) shows a table of the 40 pins.
- **I2C** (the Zero 2 W way, with bus numbers) uses the shared library `/usr/lib/i2c` (`-li2c`, `#include <monocs_i2c.h>`; it uses /usr/lib/gpio inside):
  - Bus 1 = GPIO2 (SDA, header pin 3) and GPIO3 (SCL, pin 5), with 1.8 kΩ pull-ups on the board. Bus 0 = GPIO0 and 1 (pins 27 and 28; for the HAT ID EEPROM, no pull-ups on the board; add them externally).
  - `i2c_open(bus, hz)` (if omitted, opened at 100 kHz on first use), `i2c_read_reg(bus, addr, reg)`, `i2c_write_reg`, `i2c_read_regs(bus, addr, reg, buf, len)`, `i2c_write_regs`, `i2c_write`, `i2c_read`, `i2c_write_read` (repeated start; up to 16 bytes written), `i2c_probe`, `i2c_close`. Failure gives -1 with errno ENXIO (no answer), ETIMEDOUT, EINVAL or EIO.
  - The BCM2835 I2C cannot handle clock stretching (SCL held low) by the device correctly (a hardware bug; the same with Linux on a Raspberry Pi). Use a slow clock with such devices.
  - If the application also includes `monocs_gpio.h`, add `-lgpio` too (headers of libraries a library uses are not visible to the application).
  - The shell commands **`i2cdetect`, `i2cget` and `i2cset`** (/usr/bin; the same syntax and output as Linux's i2c-tools): `i2cdetect -y 1`, `i2cget -y 1 0x76 0xd0`, `i2cset -y 1 0x76 0xf4 0x27`. i2cdetect probes every address by reading one byte (the same as `-r`; there is no `-q`). SMBus block (s) and PEC are missing.
- **SPI** uses the shared library `/usr/lib/spi` (`-lspi`, `#include <monocs_spi.h>`; it uses /usr/lib/gpio inside):
  - SPI0: GPIO11 (SCLK, header pin 23), 10 (MOSI, pin 19), 9 (MISO, pin 21), 8 (CE0, pin 24), 7 (CE1, pin 26). The auxiliary SPI1 and 2 are not supported.
  - The usual way (choosing by name): `spi_device *d = spi_device_open(NULL, hz, mode)` (NULL is the usual device "spi0.0"; the names are the same as Linux's, "spi0.0" and "spi0.1"), `spi_device_transfer(d, tx, rx, len)`, `spi_device_write`, `spi_device_read`, `spi_device_write_read`, `spi_device_get_hz`, `spi_device_close`, `spi_device_name(i)`.
  - The Zero 2 W way (with CS numbers; to be removed some day): `spi_open(cs, hz, mode)` (cs is 0 or 1; if omitted, 1 MHz and mode 0 on first use), `spi_transfer(cs, tx, rx, len)` (full duplex; if tx is NULL, 0x00 is sent; if rx is NULL, received data is discarded), `spi_write`, `spi_read`, `spi_write_read(cs, tx, txlen, rx, rxlen)` (send, then receive, with CS held active), `spi_get_hz`, `spi_close`.
  - mode uses the same values as Linux's spidev (`SPI_MODE_0`–`3`, `SPI_CS_HIGH`, `SPI_NO_CS` (do not use the CE pins; drive another GPIO as CS yourself)). 8 bits, most significant bit first. The speed is 400 MHz divided by an even number (the nearest slower one).
  - The shell command **`spi`** (/usr/bin; a Monocs command): `spi 9f -r 3` (sends 0x9F, receives 3 bytes, and prints everything received in hex). `-c 0|1`, `-s HZ`, `-m 0–3`, `-H` (CS active High), `-N`. Bytes are in hex.
- **UART**: the only pins on the header that can carry the Zero 2 W's real UART are GPIO14 and 15, which the Monocs console uses. So use the software UART shared library `/usr/lib/softuart` (`-lsoftuart`, `#include <monocs_softuart.h>`; it uses /usr/lib/gpio inside):
  - The usual way (choosing pins by name): `softuart_port *u = softuart_port_open("GPIO17", "GPIO27", 9600)` (TX and RX; NULL means not used), `softuart_port_write`, `softuart_port_putc`, `softuart_port_read(u, buf, len, timeout_ms)`, `softuart_port_getc`, `softuart_port_available`, `softuart_port_errors`, `softuart_port_close`.
  - The Zero 2 W way (with pin numbers): `int u = softuart_open(tx_pin, rx_pin, baud)` (any GPIO; -1 means not used; 8N1, 300–115200 bps), `softuart_write`, `softuart_putc`, `softuart_read(u, buf, len, timeout_ms)` (what has arrived; 0 = timeout), `softuart_getc`, `softuart_available`, `softuart_errors` (framing errors and overruns), `softuart_close`. Up to 4.
  - Receiving keeps running in the background on one free core (1–3) (a 4 KB ring). If there is no free core, it receives only while read or getc is being called (`softuart_rx_background` tells you which). Note that it competes for cores with pthreads, OpenMP and `monocs_core_start`.
  - Sending is done on the calling core, with interrupts disabled for each byte (about 1 ms at 9600 bps).
  - Using the same pin for TX and RX receives what you send (a test without wires). The voltage is 3.3 V (do not connect a 5 V device's TX directly).
  - The shell command **`softuart`** (/usr/bin; a Monocs command): `softuart [-b BAUD] TX RX` (used like a terminal; Ctrl-] ends), `softuart -b 115200 -x "AT\r\n" -w 500 17 27` (sends, prints what comes back, and ends; usable from a Pi 5 with nos.py).
- **PWM** (the Zero 2 W way, with BCM numbers) uses the shared library `/usr/lib/pwm` (`-lpwm`, `#include <monocs_pwm.h>`; it uses /usr/lib/gpio inside). The hardware keeps producing the wave (no CPU used):
  - Pins: channel 0 = GPIO12 (header pin 32) and 18 (pin 12); channel 1 = GPIO13 (pin 33) and 19 (pin 35). Two pins of the same channel carry the same wave.
  - `pwm_set(pin, freq_hz, duty)` (duty from 0.0 to 1.0; 1 Hz–4.8 MHz), `pwm_set_ns(pin, period_ns, duty_ns)` (the same form as Linux's /sys/class/pwm), `pwm_servo(pin, pulse_us)` (50 Hz), `pwm_set_polarity`, `pwm_off` (the pin becomes an output at its idle value), `pwm_get` (the current settings, from the registers).
  - The PWM clock is fixed at 9.6 MHz (half the 19.2 MHz crystal). The resolution is 9.6 MHz ÷ frequency steps (9600 steps at 1 kHz, 480 at 20 kHz).
  - **The wave does not stop when the application ends** (stop it with `pwm_off` or the shell's `pwm PIN off`).
  - Example: `samples/servo.c` (an SG90 servo: `cc -o servo -lpwm /usr/share/samples/servo.c && ./servo` sweeps from end to end; the wiring is at the top of the file).
  - The shell command **`pwm`** (/usr/bin; a Monocs command): `pwm` (current settings), `pwm 18 1000 25` (1 kHz, 25%), `pwm 18 servo 1500`, `pwm 18 invert on`, `pwm 18 off`.
  - When PWM is needed on other pins, toggle a GPIO in software (there is no library for that).
- **The GPU (QPU)** uses the shared library `/usr/lib/qpu` (`-lqpu`, `#include <monocs_qpu.h>`). **These are Zero 2 W functions, outside the promise** (other hardware does not have them):
  - `qpu_open()` (the number of QPUs, 12; -1 if unusable: EBUSY, ENODEV), `qpu_assemble(src)` and `qpu_assemble_file(path)` (NULL and `qpu_error()` on failure), `qpu_alloc(size)` (memory shared with the GPU; ordinary malloc memory cannot be passed), `qpu_bus(p)` and `qpu_float(f)` (values to put in uniforms), `qpu_execute(p, nqpu, uniforms, nunif, timeout_ms)`, `qpu_close()`.
  - Only one program at a time. When it ends (also by Ctrl-C), the power is turned off. Suited to work with much computation and little memory traffic (the Mandelbrot set runs about 21 times faster than one ARM core; reading, computing a little and writing runs at the same speed as the ARM).
  - How to write the assembly and its rules (one read each from regfile A and B, ra and rb written by the previous instruction cannot be read right away, the 3 instructions after a branch, the VPM and DMA procedures) are in [docs/en/qpu.md](qpu.md). Examples: `samples/qpu_mandel.c`, `samples/qpu_vec.c`. Usually it is simpler to let OpenMP's `target` (10.2) generate the GPU code.
- Drivers not needed for booting are not put in the kernel but kept as C source.
  - Things that only read and write registers when called, such as I2C and SPI sensors and GPIO parts like buttons and LEDs, are written as shared libraries (`/usr/lib/NAME`, `-lNAME`; 3.6). They are compiled together with the applications that use them, and are fast from the second time thanks to the cache.
  - Things that stay resident to receive interrupts or keep state across applications, such as sound and an HDMI screen, are planned to go in `/drivers` (the mechanism does not exist yet; it will be made together with the first such driver).

---

## 15. Tips for speed

- **Measuring time**: the shell's `time command` (as in bash, a reserved word that covers the whole pipeline; `time -p` gives the POSIX form). real is the elapsed time; user is the total time the cores available to applications (0–2) were running (more than real when 3 cores work); sys is always 0 (Monocs does not count applications and the OS separately).
- **Watching the state**: the shell's `top` (per-core load, interrupt counts and what is running, memory, CPU and "did work" counts per service). `top -b -n 2` gives text only (the second sample is the recent value). From applications: `monocs_sysstat(&st)` (`monocs_sysstat.h`).
- **Measure first**: the shell's `perf command` (instruction counts, L1 and L2 cache accesses and misses and so on) and `perf record [-e cycles] [-g] command` (which functions use the time or cause the misses, with their callers). When running an application, only the application's execution is counted, excluding compilation. QEMU counts only cycles, so measure on the real board.
- **Measure the service core too** (2026-12-28): `perf -s command` and `perf record -s -e cycles command`. They also show what the services (ssh, HTTP and so on) did on core 3 while the application ran, labelled with the service name. For an application that writes a lot to the terminal, this is where the time for the ssh encryption shows up. Time spent with interrupts off is attributed to the place that turns them back on.
- **See the waiting time** (2026-12-28): `perf wait command`. `perf record` only sees time spent running, so use this one when a program is slow without using the CPU. For each place that waited it shows the total, count, average and maximum, with the callers in the application (file:line). `[lock malloc]` is a lock held by another core; `[SD card write]` and the like are reads and writes of the SD card. `tick` is the share of core 0's waits that ended when the 10 ms timer woke it; a `!` means the program may have noticed late that something had arrived, or that the wait timed out. Waits on several cores are added up, so the percentages can exceed 100% in total.
- **Properties of the Cortex-A53**: it executes instructions in order (not out of order). 64-bit division is slow, so use `int` (32 bits) when it is enough.
- **Properties of slimcc**: vectorization (NEON) only for simple loops (4.2), a limited number of variables in registers, inlining only of small functions. Integer code is within a few % of GCC -O2, but heavy floating-point code takes about 1.3 times as long. Keep inner loops simple.
- **`long double` is slow** (computed in software; one addition takes hundreds of instructions). Use it only when needed.
- **Caches**: L1 is 32 KB and L2 512 KB. Sweeping repeatedly over data larger than that increases L2 misses.
- **Files**: rather than calling small read/write many times, gather them with FILE (fread/fwrite) or a larger buffer. Files opened read-only are read from memory from the second time.
- **Display**: lots of printf waits for the terminal. Print only what you need.

---

## 16. Debugging

- **Compile and link errors**: 4.4.
- **Exceptions**: the cause (`NULL pointer`, `write to read-only memory ...` (a write to code, a string literal or `const` data), `tried to run data as code ...`, `no memory there ...` (a wild pointer, or outside the variables or the heap), `stack overflow`) and the address it tried to access (`(address 0x10)`) are shown, followed by where it stopped, as function names (`at outer+0x3c`, the caller `from main+0x6c`; inside an OS function, `strlen+0xc [kernel]`). For application functions, the source file and line (`at outer+0x3c (prog.c:13)`) and that line are shown too (the compiler remembers the line of each instruction and builds a line table; compiling is no slower). With `run -g`, it compiles without optimization and also shows the values of local variables in the stopped function and its callers (`parse_line: p = 0x0 (struct item *), total = 3 (int)`; the stack is copied when it stops and read using the variable table (names, types, positions in the frame) the compiler emits). Small functions are inlined and appear inside their callers. The same applies when stopped with Ctrl-C. The register values (`ESR`, `ELR` (the address of the instruction that stopped), `FAR`, x0 to x30) are not shown on the screen; they stay in `dmesg`. The log (dmesg, `/var/log/dmesg`) also records the function where it stopped.
- **The debugger (`run -d`)**: commands with the same names as gdb (break, run, next, step, finish, continue, print, info locals, bt, up, down, list, quit) to stop and investigate. The instruction at the stopping place is replaced with BRK (applications run at EL1 in the same address space as the OS, so the OS can write it directly), and commands are taken inside the BRK exception. It compiles without optimization (reading variables with the same tables as `run -g`). Only core 0 stops; threads on other cores keep running. Usage is in chapter 6 of the manual and chapter 2 of the tutorial.
- **Does not stop, or is slow**: stopping with Ctrl-C shows where it stopped and its callers. `perf record -e cycles` shows, by application function name, where the time goes.
- **Temporary files**: `tmpnam` and `tmpfile` create files in `/tmp`. Files from `tmpfile` are deleted at the end of the application, because FAT cannot delete files that are open. `L_tmpnam` is 20 and `P_tmpdir` is `"/tmp"` (the same as Linux).
- **Logs of earlier boots**: `/var/log/dmesg` (this boot), `/var/log/dmesg.1` (the previous boot; for seeing what happened when it hung and restarted; the last 5 seconds or so may be missing).
- **Memory**: `mem` (the heap, the size of the last application's heap and how much was not freed, the file cache, SD card reads and writes).
- **QEMU** (`make qemu`): there is no USB or external network (`usb: not available`; only loopback), the PMU counts only cycles, and speeds differ from the board. QEMU is fine for checking behavior, but check speed, the network and USB on the board.

---

## 17. Common pitfalls (checklist)

- [ ] You want keys one at a time but call `getchar` with the defaults → nothing arrives until Enter (line by line). Clear `ICANON` and `ECHO` with `tcsetattr` (8.2).
- [ ] A function is used without `#include`-ing its header → an error.
- [ ] Using `fork`, `exec`, `memalign` and the like → `undefined symbol` or a stub that always fails. 5.2.
- [ ] A SIGINT handler is registered and the program computes without waiting → Ctrl-C does not get through. Stop it with Ctrl-\ (6.5).
- [ ] Declarations of POSIX functions are not visible → add `-D_DEFAULT_SOURCE`.
- [ ] Cleanup is left to `atexit` → not called when stopped by Ctrl-C or an exception (called when returning from `main` or calling `exit`).
- [ ] A large array is a local variable (over 64 KB) → use malloc or static.
- [ ] Assuming `char` is signed → it is unsigned. Use `signed char` if needed.
- [ ] The same global (`int x;`) in two files → `multiple definition`. Make one of them `extern`.
- [ ] A test main is in the same folder → with a Makefile, it is followed; without one, list it in `.runignore`.
- [ ] Telling files apart by case → FAT does not distinguish case.
- [ ] Turning the power off right after writing → up to 1 s of writes is lost. `sync` (or `fsync` in the program).
- [ ] Waiting inside a service's `service_poll` → the other services stop (beyond 5 s, that service is stopped).
- [ ] Using `__DATE__` or `__TIME__` → recompiled every time, so starting is slow.
- [ ] Opening more than 253 files at once → opening fails (EMFILE).
- [ ] Using static variables expecting the previous run's values to remain → they start from the initial values every time. Write to a file.
- [ ] Opening a server with `INADDR_ANY` without authentication → anyone on the Wi-Fi LAN can reach it. Bind to `192.168.7.2` if only USB should reach it.

---

## 18. Development workflow

- **Write on a Pi 5 and send**: `nos.py run prog.c [args]` (send, build and run), `nos.py push` and `pushdir` (place files), `nos.py cmd 'shell command'`. Sending works over HTTP too (`curl -T FILE http://192.168.7.2/root/apps/x.c`). Over ssh, `scp FILE monocs:/root/apps/`.
- **Write on Monocs**: `nano FILE` or `mi FILE`. Over ssh or telnet, the window size is passed along. To write directly in your PC's editor, `sshfs monocs:/ ~/monocs`. Leave `run -w FILE.c|DIR` running on Monocs, and it runs again every time you save (stopping it if it is running; on a compile error it waits for the next save; Ctrl-C ends).
- **The Pi 5 editor (clangd)**: clangd can read a folder's `compile_flags.txt` as it is. Adding Monocs's headers (`os/api/include` in the repository and picolibc's headers) with `-I` makes completion work.
- **Trying in QEMU**: put it in the image from `make sdimage` and `make qemu` (or `tools/test/qdrive.py`).
- **When you want to change the OS side** (adding usable functions and so on): follow the working rules in `CLAUDE.md` in the repository (`make`, `tools/test/verify.sh`, and on the board `tools/test/hwcheck.sh`).

---

## 19. Files to refer to

| What you want to know | File |
|---|---|
| The list of usable functions | `os/api/api.def` |
| Descriptions of Monocs's own API | 5.3 of this guide, and `os/api/include/monocs.h` (comments in Japanese) |
| Samples | `samples/` (hello, primes_mc, libc_mc, tcp_echo, http_get, tui, curses_demo, crash, tutorial/) |
| Bundled applications (examples of how to write them) | `bin/` (ls, less, grep and others) |
| Service examples | `services/` (httpd, telnetd, sntp, wifid, sshd) |
| The whole OS | the [reference manual](manual/README.md) |
| Learning step by step | the [tutorial](tutorial/README.md) |
| How it works and its history | `CLAUDE.md` (Japanese) |
| Steps on the real board | `docs/hardware-test.md` (Japanese) |
