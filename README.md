# Monocs

English | [日本語](README.ja.md)

[![release](https://img.shields.io/github/v/release/wildflare/monocs)](https://github.com/wildflare/monocs/releases/latest)

Monocs is a simple bare-metal OS for the Raspberry Pi Zero 2 W, written in C. About 4.3 seconds after power-on, you get a shell where you can write C, compile it on the device and run it right away.

```
/root> nano hello.c        # write it
/root> run hello.c         # compile and run it on the spot (cached from the second run)
Hello, Monocs!
```

The reference manual, the tutorial, the programming guide and the GPU guide are available in English ([docs/en/manual](docs/en/manual/README.md), [docs/en/tutorial](docs/en/tutorial/README.md), [docs/en/programming-guide.md](docs/en/programming-guide.md), [docs/en/qpu.md](docs/en/qpu.md)); the other documents are in Japanese.

## Features

| Feature | What it means |
|---|---|
| **Runs from source** | A C compiler (slimcc-a64) and linker live inside the OS; programs are compiled in memory and run |
| **Self-hosting** | Rebuilds its own kernel and C library |
| **Fast** | A shell about 4.3 s after power-on (about 2.8 s of firmware boot + 1.5 s of Monocs). Small programs compile in 0.1 s |
| **Simple** | One application at a time. No virtual memory (addresses are physical). Applications call OS functions directly. One core is kept for services |
| **Feels like Linux** | A bash-like shell, POSIX, sockets (AF_UNIX too), epoll, pthreads, OpenMP and iconv, C23 with `_Complex` and `_Thread_local`. Lua, SQLite, vim, nano, QuickJS, curl, xz and zstd run from unmodified source |
| **Built for remote use** | USB (serial and Ethernet), Wi-Fi, SSH (sftp, scp, sshfs, Ed25519 keys), telnet, HTTP/HTTPS, mDNS (reach it as `NAME.local`) |
| **Electronics** | GPIO, I2C, SPI, PWM and a software UART |
| **GPU** | Run code on the 12 QPUs of the VideoCore IV GPU, or mark a loop with `#pragma omp target` and let Monocs choose GPU or CPU ([docs/en/qpu.md](docs/en/qpu.md)) |

## Getting started

You need a Raspberry Pi Zero 2 W, a microSD card, a micro-B USB cable that carries data, and a PC (Linux recommended).

1. Write `monocs-VERSION-sdcard.img.xz` from [Releases](https://github.com/wildflare/monocs/releases) to the SD card with Raspberry Pi Imager or a similar tool
2. Connect the inner micro-B port labelled "USB" on the Zero 2 W to your PC (it also powers the board)
3. Give the PC's USB Ethernet interface 192.168.7.1 and connect in one of these ways (no password is needed over USB)

| Connection | Command |
|---|---|
| telnet | `telnet 192.168.7.2` |
| ssh | `ssh -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null root@192.168.7.2` |
| USB serial | `picocom /dev/serial/by-id/usb-Monocs_Monocs_console-if00` (quit with Ctrl-A, Ctrl-X) |

Wi-Fi works too (put the settings in `/etc/wpa_supplicant.conf`, set a password with `passwd`, then `ssh monocs@ADDRESS`).

The editor is GNU nano (`nano FILE.c`, save with Ctrl-O, quit with Ctrl-X). The first run compiles nano itself, which takes about 20 seconds.
For details, see [chapter 2](docs/manual/02-setup.md) and [chapter 3](docs/manual/03-connect.md) of the manual.

## How it works

### Memory map

There is no virtual memory. The OS and applications share one address space. The MMU keeps every address equal to the physical address (an identity map) and is used only for caching and protection (read-only kernel code, stack guard pages). There are no per-process address spaces and no swap.

| Address | Contents |
|---|---|
| `0x00000000` | Page 0 (unmapped, to catch NULL pointers) |
| `0x00060000` | Kernel log (kept across reboots) |
| `0x00080000` | Kernel (code is read-only), 8 MB stack × 4 cores, 1 MB TLS × 4 cores |
| above that | Heap, about 400 MB (kernel from the bottom, applications from the top) |
| `0x1C000000` | GPU memory, 64 MB |
| `0x3F000000` | Peripherals (GPIO, UART, timer, mailbox, …) |
| `0x40000000` | ARM local peripherals (per-core timers and interrupts) |

### Cores

The four Cortex-A53 cores each have a role (asymmetric multiprocessing). Services never interrupt the application's cores.

| Core | Role |
|---|---|
| 0 | The shell and the application's main. Interrupts (timer, UART, USB) also go here |
| 1, 2 | Application work (pthreads, OpenMP, `monocs_core_start`) and parallel compiling. Threads take turns only when there are more threads than cores |
| 3 | Background services (ssh, HTTP, telnet, Wi-Fi, time sync). Applications can use it when no service runs |

### Threads

pthreads and OpenMP work as on Linux. main runs on core 0 and never takes turns with other threads.

| Threads | How they run |
|---|---|
| Up to the number of free cores (usually 2) | Each thread gets a whole core, with no switching and no interruptions |
| More than that | They take turns every 10 ms on the application's cores (usually cores 1 and 2) |

See [chapter 12](docs/manual/12-internals.md) of the manual for details.

## Building

You need a Linux machine (tested on a Raspberry Pi 5 with 64-bit Raspberry Pi OS).

```sh
git clone --recursive https://github.com/wildflare/monocs
cd monocs
sudo apt install build-essential gdb qemu-system-arm qemu-user picocom mtools
```

| Command | What it does |
|---|---|
| `make` | Build the kernel `build/kslim/kernel8.img` |
| `make qemu` | Try it in QEMU (raspi3b) |
| `make sdimage` | Build the SD card image `build/sdcard.img` |

On an x86 PC, `make CROSS_COMPILE=aarch64-linux-gnu-` is meant to work, but it has not been tried yet.

## Documents

| Document | Contents |
|---|---|
| [docs/en/manual/](docs/en/manual/README.md) | The reference manual in English. Start here |
| [docs/manual/](docs/manual/README.md) | The reference manual (Japanese original) |
| [docs/en/tutorial/](docs/en/tutorial/README.md) | A hands-on tutorial in English, from your first C program to LEDs, sensors, cores, the GPU and a device that starts at power-on |
| [docs/en/programming-guide.md](docs/en/programming-guide.md) | A guide to writing programs: available functions, quirks and pitfalls |
| [docs/resume.md](docs/resume.md) | Notes for resuming development (Japanese) |
| [CLAUDE.md](CLAUDE.md) | Development history, measurements and bug records (Japanese) |

## License

Monocs itself is under the [MIT License](LICENSE) (Copyright (c) 2026 asamizu). Parts from other projects (slimcc, picolibc, FatFs, lwIP, BearSSL and others) keep their own licenses; see [THIRD_PARTY.md](THIRD_PARTY.md).

Author: asamizu ([wildflare](https://github.com/wildflare) on GitHub), developed together with Claude by Anthropic.
