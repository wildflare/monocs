# 11. Investigating and troubleshooting

[日本語](../../manual/11-troubleshooting.md) | English

## 11.1 Tools for seeing what is going on

| Command | What it tells you |
|---|---|
| `dmesg` | The kernel log: boot messages, services starting and failing, Wi-Fi and USB events, applications stopped by exceptions, slow starts, running out of memory |
| `top` | How busy each core is and what runs on it, memory, CPU use per service (quit with q; `top -b -n 2` over ssh) |
| `mem` | The heap (now and at its peak), the file cache, SD card read and write counts, times and errors |
| `clock` | The CPU clock (is it 1000 MHz?), temperature, voltage, throttled (slowed down by low voltage or heat?) |
| `uptime` | Time since boot, how much core 0 was asleep, the number of interrupts with no source (spurious irqs; not shown when 0) |
| `usb`, `wifi status`, `wifi events` | USB and the network, the state of Wi-Fi |
| `svc` | The running services |
| `cache` | The size of the compile cache and its hit count |
| `time command` | How long it took |
| `perf command` | Performance counters (instruction counts, cache misses) |
| `perf record [-e cycles] [-g] command` | Which functions the time is spent in |

The log is also kept on the SD card: `/var/log/dmesg` (this boot), `/var/log/dmesg.1` (the previous boot), `/var/log/dmesg.crash` (the last records after a hang or a halt).
From a Pi 5: `nos.py log`, or `curl http://192.168.7.2/.log`.

The spurious irqs count in `uptime` is the number of interrupts whose source had already gone when they were taken. It is normally 0
(until 2026-12-10 it happened occasionally when Wi-Fi was used while an application was running; that was fixed).
If it grows, something is wrong, so find out when it grows (if you suspect Wi-Fi receiving, the method used on 2026-12-10 is in the git history).

## 11.2 An application crashed

When an exception such as a NULL dereference happens, the details and the function where it stopped are shown, and you are back at the shell.

```
*** exception: Sync / data abort
 ESR 0x0000000096000047  ELR …  FAR 0x0000000000000000
 (NULL pointer)
  at crash_fn+0x8 (calc.c:13)
     13 |         total += p->value;
  from main+0x6c (calc.c:22)
     22 |     crash_fn(&a);
```

`at` is the function where it stopped and `from` its caller. For programs run with `run`, by name, with make or built with cc -o, the source file and line are shown too, along with the line itself (since 2026-12-03). Small functions are inlined and shown under the caller's name, but the line is the one inside the inlined function. Stopping with Ctrl-C shows the same. The exit status is 139. Neither the OS nor other applications are affected.

Run it with `run -g` to see the local variables as well (2026-12-03; it compiles without optimization). To stop and step line by line while investigating, use `run -d` (the debugger; chapter 6).

```
  local variables:
    parse_line: line = 0x1db79b0 "3 + x" (const char *), p = 0x0 (struct item *), total = 3 (int),
      ratio = 0.5 (double), c = 51 '3' (char)
    main: buf = "3 + x" (char[64]), b = {...} (struct item), n = 2 (unsigned int)
```

Numbers, characters, pointers and strings (char arrays and what char pointers point to, up to 47 characters) are shown. Structs and arrays of types other than char appear as `{...}`. All the local variables of each function are shown, so variables not yet assigned (such as those of later blocks) show meaningless values.

## 11.3 An application does not stop

- Ctrl-C; if that does not work, Ctrl-\.
- Over ssh, closing `ssh` stops that command.
- Something that spins with interrupts disabled cannot be stopped. Then the watchdog (below) or a power cycle is the only way.

## 11.4 The OS hung or halted

A **watchdog** is always on: when the OS hangs, it resets and reboots after about 16 s. When the kernel stops by itself
(an exception it cannot recover from, for example), it also writes the message to the log and reboots after 5 s.

After the reboot, `dmesg` shows how the previous boot ended.

| Message | Meaning |
|---|---|
| `previous boot: ended by reboot` | An ordinary reboot |
| `… the kernel halted` | The kernel halted (the last lines before the halt are in `/var/log/dmesg.crash`) |
| `reset without a reboot (a hang and the watchdog?)` | It hung and the watchdog reset it |
| `stall: core N spinning at FILE:LINE for 2 s (…)` | Core N could not get past a wait (on a lock, for example) for 2 s (a clue to a hang; kept in `dmesg.crash`. In the parentheses: which cores hold the main locks, and where core 0 last was) |
| `stall: core 0 took no timer interrupt for 2 s (…)` | Core 0 has been running with interrupts off for 2 s (also a clue) |
| `stall: core 0 is at pc … called from …` | Where core 0 really was at that moment, and its callers (`/boot/kernel8.sym` turns the addresses into functions). `does not answer the FIQ probe` means the CPU itself is stuck |
| `no log left in RAM` | The power was off |

To keep it stopped for investigation (with the UART or a debugger), use `watchdog off`.

## 11.5 It does not boot

| Symptom | What to do |
|---|---|
| Cannot connect after sending a new kernel over Wi-Fi | Wait about 2 minutes. If the trial boot fails, it boots the previous kernel again ([chapter 10](10-development.md)) |
| Cannot connect at all | Connect the UART and watch the boot messages (`picocom -b 3000000 /dev/ttyAMA0`) |
| After a reset it does not boot, and `lsusb` on the PC connected by USB shows `0a5c:2764` (BCM2710 Boot) | The SD card is not answering. Turn the power off and on (unplug the USB cable and plug it in again) |
| The LED stays off or stays on | Put the SD card in a PC and restore `boot/kernel8.img` from your backup. Check `config.txt` too |
| Fast blinking | The SD card cannot be read. Reinsert the card or try another one |
| It stops at the same point in every boot (a bad service, for example) | Put the SD card in a PC and comment out that line of `etc/services.txt` with `#` |

If only the UART works, you can send built-in shell commands right after power-on. For example, to remove a broken service,
replace the list with `recv /etc/services.txt …` (`--uart push` in nos.py) and then `reboot`.

## 11.6 The prompt became `rescue>`

When `*** /usr/bin/sh を動かせません。非常用のシェルです` ("cannot run /usr/bin/sh; this is the rescue shell") appears and the prompt is `rescue>`, the shell
`/usr/bin/sh` is missing or does not compile (a compile error is shown just before). ssh commands and `system()` also use
sh, so they do not work meanwhile (sftp, HTTP PUT and USB serial still work).

- At `rescue>` only the kernel's commands (`help` lists them: `dmesg`, `reboot`, `recv` and others), program paths
  (`/usr/bin/ls.c /usr/bin`, `/usr/bin/mv.c FROM TO`), `cd` and `exit` work. Words are only split at spaces; there are no quotes,
  variables, pipes or redirections.
- To fix it: send the sh source again from a Pi 5 (`nos.py push bin/sh/sh.c /usr/bin/sh/sh.c` and so on; over Wi-Fi this uses sftp,
  so it works without sh), or restore it at `rescue>` with `/usr/bin/mv.c` and the like. Once fixed, `exit` tries
  `/usr/bin/sh` again.
- It also happens when an sh that uses new kernel functions is sent to a board with an old kernel. Send the kernel first, or go back to the previous sh
  ([12.12](12-internals.md)).

## 11.7 Cannot connect

| Symptom | Where to look |
|---|---|
| ssh over Wi-Fi does not connect | `wifi status` (over USB or UART). Has the address changed? `/etc/wpa_supplicant.conf` |
| Refused over Wi-Fi | The password (`passwd`) or the key (`/root/.ssh/authorized_keys`). It may be refusing for 30 s after repeated mistakes |
| "console is in use … Take it over?" | The interactive shell is already in use elsewhere (only one allowed; possibly a connection left over without closing). Answer y to take it over (the application keeps running) |
| An ssh command does not return | An application is running on the console (you get a "waiting for …" notice). End that application |
| USB serial went silent | `nos.py --uart reboot`. Unplug and replug USB |
| HTTPS does not connect | Is the clock set? (Does `date` say it is an estimate?) |

## 11.8 It is slow

- Check with `clock` that it runs at 1000 MHz (`force_turbo=1` in `config.txt`) and that throttled is 0.
- Things run for the first time take extra time to compile (after 0.5 s, progress such as "compiling 12/38 files" is shown).
- Slow starts leave a "slow start" line with a breakdown in `dmesg` (the threshold is the environment variable `MONOCS_SLOW_MS`, 1000 ms by default).
- SD card writes vary by 2–3 times for the same amount, depending on the card's internal state.

## 11.9 The compile cache looks wrong

If a program still seems to behave the old way after you changed the source (it can rarely miss changes, for example when the clock was set back and a file was rewritten with the same size):

```sh
cache clear NAME         # delete only that program's entries (e.g. cache clear vim)
cache clear              # everything
```

## 11.10 The SD card is damaged

1. First copy out the whole partition and keep it: `curl -o fat.img http://192.168.7.2/.sdcard/fat.img` (over Wi-Fi, add `--digest -u monocs`).
2. Check it on the Pi 5 with `fsck.vfat -n fat.img` (`-n` does not repair).
3. A repaired image can be written back with `curl -T fat.img http://192.168.7.2/.sdcard/fat.img` (only when it is the same size as the partition; it reboots after writing).

You can also put the SD card in a PC and run `fsck.vfat` on it. Keep your backups (`build/sd-backup/`).
Monocs also has its own `fsck.fat` (`fsck.fat -n` checks, `fsck.fat -a` repairs harmless leftovers such as lost clusters while running).
