# Wake-up precision: Monocs compared with Linux (2026-12-03)

[日本語](../timing.md) | English

For programs that "wake up at a fixed time and do some work" (control and measurement), we compared how late they wake up relative to the scheduled time,
on the same Raspberry Pi Zero 2 W running Monocs and running Linux (Raspberry Pi OS Lite).

This English version is a translation of the Japanese document, which is the original.

## 1. How it was measured

- `tools/timing/latency.c` (POSIX functions only; the same source on Monocs and Linux). The same idea as Linux's cyclictest:
  set a time every 1 ms, sleep with `clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME)`, and record the difference (the delay) from the time it actually woke up.
  30 s (30,000 times) per run. `-b` spins watching the clock instead of sleeping. `-t 2` measures with two threads at the same time.
- On Linux, latency.c and cyclictest were checked to agree (both at most 23–24 µs when idle).
- Load: the Pi 5 keeps sending a 4 MB file with scp (Wi-Fi receiving, ssh encryption, writing to the SD card).
- Both were connected over Wi-Fi only, with the CPU fixed at 1000 MHz (force_turbo=1 in config.txt).
- Machines: both Zero 2 W (4 × Cortex-A53, 1000 MHz).
  - Monocs: the standard kernel at ab5e93a.
  - Linux: Raspberry Pi OS Lite 64-bit, 2026-12-03 release (Debian 13, kernel 6.18, PREEMPT; not PREEMPT_RT).

No external instrument (such as a logic analyzer) was used. Both are values measured with the board's own clock (CNTPCT), and do not include the delay until a pin changes.

## 2. Results

Average and maximum delay (µs). "p99.99" means the delay exceeded once in 10,000 times.

| | Idle | Under scp load | p99.99 under load |
|---|---|---|---|
| Monocs main (core 0) | 0.10, 0.16 | 0.11, 0.73 | under 1 |
| Monocs, two threads (cores 1 and 2) | 0.10, 0.10 | 0.10, 0.31 | under 1 |
| Linux, as is (no priority) | 63, 102 | 68, 5,234 (36 missed deadlines) | over 1,000 |
| Linux, SCHED_FIFO 80 + mlockall | 9.0, 23 | 12, 397 | 171 |
| Linux, the above + isolated cores (isolcpus=1-3, irqaffinity=0; measured on an isolated core) | 8.4, 23 | 10, 78 | 72 |
| The same, two threads | 8.3, 21–33 | 9.4–10, 47–63 | 40–53 |
| The same, spinning (-b) | 0.05, 21 | 0.22, 86 | 48 |

- The transfer speed under load was about 1.3–1.4 MB/s on both.
- For isolating cores on Linux, `isolcpus=1,2,3 nohz_full=1,2,3 rcu_nocbs=1,2,3 irqaffinity=0` was added to cmdline.txt.

## 3. How to read it

- **Different ways of sleeping**: when the table above was measured, Monocs waited out sleeps shorter than 10 ms by spinning on the core and watching the clock.
  Since 2026-12-26 the core sleeps, waking about every 7 µs to look at the clock, and spins only for the last 10 µs or so (with 1 ms intervals it sleeps about 98% of the time).
  The delays did not change: measured again under load, the maximum was 0.47 µs for main (15 s) and 0.10 µs for threads (10 s).
  Linux really sleeps, wakes on a timer interrupt and is brought back by the scheduler, which takes 7–9 µs each time (the minimum delay).
  To compare like with like, compare against Linux's `-b` (spinning). Even then, the maximum delay is 21–86 µs on Linux and under 1 µs on Monocs.
- **Where Linux's large delays come from**: interrupts, and other processes and kernel threads. Isolating cores brought it down from 397 to 78 µs,
  but two things could not be removed with this kernel's configuration:
  - The Wi-Fi (SDIO, mmc1) interrupt is counted on all 4 cores, and the setting to steer it to one core (`/proc/irq/N/smp_affinity`)
    was refused with "Operation not permitted" (a BCM2837 GPU-side interrupt; the exact path that causes this was not investigated).
  - nohz_full, which stops the timer interrupt on isolated cores, is not supported by the Raspberry Pi kernel
    (the boot log says "Housekeeping: nohz unsupported. Build with CONFIG_NO_HZ_FULL").
- **Why Monocs is fast**: there are no processes and no scheduler, and an application's threads have their cores to themselves. No interrupts go to
  cores 1 and 2. While an application runs, Wi-Fi receive processing (reading from the chip and lwIP) is also done by the service core (3)
  (`wifi offload`; 2026-12-03), so all that is left for main on core 0 is the 10 ms timer and the receive-notification interrupt (about 1 µs each).
  Before that change, main was up to 7.6 ms late under the scp load.
- **What Monocs gives up for it**:
  - While an application runs, fetching a file over HTTP is about 15% slower (17.2 → 14.7 MB/s over USB), because since 2026-12-26 the service core also takes the USB and UART interrupts. In return, main stays under 1 µs under constant USB traffic. Maximum delay of main with `tools/timing/usbload.sh`, every 1 ms for 10 s each:
    TCP echo 233 → 0.57 µs, HTTP PUT 111 → 0.68 µs, GET 256 → 0.26 µs. However, when a wake-up fell exactly on the OS's 10 ms timer tick, main could wait for the network lock and be a few to 36 µs late (found on 2026-12-27; the tick no longer waits for the lock). A 1 ms interval and the tick run on the same clock, so the start time decides whether they coincide; if they do not, even a 10-minute run shows nothing (at most 0.21 µs in 600,000 wake-ups). An interval of 1001 µs passes through every alignment and shows it within a minute: `tools/timing/usblong.py -i 1001 60`. Separately, main was 200–320 µs late when the same tick retransmitted unanswered TCP data in one go (found with `-i 201`). While an application runs, the service core now does this timer work too. After both fixes, the largest delay was 1.7 µs at either interval (six 12-second runs at 201 µs, two one-minute runs at 1001 µs).
  - Sending large files to Monocs while an application runs is slower (the service core does both Wi-Fi receiving and sshd's encryption).
  - Only one program runs at a time.

## 4. Not tried

- Linux with PREEMPT_RT. There is no package for the Raspberry Pi, only Debian's generic linux-image-rt-arm64 (6.12).
  It is unknown whether the Zero 2 W's Wi-Fi works with it (if not, ssh would be unreachable), so it was not tried.
  Building the Raspberry Pi kernel with PREEMPT_RT is another way (several hours on a Pi 5). PREEMPT_RT shrinks the maximum delay,
  but the 7–9 µs to wake from sleep and the interrupts that cannot be removed are expected to remain.
- Measuring through a pin output (toggling a GPIO and watching it with an external instrument). A second Zero 2 W is available, but no instrument.
- Maximums over longer periods (hours).

## 5. Repeating the same measurement

- Monocs: `cc -o latency tools/timing/latency.c` (on the board), then `./latency -D 30`, `-b`, `-t 2`. Load with scp from the Pi 5.
- Linux: `gcc -O2 -o latency latency.c -lpthread`, `sudo ./latency -D 30 -p 80 -m [-a 3] [-b] [-t 2 -a 2]`,
  `sudo cyclictest -q -m -p 80 -i 1000 -D 30 -t 2 -a 1` (rt-tests).
- The card of the second board (Linux): Raspberry Pi OS Lite with cloud-init user-data (user, keys, packages) and network-config
  (Wi-Fi) placed in the boot partition. The original cmdline.txt is kept as cmdline.txt.orig.
