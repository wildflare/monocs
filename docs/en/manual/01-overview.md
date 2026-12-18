# 1. What Monocs is

[日本語](../../manual/01-overview.md) | English

## 1.1 In one sentence

Monocs is a simple bare-metal OS for the Raspberry Pi Zero 2 W, written in C. When you turn it on, a shell appears right away, and you can
write C, compile it and run it on the spot.

The name comes from Mono + Computing System: only one program runs at a time, and there is one address space and one privilege level.
Documents write "Monocs"; in program names (the API) it is `monocs_*`.

## 1.2 What it values

| Principle | Meaning |
|---|---|
| **Speed first** | Booting, compiling, starting applications and computing should all be fast. New features must not slow these down |
| **A companion OS** | It is meant to be used from a PC or a Raspberry Pi 5 over USB or Wi-Fi (serial, telnet, SSH, HTTP), not on its own. An HDMI screen and a keyboard come last |
| **Like Linux** | The C library, the terminal, the shell and the output of commands follow Linux (GNU and POSIX) as closely as possible, so that programs written for Linux run from source and people who know Linux can use it right away |
| **Self-contained** | With the built-in compiler (slimcc-a64, rebuilt for AArch64 from slimcc) and its own linker (slimld), Monocs can rebuild its C library and itself on the device (self-hosting). The standard kernel is also built with this compiler |
| **Runs from source** | Programs are kept as C source and compiled when you run them. From the second run, the cached compile results are used, so they start quickly |

## 1.3 How it differs from Linux (by design)

These points do not follow Linux, because they are the design of Monocs itself.

- **Only one application runs at a time** (single-tasking). There are no processes, no `fork` or `exec`, and no `&` (running in the background).
  You can still call another program with `system()` and wait for it to finish (it runs nested).
- **The OS and applications run at the same privilege level (EL1) in the same address space.** Applications can touch the hardware and the OS memory directly.
  Common accidents (a NULL dereference, writing to OS code, a stack overflow) are caught as exceptions; only the application is stopped and you are back at the shell.
- **There is no virtual memory.** The MMU is used, but every address equals the physical address (an identity map), and there are no per-process address spaces and no swap.
  The MMU is used to enable caching and to protect pages so that the accidents above are caught. It protects only against bugs, not against malicious programs ([chapter 12](../../manual/12-internals.md), 12.5, Japanese).
- **There are no system calls.** Applications call OS functions (including `printf`, `open` and `read`) directly, as ordinary functions.
  A call costs the same as an ordinary function call ([chapter 12](../../manual/12-internals.md), 12.6, Japanese).
- **Multicore means "the application borrows cores".** Of the four cores, core 3 is for background services, and applications
  can use the three cores 0–2. pthreads give each thread a whole core while free cores remain;
  when there are not enough, the threads take turns on cores 1 and 2 (there is no switching on core 0, where main runs, or on core 3, the services' core).
- **The only file system is FAT32 on the SD card.** There are no permissions or owners, and upper and lower case are not distinguished.
- **There is no real-time clock (RTC)**, so the time is set from the network (NTP).

## 1.4 Hardware

| Item | Details |
|---|---|
| Board | Raspberry Pi Zero 2 W (SoC RP3A0, equivalent to the BCM2837; the same family as the Raspberry Pi 3) |
| CPU | 4 × Cortex-A53, 1000 MHz, AArch64 (ARMv8.0-A) |
| Memory | 512 MB (about 400 MB of heap is available to applications) |
| Storage | microSD card |
| Connections | USB (OTG; connects to a PC as USB serial and USB Ethernet), built-in Wi-Fi (2.4 GHz), UART (GPIO14 and 15), the 40-pin header |

Development is done on a Raspberry Pi 5 (64-bit Raspberry Pi OS). You can also connect from a PC (Windows and others) over SSH.
It has been tested only on a real Zero 2 W and on QEMU's `raspi3b`.

## 1.5 What it can do

| Area | What it can do |
|---|---|
| Shell | bash-like syntax (pipes, redirection, variables, `if`, `for`, `while`, `case`, functions, `$(...)`, `*` expansion), line editing, history and Tab completion |
| Programs | Compile C23 on the spot (`run`), run programs by name, `make` and `cc -o`, shared libraries, pthreads, OpenMP, curses |
| Linux software | Lua, SQLite, vim, nano, QuickJS, curl, xz and zstd run from unmodified source, as do the file manager fd and the editor mi |
| Network | USB Ethernet, built-in Wi-Fi (WPA2, connects automatically at boot), DNS, mDNS (`NAME.local`), NTP, HTTP and HTTPS (`curl`), Linux-compatible sockets |
| Ways in | USB serial, UART, telnet, SSH (with sftp, scp and sshfs), reading and writing files over HTTP |
| Hardware | GPIO, I2C, SPI, a software UART and PWM (libraries and commands) |
| Protection | Restarts automatically when it hangs (a watchdog); a new kernel is booted on trial and falls back to the previous one if it fails (tryboot) |
| Tools | `top`, `perf` (performance counters), `dmesg` (the log is also kept on the SD card), `mem`, `clock` |

## 1.6 What it cannot do (for now)

- `fork` and `exec`, running another program at the same time in a pipe, `&`
- IPv6
- C++ (the compiler handles only C), and some `long double` arithmetic
- `dlopen` of shared libraries
- An HDMI screen, a USB keyboard, Bluetooth, sound

A detailed list is in [chapter 14](../../manual/14-appendix.md) (Japanese).

## 1.7 Compared with Linux (strengths and weaknesses)

This compares Monocs with Raspberry Pi OS (Linux) on the same Zero 2 W. The Monocs numbers were measured on the real board.
On the Linux side, only the wake-up timing precision was measured side by side on the same board (the "Not interrupted" row below and [docs/timing.md](../../timing.md), Japanese). The rest are **estimates that have not been measured**.

### What Monocs is good at

| Task | Monocs | Linux (estimate) |
|---|---|---|
| Booting | About 1.5 s from the start of the kernel to the shell (over USB), about 6 s until you can ssh over Wi-Fi. Before that, the firmware takes about 2.8 s (about 4.3 s from power-on to the shell) | Several tens of seconds is usual on a Zero 2 W |
| Write and run right away | The compiler is inside the OS and links in memory. A small program takes about 0.1 s, about 0.01 s from the second time | gcc on a Zero 2 W should take about 1 s even for hello.c |
| Not interrupted | The application has its cores to itself; there are no other processes and no scheduler. A task that wakes up every 1 ms is late by less than 1 µs at most, even while receiving a file by scp over Wi-Fi (measured on the board) | Measured on the same board: about 5 ms at most as is, and about 78 µs even with a raised priority and an isolated core ([docs/timing.md](../../timing.md)) |
| Close to the hardware | GPIO and other registers are read and written directly, with no system call | Each access goes through the kernel (or directly through `/dev/gpiomem`) |

Because nothing interrupts it, **you can write, as ordinary C loops, things that on Linux need special settings or mechanisms**:

- **Generating signals in software** (bit-banging): for example WS2812 (full-color LED strips), where each bit must be produced within about ±150 ns.
- **Receiving in software**: Monocs's software UART runs its receive loop on a free core and does not lose characters even at 115200 bps (checked on the board).
- **Measuring time precisely**: the echo of an ultrasonic sensor (HC-SR04), infrared remote-control signals, pulse widths.
- **Reacting immediately**: by watching a GPIO pin in a loop you can react within 1 µs (Linux interrupts take tens of µs and are sometimes much later).
- **Measuring speed**: nothing else runs, so the results vary little from run to run.

Linux can do these too, with a real-time kernel (PREEMPT_RT), settings that keep cores free (isolcpus and others), kernel drivers,
or DMA and hardware features (pigpio and others). They need setup and knowledge of how those mechanisms work.

Time-critical work is best **run on cores 1 and 2** (`monocs_core_start`, [chapter 6](../../manual/06-programs.md), 6.6, Japanese).
Core 0 receives the 10 ms timer and the USB, UART and Wi-Fi interrupts, but cores 1 and 2 receive no interrupts while they work,
except when they are being stopped. Memory accesses from other cores can still cause cache misses that shift timing by tens to hundreds of ns.

### What Monocs is not good at

| Task | Monocs | Linux (estimate) |
|---|---|---|
| Heavy computation | Code from slimcc-a64 is 1.0–1.3 times slower than GCC's ([chapter 6](../../manual/06-programs.md), 6.9) | GCC, clang |
| SD card | The CPU moves one word at a time (PIO). About 22 MB/s for large reads | Uses DMA |
| Wi-Fi | TCP on the same LAN: 3.6–5 MB/s receiving, 2.3–3 MB/s sending (2.4 GHz, 65–72 Mbps link; limited by the radio. SDIO at 50 MHz, PIO) | The radio is the same, so probably not much different (not measured) |
| Doing many things at once | One application at a time (services run in the background on core 3) | Many processes |
| Protection | Applications have the same privileges as the OS; it cannot protect against malicious programs | Processes are isolated |
| Available software | Only things that run from C source (programs in C++ or using fork and exec do not run) | Full package collections |

### Summary

**Monocs suits "turn it on, write C and run it right away" and "driving hardware with precise timing";**
Linux suits large computations, reading and writing large amounts of data, and using lots of ready-made software.

## 1.8 Overview diagram

```
   PC / Raspberry Pi 5
     │  USB (serial, Ethernet), Wi-Fi (SSH, telnet, HTTP), UART
     ▼
 ┌─────────────────── Raspberry Pi Zero 2 W ───────────────────┐
 │  core 0           cores 1, 2             core 3              │
 │  shell, app       borrowed by the app    services            │
 │                   (compiling, pthreads)  (httpd, sshd, wifid…)│
 │ ─────────────────────────────────────────────────────────── │
 │  kernel: exceptions, MMU, memory, locks, VFS (FAT32), lwIP   │
 │          built-in compiler slimcc and linker, C library      │
 │  drivers: UART, USB, SD card, Wi-Fi, timer, interrupts       │
 └─────────────────────────────────────────────────────────────┘
     │
   microSD card (/boot, /usr, /root, /etc …)
```

The details of how it works are in [chapter 12](../../manual/12-internals.md) (Japanese).
