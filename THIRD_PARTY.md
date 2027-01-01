# Third-party components

English | [日本語](THIRD_PARTY.ja.md)

Monocs itself is under the MIT License (`LICENSE`, Copyright (c) 2026 asamizu). The components below follow their own licenses.
Of these, slimcc (`cc/`), picolibc, FatFs and lwIP are inside the kernel (`kernel8.img`) and the SD card image.
On the SD card, BearSSL goes in `/usr/lib/bearssl`, mbedTLS in `/usr/lib/mbedtls`, zlib in `/usr/lib/z`, nghttp2 in `/usr/lib/nghttp2`, MD4C in `/usr/lib/md4c`, stb_image in `/usr/lib/stb_image`, raylib in `/usr/lib/raylib`, libcurl in `/usr/lib/curl`, the curl command in `/usr/bin/curl`, libpcap in `/usr/lib/pcap`, tcpdump in `/usr/bin/tcpdump`, jq in `/usr/bin/jq`, libevent in `/usr/lib/event`, ncurses in `/usr/lib/ncursesw`, XZ Utils in `/usr/lib/lzma` and `/usr/lib/xzcli`, Zstandard in `/usr/lib/zstd` and `/usr/lib/zstdcli` (all as source), awk in `/usr/bin/awk` (as source), and the Wi-Fi firmware in `/usr/lib/firmware/brcm`.
The SD card image contains each license text in `/usr/share/licenses/NAME/` (`tools/mksd.sh`).

The editor mi and the file manager fd are separate projects by the same author, under the same MIT License as Monocs (Copyright (c) 2026 asamizu). They go into the SD card image as source, together with their `LICENSE`, at `/usr/bin/mi` and `/root/apps/fd` (fd only in the Release image).
They are copied, when the image is built, from the folders named by `MI_SRC` in the Makefile and `FD_SRC` in `tools/port/apps.sh`. They are not in the repository, so if those folders are absent, the image is built without them.

The Release image also contains [postty](https://github.com/wildflare/postty), the web terminal by the same author (MIT), as source in `/root/postty` together with its `LICENSE`. The license of the font glyph in its page is `/root/postty/web/css/OFL.txt` (SIL Open Font License).

The Release image (`make sdimage-release`; `docs/release.md`) also contains the editor GNU nano 9.3. nano is GPLv3. It is placed as source in `/root/apps/nano`, together with its license text `COPYING` (`tools/port/nano.sh` downloads it from gnu.org and checks the signature; it is not in the repository). nano is only placed alongside as a separate program; Monocs itself stays under the MIT License.

| Component | Location | License | License text |
|---|---|---|---|
| slimcc (the base of the compiler slimcc-a64) | `cc/` (modified), `third_party/slimcc` (original) | MIT (Copyright (c) 2019 Rui Ueyama, 2023-2026 Hsiang-Ying Fu) | `cc/LICENSE` |
| picolibc (C library) | `third_party/picolibc` | BSD-style (several, per file) | `third_party/picolibc/COPYING.picolibc` |
| FatFs (FAT file system) | `third_party/fatfs` | The FatFs license (equivalent to 1-clause BSD) | `third_party/fatfs/LICENSE.txt` |
| lwIP (TCP/IP) | `third_party/lwip` | 3-clause BSD | `third_party/lwip/COPYING` |
| BearSSL (TLS and cryptography) | `third_party/bearssl` | MIT | `third_party/bearssl/LICENSE.txt` |
| curl and libcurl (8.24.0; HTTP, HTTPS and other transfers; replaced Monocs's own small curl on 2026-12-13) | `third_party/curl` (unmodified; configure and the version number are handled by `tools/curl/mkcurl.sh`) | The curl license (MIT-style) | `third_party/curl/COPYING` |
| Mbed TLS (TLS and cryptography; 3.6.8, long-term support; curl's TLS) | `third_party/mbedtls` (unmodified; configuration in `lib/mbedtls/mbedtls_config.h`) | Apache-2.0 or GPL-2.0-or-later (Monocs uses it under Apache-2.0) | `third_party/mbedtls/LICENSE` |
| zlib (compression and decompression; 1.4; curl's `--compressed` and `-lz`) | `third_party/zlib` (unmodified; `tools/tls/mklib.sh` makes the same change to zconf.h as zlib's configure) | The zlib license | `third_party/zlib/LICENSE` |
| nghttp2 (HTTP/2; 1.72.0; curl's HTTP/2 and `-lnghttp2`) | `third_party/nghttp2` (unmodified; only `lib/` is used; `tools/tls/mklib.sh` fills in the version in nghttp2ver.h as its configure does) | MIT | `third_party/nghttp2/COPYING` |
| MD4C (Markdown parser; 0.6.0; `mdv` and `-lmd4c`) | `third_party/md4c` (unmodified; only `src/` is used) | MIT | `third_party/md4c/LICENSE.md` |
| stb_image (picture loader; 2.34, nothings/stb 1da9ade1; `mdv` and `-lstb_image`) | `third_party/stb_image` (unmodified) | Public domain or MIT | The end of `third_party/stb_image/stb_image.h` |
| raylib (2D and 3D graphics for C; 6.2; `-lraylib`) | `third_party/raylib` (unmodified; `tools/raylib/mkraylib.sh` applies `third_party/patches/raylib/0001-monocs.patch` when it copies the source; the part that draws in a terminal is Monocs's own `lib/raylib/`) | zlib | `third_party/raylib/LICENSE` (the single-file libraries in `src/external/` that raylib includes carry their own licenses, public domain, MIT or similar, in each file) |
| libpcap (packet capture; 1.11.1; `-lpcap`) | `third_party/libpcap` (unmodified; the platform part is Monocs's own `lib/pcap/pcap-monocs.c`; `tools/tcpdump/mktcpdump.sh` runs autoconf, configure, bison and flex) | 3-clause and 4-clause BSD and similar (stated in each file; the grammar.c that bison generates is GPL with the bison exception) | `third_party/libpcap/LICENSE` |
| tcpdump (4.99.7) | `third_party/tcpdump` (unmodified; built without libcrypto, so ESP is not decrypted) | 3-clause and 4-clause BSD and similar (stated in each file) | `third_party/tcpdump/LICENSE` |
| jq (JSON processor; 1.8.2) | `third_party/jq` (unmodified; `tools/jq/mkjq.sh` runs autoconf and configure; includes decNumber for decimal arithmetic) | MIT (decNumber: the ICU license) | `third_party/jq/COPYING`, `third_party/jq/vendor/decNumber/ICU-license.html` |
| Oniguruma (regular expressions, used by jq; the version jq 1.8.2 points to) | `third_party/oniguruma` (unmodified) | 2-clause BSD | `third_party/oniguruma/COPYING` |
| libevent (event library; 2.1.12) | `third_party/libevent` (unmodified) | 3-clause BSD | `third_party/libevent/LICENSE` |
| ncurses (terminal screen library; 6.6; v6_6 of the author's official repository ThomasDickey/ncurses-snapshots, checked to be identical to the GNU release) | `third_party/ncurses` (unmodified; configure and generated sources by `tools/ncurses/mkncurses.sh`) | X11-style (equivalent to MIT) | `third_party/ncurses/COPYING` |
| XZ Utils (xz, unxz, xzcat and liblzma; 5.8.5) | `third_party/xz` (unmodified; config.h and the file lists in `lib/lzma` and `lib/xzcli`) | liblzma is 0BSD. The xz command is 0BSD, with some parts GPLv2+ and LGPLv2.1+ | `third_party/xz/COPYING`, `COPYING.0BSD`, `COPYING.GPLv2` |
| Zstandard (zstd, unzstd, zstdcat and libzstd; 1.6.0) | `third_party/zstd` (unmodified) | 3-clause BSD or GPLv2 (dual license) | `third_party/zstd/LICENSE`, `COPYING` |
| Telescope (Gemini and Gopher browser; 0.11; not on the image) | `third_party/telescope` (unmodified; `tools/port/telescope.sh` applies the patches in `third_party/patches/telescope/` to a copy) | ISC and others (at the top of each file) | `third_party/telescope/LICENSE` |
| The One True Awk (awk; the upstream bsd-features version 20250804, copied from FreeBSD's contrib/one-true-awk (b45a181a); upstream github.com/onetrue-awk/awk could not be fetched on 2026-11-27) | `third_party/awk` (unmodified) | Lucent Technologies permission (equivalent to MIT) | `third_party/awk/LICENSE` |
| FreeBSD grep (grep; "2.6.0-FreeBSD", usr.bin/grep of freebsd-src a74c77cc) | `third_party/grep` (unmodified; port files in `tools/grep`) | 2-clause BSD | `third_party/grep/LICENSE` |
| Wi-Fi firmware (CYW43436s) | `third_party/firmware` | Synaptics and Cypress permission to redistribute the binary (modification and disassembly prohibited) | `third_party/firmware/brcm/LICENCE.cypress`, `LICENCE.synaptics`, `third_party/firmware/README.md` |
| Raspberry Pi firmware and device trees | The root of the SD card and `/boot` (copied from `/boot/firmware` of the Pi 5 that builds the image; not in the repository) | Broadcom permission to redistribute | `/boot/LICENCE.broadcom` |
| GNU nano (editor; 9.3; Release image only) | `/root/apps/nano` on the SD card (as source; `tools/port/nano.sh`; not in the repository) | GPLv3 | `/root/apps/nano/COPYING` |
| LibreQuake (game data; v0.09-beta, lite edition; one video only) | `docs/images/quake.webp` (the data is in neither the repository nor the image; `tools/port/quake.sh` downloads it) | BSD 3-clause | `id1/docs/COPYING` in the release archive at https://github.com/lavenderdotpet/LibreQuake |
| MicroPython (1.29.0; Release image only) | `/root/apps/micropython` on the SD card (as source; the settings, threads and `machine` come from `tools/port/micropython/`; `tools/port/micropython.sh`; not in the repository) | MIT. Inside it, littlefs and re1.5 are 3-clause BSD, FatFs is equivalent to 1-clause BSD, uzlib is zlib, and Berkeley DB 1.xx is BSD | `/root/apps/micropython/LICENSE`, `LICENSE.micropython-lib`, `lib/berkeley-db-1.xx/README.Impt.License.Change`, and the head of each source |
| CA certificates | `/etc/ssl/certs/ca-certificates.crt` on the SD card (copied from the machine that builds the image; not in the repository) | The Mozilla list (MPL 2.0) | Debian's ca-certificates |
