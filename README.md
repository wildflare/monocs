# Monocs

English | [日本語](README.ja.md)

[![release](https://img.shields.io/github/v/release/wildflare/monocs)](https://github.com/wildflare/monocs/releases/latest)

Monocs is a simple bare-metal OS for the Raspberry Pi Zero 2 W, written in C. About 4.3 seconds after power-on, you get a shell where you can write C, compile it on the device and run it right away. A small program compiles in 0.1 seconds.

```
/root> nano hello.c        # write it
/root> run hello.c         # compile and run it on the spot (cached from the second run)
Hello, Monocs!
```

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

The numbers show how late the program woke up, in µs (millionths of a second); smaller is better. 1 ms is 1,000 µs, so 5,234 µs late is about five wake-ups.

Under constant USB traffic, main was at most 1.7 µs late, because the service core handles USB.

The core rests while it waits: Monocs lets it sleep about 98% of the time and watches the clock only for the last 10 µs or so. Linux watching the clock all the time, tuned, was up to 86 µs late.

Unlike real bare metal, a mistake rarely means a reset: when a program crashes, Monocs shows the source line and usually takes you back to the shell.

```
/usr/share/samples/tutorial> run crash.c
total = 550

*** program stopped by exception: NULL pointer (address 0x10)
  at main+0x16c (crash.c:27)
     27 |     printf("cheese costs %d\n", found->price);   // found is NULL if not found
```

The price is that nothing isolates a program from the OS, so run only programs you trust ([safety and security](#safety-and-security)).

## Sensors and servos over GPIO

Connect parts to the 40-pin header and drive them from C. This is all it takes to blink an LED:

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

There are libraries for GPIO, I2C, SPI, PWM and serial, and shell commands to try things out. See the [tutorial](docs/en/tutorial/README.md), which starts with the wiring, and [the pinout and the functions](docs/en/manual/09-hardware.md).

## Plenty to do in the terminal

Just connect from your PC, over USB or Wi-Fi, with the terminal you already use (ssh or telnet). [A web browser](#from-a-web-browser) works too.

- **Write and fix**: the editor `nano`. `run -w FILE.c` runs your program again every time you save, and a crash shows the source line.
- **Linux tools and programs**: a bash-like shell with `grep`, `awk`, `curl`, `jq` and more. Much of the C written for Linux runs as it is.
- **More than C**: [MicroPython](docs/en/micropython.md), [BASIC](docs/en/manual/basic.md) in the style of N88-BASIC, and [computing on the GPU](docs/en/qpu.md).
- **Graphics and games**: pictures, charts and [raylib](docs/en/programming-guide.md#85-graphics-and-3d-raylib) 3D appear in the terminal. It even runs [Quake](docs/en/quake.md).

![The Mandelbrot set](docs/images/mandel.png)

The Mandelbrot set, computed on the GPU (`run -fopenmp /usr/share/samples/mandel.c`). Terminals with Sixel, such as Windows Terminal, show it like this; others draw it with characters.

## Getting started

You need a Raspberry Pi Zero 2 W, a microSD card, a micro-B USB cable that carries data, and a PC.

1. Write the image from [Releases](https://github.com/wildflare/monocs/releases) to the SD card with Raspberry Pi Imager or a similar tool
2. Connect the inner micro-B port labelled "USB" on the Zero 2 W to your PC (it also powers the board)
3. Give the PC's USB Ethernet interface 192.168.7.1, and run `telnet 192.168.7.2` (no password needed)

For details, see [setup](docs/en/manual/02-setup.md) and [connecting](docs/en/manual/03-connect.md) (ssh, Wi-Fi, USB serial, copying files). Sample programs are in `/usr/share/samples`.

### From a web browser

The web terminal [postty](https://github.com/wildflare/postty) is included. Start it with these two lines and open `http://192.168.7.2:22888/`.

```sh
passwd                     # the name and password to log in with
svc start /root/postty
```

## How it works

- **Simple**: one application at a time, with no processes and no virtual memory.
- **Runs from source**: a C compiler ([slimcc](https://github.com/fuhsnn/slimcc), reworked for Arm) lives inside the OS, and compiles and runs programs in memory.
- **Cores have roles**: one of the four is kept for services such as the network, so your program is left alone.
- **Rebuilds itself**: Monocs can rebuild its own kernel and C library.

To learn more, see [inside the OS](docs/en/manual/12-internals.md).

## Safety and security

**Monocs protects the OS from mistakes in your own programs, but not from malicious ones.** Run only programs you trust.

- **Mistakes**: the CPU catches NULL pointers, stack overflows, writes to read-only memory and the like, and only that program is stopped. Some are not caught, such as a write that lands on the data of the OS.
- **Ways in**: a PC connected by USB is trusted. Wi-Fi needs a password or a key, and nobody can get in until you set one.
- **Encryption**: ssh is encrypted. telnet, HTTP and postty are not.

Use it inside your own network, and do not put it directly on the internet. For details, see [safety](docs/en/manual/12-internals.md#safety).

## Building

You need a Linux machine (tested on a Raspberry Pi 5 with a 64-bit OS).

```sh
git clone --recursive https://github.com/wildflare/monocs
cd monocs
sudo apt install build-essential gdb qemu-system-arm qemu-user picocom \
    mtools dosfstools fdisk meson ninja-build autoconf automake libtool bison flex
make              # the kernel
make qemu         # try it in QEMU
make sdimage      # the SD card image
```

For details, see [developing the OS](docs/en/manual/10-development.md).

## Documents

- [The manual](docs/en/manual/README.md) (start here), [the tutorial](docs/en/tutorial/README.md), [the programming guide](docs/en/programming-guide.md)
- By use: [MicroPython](docs/en/micropython.md), [BASIC](docs/en/manual/basic.md), [the GPU](docs/en/qpu.md), [Quake](docs/en/quake.md)
- Inside: [timing compared with Linux](docs/en/timing.md), [the slimcc compiler book](docs/en/slimcc-book.md), [development history and records](CLAUDE.md) (in Japanese)

## License

[MIT License](LICENSE) (Copyright (c) 2026 asamizu). Parts from other projects keep their own licenses ([list](THIRD_PARTY.md)).

Author: asamizu ([wildflare](https://github.com/wildflare) on GitHub), developed together with Claude by Anthropic.
