# Monocs

English | [日本語](README.ja.md)

Monocs is a simple bare-metal OS for the Raspberry Pi Zero 2 W, written in C. It boots straight into a shell, where you can write C, compile it on the device and run it right away.

```
$ ssh monocs
/root> nano hello.c        # write it in GNU nano, included in the image
/root> run hello.c         # compile and run it on the spot (cached from the second run)
Hello, Monocs!
/root> gpio readall        # the state of the 40-pin GPIO header
```

The manual and the other documents are in Japanese. This README is the English summary.

## Features

- **Runs from source**: The OS contains a C23 compiler, slimcc-a64, and a linker. It compiles C source in memory and runs it. The bundled commands and services are also kept as C source.
- **Self-hosting**: Monocs can rebuild its own C library (picolibc) and its kernel, including the compiler and linker inside it. The results are byte-for-byte identical to the build on Linux.
- **Speed first**: The shell is ready about 1.5 seconds after the kernel starts, and ssh over Wi-Fi works after about 6 seconds. Small programs compile in around 0.1 seconds.
- **A simple design**: Only one application runs at a time. Ordinary applications run in the same address space and at the same privilege level as the OS, and call OS functions directly instead of going through system calls. One of the four cores is reserved for background services, so an application gets the other cores to itself.
- **Feels like Linux**: A bash-like shell, plus a C library, terminal, sockets, pthreads and OpenMP that you use the same way as on Linux. Lua, SQLite, vim and QuickJS run on it from unmodified source.
- **Built for remote use**: Connect over USB serial and USB Ethernet, UART, the built-in Wi-Fi, SSH (with sftp, scp and sshfs), telnet, and HTTP/HTTPS (curl).
- **Electronics**: Commands and libraries for GPIO, I2C, SPI, a software UART and PWM.
- **Experiment: a sandbox and a C Web**: An experimental way to try C programs written by other people safely. A program started with `sandbox FILE.c` can only do a few things, such as writing to the screen and reading keys; it cannot touch files, the network or the hardware.
  On top of this, there is a small experimental web where each page is a C program instead of HTML. Open one with `cweb URL` and follow links to other pages. A page is checked for changes before it runs. See [docs/cweb.md](docs/cweb.md) (in Japanese).

## Getting started

You need:

- A Raspberry Pi Zero 2 W, a microSD card, and a micro-B USB cable that carries data
- A PC to connect it to. On Linux, both USB serial and USB Ethernet work

To just try it, write `monocs-DATE-sdcard.img.xz` from [Releases](https://github.com/wildflare/monocs/releases) to the SD card with Raspberry Pi Imager or a similar tool.

To build it yourself, you need a Linux machine. It is tested on a Raspberry Pi 5 running 64-bit Raspberry Pi OS.
On an x86 PC, `make CROSS_COMPILE=aarch64-linux-gnu-` is meant to work, but it has not been tried yet.

```sh
git clone --recursive https://github.com/wildflare/monocs
cd monocs
sudo apt install build-essential gdb qemu-system-arm qemu-user picocom mtools
make             # build the kernel build/kslim/kernel8.img with slimcc-a64
make qemu        # try it in QEMU (raspi3b) first
make sdimage     # build the SD card image build/sdcard.img
```

Write `build/sdcard.img` or the released image to the SD card, then connect the inner micro-B port labelled "USB" on the Zero 2 W to your PC. The board is powered through the same port.
The PC sees a USB serial port and a USB Ethernet interface. Monocs is 192.168.7.2, so give the PC side 192.168.7.1.

The released image also includes GNU nano (as source in `/root/apps/nano`, GPLv3) for writing source on Monocs.
Open a file with `nano FILE.c`. Save with Ctrl-O, quit with Ctrl-X. The first run compiles nano itself (about 20 seconds); after that it starts from the cache.

The easiest way in is telnet. Over USB, no password or key is needed; you get the shell directly.

```sh
telnet 192.168.7.2
```

ssh over USB also needs no password. The host key is created on the first boot, so it changes every time you rewrite the card.

```sh
ssh -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null root@192.168.7.2
```

For the USB serial port, use `picocom /dev/serial/by-id/usb-Monocs_Monocs_console-if00`. Press Ctrl-A, Ctrl-X to quit.
For details, see [chapter 2](docs/manual/02-setup.md) and [chapter 3](docs/manual/03-connect.md) of the manual (in Japanese).

## Documents (in Japanese)

| Document | Contents |
|---|---|
| [docs/manual/](docs/manual/README.md) | The reference manual: how to use Monocs and how it works. Start here |
| [docs/programming-guide.md](docs/programming-guide.md) | A guide to writing programs for Monocs |
| [docs/resume.md](docs/resume.md) | Notes for resuming development |
| [CLAUDE.md](CLAUDE.md) | The development history, measurements and bug records |

## License

Monocs itself is under the [MIT License](LICENSE). Copyright (c) 2026 asamizu.
Parts that come from other projects (slimcc, picolibc, FatFs, lwIP, BearSSL, The One True Awk and the Wi-Fi firmware) keep their own licenses. See [THIRD_PARTY.md](THIRD_PARTY.md) for the list.

The compiler slimcc-a64 is a rework for AArch64 of [slimcc](https://github.com/fuhsnn/slimcc), which is under the MIT License.

## Author

asamizu ([wildflare](https://github.com/wildflare) on GitHub), developed together with Claude by Anthropic.
