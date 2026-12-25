# 2. Getting ready and first boot

[日本語](../../manual/02-setup.md) | English

## 2.1 What you need

| Item | Used for |
|---|---|
| Raspberry Pi Zero 2 W | The board Monocs runs on |
| microSD card | The OS and your files. The image is 64 MB, so any card works; the developer's board uses a 32 GB card with the partition grown to 29 GB |
| A micro-B USB cable that carries data | Connects the Zero 2 W's "USB" port to the PC, for both power and communication |
| PC | You use Monocs from it. A Linux PC can use both USB serial and USB Ethernet |
| 3 jumper wires (optional) | UART: to see the boot messages and to recover when nothing else works |
| 2.4 GHz Wi-Fi (optional) | To use it without a cable and to reach the Internet |

**If you only want to try it**, writing the released image to an SD card is enough (2.2). You do not need a machine to build the OS.

**To build the OS yourself or to develop it**, you need a Linux machine. It is tested on a Raspberry Pi 5 with 64-bit Raspberry Pi OS.
Other 64-bit ARM Linux machines should work the same way.
On an x86 PC, `make CROSS_COMPILE=aarch64-linux-gnu-` is meant to work, but it has not been tried yet.
To operate the built OS over Wi-Fi only (`tools/uart/nos.py` and ssh), any PC with Python and ssh will do.

Install these on the build machine:

```sh
sudo apt install build-essential gdb qemu-system-arm qemu-user picocom \
    mtools dosfstools fdisk meson ninja-build autoconf automake libtool bison flex
```

## 2.2 Getting an image

### Using a released image

Download `monocs-VERSION-sdcard.img.xz` (releases up to 2026-12-11 are named `monocs-DATE-sdcard.img.xz`) from the
[Releases](https://github.com/wildflare/monocs/releases) page on GitHub and write it with method A in 2.3.
Raspberry Pi Imager can write the .xz file as it is. With other tools, decompress it first with `xz -d`.
You can check the download with the `.sha256` file next to it (`sha256sum -c FILE.sha256`).

### Building it yourself

At the top of the repository:

```sh
make             # build the standard kernel build/kslim/kernel8.img with slimcc-a64
make sdimage     # build the SD card image build/sdcard.img (64 MB, FAT32)
make qemu        # boot it in QEMU before trying the real board (quit with Ctrl-A, X)
```

- The first time takes a while, because the C library (picolibc) and the compiler are built too.
- A GCC-built kernel for comparison is built with `make kernel-gcc` (build/kernel8.img). It is not used normally.

## 2.3 Making the SD card

Use one of these two methods.

**Method A: write the image** (the easiest)

Write `build/sdcard.img` or a released image to the SD card with Raspberry Pi Imager ("Use custom"), Rufus, `dd` or a similar tool.
Everything on the card is erased. The image is 64 MB, so the partition is 64 MB even on a large card (to grow it, see [chapter 5](05-files.md), 5.7).

**Method B: copy the files**

```sh
make sdcard                       # collect the contents in build/sdcard/
cp -r build/sdcard/* /media/user/BOOT/    # copy everything to a card formatted as FAT32
sync
```

The root of the SD card holds the firmware (`bootcode.bin`, `start.elf`, `fixup.dat`), `config.txt` and folders.
The kernel is `/boot/kernel8.img` (because of `os_prefix=boot/` in `config.txt`).

### What config.txt contains

| Line | Meaning |
|---|---|
| `arm_64bit=1` | Boot in 64-bit mode |
| `os_prefix=boot/` | Read the kernel and related files from /boot |
| `kernel=kernel8.img` | The kernel's file name |
| `enable_uart=1`, `dtoverlay=disable-bt`, `init_uart_clock=48000000` | Make the UART (GPIO14 and 15) usable |
| `force_turbo=1` | Keep the CPU at 1000 MHz (without it, the CPU drops to 600 MHz 60 s after boot and computation becomes about 40% slower) |
| `uart_2ndstage=1` | Send the firmware's log to the UART too |

## 2.4 Wiring

### The easiest: one USB cable

Connect the Zero 2 W's **inner port labelled "USB"** to a USB port on the PC. **Power comes through this port too**, so
leave the outer "PWR IN" port empty. The PC sees two devices: USB serial and USB Ethernet ([chapter 3](03-connect.md)).

> Avoid powering the board through "PWR IN" while the "USB" port is also connected to a host (the two 5 V supplies would probably be connected together; this has not been checked).

### UART (for peace of mind)

These wires let you see the boot messages and operate the board even after sending a kernel whose USB or Wi-Fi does not work.
The table below is for connecting to the GPIO pins of a Pi 5. On a PC, connect the TX, RX and GND of a 3.3 V USB-serial adapter the same way.

| Zero 2 W | | Pi 5 |
|---|---|---|
| Pin 8 (GPIO14, TXD) | → | Pin 10 (GPIO15, RXD) |
| Pin 10 (GPIO15, RXD) | ← | Pin 8 (GPIO14, TXD) |
| Pin 6 (GND) | — | Pin 6 (GND) |

- Do not connect the 5 V or 3.3 V pins. Both sides use 3.3 V signals, so no level shifter is needed.
- On a Pi 5, add `dtparam=uart0=on` at the end of `/boot/firmware/config.txt` and reboot; the port becomes `/dev/ttyAMA0`.
- The speed is 3 Mbps (`picocom -b 3000000 /dev/ttyAMA0`; only the firmware's log is at 115200 bps).

### Wi-Fi only

Once Wi-Fi is set up ([chapter 3](03-connect.md), 3.4), you need only power (through PWR IN or USB). Development is mostly done this way now.
However, if you send a kernel that stops very early in the boot, the only fix is to put the SD card in a PC and repair it ([chapter 11](11-troubleshooting.md)).

## 2.5 Preparing the PC (the first time)

On a Linux PC, give the USB Ethernet interface the address 192.168.7.1. On a machine that uses NetworkManager, such as Raspberry Pi OS, these scripts do it.
chrony, which serves the time, is optional: if Monocs can reach the Internet over Wi-Fi, it sets its clock by itself.

```sh
sh tools/pi5/setup-usbnet.sh     # give USB Ethernet 192.168.7.1 (NetworkManager connection monocs-usb)
sh tools/pi5/setup-chrony.sh     # serve the time to Monocs (chrony)
```

It is handy to create an SSH key and register it with Monocs ([chapter 3](03-connect.md), 3.7).

## 2.6 Checking the boot

After power-on, the boot proceeds as below. The times are counted from the start of the kernel (the times in `dmesg`, measured on the board on 2026-11-26).
Before that, the firmware takes about 2.8 s to start the kernel (reading `start.elf` and other files from the SD card; measured on 2026-12-05 from the firmware's log on the UART. It takes longer with a large partition and small clusters: [chapter 5](05-files.md), 5.7). From power-on until the shell is usable over USB takes about 4.3 s.

| Time | What happens |
|---|---|
| 0 s | (Before this) the firmware reads the SD card (the green LED blinks irregularly) |
| about 0.2 s | The kernel starts (`Monocs: hello from Raspberry Pi Zero 2 W`) |
| about 0.7 s | USB connects, the 4 cores start, the SD card is read |
| about 0.8–1.5 s | The services (HTTP, telnet, SSH, Wi-Fi, time sync) start |
| about 1.5 s | The shell prompt appears (after the line `Monocs 0.1.4 shell. "help" でコマンドの一覧を表示します`, which means "type help for a list of commands"). Over USB you can use it from here |
| about 4.3 s | Wi-Fi connects |
| about 6.3 s | Wi-Fi gets an address (from here you can ssh over Wi-Fi) |

Right after the kernel is replaced, when the services (SSH's BearSSL and others) have no cached compile results, starting the services takes a few seconds longer.

The green LED (ACT) also shows what is happening.

| LED | Meaning |
|---|---|
| Blinks once a second | Running normally |
| Blinks fast, every 0.2 s | Booted, but could not read the SD card |
| Stays on | Stopped during boot |
| Stays off | The kernel is not running (a problem with the SD card's contents or config.txt) |

You can read the boot messages later with `dmesg`. When the prompt appears, type `help` for a list of commands.
