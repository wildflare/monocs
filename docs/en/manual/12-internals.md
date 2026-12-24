# 12. Inside the OS

[日本語](../../manual/12-internals.md) | English

This chapter is for when you have forgotten how things are built or want to change them. The detailed history and measurements are in `CLAUDE.md` (Japanese).

## 12.1 Design pillars

| Pillar | Details |
|---|---|
| One address space, one privilege level | The OS and applications both run at EL1. The MMU uses an identity map (address = physical address) and is used for caching and for protection (below) |
| Single-tasking | One application runs at a time. Application threads take turns on cores 1 and 2 only when there are not enough cores (os/kernel/sched.c) |
| Roles of the cores | Core 0: the shell and the application. Cores 1 and 2: borrowed by the application (parallel compiling, pthreads, `monocs_core_start`). Core 3: services |
| OS functions through a table | Applications call OS functions directly. Compiled code keeps OS functions as names, and at run time they are linked through a "name → address" table (`os/api/api.def`) |
| Runs from source | The compiler and linker are built into the kernel; programs are compiled every time they run (with a cache) and linked in memory |
| Minimal drivers | The kernel contains only what booting needs (UART, USB, SD, timer, interrupts, mailbox, LED), plus Wi-Fi as an exception. Drivers for parts are libraries in `/usr/lib` |

## 12.2 Boot order

1. **The GPU firmware** (`bootcode.bin`, `start.elf`) reads `config.txt` and puts `/boot/kernel8.img` at 0x80000.
   Cores 1–3 are kept waiting on a spin table (address 0xD8 + 8n).
2. **`os/arch/aarch64/boot.S`**: parks every core except core 0, drops from EL2 to EL1, enables FP/SIMD, sets up the stack, clears BSS and jumps to `kernel_main`.
3. **`kernel_main` in `os/kernel/main.c`**: UART → LED → exception vectors → MMU → TLS (per-core variables) → memory → interrupts → timer →
   the trial-boot check (tryboot) → watchdog → USB and network → wake cores 1–3 → mount the SD card → shell.
4. **`kshell_main` in `os/kernel/kshell.c`**: empties `/tmp`, reads the time from `/etc/fake-hwclock.data`, starts the services
   (`/etc/services.txt`), runs `/autorun.c` if present, and then keeps running **the shell `/usr/bin/sh`** (bin/sh, an ordinary C program)
   as the login shell (`-sh`). sh runs `/root/.profile` and shows the prompt (since 2026-12-15; before that,
   the shell was inside the kernel). If sh cannot be loaded (deleted, or a compile error), you get the kernel's rescue shell
   (`rescue>`: only kernel commands and program paths).
   - The kernel marks sh as "the shell" and treats the programs it runs as top-level applications (app_user_running in
     `os/kernel/app.c`). Ctrl-C does not stop sh (sh looks at the count and stops loops such as while).
   - sh reaches the kernel through `monocs_shell.h` (not part of the promised API): kernel commands (`monocs_kcmd`: run, cc, svc, mem, reboot
     and so on; `os/kernel/kcmd*.c`), running programs (`monocs_run`), and waiting for input (`monocs_shell_wait_input`: while waiting it advances ssh
     exec lines, logging, the clock, SD card write-back and the service watchdog), among others. Redirections and pipes use `dup2`, as on Linux.
   - `system()`, `popen` and ssh exec run `/usr/bin/sh -c LINE`.

## 12.3 Memory layout

```
0x00000000  Page 0 (unmapped, to catch NULL dereferences)
0x000000D8  The firmware's spin table (where cores 1–3 jump)
0x00060000  The kernel log ring (kept across reboots; 0x60000–0x70020)
0x00080000  Kernel: .text and .rodata (read-only), .data, .bss
            8 MB stack for core 0, 8 MB × 3 stacks for cores 1–3 (the lowest 64 KB of each is a guard page)
            1 MB TLS × 4, one per core
   …        Heap (about 400 MB): grows from the bottom for the kernel and from the top for applications (both TLSF)
0x1C000000  GPU memory (64 MB; not used)
0x3F000000  Peripherals (GPIO 0x3F200000, UART 0x3F201000, system timer 0x3F003000, mailbox 0x3F00B880 …)
0x40000000  ARM local peripherals (per-core timers, interrupts and mailboxes)
```

- RAM is mapped in 2 MB blocks with write-back caching. Only the kernel code and the stack guards are split into 4 KB pages.
- **The application heap**: malloc while an application runs takes memory from the application heap, which is thrown away as a whole when the application ends (memory that was never freed comes back too).
  Things that must outlive the application, such as the file cache, come from the kernel heap.

## 12.4 Exceptions and protection

- The exception vectors (`os/arch/aarch64/vectors.S`) save the registers, and `os/arch/aarch64/exception.c` dispatches them.
- When a synchronous exception happens in an application (or on a core the application borrowed), the details are printed and control `longjmp`s back to the shell's return point saved with `setjmp`
  (`app_call` in `os/kernel/app.c`). At that point, open files and sockets are closed, work on other cores is stopped, and the heap is thrown away.
- Writing to kernel code causes an exception because its pages are read-only.
- When the stack runs into a guard page, the vector entry notices, switches to a per-core emergency stack and stops the program.
- This protects only against bugs. Applications also run at EL1, so they could switch the protection off by rewriting the MMU settings on purpose.

## 12.5 Memory protection (there is no virtual memory)

The MMU is used, but addresses equal physical addresses (an identity map). There are no separate per-process address spaces and no swap.
Page settings catch only the common accidents (`os/arch/aarch64/mmu.c`).

| Accident | How it is caught |
|---|---|
| NULL dereference | The page at address 0 is unmapped, so reading or writing it causes an exception |
| Overwriting OS code | The pages holding the kernel's code and constants (.text and .rodata) are read-only |
| Stack overflow | The lowest 64 KB of each core's stack is an unmapped page (a guard page). Entering it switches to an emergency stack and stops the program |

In every case only the application is stopped; the function where it stopped is shown and you are back at the shell. The OS and the services keep running.

Some things are not protection but make accidents easier to notice:

- The application heap is separate from the OS heap; when an application ends, its heap is thrown away and filled with zeros. If the OS uses memory that was thrown away, it reads NULL and an exception makes the bug obvious at once.
- `free` of an address that belongs to neither heap prints "free: invalid pointer" and is ignored.

What is not protected:

- **OS data (variables and the heap)**: applications can overwrite it (same privilege level, same address space).
- **Large local variables that jump over 64 KB**: a stack overflow that skips the guard page is not caught.
- **Deliberate bypassing**: applications also run at EL1, so they can switch the protection off by rewriting the MMU settings.
- There are at most 12 tables for splitting into 4 KB pages (`L3_POOL`). If the kernel grows beyond that, the rest is not protected.

In short, Monocs's protection is **for protecting against bugs**; it cannot protect against malicious programs. This follows from the design,
and in exchange applications can use OS functions and the hardware directly and quickly.

## 12.6 There are no system calls (OS functions are called directly)

On Linux, applications ask the OS through the `svc` instruction. Each request changes the privilege level (EL0 → EL1) and involves saving registers and checking arguments.

On Monocs, applications and the OS both run at EL1, so **OS functions are called directly as ordinary functions**.

- When an application calls `printf` or `open`, it jumps straight to a C function inside the kernel. Functions such as `open`, `read` and `write`,
  which are system calls on Linux, are ordinary functions on Monocs.
- Addresses are linked when the application starts. Compiled code keeps OS functions as names, and every time a program runs, the
  OS function table (`os/api/api.def`, about 1,030 functions) is used to look up "name → address" and fill them in (`cc/memlink.c`). That is why
  applications do not need rebuilding when the kernel is replaced. Calling a function that is not in the table gives `undefined symbol` at run time.
- To make more functions callable from applications, add them to `api.def`.
- The idea is close to SWIs in the old RISC OS (calling the OS through a table of functions).

The advantages are that a call costs the same as an ordinary function call (calling `read` or GPIO access many times in small pieces is not slow)
and that the mechanism is very simple. The price is that there is no wall between the OS and applications (12.5 above).

## 12.7 Multicore and locks

- `os/kernel/smp.c`: hands functions to cores 1–3 and runs them (`smp_run`, `smp_wait`). Stopping is signalled with a mailbox interrupt.
- Locks (`os/kernel/lock.c`): spinlocks with ldaxr and stlxr (the A53 has no LSE atomic instructions). While a core holds an OS lock,
  interruptions on that core (Ctrl-C and so on) are deferred. Each lock takes a whole cache line (to avoid false sharing).
- State in the C library (picolibc), such as errno, is in per-core TLS (`_Thread_local`). The compiler's state is per-core too, so three cores can compile at the same time.
- While waiting, cores sleep with `wfi` (core 0) or `wfe` (the others).

## 12.8 The console

- Input: characters received by the UART and USB serial interrupts go into one receive buffer. Characters from telnet and ssh are put there by the services.
- Output: written to the UART transmit buffer and sent by interrupts. The same output also goes to USB serial and to the "console tap" (`os/kernel/contap.c`, read by the telnet and ssh services).
- `ssh monocs 'command'` takes a separate path (`os/kernel/rexec.c`): while the shell waits at its prompt, it takes the line and runs it with its output directed to the ssh ring.
- Terminal settings (termios) are the same as on Linux (`os/libc/termios.c`).

## 12.9 The file system

```
application (open, read, fopen …)
  → VFS (os/fs/vfs*.c, fcache.c)  the fd table, the file cache, remembered missing paths, /dev/null, dispatch to sockets and pipes
  → FatFs (third_party)      FAT32
  → diskio (os/fs/diskio.c, writeback.c)  write collection (write-back), read-ahead, a sector cache
  → sdhost.c, sd_card.c      the SD card driver (SDHOST, 50 MHz, PIO; os/board/rpi3)
```

- FatFs is called only inside the VFS lock (`vfs_lock`). Requests that hit the cache are answered under a separate lock (`vfs_fc_lock`) alone, without waiting for the SD card.
- The SoC's EMMC controller is used for the Wi-Fi chip (SDIO).

## 12.10 Network

- lwIP (`third_party/lwip`) is called only from inside one lock (`net_lock`, taken with interrupts disabled) (NO_SYS, raw API). It is called from the receive path, the 10 ms timer and sends.
- There are two interfaces (plus loopback): USB Ethernet (CDC-ECM in `os/board/rpi3/usb_eth.c`) and Wi-Fi (`os/board/rpi3/sdio.c` and `wifi.c`; the chip is a CYW43436s, its firmware is in `/usr/lib/firmware/brcm`).
- For applications: `os/net/tcp_api.c`, `udp_api.c` and `dns_api.c` (Monocs's API), and on top of them `os/libc/sock*.c`, `select.c`, `epoll.c` and `netdb.c` (Linux-compatible sockets).
- lwIP alone does not resend several packets lost in a row until a timeout, so `os/net/tcp_loss.c` resends them at once (NewReno). It also keeps the timeout from growing too long compared with the dropout.

## 12.11 How programs are run

```
run hello.c / by name / make
  → os/slimcc/sources.c   collects the files (folders, Makefile, compile_flags.txt, -l libraries)
  → os/slimcc/cache*.c    can the cache be used? (size, date and content hash of every file read)
  → cc/ (libslimcc)       preprocess → parse → SSA intermediate representation and optimization → machine code (built-in assembler); split across 3 cores
  → cc/memlink.c          links in memory; OS functions are resolved through the api.def table
  → os/kernel/app.c       app_call calls main (the end, exceptions and Ctrl-C all come back here)
```

- Compiled objects are cached in a form that contains no OS addresses, so they stay usable when the kernel is replaced (they are rebuilt when the compiler changes).
- From the second run, a copy of the memory after linking is also kept and simply restored (large programs start quickly).
- `system()` runs the child application nested inside the parent (up to 8 levels).
- Makefiles are read by `/usr/bin/make` (bin/make/makefile.c) the way GNU make reads them (without running the commands); it writes the result (the program, options and .c files) and what it read (content hashes of files, folders, environment variables) to the folder's `.monocs-plan`. The kernel (os/slimcc/plan.c) only reads that file; if anything it depends on has changed, it has `make --plan DIR` rewrite it before running (2026-12-15).

## 12.12 The boundary between the shell and the kernel

The shell `/usr/bin/sh` (`bin/sh/sh.c`, `lineedit.c`) is an ordinary C program that runs from source like any other program
(since 2026-12-15; before that it was inside the kernel). The whole shell language (syntax, variables, pipes, functions, line editing,
history, completion) is in sh; only the following remain in the kernel (`os/kernel/kshell.c`, `kcmd.c`).

| What stayed in the kernel | Details |
|---|---|
| The end of the boot | Emptying `/tmp`, the clock, the services, `/autorun.c`. Then it keeps running `/usr/bin/sh` as the login shell (`-sh`), starting it again when it ends |
| The rescue shell `rescue>` | When sh cannot be loaded (missing or does not compile). It splits a line at spaces and runs a kernel command or a program path, nothing more (no quotes, variables, pipes or redirections). `exit` tries sh again |
| Kernel commands | run, cc, svc, cache, mem, clock, usb, wifi, date, uptime, dmesg, perf, watchdog, sync, reboot, poweroff, tryboot, recv (the table in `kcmd.c`): things that look into or change the kernel |
| `system()`, `popen` and ssh commands | All run `/usr/bin/sh -c LINE` |
| Reading a single line | `run -` and the debugger's `(mdb)` (Backspace, Ctrl-U, Ctrl-C and Ctrl-D only) |

**The shell mark**: the kernel marks the boot-time sh and the sh for ssh commands as "the shell" (`os/kernel/app.c`).
- Programs run by sh are treated as top-level applications (for the cache of linked results, routing Wi-Fi receiving, performance counters and so on, just as when the old in-kernel shell ran them).
- Ctrl-C does not stop sh; it is only counted. sh looks at the count and stops loops such as `while` (the same behavior as bash).
- The `sh -c` of `system()` is not marked (it is a child of the calling application and stops together with it on Ctrl-C).

**Functions sh uses** (`/usr/include/monocs_shell.h`; an interface for sh that is **not part of the promise**: it is not guaranteed to behave the same
on Monocs on other hardware, and ordinary programs should not use it):

| Function | Role |
|---|---|
| `monocs_kcmd_list`, `monocs_kcmd_group`, `monocs_kcmd` | The list of kernel commands (for help, completion and which) and running one by name (-1 if there is none) |
| `monocs_run` | Runs a program (source, folder or executable) and returns its exit status (exception 139, Ctrl-C 130, timeout 124) |
| `monocs_shell_wait_input` | Waits until the terminal can be read. While waiting it advances ssh commands, logging, the clock, SD card write-back and the service watchdog |
| `monocs_interrupt_count` | The number of Ctrl-C and Ctrl-\ presses made while no application was running |
| `monocs_timeout_push`, `monocs_timeout_pop` | The deadline for `timeout` (a signal to the next program run, and stopping it after the `-k` time) |
| `monocs_program_name` | The name of the program a folder's Makefile builds (for finding `./prog`) |
| `monocs_fd_hold`, `monocs_fd_put` | Save and restore where 0–2 point, without using up fd numbers (for redirection steps) |
| `monocs_fd_open` | Open a file and point 0–2 at it directly (`> file`, without occupying a number) |
| `monocs_shell_set_status`, `monocs_console_logout` | The last exit status (for `nos.py cmd`); closing a telnet or ssh connection (`exit`) |

On Monocs, fd numbers form one table shared with the programs being run (there are no processes). sh does not use `dup` for
redirections but `monocs_fd_hold` and `monocs_fd_open`, and it closes `/dev/tty` while waiting for input, so `open` in a program sh runs
starts at 3, as on Linux (redirection targets and temporary files for pipes do not take numbers, although each uses one of the
open-file slots).

**When changing it**: editing `/usr/bin/sh/` on the board takes effect from the next sh that runs (no kernel rebuild needed).
When you add a function to `monocs_shell.h`, **send the kernel first, check it, and then send sh**. An old kernel cannot compile the new sh,
and every ssh command fails (this happened once on 2026-12-17; sftp does not use sh, so it was fixed by putting the previous sh back
with sftp).

## 12.13 Services

`os/kernel/svc.c` (starting and stopping) and `svc_run.c` (the core 3 side): on core 3, every service's `service_poll` is called in turn, forever. When none of them did any work, the core sleeps with `wfe`
(woken about every 1 ms by timer events). Files and sockets carry an owner (the service's number) and are closed when the service stops.

## 12.14 Protection and logging

- Watchdog (`os/kernel/watchdog.c`): the timer interrupt on core 0 feeds it. If it stops, the board resets after about 16 s.
- Trial boot (`os/kernel/tryboot.c`): if the command line contains `monocs.tryboot` and the boot is not confirmed within 90 s, the board resets and goes back to the previous kernel.
- Before a reset (`sd_settle` in `os/board/rpi3/sdhost.c`): new reads and writes are refused, and the kernel waits until the SD card has finished writing. If only the SoC is reset while the card is still writing internally, the card may not answer and the next boot may fail.
- Logging (`os/kernel/klog.c`, `klog_file.c`): a 64 KB ring at a fixed address, which survives reboots. It is also written to `/var/log` on the SD card.

## 12.15 The compiler slimcc-a64

- It started as slimcc (a C11 compiler, MIT; `cc/UPSTREAM.md`), was rebuilt for AArch64 and is changed directly in `cc/`.
- C23, an SSA intermediate representation (`cc/ir_*.c`; AArch64 registers and the calling convention are in `cc/ir_a64.c`, instruction output in `cc/ir_emit*.c`; hints for adding another CPU are in section 0.1 of `docs/slimcc-codegen.md`), inlining, loop optimizations, instruction scheduling for the Cortex-A53 (`cc/sched_*.c`), strict aliasing, OpenMP (`cc/omp*.c`).
- A built-in assembler (`cc/asm_*.c`) and the linker slimld (`cc/ld*.c`). Both are checked to give the same results as GNU as and ld.
- Branch-reducing transformations (csel, ccmp, tbz, cset), table lookups and bit tables for switch, and register allocation that uses x0–x7 for values even in functions that make calls (2026-11-27).
- On the benchmarks we measure (`tools/slimcc/bench/`), its code runs at about the same speed as GCC -O2 without vectorization, or faster (2026-12-23). The guide is `docs/slimcc-codegen.md` (Japanese).

## 12.16 Where the sources are

A list of the kernel files one by one is in `docs/os-files.md` (Japanese).

| Folder | Contents |
|---|---|
| `os/arch/aarch64/` | CPU-dependent parts: boot (boot.S), exception entry (vectors.S), exceptions, MMU, TLS, performance counters (pmu, perf), the debugger, thread switching, small CPU operations (cpu.h) |
| `os/board/` | The list of functions the kernel needs from a board (board.h) |
| `os/board/rpi3/` | Parts specific to the Zero 2 W (BCM2837): uart, usb, sd (sdhost), sdio and wifi, timer, irq, mailbox, led, rng, the GPU (qpu), waking and signalling cores (cores.c), the watchdog and reset (power.c), information from the firmware (info.c), the clock and wifi commands, the linker script, config.txt |
| `os/kernel/` | Memory, multicore, locks, running applications, services, the clock, logging, the watchdog, kernel commands (kcmd.c: run, cache, mem, reboot and so on; the shell calls them by name). It holds no peripheral addresses or assembly (checked by `tools/test/board_check.sh`) |
| `os/fs/` | VFS, the FatFs glue, SD card write collection |
| `os/net/` | lwIP glue, TCP, UDP and DNS APIs |
| `os/libc/` | C library glue, malloc (TLSF), POSIX additions, sockets, pthreads, OpenMP, signals, termios and more |
| `os/slimcc/` | Calling the built-in compiler (run, cc, the cache, Makefiles) |
| `os/api/` | The OS function table (`api.def`) and headers for applications (`include/`) |
| `cc/` | slimcc-a64 (compiler, assembler, linker) |
| `bin/`, `services/`, `lib/`, `samples/` | What goes into `/usr/bin`, `/usr/sbin`, `/usr/lib` and `/usr/share/samples` on the SD card |
| `third_party/` | picolibc, FatFs, lwIP, BearSSL, slimcc (the original), curl, mbedTLS, zlib, nghttp2, xz, zstd, ncurses, libevent, the Wi-Fi firmware and others (all unmodified, except where kept as patches) |
| `tools/` | Tools used on the Pi 5 (nos.py, tests, making SD card images, self-hosting) |
