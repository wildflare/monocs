# 2. Getting ready and first boot

[日本語](../../manual/02-setup.md) | English

## What you need

- A Raspberry Pi Zero 2 W and a microSD card
- A micro-B USB cable that carries data (used for both power and communication)
- A PC (Linux recommended)

## 1. Write the SD card

Get `monocs-VERSION-sdcard.img.xz` from the [Releases](https://github.com/wildflare/monocs/releases) and write it with "Use custom" in Raspberry Pi Imager. Everything on the card is erased.

To build it yourself, see [chapter 10](10-development.md).

## 2. Connect USB

Connect the **inner port marked "USB"** on the Zero 2 W to the PC. It also supplies the power. Leave the outer "PWR IN" port empty.

## 3. Prepare the PC (first time only)

Give the PC's USB Ethernet interface the address 192.168.7.1/24. On Linux with NetworkManager, a script in the repository does it.

```sh
sh tools/pi5/setup-usbnet.sh
```

You do not need this if you only use USB serial.

## 4. Log in

```sh
telnet 192.168.7.2
```

When you see `/root> `, it is ready. `help` lists the commands. For Wi-Fi, see [chapter 3](03-connect.md).

## The green LED

| LED | Meaning |
|---|---|
| Blinks once a second | Running |
| Blinks fast | Cannot read the SD card |
| Stays on, or stays off | Not booted ([chapter 11](11-troubleshooting.md)) |

## UART (optional)

Wires for watching the boot messages, or for when neither USB nor Wi-Fi works. The signals are 3.3 V, at 3 Mbps.

| Zero 2 W | Other side (a Pi 5, or a 3.3 V USB serial adapter) |
|---|---|
| Pin 8 (TXD) | RXD |
| Pin 10 (RXD) | TXD |
| Pin 6 (GND) | GND |

On a Pi 5, add `dtparam=uart0=on` to `/boot/firmware/config.txt` and run `picocom -b 3000000 /dev/ttyAMA0`.

## config.txt

It is in the root of the SD card. Do not remove `arm_64bit=1`, `os_prefix=boot/` and `kernel=kernel8.img`. `force_turbo=1` keeps the CPU at 1 GHz.
