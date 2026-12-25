# 14. Appendix

[日本語](../../manual/14-appendix.md) | English

## 14.1 Limits

| Item | Limit |
|---|---|
| Heap available to applications | About 400 MB (shared with the kernel) |
| Application stack | 8 MB (per core) |
| Applications running at once | 1 (`system()` can nest up to 8 levels) |
| Cores available to applications | 3 (when services are running) |
| pthread threads | 64 (2 of them get whole cores; the rest take turns on cores 1 and 2. Stacks of the extra threads come from the heap, by default 8 MB or 1/16 of the free memory, whichever is smaller) |
| Open files (including sockets and pipes) | 253 (fd 3–255) |
| Open folders | 32 |
| Linux-style sockets | 32 |
| TCP connections (including the services') | 16, each with a 64 KB receive buffer |
| UDP sockets | 8 |
| ssh connections | 3 (1 interactive shell) |
| telnet connections | 1 |
| File cache | Up to 4 MB per file, 64 MB in total |
| Pending writes | Up to 4 MB (written out after about 1 s) |
| One shell line (including continuation lines) | 8192 characters |
| Words in the shell | 65,536 |
| `{a,b}` expansion | 1,024 from one word |
| History | 200 lines |
| Kernel log | A 64 KB ring (/var/log/dmesg on the SD card is rewritten at 1 MB) |
| pthread keys | 64 |

## 14.2 What is missing

| Area | Missing |
|---|---|
| Processes | `fork` and `exec` (the functions exist but return ENOSYS), `&`, running another program at the same time in a pipe |
| Language | C++, parts of `long double`, integer complex numbers (`_Complex int`) and `_Imaginary` |
| Libraries | `dlopen` (always NULL), Chinese and Korean encodings and UTF-7 in `iconv` (Japanese, European encodings and Unicode are there), ncurses's panel, menu and form (ncurses itself is `-lncursesw`) |
| Network | Stateful DHCPv6, multicast sockets for applications, HTTP/3, TLS 1.3 in /usr/lib/tls (curl does support TLS 1.3), AF_UNIX SOCK_DGRAM and SOCK_SEQPACKET |
| SSH | Ed25519 host keys (Ed25519 keys for logging in do work), port forwarding |
| Hardware | An HDMI screen, a USB keyboard, Bluetooth, sound, GPIO interrupts |
| Files | Symbolic links, permissions, file systems other than FAT32 (such as ext4) |

## 14.3 Glossary

| Term | Meaning |
|---|---|
| Application | A program run from the shell (on core 0; one at a time) |
| Service | A program that keeps running in the background (on core 3) |
| OS API table | The list of OS functions applications can call (`os/api/api.def`). Addresses are looked up by name when linking |
| Compile cache | Compile results kept in `/var/cache/slimcc`. Makes the second and later runs fast |
| Self-hosting | Rebuilding Monocs itself (its C library and kernel) on Monocs |
| Standard kernel, slimcc build | The kernel built with slimcc-a64 (`build/kslim/kernel8.img`). Used normally |
| GCC build | A kernel built with GCC for comparison (`build/kernel8.img`) |
| Trial boot (tryboot) | Trying a new kernel for one boot only, and going back to the previous one if it cannot be confirmed |
| Watchdog | A timer that resets the machine when it hangs |
| Console tap | The mechanism that passes the shell's output to the telnet and ssh services |
| EL1 | An ARM privilege level (the OS level). On Monocs, applications run here too |
| SDHOST, EMMC | The SoC's two SD controllers. The SD card uses SDHOST; EMMC is used for the Wi-Fi chip |
| lwIP | The TCP/IP stack (third_party) |
| picolibc | The C library (third_party) |
| slimcc-a64 | The built-in compiler (`cc/`; rebuilt for AArch64 from slimcc) |
| slimld | Monocs's own linker |
| nos.py | The tool for operating the board from a Pi 5 |

## 14.4 Related documents

These are in Japanese.

| Document | Contents |
|---|---|
| [`docs/en/programming-guide.md`](../programming-guide.md) | A detailed guide to writing programs for Monocs (in English) |
| [`docs/en/qpu.md`](../qpu.md) | Computing on the GPU (QPU): OpenMP target and QPU assembly (in English) |
| [`docs/en/tutorial/`](../tutorial/README.md) | The tutorial (in English), from your first C program to LEDs, sensors, cores and the GPU |
| `docs/hardware-test.md` | The steps used when the board was first checked (LED, wiring) |
| `docs/resume.md` | Notes for resuming development |
| `docs/slimcc-codegen.md`, `slimcc-compile-speed.md` | Work on improving the compiler |
| `docs/memcpy.md` | Notes on the memcpy implementation |
| `tools/test/README.md` | The list of tests |
| `CLAUDE.md` | The full record of development history, measurements and bugs |
| `cc/UPSTREAM.md` | The slimcc the compiler is based on |
| `third_party/firmware/README.md` | The license of the Wi-Fi firmware |

## 14.5 Licenses

- **Monocs itself is under the MIT License** (`LICENSE` at the top of the repository, Copyright (c) 2026 asamizu).
  Anyone may use, modify and distribute it freely as long as the copyright notice and license text are kept. There is no warranty.
- Parts from other projects follow their own licenses (listed in `THIRD_PARTY.md`):
  slimcc (MIT; `cc/` is a modified slimcc and keeps the author's notice in `cc/LICENSE`), picolibc (BSD-style),
  FatFs (equivalent to 1-clause BSD), lwIP (3-clause BSD), BearSSL (MIT), curl (curl license), mbedTLS (Apache-2.0 or GPL-2.0-or-later), zlib, nghttp2 (MIT), MD4C (MIT), stb_image (public domain or MIT), XZ Utils, Zstandard,
  ncurses, libevent, the Wi-Fi firmware (Synaptics and Cypress permission to redistribute the binary; modification and
  disassembly are prohibited), and the Raspberry Pi firmware (Broadcom permission to redistribute).
- The kernel contains slimcc, picolibc, FatFs and lwIP, so when you distribute the kernel or an SD card image,
  distribute these license texts with it. The SD card image has them in `/usr/share/licenses/NAME/` (`tools/mksd.sh`).
