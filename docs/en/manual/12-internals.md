# 12. Inside the OS

[日本語](../../manual/12-internals.md) | English

## Ideas

- The OS and applications run in one address space at the same privilege (EL1). Addresses are physical addresses.
- There are no system calls. Applications call `printf` and `open` directly, as ordinary functions.
- The compiler and linker are in the kernel. They compile and link sources in memory.

## Memory

| Address | Contents |
|---|---|
| `0x00000000` | Invalid (catches NULL) |
| `0x00060000` | The log (survives a reboot) |
| `0x00080000` | The kernel, 4 stacks of 8 MB, 1 MB of per-core variables × 4 |
| Above that | The heap, about 400 MB (the OS from the bottom, applications from the top) |
| `0x1C000000` | 64 MB for the GPU |
| `0x3F000000` | Peripherals |

An application's heap is thrown away as a whole when it ends. The kernel's code is read-only and there is an invalid page below each stack, so bugs stop there.

## Cores

| Core | Role |
|---|---|
| 0 | The shell, the application's main, interrupts |
| 1, 2 | Threads, shared compiling |
| 3 | Services |

A core with nothing to do sleeps. That goes for the shell waiting for a key, a program waiting in `nanosleep` or `usleep`, and the core of a thread that has no work.

- In short waits the core wakes about every 7 µs to look at the clock, and keeps watching it only for the last 10 µs or so. Even a program that works every 1 ms sleeps for about 98% of the waiting time, and usually wakes less than 1 µs late (main can be about 40 µs late while data arrives over USB).
- What does not sleep: a waiting loop you write yourself, `gpio_wait`, and `timer_delay_us` for less than 10 ms (always, in a thread).
- `top` shows how much each core rests, and `clock` shows the temperature.

## Boot

Firmware → `boot.S` → `kernel_main` (MMU, memory, USB, SD card) → services → `/usr/bin/sh`.

## From source to running

1. Collect the sources (folder, Makefile, `-l`)
2. Compile, unless the cache can be used (shared by 3 cores)
3. Link in memory, using the table of OS functions (`os/api/api.def`)
4. Call `main`. On return, an exception or Ctrl-C, go back to the shell

To give applications a new function, add it to `api.def`.

## Files and network

- Files: application → VFS (read cache) → FatFs → write-back → SD card
- Network: application → sockets → lwIP → USB Ethernet, Wi-Fi

## Safety

A watchdog reboots the board if it hangs. A new kernel is tried once and undone if it fails. Before a reboot, the OS waits for the SD card to finish writing.

## The shell

`/usr/bin/sh` is an ordinary C program. Change `bin/sh/` and send it. If you add a function to the kernel and use it in sh, **always send the kernel first**.

## Where the sources are

| Folder | Contents |
|---|---|
| `os/kernel` `os/fs` `os/net` `os/libc` `os/slimcc` | Kernel, files, network, additions to the C library, calling the compiler |
| `os/arch/aarch64`, `os/board/rpi3` | Parts that depend on the CPU and the board |
| `os/api` | The table and headers of the functions applications can call |
| `cc` | The slimcc-a64 compiler, assembler and linker |
| `bin` `services` `lib` `samples` | Commands, services, libraries, samples |
| `third_party` | What comes from other projects |
| `tools` | Development tools and tests |

These are in Japanese: the list of kernel files ([os-files.md](../../os-files.md)), the compiler ([slimcc-codegen.md](../../slimcc-codegen.md)), and the reasons and history (`CLAUDE.md`).
