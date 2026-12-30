# 11. Troubleshooting

[日本語](../../manual/11-troubleshooting.md) | English

## Look here first

| Command | What it tells you |
|---|---|
| `dmesg` | The kernel log (the previous boot is in `/var/log/dmesg.1`, a hang in `dmesg.crash`) |
| `top` | Cores, memory, services |
| `mem`, `clock` | Memory and the SD card; clock speed and temperature |
| `perf record COMMAND` | Which functions take the time |
| `perf wait COMMAND` | Where it waited, for what, and for how long (sleeps, locks, the SD card) |

## An application crashed

You see the cause, and the function and source line where it stopped. `run -g` also shows the variables, and `run -d` lets you go line by line. The register values are in `dmesg`.

```
*** program stopped by exception: NULL pointer (address 0x10)
  at crash_fn+0x8 (calc.c:13)
     13 |         total += p->value;
  from main+0x6c (calc.c:22)
```

## It does not stop, or it hangs

- For an application, Ctrl-C, and if that fails Ctrl-\\.
- If the OS hangs, it reboots by itself after about 16 seconds. To keep it stopped for a closer look, use `watchdog off`.

## It does not boot

| What you see | What to do |
|---|---|
| No connection after replacing the kernel over ssh | Wait 2 minutes (the previous kernel comes back) |
| The LED blinks fast | Reinsert the SD card |
| The LED stays on, or stays off | Restore `boot/kernel8.img` and `config.txt` on a PC |
| `lsusb` on the PC shows `0a5c:2764` | Turn the power off and on |
| It stops at some service | Put `#` on that line of `etc/services.txt` on a PC |

## You cannot connect

| Symptom | Where to look |
|---|---|
| No connection over Wi-Fi | Log in over USB and run `wifi status` |
| The password is refused | Set it again with `passwd`. After repeated failures, wait 30 seconds |
| "Take it over?" | Another connection is using the shell. `y` takes it over |
| An ssh command does not return | End the application running on the console |
| Only HTTPS fails | Check the time with `date` |
| Over Wi-Fi, the picture of a game freezes for a moment now and then | Make the picture or the window smaller. Use USB for large pictures |

## The prompt says `rescue>`

This is the emergency shell, used when `/usr/bin/sh` cannot run. It only knows the kernel's commands and program paths.
Restore the files in `/usr/bin/sh/` from a PC with `sftp`, then type `exit`.

## It is slow

Use `clock` to check that it runs at 1000 MHz and that throttled is 0. The first run of a program includes the time to compile it.

## The SD card is damaged

```sh
fsck.fat -n                # check only
fsck.fat -a                # repair harmless leftovers
```

If it says it cannot repair the card, put it in a PC, copy the contents, and use `fsck.vfat`.
