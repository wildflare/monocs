# 5. Files and folders

[日本語](../../manual/05-files.md) | English

`/root` is yours; `/usr` comes with Monocs and is replaced by updates.

| Folder | Contents |
|---|---|
| `/root` | Home |
| `/root/apps` | Your commands. Anything here runs by its name |
| `/tmp` | Scratch space. **Emptied at every boot** |
| `/etc` | Settings (below) |
| `/usr/bin`, `/usr/sbin` | Commands and services (as C sources) |
| `/usr/lib`, `/usr/include` | Libraries and headers |
| `/usr/share/samples`, `/usr/share/doc/monocs` | Samples, and this manual (read it with `mdv`) |
| `/usr/src/kernel` | The sources of Monocs itself |
| `/boot` | The kernel |
| `/var/log` | Logs |

| Setting | Contents |
|---|---|
| `/etc/services.txt` | Services started at boot |
| `/etc/wpa_supplicant.conf` | Wi-Fi |
| `/etc/htdigest` | The password (made by `passwd`) |
| `/etc/hostname` | The name (`NAME.local`) |

## Powering off

What you write goes to the SD card together, about 1 second later. **Type `poweroff` and wait until the LED goes out** before you cut the power.
`sync` writes everything at once.

## FAT32 rules

- Upper and lower case are the same. There are no permissions and no links.
- Times are in steps of 2 seconds.
- `ls -a` shows hidden files. `fatattr` changes the attributes.

## Reading the card on a PC

Power off, put the SD card in a PC, and you can read and write it as ordinary FAT32.

## When the card is full

A failed write prints "No space left on device" and the exit status is not 0. `df` shows the free space. `cache clear` deletes the compile cache (programs are just compiled again the next time). The cache stops growing when less than 4 MB is free.

## Using all of a large card

The partition of the image is 128 MB. To enlarge it, copy the files to a PC, enlarge the partition, format it again with `mkfs.vfat -F 32 -s 64`, and copy the files back. Without `-s 64` (32 KB clusters) the boot takes several seconds longer.
