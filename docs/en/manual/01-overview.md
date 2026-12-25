# 1. What Monocs is

[日本語](../../manual/01-overview.md) | English

An OS that shows a shell right after power-on and lets you write and run C on the spot. You use it from a PC over USB or Wi-Fi.
The name comes from Mono + Computing System. One application at a time, one address space, one privilege level: simple by design.

## What it can do

| Area | Contents |
|---|---|
| Programs | Compiles C23 on the spot. pthread, OpenMP, curses. The OS itself can be rebuilt on Monocs |
| Shell | Syntax close to bash, history, Tab completion |
| Connecting | USB, Wi-Fi, SSH (sftp, scp, sshfs), telnet, HTTP |
| Network | IPv4 and IPv6, HTTPS, the same sockets as Linux |
| Hardware | GPIO, I2C, SPI, PWM, UART, GPU |
| Linux software | Lua, SQLite, vim, nano, QuickJS, curl and others run from their sources |

## How it differs from Linux

- **Only one application runs at a time.** There is no `fork`, `exec` or `&`. You can call `system()` and wait for it.
- **Applications run with the same privilege as the OS.** They can touch the hardware directly. Bugs such as a NULL dereference are caught and you return to the shell, but there is no protection from malicious programs.
- **Each core has a role.** Core 0 runs the shell and the application, applications borrow cores 1 and 2, and core 3 runs the services.
- **The SD card is FAT32.** No permissions, and upper and lower case are the same.
- **There is no clock chip.** The time is set over the network.

## Good at, not good at

| Good at | Not good at |
|---|---|
| Fast boot (a shell about 4.3 seconds after power-on) | Running several things at once |
| Write and run (a small program compiles in 0.1 seconds) | C++, and software that needs `fork` or `exec` |
| Precise timing (waking every 1 ms is late by less than 1 µs; [comparison with Linux](../timing.md)) | HDMI, USB keyboards, sound, Bluetooth (not supported) |

## Hardware

Raspberry Pi Zero 2 W (four Cortex-A53 cores, 1 GHz, 512 MB of memory, 2.4 GHz Wi-Fi). You can also try it on QEMU's `raspi3b`.
