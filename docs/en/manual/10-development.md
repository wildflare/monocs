# 10. Developing the OS

[日本語](../../manual/10-development.md) | English

How to change Monocs itself. You work on a Linux machine (tested on a Raspberry Pi 5).

## Building

```sh
git clone --recursive https://github.com/wildflare/monocs
cd monocs
sudo apt install build-essential gdb qemu-system-arm qemu-user picocom \
    mtools dosfstools fdisk meson ninja-build autoconf automake libtool bison flex
```

| Command | What it does |
|---|---|
| `make` | The kernel, `build/kslim/kernel8.img` |
| `make qemu` | Run it in QEMU (quit with Ctrl-A, X) |
| `make sdimage` | The SD card image, `build/sdcard.img` |

## Controlling the board (nos.py)

```sh
export NOS_HOST=monocs.local       # over ssh. Without it, USB serial
alias nos='python3 tools/uart/nos.py'

nos cmd 'ls /'                     # a command
nos push FILE /path                # a file
nos pushdir DIR /path              # a folder
nos run hello.c                    # send and run
nos kernel                         # replace the kernel and reboot
nos log                            # dmesg
```

If an application is running on the board, it waits or stops. `--stop-app` stops the application and goes on (unsaved edits in an editor are lost).

## Replacing the kernel

`make && nos kernel`. Over ssh, the new kernel is tried just once; if it cannot be reached, the previous kernel is back in about 2 minutes.
Only a kernel that stops at the very start of the boot cannot be undone. In that case put the SD card in a PC and restore `boot/kernel8.img`.

## Replacing other parts

| Part | How |
|---|---|
| Commands and services | `sh tools/update_bin.sh` |
| Libraries | `sh tools/tls/mklib.sh && nos pushdir build/lib /usr/lib` |
| Your applications | `sh tools/apps/push.sh DIR` |

If something uses a new OS function, install the kernel and the headers (`/usr/include/monocs.h` and so on) first.

## Tests

| Command | What it covers |
|---|---|
| `sh tools/test/verify.sh quick` | The main set (QEMU, a few minutes) |
| `make cc-test` | The compiler |
| `sh tools/test/hwcheck.sh` | The board |

The others are in `tools/test/README.md`.

## Building Monocs on Monocs

```sh
make sdimage-self && nos pushdir build/selfsrc /usr/src/kernel      # on Linux
```

```sh
cd /usr/src/kernel                                                  # on Monocs
cc -o buildlibc buildlibc.c && ./buildlibc                          # the C library
cc -o build-kernel build.c && ./build-kernel                        # the kernel
```

The result is identical, byte for byte, to what Linux builds.
