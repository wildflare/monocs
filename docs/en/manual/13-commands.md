# 13. Command list

[日本語](../../manual/13-commands.md) | English

`help` in the shell also lists the commands. Commands with the same names as on Linux follow Linux's syntax and output as closely as possible.

## 13.1 Built-in commands

Commands that change the shell's own state (the "Shell" table) are built into `/usr/bin/sh`. Those that run programs or look into or change
the kernel (the "Programs" and "Kernel and machine" tables) are kernel commands (`os/kernel/kcmd*.c`; sh calls them through
`monocs_kcmd`, and they also work in the rescue shell `rescue>`). Both kinds appear in `help`, `which` and Tab completion.

### Shell

| Command | Meaning |
|---|---|
| `help [NAME]` | The list of commands (grouped by kind, with syntax and descriptions aligned). With NAME, details of that command |
| `cd [DIR]`, `pwd` | Change folder, show the current folder |
| `export NAME=VALUE`, `unset NAME`, `env [-i] [-u N] [N=V]… [CMD]` | Environment variables |
| `set -- ARG…`, `shift [N]`, `local`, `return [N]` | Positional parameters, inside functions |
| `test`, `[`, `true`, `false`, `:` | Conditions, doing nothing |
| `break [N]`, `continue [N]` | Leave a loop, go to the next iteration |
| `source FILE`, `. FILE`, `sh FILE`, `sh -c CMD` | Scripts |
| `history [-c]` | History |
| `which NAME…` | Which one runs |
| `timeout [-s SIG] [-k SECS] SECS CMD…` | Run with a time limit (124 when it expires) |
| `time [-p] CMD` | Time taken (a reserved word) |
| `write FILE` | Write what you type to a file |
| `exit`, `logout` | Close a telnet or ssh connection |

### Programs

| Command | Meaning |
|---|---|
| `run FILE[.c]\|DIR\|- [args]` | Compile and run on the spot (`-w` reruns on every save, `-g` also shows variables after a crash, `-d` is the debugger, `-n` only compiles into the cache) |
| `cc [-o PROG] FILE.c…`, `cc -c FILE.c -o FILE.o` | Make an executable or a .o |
| `cc --report [-lNAME] FILE.c…` | Without building, list the OS features the program uses (deleting files, the network, other programs, machine settings such as the SD card and reboot, other cores, hardware libraries), plus inline assembly and hard-coded peripheral addresses. Use it before running code written by others. Tricks such as poking OS memory through pointers do not show up, so it cannot stop malicious code |
| `ld -o kernel8.img FILE.o… LIB.a…` | The linker (only for building the Monocs kernel) |
| `cache [clear [NAME\|PATH]…]` | The compile cache |
| `svc [list\|start FILE\|stop NAME]` | Services |
| `perf [-e EV,…] [-c] CMD…`, `perf -l`, `perf record …` | Performance counters |

### Kernel and machine

| Command | Meaning |
|---|---|
| `dmesg [-c\|-C]` | The kernel log |
| `mem [-r]` | Memory, the file cache, SD card reads and writes |
| `clock` | CPU clock, temperature, voltage |
| `uptime` | Time since boot, how much core 0 was asleep, the number of interrupts with no source |
| `date [-s @SECS\|-s YYYY-MM-DD HH:MM[:SS]] [-z +0900] [+FORMAT]` | Date, time and time zone. The format is that of GNU date (`date +%s`, `date "+%Y-%m-%d %H:%M"`) |
| `usb` | The state of USB and the network |
| `wifi [start\|scan\|connect [SSID PASS]\|disconnect\|status\|log\|events\|pm [0\|1\|2]]` | Built-in Wi-Fi (pm: power saving) |
| `sync` | Write pending data to the SD card now |
| `reboot [tryboot]` | Restart (tryboot: use tryboot.txt for the next boot only) |
| `poweroff`, `halt` | Write everything and stop |
| `tryboot [status\|confirm]` | The trial boot |
| `watchdog [on\|off\|status]` | The watchdog |
| `recv PATH SIZE CRC32 [BLOCK]` | Receive a file (used by nos.py) |

## 13.2 Commands in /usr/bin

All of them are kept as C source and compiled the first time you use them.

### Files

| Command | Meaning |
|---|---|
| `ls [-aAdhlrSt1] [PATH…]` | List (close to GNU ls; `-t` newest first, `-S` largest first, `-r` reversed, `-d` the folder itself) |
| `cat [FILE…]` | Print contents |
| `cp [-r] SRC… DST`, `mv SRC… DST`, `rm [-rf] PATH…` | Copy, move, delete |
| `mkdir [-p] DIR…`, `rmdir DIR…`, `touch FILE…` | Create and remove folders, set dates |
| `df [-h]` | Free space |
| `fatattr [+-ahrs] FILE…` | FAT attributes |
| `fsck.fat [-n] [-v]` | Check whether the SD card's FAT is damaged (read-only; repairs nothing) |
| `fsck.fat -a [-v]` | Repair problems that only waste space (clusters that belong to no file, chains longer than the file, a stale second FAT, the free count in FSInfo). If there is any other problem, nothing is repaired (exit status 4; repair it on a PC). File operations wait while it repairs (a few seconds) |
| `less [+g\|+G] [FILE]` | Page through text (/ and ? search, q quits) |
| `mdv [-pn] [-w WIDTH] [FILE.md]` | Read Markdown, with rules, marks and shades of gray for headings, tables and code. Shows pictures (PNG, JPEG) and Mermaid pie charts (`pie`) and bar and line charts (`xychart`); see `/usr/share/samples/charts.md` for examples. A program can print one too: `./myprog \| mdv`. Click a link to open it, or select it with Tab and press Enter; `[< Back]` at the bottom left or Backspace goes back, `/` searches (n and N for the next and previous match), t shows the contents, h the help, q quits; other keys are as in `less`. The mouse wheel and the scroll bar at the right edge (drag the thumb, or click above or below it for a page) work too; hold Shift while dragging to select text. `-p` prints everything without the screen, `-n` leaves out pictures. For the Monocs manual: `mdv /usr/share/doc/monocs/en/manual/README.md` |
| `head [-n N] [-c N]`, `tail [-n N] [-c N] [-f]`, `wc [-lwc]` | Beginning, end, counts (also `head -n -N`, `tail -n +N`; `tail -f` keeps printing what is appended) |
| `grep [-EFivwxnclLoqsrHhabz] [-A N] [-B N] [-C N] [-m N] [-e PATTERN] [-f FILE] [--include=GLOB] [--exclude-dir=GLOB] [--color=WHEN] PATTERN [FILE…]` | Search (FreeBSD grep; the folder `/usr/bin/grep`). Used almost exactly like GNU grep (`a\\|b` in the basic form; `a\|b`, `( )` and `{ }` with `-E`; `\w`, `[[:alpha:]]`, `\1` and so on; Japanese is matched character by character). There is no `-P`, `-T` or `-Z` (use `--null`). With `-r` and no FILE, names start with `./` |
| `sha256sum [-c] [FILE…]` | SHA-256 (same output as GNU; `-c` checks) |
| `make [-C DIR] [target] [VAR=VALUE]` | Choose how to build from a Makefile and compile (`make clean` forgets it). Since 2026-12-15 it is /usr/bin/make, not a shell built-in (`make --plan DIR` only rewrites .monocs-plan) |
| `tar x\|t [v] [f FILE] [-C DIR] [--strip-components=N]` | Extract and list tar files (gzip, xz and zstd too; detected from the contents, so z, J and --zstd are not needed. There is no c for creating) |
| `gunzip [-c] [-k] [-f] FILE…`, `zcat FILE…` | Decompress gzip |
| `xz`, `unxz`, `xzcat` | The real XZ Utils 5.8.5 (compress and decompress; -9 needs about 674 MB, so with 512 MB of RAM use up to -6) |
| `zstd`, `unzstd`, `zstdcat` | The real Zstandard 1.6.0 (compress and decompress) |
| `echo [-n] …`, `clear` | Print, clear the screen |
| `find [PATH…] [EXPR]` | Find files (`-name`, `-type`, `-size`, `-newer`, `-mtime`, `-maxdepth`, `!`, `-o`, `( )`, `-print0`, `-printf`, `-exec … {} ;`, `+`, `-delete`, `-prune`) |
| `du [-a] [-s] [-h] [-c] [-b] [-d N] [PATH…]` | Space used (in SD card clusters; `-b` gives content sizes) |
| `diff [-u\|-U N] [-q] [-r] [-i] [-w] [-b] A B`, `cmp [-s] [-l] A B` | Show differences, compare bytes |
| `sort [-nrufbghVM] [-k POS] [-t SEP] [-o FILE]`, `uniq [-c] [-d] [-u] [-i]` | Sort, collapse adjacent identical lines |
| `cut -b\|-c\|-f LIST [-d D]`, `tr [-cds] SET1 [SET2]` | Cut out fields, translate characters |
| `sed [-n] [-E] [-i[SUF]] [-e SCRIPT] [-f FILE]` | Stream editing (s, d, p, a, i, c, y, N, D, h, G, b, t and more, including GNU's `\+`, `\?`, `\\|` and `\U`) |
| `awk [-F FS] [-v VAR=VAL] [--csv] [-f FILE \| 'PROG'] [FILE…]` | The pattern-action language (The One True Awk, with UTF-8 and CSV; the folder `/usr/bin/awk`) |
| `basic [FILE.bas]` | A BASIC in the style of N88-BASIC ([how to use it](basic.md)) |
| `xargs [-0] [-n N] [-L N] [-I R] [-r] [-t] CMD…` | Run a command with input as arguments (one at a time through system()) |
| `tee [-a] FILE…`, `xxd [-p] [-i] [-r] [-g N] [-c N] [-l N] [-s N]` | Save while passing through, view in hex (and convert back) |
| `printf FORMAT [ARG…]`, `seq [-w] [-s SEP] [-f FMT] [A [B]] C`, `sleep N[smhd]…` | Formatted output, number sequences, waiting |
| `basename`, `dirname`, `realpath [-e\|-m]` | Parts of paths |

### Network and security

| Command | Meaning |
|---|---|
| `curl [options] URL` | HTTP, HTTPS and more |
| `host NAME` | DNS lookup (IPv4 and IPv6 addresses) |
| `ip [-br] [-s] [-4\|-6] addr\|link\|route [dev NAME]` | Interfaces, addresses, routes (same format as Linux's iproute2; view only) |
| `ping [-c N] [-i SECS] [-W SECS] [-w SECS] [-s N] [-t TTL] [-q] [-4\|-6] HOST` | Reachability and round-trip time (same format as Linux's iputils) |
| `tcpdump [-n] [-i IFACE] [-c N] [-w FILE] [-r FILE] [FILTER]` | Show the packets that pass (the real tcpdump 4.99.7; [8.9](08-network.md)) |
| `nc [-4\|-6] [-l] [-u] [-z] [-v] [-N] [-q SECS] [-w SECS] [HOST] PORT` | Connect or listen over TCP and UDP (same syntax as Debian's netcat-openbsd) |
| `ss [-4\|-6] [-t] [-u] [-l] [-a] [-n]` | TCP and UDP connections and listeners (same format as iproute2's ss) |
| `passwd [-d] [NAME]` | The password for logging in over Wi-Fi |

### Monitoring

| Command | Meaning |
|---|---|
| `top [-b] [-n COUNT] [-d SECS]` | Cores, memory, services |
| `free [-h] [-m] [-b]` | Memory (same format as procps's free; Swap is always 0) |
| `uname [-asnrmo]`, `hostname` | The OS and machine names (Monocs; `/etc/hostname`, or monocs if absent; the version, such as 0.1.4; aarch64). The OS and version are also in `/etc/os-release`. The machine name is the mDNS name `NAME.local` (8.2) |
| `watch [-n SECS] [-d] [-t] CMD…` | Run repeatedly and redisplay (end with Ctrl-C) |

### Hardware

| Command | Meaning |
|---|---|
| `gpio readall`, `gpio [-g\|-1] read\|write\|toggle\|mode PIN …` | GPIO (same syntax as WiringPi's gpio) |
| `pinctrl get\|set\|lev\|funcs\|poll …` | GPIO (same syntax as pinctrl on Raspberry Pi OS) |
| `i2cdetect`, `i2cget`, `i2cset` | I2C (same syntax as i2c-tools) |
| `spi [-c CS] [-s HZ] [-m MODE] [-r N] BYTE…` | SPI |
| `softuart [-b BAUD] [-x TEXT] TX RX` | Software UART |
| `pwm [PIN FREQ DUTY%\|PIN servo US\|PIN off]` | PWM |

## 13.3 What is in /root/apps (on the developer's board)

The release image has `fd` and `nano` here (and `mi` in `/usr/bin`); the others were put there by hand.

| Name | Contents |
|---|---|
| `mi` | A terminal editor (Ctrl-S saves, Ctrl-Q quits) |
| `fd` | A file manager |
| `nano` | GNU nano 9.3 |
| `lua` | Lua 5.4.9 |
| `sqlite3` | SQLite 3.54.1 |
| `vim` | vim 9.2 |
| `qjs` | QuickJS (JavaScript) |
| `telescope` | Telescope 0.11 (a Gemini and Gopher browser) |

## 13.4 Tools on the Pi 5 (tools/)

| Tool | Meaning |
|---|---|
| `tools/uart/nos.py` | Operating the board ([chapter 10](10-development.md)) |
| `tools/update_bin.sh` | Replace /usr/bin and /usr/sbin |
| `tools/apps/push.sh [-a] DIR` | Send your own application to /root/apps (`-a` sends the whole folder so the contents match the local copy) |
| `tools/apps/mi.sh` | Send the editor mi (`push.sh -a`) |
| `tools/test/verify.sh`, `hwcheck.sh` | The verification sets (QEMU and the board) |
| `tools/mkimg.sh`, `mksd.sh` | Make the SD card image or its contents |
| `tools/pi5/setup-usbnet.sh`, `setup-chrony.sh` | Preparing the Pi 5 |
| `make install-mdv` | Build `mdv` for Linux and put it in `~/.local/bin` (it works just as on Monocs) |
| `make mdv-pack` | Make `build/mdv` and `build/mdv.zip`, a folder from which `mdv` alone can be built on Linux and Windows (MSYS2 MINGW64). It includes `mdv.exe` if mingw-w64 is installed |
