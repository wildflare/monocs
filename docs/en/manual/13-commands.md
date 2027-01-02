# 13. Command list

[日本語](../../manual/13-commands.md) | English

Commands that share a name with a Linux command work almost the same way. `help NAME` explains the commands of the shell and the kernel.

## Files and text

| Command | Meaning |
|---|---|
| `ls` `cat` `cp` `mv` `rm` `mkdir` `rmdir` `touch` | Work with files |
| `less` `head` `tail` `wc` | Read, count |
| `mdv FILE.md` | Read Markdown (with pictures and charts; drag to copy, double-click a code block to copy all of it; `h` shows help) |
| `grep` `find` `sed` `awk` `sort` `uniq` `cut` `tr` `xargs` `tee` | Search, edit, sort |
| `diff` `cmp` `xxd` `sha256sum` | Compare, hex, hash |
| `tar x\|t` `gunzip` `zcat` `xz` `unxz` `xzcat` `zstd` `unzstd` `zstdcat` | Extract (`xz` and `zstd` also compress) |
| `df` `du` | Free and used space |
| `fatattr` `fsck.fat` | FAT attributes, checking |
| `echo` `printf` `seq` `sleep` `basename` `dirname` `realpath` `clear` | Small tools |

## Programs

| Command | Meaning |
|---|---|
| `run [-w\|-n\|-g\|-d] FILE.c\|DIR [ARGS]` | Run on the spot |
| `cc -o PROG FILE.c…` | Make an executable (`ld` is only for building the kernel) |
| `cc --report FILE.c` | Show which OS features a program uses, without running it |
| `cfix [-n] FILE.c` | Repair mistakes with an obvious fix (a missing `;`, a misspelled name, a missing `#include`, …) |
| `optcheck FILE.c\|DIR [ARGS]` | Run with and without optimization and compare the results |
| `make [TARGET]` | Build with a Makefile |
| `cache [clear [NAME]]` | The compile cache |
| `svc [start FILE\|stop NAME]` | Services |
| `time` `timeout SECONDS` `watch` | Measure, limit, repeat |
| `perf CMD`, `perf record CMD`, `perf wait CMD` | Measure performance (`perf -s` and `perf record -s` include the service core) |
| `basic [FILE.bas]` | [BASIC](basic.md) |

## The machine

| Command | Meaning |
|---|---|
| `poweroff` `reboot` `sync` | Stop, reboot, write everything out |
| `dmesg` `top` `free` `mem` `uptime` | State |
| `clock` | Clock speed and temperature |
| `date [-s DATE] [-z +0900] [+FORMAT]` | Date and time |
| `uname` `hostname` | Version, name |
| `watchdog [on\|off]` `tryboot` `recv` | Automatic reboot, trial boot, receiving files (for nos.py) |

## Network

| Command | Meaning |
|---|---|
| `wifi [status\|scan\|connect\|disconnect\|pm]` | Wi-Fi |
| `ip` `ss` `usb` | Addresses, connections, USB |
| `ping` `host` `curl` `nc` `tcpdump` | Communication |
| `jq` | Pick values out of JSON, reshape it |
| `passwd [-d]` | Password |

## Hardware

| Command | Meaning |
|---|---|
| `gpio` `pinctrl` | GPIO |
| `i2cdetect` `i2cget` `i2cset` | I2C |
| `spi` `softuart` `pwm` | SPI, UART, PWM |

## Shell

`cd` `pwd` `help` `which` `history` `export` `unset` `env` `test` `[` `source` `eval` `sh` `set` `shift` `local` `return` `break` `continue` `true` `false` `write` (what you type goes to a file) `exit`

## Applications (in /root/apps and so on)

`mi` (editor; Ctrl-S saves, Ctrl-Q quits), `nano`, `fd` (file manager), `micropython` ([how to use it](../micropython.md))
