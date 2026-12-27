# Monocs

English | [日本語](README.ja.md)

[![release](https://img.shields.io/github/v/release/wildflare/monocs)](https://github.com/wildflare/monocs/releases/latest)

Monocs is a simple bare-metal OS for the Raspberry Pi Zero 2 W, written in C. About 4.3 seconds after power-on, you get a shell where you can write C, compile it on the device and run it right away. A small program compiles in 0.1 seconds.

```
/root> nano hello.c        # write it
/root> run hello.c         # compile and run it on the spot (cached from the second run)
Hello, Monocs!
```

**What you can do**

1. **[Your programs run almost on bare metal](#your-programs-run-almost-on-bare-metal)**: the CPU and the hardware are theirs to use directly.
2. **[Sensors and servos over GPIO](#sensors-and-servos-over-gpio)**: connect parts and drive them with a few lines of C.
3. **[Plenty to do in the terminal](#plenty-to-do-in-the-terminal)**: write, debug, read, draw and play games.

**From here** — to try it, see [Getting started](#getting-started); for what is inside, [How it works](#how-it-works) and [Safety and security](#safety-and-security); to build it from source, [Building](#building); for the full story, [Documents](#documents).

The manual, the tutorial and the guides are available in English (see [Documents](#documents)); the other documents are in Japanese.

## Your programs run almost on bare metal

An OS is there when you need it, and out of the way when you don't. The CPU executes your program's machine code directly, with the same privilege as the OS, and addresses are the physical ones. You still get `printf`, files and the network.

```c
#include <stdio.h>

int main(void)
{
    volatile unsigned *timer = (unsigned *)0x3F003004;   // a hardware register: microseconds
    unsigned start = *timer;
    printf("Hello from bare metal!\n");
    printf("printf took %u us\n", *timer - start);
}
```

```
/root> run timer.c
Hello from bare metal!
printf took 11 us
```

| | An application on Linux | An application on Monocs |
|---|---|---|
| CPU privilege | User mode | The same as the OS (EL1) |
| Calling the OS | A system call | An ordinary function call |
| Memory | Virtual addresses for each process | Physical addresses |
| Hardware | Through drivers | Registers can be read and written directly, or use the libraries (GPIO, I2C, …) |
| Other programs | Share the CPU | None. Your threads get whole cores |

It shows in the timing. A program that wakes up every millisecond, while a large file arrives over Wi-Fi, on the same board (30 seconds, [how it was measured](docs/en/timing.md)):

| | Latest wake-up |
|---|---|
| **Monocs**, threads | 0.31 µs |
| **Monocs**, main | 0.73 µs |
| Linux, tuned (real-time priority, isolated cores) | 78 µs |
| Linux, as installed | 5,234 µs |

Under constant USB traffic, main was at most 1.7 µs late, because the service core handles USB.

The core rests while it waits: Monocs lets it sleep about 98% of the time and watches the clock only for the last 10 µs or so. Linux watching the clock all the time, tuned, was up to 86 µs late.

Unlike real bare metal, a mistake rarely means a reset: when a program crashes, Monocs shows the source line and usually takes you back to the shell.

```
/usr/share/samples/tutorial> run crash.c
total = 550

*** program stopped by exception: NULL pointer (address 0x10)
  at main+0x13c (/usr/share/samples/tutorial/crash.c:27)
     27 |     printf("cheese costs %d\n", found->price);   // found is NULL if not found
```

The price is that nothing isolates a program from the OS, so run only programs you trust ([safety and security](#safety-and-security)).

## Sensors and servos over GPIO

Connect parts to the 40-pin header and drive them from C. This is all it takes to blink an LED on GPIO17:

```c
#include <monocs_gpio.h>
#include <unistd.h>

int main(void)
{
    gpio_line *led = gpio_open("GPIO17", GPIO_OUTPUT);
    for (int i = 0; i < 10; i++) {
        gpio_set(led, i % 2 == 0);     // on, off, ...
        usleep(500000);
    }
    gpio_close(led);
}
```

```
/root> run -lgpio led.c
```

| What you connect | Library | Shell commands |
|---|---|---|
| LEDs, buttons and so on (GPIO) | `-lgpio` | `gpio`, `pinctrl` |
| Sensors and so on (I2C) | `-li2c` | `i2cdetect`, `i2cget`, `i2cset` |
| Displays, memory chips and so on (SPI) | `-lspi` | `spi` |
| Servos, dimming (PWM) | `-lpwm` | `pwm` |
| Serial devices (a software UART) | `-lsoftuart` | `softuart` |

- **Try it from the shell first**: `gpio readall` shows the state of all 40 pins as a table, and `pwm 18 servo 1500` turns a servo to its center.
- **On time**: a program wakes up only about 1 µs late, even while the network is busy ([measured above](#your-programs-run-almost-on-bare-metal)).
- **Leave it running**: turn a program into a service and it starts at power-on, for example as a device that shows its readings in a web browser.

The [tutorial](docs/en/tutorial/README.md) takes you through it step by step, starting with the wiring (an LED, a button, a servo and a temperature sensor). Signals are 3.3 V. The pinout and the functions are in [chapter 9](docs/en/manual/09-hardware.md) of the manual.

## Plenty to do in the terminal

Just connect from your PC, over USB or Wi-Fi, with the terminal you already use (ssh or telnet). A terminal normally shows only text; Monocs shows graphics in it too. Everything below is already on the SD card.

| To | Use |
|---|---|
| **Write** | The editor `nano FILE.c` (save with Ctrl-O, quit with Ctrl-X) |
| **Run as you write** | `run -w FILE.c` compiles and runs it again every time you save |
| **Find mistakes** | A crash shows the source line. `run -g` shows the variables too, and `run -d` is a debugger |
| **Read documents** | `mdv FILE.md` shows Markdown with tables, pictures and charts. This documentation is included (`mdv /usr/share/doc/monocs/en/manual/README.md`) |
| **Use Linux tools** | A bash-like shell with `grep`, `sed`, `awk`, `curl`, `jq`, `tar`, `tcpdump` and more |
| **Run C written for Linux** | C23 with POSIX, sockets, epoll, pthreads, OpenMP and ncurses. Lua, SQLite, vim and QuickJS have run from unmodified source too (these four are not included; add them yourself) |
| **Run Python** | MicroPython, included in the published image: `micropython hello.py`. Pins, I2C, SPI and PWM work too ([how to use it](docs/en/micropython.md)) |
| **Compute on the GPU** | Mark a loop with `#pragma omp target`, and Monocs chooses whether to run it on the GPU or the CPU ([the GPU guide](docs/en/qpu.md)) |
| **Use a web browser** | [postty](#from-a-web-browser), instead of a terminal program. It uploads and downloads files too |

| | |
|---|---|
| ![The Mandelbrot set](docs/images/mandel.png) | ![mdv](docs/images/mdv.png) |
| **Graphics** — `run -fopenmp /usr/share/samples/mandel.c`. Computed on the GPU, 0.04 s for this screen. Move around with the arrows, + and - | **Read** — `mdv FILE.md`. `mdv` also runs on Linux and Windows |

Graphics (pictures, charts, game screens and so on) appear as they are in a terminal that supports Sixel, such as Windows Terminal 1.22 or later. In other terminals they are drawn with characters.

### Games too

Your terminal is a game console as well. This is the picture that Breakout, running on a Zero 2 W, sends to a terminal over ssh.

![Breakout, written in C with raylib](docs/images/block.gif)

```
/root> cd /usr/share/samples
/usr/share/samples> run -lraylib raylib/block.c     # mouse or arrow keys, M for music
```

- **Smooth**: 60 frames per second. Only the parts that changed are sent, so it is playable over ssh on Wi-Fi.
- **3D as well**: [raylib](https://www.raylib.com/), the C graphics library, works as it is (except its sound functions and shaders; [how to use it](docs/en/programming-guide.md#85-graphics-and-3d-raylib)).
- **Sound**: simple, one note at a time, but enough for effects and background music (in postty and in terminals that know the command for it, DECPS, such as Windows Terminal).
- **Controls that suit a game**: play with the mouse, and hold several keys or let go of one, and the game knows (in terminals that support it).

![A turning cube](docs/images/cube.gif)

This is `run -lraylib raylib/cube.c`, drawn by three CPU cores without the GPU.

**It runs Quake.** Type the command, and a 3D game starts in the terminal you are typing in. A Zero 2 W computes this picture without the GPU, at about 70 frames per second, and sends it over ssh (the video below shows 15 of them).

![Quake (LibreQuake), started from the shell in an ssh terminal](docs/images/quake.webp)

The game shown is [LibreQuake](https://github.com/lavenderdotpet/LibreQuake), freely distributable game data ([how to install and play it](docs/en/quake.md)).

**It runs DOOM too.** A Zero 2 W draws this at about 34 frames per second and sends it to a terminal over ssh. Play with the mouse and keys, and with sound in terminals that support it.

![DOOM (Freedoom)](docs/images/doom.png)

Both are compiled on Monocs itself. The game shown is [Freedoom](https://freedoom.github.io/), freely distributable game data. Neither game is in the published image; [one command collects it for you to install](docs/en/doom.md).

You can write games in BASIC too. `basic`, in the style of N88-BASIC, is included ([how to use](docs/en/manual/basic.md)), and `basic basic/block.bas` is the same Breakout written in BASIC.

The samples ship as source. Change one, `run` it again, and it changes.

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
| Web browser | `http://192.168.7.2:22888/`, after starting postty (below) |

Wi-Fi works too (put the settings in `/etc/wpa_supplicant.conf`, set a password with `passwd`, then `ssh monocs@ADDRESS`). With mDNS, `monocs.local` works in place of the address. Copy files with `sftp`, `scp` or `sshfs`.

Sample programs are in `/usr/share/samples`. For details, see [chapter 2](docs/en/manual/02-setup.md) and [chapter 3](docs/en/manual/03-connect.md) of the manual.

### From a web browser

The web terminal [postty](https://github.com/wildflare/postty) is included. It gives you the same shell, with graphics and sound, and a panel for uploading and downloading files. In the Monocs shell:

```sh
passwd                     # the user name and password for the browser
svc start /root/postty     # start it
```

Open `http://192.168.7.2:22888/` (over Wi-Fi, use the address of the board). `,files` opens the file panel. To start it at every power-on, remove the `# ` from the last line of `/etc/services.txt`, `# /root/postty`.

It is plain HTTP, so use it only inside your own network. The browser loads parts of the page from the internet, so the PC that runs the browser needs a connection.

## How it works

### Design

| | |
|---|---|
| **Simple** | One application at a time. Applications call OS functions directly. One core is kept for services |
| **Runs from source** | A C compiler (slimcc-a64) and linker live inside the OS; programs are compiled in memory and run. The included commands and services are installed as source too |
| **Rebuilds itself** | Monocs can rebuild its own kernel and C library |
| **Starts quickly** | A shell about 4.3 s after power-on (about 2.8 s of firmware boot + 1.5 s of Monocs) |

### Memory map

There is no virtual memory. The OS and applications share one address space. The MMU keeps every address equal to the physical address (an identity map) and is used only for caching and protection (read-only code and constants, non-executable data, stack guard pages). There are no per-process address spaces and no swap.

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
| 0 | The shell and the application's main. The OS timer interrupt also goes here, and so do the UART, USB and Wi-Fi interrupts while no application is running |
| 1, 2 | Application work (pthreads, OpenMP, `monocs_core_start`) and parallel compiling. Threads take turns only when there are more threads than cores |
| 3 | Background services (ssh, HTTP, telnet, Wi-Fi, time sync). Applications can use it when no service runs. While an application runs, it also takes the UART and USB interrupts and receives from Wi-Fi |

**The core that receives data changes when an application starts and ends.** While one is running, core 3 does it, so that main is not interrupted. The rest of the time core 0 does it, since it is free: core 3 also decrypts ssh, and sharing the work between two cores makes incoming files faster.

**A core with nothing to do sleeps**, whether it is waiting for a key or, in `nanosleep`, for the next piece of work. Even a program that works every 1 ms sleeps for about 98% of the waiting time, and still wakes just as precisely.

### Threads

pthreads and OpenMP work as on Linux. main runs on core 0 and never takes turns with other threads.

| Threads | How they run |
|---|---|
| Up to the number of free cores (usually 2) | Each thread gets a whole core, with no switching and no interruptions |
| More than that | They take turns every 10 ms on the application's cores (usually cores 1 and 2) |

See [chapter 12](docs/en/manual/12-internals.md) of the manual for details.

## Safety and security

Monocs **protects the OS from mistakes in your own programs. It does not protect it from malicious ones.** For speed and simplicity, applications and the OS run with the same privilege in the same memory.

### Memory protection

**Monocs uses the memory protection of the Arm CPU (the MMU).** Code and constants, of both the OS and the program, are read-only, and machine code cannot run from data memory. Address 0 and the area below the stack of each core are invalid pages. Breaking these rules raises an exception in the CPU, and the OS stops only that program. The CPU does the checking, so programs do not get slower.

| Mistake | What happens |
|---|---|
| Reading or writing through a NULL pointer | The program is stopped, the source line is shown, and you are back in the shell |
| Overwriting the code of the OS, or the program's own code, string literals or `const` data | The same (read-only) |
| Jumping to data through a broken function pointer | The same (heap, stack and variables are not executable) |
| Stack overflow | The same (invalid pages below the stack) |
| Running past the end or the start of the global variables, or using a wild pointer | The same if it lands on an invalid page: there is one on each side of the program's variables, and most unused memory is invalid |
| Forgetting `free` or `fclose` | The OS cleans everything up when the program ends |
| A service hangs or crashes | Only that service is stopped |
| The whole OS freezes | The watchdog reboots it and leaves the last log in `/var/log/dmesg.crash` |

What is not covered: a write to a wrong address that lands on memory in use, such as the data of the OS, is not stopped and can corrupt it. Overrunning one variable into the next, or one `malloc` block into another, is not detected either. There is no address randomization (ASLR) and there are no per-user permissions. The separation of privilege that would isolate applications from the OS (EL0) is left out on purpose, so that the OS can be called as plain functions and the hardware touched directly.

### Network

| Way in | Protection |
|---|---|
| USB | The connected PC is trusted: ssh, telnet and HTTP ask for no password (only postty does) |
| Wi-Fi | A password or a key is needed. **Until you run `passwd` or add a key, nobody can get in.** After five wrong tries in a row, further tries are refused for a while |
| From outside the LAN | Connections arriving over IPv6 are not accepted. For IPv4, your router is the barrier |

- **Encryption**: ssh, sftp and scp are encrypted. telnet, HTTP and postty are **not**. Over Wi-Fi, prefer ssh.
- **https**: `curl` checks the certificate of the server.
- **Passwords**: the password for getting into Monocs is stored as a hash (MD5), not as it is. The Wi-Fi password is in `/etc/wpa_supplicant.conf` as plain text. The SD card is not encrypted, so look after it.
- Ports opened by your own programs have no password.
- The ssh server is our own and has not been audited by experts.

**Recommended use**: inside your home or lab network, running only programs you trust. Do not open a port on your router to put it directly on the internet.

## Building

You need a Linux machine (tested on a Raspberry Pi 5 with 64-bit Raspberry Pi OS).

```sh
git clone --recursive https://github.com/wildflare/monocs
cd monocs
sudo apt install build-essential gdb qemu-system-arm qemu-user picocom \
    mtools dosfstools fdisk meson ninja-build autoconf automake libtool bison flex
```

| Command | What it does |
|---|---|
| `make` | Build the kernel `build/kslim/kernel8.img` |
| `make qemu` | Try it in QEMU (raspi3b) |
| `make sdimage` | Build the SD card image `build/sdcard.img` (copies the Raspberry Pi firmware from `/boot/firmware`) |
| `make install-mdv` | Build `mdv` for Linux and put it in `~/.local/bin` |
| `make mdv-pack` | Make a folder and a zip in `build/` from which `mdv` alone can be built on Linux and Windows (MSYS2) |

On an x86 PC, `make CROSS_COMPILE=aarch64-linux-gnu-` is meant to work, but it has not been tried yet.

`make sdimage-release` builds the same image as the published one, with mi, fd, postty, nano and MicroPython. The first three are separate repositories: clone them and put `MI_SRC=PATH-TO-miniedit FD_SRC=PATH-TO-filedeck POSTTY_SRC=PATH-TO-postty` before the command.

## Documents

| Document | Contents |
|---|---|
| [docs/en/manual/](docs/en/manual/README.md) | The reference manual in English. Start here |
| [docs/manual/](docs/manual/README.md) | The reference manual (Japanese original) |
| [docs/en/tutorial/](docs/en/tutorial/README.md) | A hands-on tutorial in English, from your first C program to LEDs, sensors, cores, the GPU and a device that starts at power-on |
| [docs/en/programming-guide.md](docs/en/programming-guide.md) | A guide to writing programs: available functions, quirks and pitfalls |
| [docs/en/micropython.md](docs/en/micropython.md) | Running MicroPython |
| [docs/en/doom.md](docs/en/doom.md) | Playing DOOM in an ssh terminal |
| [docs/en/quake.md](docs/en/quake.md) | Playing Quake in an ssh terminal |
| [docs/en/qpu.md](docs/en/qpu.md) | The GPU guide |
| [docs/en/timing.md](docs/en/timing.md) | Wake-up timing compared with Linux |
| [docs/resume.md](docs/resume.md) | Notes for resuming development (Japanese) |
| [CLAUDE.md](CLAUDE.md) | Development history, measurements and bug records (Japanese) |

## License

Monocs itself is under the [MIT License](LICENSE) (Copyright (c) 2026 asamizu). Parts from other projects (slimcc, picolibc, FatFs, lwIP, BearSSL and others) keep their own licenses; see [THIRD_PARTY.md](THIRD_PARTY.md).

Author: asamizu ([wildflare](https://github.com/wildflare) on GitHub), developed together with Claude by Anthropic.
