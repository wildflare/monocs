# 10. Developing from a Pi 5

[日本語](../../manual/10-development.md) | English

These are the steps for changing the OS itself and trying it on the board. Work at the top of the repository on the Pi 5 (`~/dev/c/monocs`).

## 10.1 Building

| Command | What it builds |
|---|---|
| `make` | The standard kernel (built with slimcc-a64), `build/kslim/kernel8.img` |
| `make kernel-gcc` | A GCC-built kernel for comparison, `build/kernel8.img` (its compiler runs about 1.3 times faster; not used normally) |
| `make cc` | The compiler slimcc-a64 (the one that runs on Linux), `cc/slimcc` |
| `make sdimage` | The SD card image, `build/sdcard.img` |
| `make sdimage-self` | An image with the material for self-hosting (also builds `build/selfsrc`) |
| `make qemu` | Boot in QEMU (`make qemu-gcc` for the GCC build) |
| `make clean`, `make distclean` | Delete build products (distclean deletes all of build/) |

## 10.2 nos.py (operating the board)

`tools/uart/nos.py` operates the board from the Pi 5. The syntax is the same over USB, UART and Wi-Fi.

```sh
export NOS_HOST=ADDRESS               # over Wi-Fi (uses ssh). Without it: USB, and failing that, UART

python3 tools/uart/nos.py cmd 'ls /'                   # a command (its exit status is returned too)
python3 tools/uart/nos.py push FILE /path              # send a file
python3 tools/uart/nos.py pushdir DIR /path            # send a folder (sent as one bundle and unpacked on the board)
python3 tools/uart/nos.py run samples/hello.c args     # send and run
python3 tools/uart/nos.py kernel                       # replace the kernel and reboot (10.3 below)
python3 tools/uart/nos.py reboot / poweroff
python3 tools/uart/nos.py log                          # read dmesg (does not type anything)
```

- If the board is in use (an application is running, or a telnet or ssh connection is open), nos.py stops without typing anything. Use `--force` to go ahead.
- Over Wi-Fi, if an application (such as `top`) is running on the console, nos.py waits until it ends. `--stop-app` stops it first
  (do not use it while the editor mi is open: unsaved edits would be lost).
- Every time it connects, it sends the Pi 5's date and time.

## 10.3 Replacing the kernel

```sh
make && python3 tools/uart/nos.py kernel
```

Over Wi-Fi, a **trial boot (tryboot)** is done:

1. The new kernel is put at `/boot/kernel8.trial.img` and the board runs `reboot tryboot` (boot with `tryboot.txt` for the next boot only).
2. When the new kernel answers over ssh and `tryboot confirm` succeeds, it becomes `/boot/kernel8.img` (about 18 s after the reboot).
3. If it cannot be confirmed within 90 s, or it hangs, the watchdog resets the board and **it boots the previous kernel again** (about 2 minutes).
   nos.py reports the failure and shows the new kernel's log (`/var/log/dmesg.1`).

The only kernels that cannot be rolled back are those that stop very early in the boot (the first 0.2 s or so, before the trial boot is checked: the boot assembly, the MMU, setting up memory and so on).
In that case, put the SD card in a PC and restore `boot/kernel8.img`. Take a backup before risky changes.

```sh
python3 tools/uart/nos.py cmd 'cp /boot/kernel8.img /tmp/kernel8.prev'    # /tmp is cleared at boot; use /root to keep it
```

Over USB or UART, the kernel is written directly, without a trial boot.

## 10.4 Replacing other things

| What changed | How to install it |
|---|---|
| Commands in `/usr/bin`, services in `/usr/sbin` | `sh tools/update_bin.sh` (replaces the sources and reboots) |
| Shared libraries | `sh tools/tls/mklib.sh && nos.py pushdir build/lib /usr/lib` |
| Headers (`monocs.h` and others) | `nos.py push os/api/include/monocs.h /usr/include/monocs.h` |
| Your own applications (Linux folders as they are) | `sh tools/apps/push.sh ~/dev/tools/NAME` (to `/root/apps/NAME`; only the files needed to build). With `-a`, the whole folder is sent (documents, tests and so on, except git's own files), so the contents match the local copy |
| The editor mi | `sh tools/apps/mi.sh` (`push.sh -a`; the contents match the local mini-editor) |

**When a service or command uses new OS functions, send the headers first** (with old headers it cannot compile, and the service does not run).

## 10.5 Testing

| Command | What it checks | Time |
|---|---|---|
| `sh tools/test/verify.sh quick` | The verification set in QEMU (compiler tests, linker tests, self-hosting produces identical output) | about 5 minutes |
| `sh tools/test/verify.sh` | All of the above (including rebuilding the C library) | longer |
| `sh tools/test/hwcheck.sh` | Checks on the board (sends the GCC kernel and the standard kernel in turn and tests them) | a few minutes per kernel |
| `make cc-test` | Compiler tests (compares results with GCC) | |
| `sh tools/test/shell.sh` | The shell (compares output with bash) | |
| `sh tools/test/linuxapi.sh` | Linux functions (compares with Linux's output) | |

Other tests are listed in `tools/test/README.md`. After changing the compiler (cc/), run verify.sh as well as `make cc-test` to check that the kernel and self-hosting still match.
After changing the paths for compiling, booting or running, compare the speed on the board before and after (check that `clock` shows 1000 MHz, and alternate several times).

## 10.6 Self-hosting (building Monocs on Monocs)

Monocs can rebuild its own C library and kernel on itself. The results are byte-for-byte identical to the builds made on Linux.

```sh
# on the Pi 5: make the material and send it
make && make sdimage-self
python3 tools/uart/nos.py pushdir build/selfsrc /usr/src/kernel

# on the board
cd /usr/src/kernel
cc -o buildlibc buildlibc.c && ./buildlibc       # the C library (about 1,080 picolibc files). About 60 s on 3 cores
cc -o build-kernel build.c && ./build-kernel     # the kernel. About 13 s -> build/kslim/kernel8.img
```

To boot it, back up `/boot/kernel8.img`, copy the new one over it, then `sync` and `reboot`.

## 10.7 Conventions

- Commit messages are in Japanese and end with a `Co-Authored-By:` line.
- `third_party/` (picolibc, FatFs, lwIP, BearSSL and others) is not modified. Changes are kept as patches, and adding or replacing a component is discussed first.
- The kernel is C23. Register access is wrapped in small `volatile` functions, and addresses get names and sources (the chapter of the datasheet).
- Notes on not breaking the board are in section 6 of `docs/resume.md` (Japanese).
