# Monocs Reference Manual

[日本語](../../manual/README.md) | English

How to use Monocs, a simple OS written in C for the Raspberry Pi Zero 2 W.

```
$ ssh monocs@monocs.local  # log in from a PC
/root> nano hello.c        # write C
/root> run hello.c         # compile and run it on the spot
Hello, Monocs!
/root> poweroff            # stop
```

| Chapter | Contents |
|---|---|
| [1. What Monocs is](01-overview.md) | What it can do, how it differs from Linux |
| [2. Getting ready and first boot](02-setup.md) | SD card, wiring |
| [3. Connecting](03-connect.md) | USB, Wi-Fi, SSH, transferring files |
| [4. The shell](04-shell.md) | Keys, syntax |
| [5. Files and folders](05-files.md) | What the folders are for, how to power off |
| [6. Writing and running programs](06-programs.md) | run, make, libraries, the debugger |
| [7. Services](07-services.md) | Programs in the background |
| [8. Network](08-network.md) | Wi-Fi, curl, sockets |
| [9. Hardware](09-hardware.md) | GPIO, I2C, SPI, UART, PWM, GPU |
| [10. Developing the OS](10-development.md) | Building, replacing the kernel, tests |
| [11. Troubleshooting](11-troubleshooting.md) | Crashes, hangs, connection problems |
| [12. Inside the OS](12-internals.md) | Memory, cores, where the sources are |
| [13. Command list](13-commands.md) | All the commands |
| [14. Appendix](14-appendix.md) | Limits, what is missing, licenses |
| [BASIC](basic.md), [BASIC reference](basic-reference.md) | `basic`, in the style of N88-BASIC |

For writing programs in depth, see the [programming guide](../programming-guide.md). New to this? Start with the [tutorial](../tutorial/README.md).

This is a translation of the Japanese manual; when the two differ, the Japanese one is newer. Comments in the source code are in Japanese.
