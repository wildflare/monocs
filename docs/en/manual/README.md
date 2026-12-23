# Monocs Reference Manual (English)

[日本語](../../manual/README.md) | English

This manual explains how to use Monocs, a simple bare-metal OS for the Raspberry Pi Zero 2 W written in C, and how it works.
It is written for first-time users, and also as a refresher if you come back after a while.

This English version is a translation of the Japanese manual, which is the original. When the two differ, the Japanese version
is the newer one. Comments in the source code (including the headers in `/usr/include` and `/usr/lib`) are in Japanese. The other documents the manual mentions (CLAUDE.md and so on) are in Japanese, except the [tutorial](../tutorial/README.md) the [programming guide](../programming-guide.md) and the [GPU guide](../qpu.md).

## Contents

| Chapter | Contents | Read it when |
|---|---|---|
| [1. What Monocs is](01-overview.md) | The ideas behind it, what it can and cannot do, how it differs from Linux | You want the big picture |
| [2. Getting ready and first boot](02-setup.md) | What you need, making the SD card, wiring (UART, USB, power), checking the boot | You run it for the first time |
| [3. Connecting](03-connect.md) | USB serial, UART, USB Ethernet, Wi-Fi, telnet, SSH, passwords and keys, transferring files | You want to connect from a PC |
| [4. The shell](04-shell.md) | Line editing, syntax (pipes, variables, if, for, …), environment variables, Ctrl keys | You type commands |
| [5. Files and folders](05-files.md) | What the folders are for, FAT32, delayed writes, how to power off | You work with files or turn it off |
| [6. Writing and running programs](06-programs.md) | run, running by name, make, cc, the cache, libraries, running Linux sources | You write and run C |
| [7. Services](07-services.md) | Background programs (HTTP, telnet, SSH, Wi-Fi, time) and writing your own | You want something running in the background |
| [8. Network](08-network.md) | Addresses, DNS, time sync, curl, the HTTP server, sockets | You go online |
| [9. Hardware (GPIO and more)](09-hardware.md) | Pinout, commands and libraries for GPIO, I2C, SPI, UART and PWM | Electronics |
| [10. Developing from a Pi 5](10-development.md) | nos.py, replacing the kernel (trial boot), updates, tests, self-hosting | You change the OS itself |
| [11. Investigating and troubleshooting](11-troubleshooting.md) | dmesg, top, mem, perf, recovering from hangs and boot failures, the rescue shell | Something does not work |
| [12. Inside the OS](12-internals.md) | Boot order, memory layout, how the cores are used, drivers, VFS, the shell/kernel boundary, the built-in compiler, where the sources are | You want to know how it works or change it |
| [13. Command list](13-commands.md) | Built-in commands and the commands in /usr/bin | You look for a command |
| [14. Appendix](14-appendix.md) | Limits, what is missing, terms, related documents | You check the details |
| [BASIC](basic.md) | How to use `basic`, a BASIC in the style of N88-BASIC | You want to play with BASIC |
| [BASIC reference](basic-reference.md) | Every statement, function and error of BASIC, with examples | You want to look up how to write something |

## Monocs in 30 seconds

```
$ ssh monocs                      # log in from a PC over Wi-Fi (chapter 3)
/root> nano hello.c               # write C in an editor
/root> run hello.c                # compile and run it on the spot
Hello, Monocs!
/root> gpio readall               # see the state of the GPIO pins
/root> poweroff                   # flush the writes and stop
```
