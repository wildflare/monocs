# 5. Files and folders

[日本語](../../manual/05-files.md) | English

## 5.1 What the folders are for

The folder layout follows Linux (the FHS). It is enough to remember that **`/usr` is what comes with Monocs (replaced by updates),
and `/root` is yours**.

| Folder | Contents |
|---|---|
| `/boot` | The kernel (`kernel8.img`), its table of function names (`kernel8.sym`), device trees, `overlays/`. Normally left alone |
| `/` (files at the root) | `config.txt` (boot settings). `bootcode.bin`, `start.elf` and `fixup.dat` are the firmware and have the hidden attribute |
| `/usr/bin` | The commands that come with Monocs (ls, cat, less, grep, curl, gpio, top …), as C source |
| `/usr/sbin` | The services (httpd, telnetd, sshd, wifid, sntp), as C source |
| `/usr/lib` | Shared libraries (gpio, i2c, spi, pwm, softuart, tls, bearssl, inflate, event (libevent), qpu and others), `slimcc/include` (the compiler's headers), `firmware/brcm` (the Wi-Fi firmware) |
| `/usr/include` | Headers for applications (the C library, `monocs.h` and others; curses is in /usr/lib/ncursesw) |
| `/usr/share/samples` | Sample programs |
| `/usr/share/doc/monocs` | This documentation (read it with `mdv`) |
| `/usr/src/kernel` | The complete source of Monocs itself (the material for rebuilding the kernel on Monocs) |
| `/etc` | Settings (table below) |
| `/root` | Home (`$HOME`). `.profile`, `.shell_history`, `.ssh/authorized_keys`, `.local/` |
| `/root/apps` | Your own applications (on the PATH, so they run by name: mi, fd, lua, vim, sqlite3, qjs and so on) |
| `/root/work` and the like | Programs you are trying out (folders you create, with any name: [chapter 6](06-programs.md), 6.2) |
| `/tmp` | For temporary work. **Emptied at every boot** |
| `/var/cache/slimcc` | The compile cache |
| `/var/cache/tls` | A cache of the parsed certificate authorities |
| `/var/log` | The kernel log (`dmesg`, `dmesg.1` from the previous boot, `dmesg.crash` after a hang) |

### Settings files in /etc

| File | Contents |
|---|---|
| `/etc/services.txt` | Services started at boot ([chapter 7](07-services.md)) |
| `/etc/wpa_supplicant.conf` | Wi-Fi networks ([chapter 3](03-connect.md)) |
| `/etc/htdigest` | The user name and password for logging in over Wi-Fi (made with `passwd`) |
| `/etc/hostname` | The name used for mDNS (`NAME.local`); `monocs` if the file does not exist |
| `/etc/ssh/monocs_host_key` | The SSH host key (created at the first boot) |
| `/etc/ssl/certs/ca-certificates.crt` | Certificate authorities for HTTPS |
| `/etc/fake-hwclock.data` | The last remembered time (a provisional time after a reboot until it is set from the network) |

## 5.2 What FAT32 is like

The SD card uses FAT32. How it differs from Linux file systems:

- **Upper and lower case are not distinguished** (`README` and `readme` are the same file).
- There are no permissions, owners or executable bits (`chmod` does nothing).
- There are no symbolic links or hard links.
- Dates range from 1980 to 2107, in 2-second steps.
- There are FAT attributes (hidden, read-only, system, archive). `ls` shows files with the hidden attribute only with `-a`.
  Change attributes with `fatattr +h FILE` and `fatattr -h FILE`.
- Up to 253 files can be open at once, counting sockets and the like (fd 3–255).

`/dev/null` can be opened (writes are discarded; reads end immediately). `/dev/tty` is the terminal. There are no other `/dev` entries.

## 5.3 Reads are fast, writes are a little delayed

- **Reading**: files opened read-only (up to 4 MB) are kept in memory (up to 64 MB in total). Reading headers and the like
  again and again does not touch the SD card. "file cache" in `mem` shows how much is cached.
- **Writing**: what you write is first collected in memory and written to the SD card **about 1 s after the first write**, and on
  `sync`, `fsync`, `reboot` and `poweroff`. A single write to an SD card is slow, so collecting writes makes them tens of times faster.
  Writes are not waited for when an application ends (as on Linux; an editor that saves and quits returns immediately).
  The unwritten part of a file that has been deleted or replaced is never written to the SD card (a temporary file that is written and then deleted never reaches the card).
  The "write-back" line of `mem` shows how much is pending and how much was dropped because the files were deleted.

## 5.4 How to turn it off

**Writes can be delayed by up to about 1 s**, so if you cut the power during that time, those writes are lost.

- The safest: **`poweroff`** (it writes everything and stops. Once the LED goes off you can cut the power. To start again, power it off and on).
- If it has been idle for a few seconds, cutting the power is fine.
- If in doubt, run `sync` first.
- From a Pi 5: `python3 tools/uart/nos.py poweroff`.

`reboot` writes everything and then restarts.

## 5.5 Working with files

The commands are the same as on Linux (`ls`, `cat`, `cp -r`, `mv`, `rm -rf`, `mkdir -p`, `rmdir`, `touch`, `df -h`, `less`, `grep`, `head`, `tail`, `wc`, `tar`, `gunzip`, `xz`, `zstd`).
`ls` looks like GNU ls (`-l`, `-a`, `-h`, `-1`; folders in blue).

To exchange files with a PC, use scp, sftp, sshfs or HTTP ([chapter 3](03-connect.md)).

## 5.6 Looking at the SD card on a PC

Put the SD card in a PC and it reads and writes like any FAT32 drive (you can edit `config.txt`, `etc/wpa_supplicant.conf`,
`boot/kernel8.img` and so on directly). Monocs does not know about changes made by other machines, so **turn Monocs off before**
removing or inserting the card, and boot it again after putting the card back.

## 5.7 Growing the partition

The image from `make sdimage` is 64 MB. To use the whole of a large card, on a Pi 5:

1. Copy all the files out and keep them (`mcopy` from `mtools`; note the hidden attributes too).
2. Grow partition 1 to the end of the card and recreate it with `mkfs.vfat -F 32 -s 64` (32 KB clusters).
3. Copy the files back and set the hidden and system attributes on `bootcode.bin`, `start.elf` and `fixup.dat` again.

This was done on the developer's 32 GB card on 2026-11-20 (a 28.9 GB partition). The detailed steps are in `CLAUDE.md` (Japanese), under "SD カードの FAT を広げた".

Use fairly large clusters (32 KB). At every boot the firmware (start.elf) takes time proportional to the size of the FAT to open the partition: with a 28.9 GB partition and 4 KB clusters (a 30 MB FAT) it took about 4 s, with 32 KB clusters (3.8 MB) about 0.5 s (measured on 2026-12-05 from the firmware's log on the UART). In exchange, even small files take 32 KB (with 8,000 files on the board, the space used went from 149 MB to 348 MB).
