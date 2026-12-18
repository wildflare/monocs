# 3. Connecting

[日本語](../../manual/03-connect.md) | English

Monocs has no screen and no keyboard, so you use it from a PC or a Pi 5. There are five ways to connect, and all of them reach the same shell
(characters typed anywhere go to the shell, and the shell's output appears on every connection).

| Connection | Wire | Password | Good for |
|---|---|---|---|
| USB serial | USB | None | One cable, ready right away |
| UART | 3 jumper wires | None | Seeing the boot messages, recovering from a broken kernel |
| telnet | USB or Wi-Fi | Required over Wi-Fi | Passes the window size. No encryption |
| **SSH** | USB or Wi-Fi | Required over Wi-Fi (password or key) | **The everyday choice.** Encrypted, and transfers files too |
| HTTP | USB or Wi-Fi | Required over Wi-Fi | Reading and writing files, browsing with a web browser |

## 3.1 USB serial

When you connect the Zero 2 W's "USB" port to a Pi 5, it appears on the Pi 5 under this name:

```
/dev/serial/by-id/usb-Monocs_Monocs_console-if00     (the same device as /dev/ttyACM0)
```

```sh
picocom /dev/ttyACM0        # quit with Ctrl-A, Ctrl-X
```

- The speed setting does not matter (it is USB). Data flows at about 16 MB/s.
- The window size is not passed on (serial has no way to do it, so Monocs asks the terminal). If you resize the window,
  applications are not told.
- The first second or so of the boot messages is not visible, because USB is not yet connected (you can read them later with `dmesg`).

## 3.2 UART

Wire it as in [chapter 2](02-setup.md), then on the Pi 5:

```sh
picocom -b 3000000 /dev/ttyAMA0
```

You see the boot messages from the very start, and it works even when USB and Wi-Fi are broken. You do not need it day to day.
The speed is always 3 Mbps (to change it, change `UART_BAUD` in the kernel).

## 3.3 USB Ethernet

When USB is connected, the Pi 5 also gets a network interface called `usb0`.

| | Address |
|---|---|
| Monocs | 192.168.7.2 |
| Pi 5 | 192.168.7.1 (set it with `sh tools/pi5/setup-usbnet.sh`) |

**Connections that arrive over USB are let in without a password** (the other end of the cable is your own machine).

```sh
ssh monocs@192.168.7.2      # SSH (any user name works)
telnet 192.168.7.2          # telnet (quit with Ctrl-], then quit)
curl http://192.168.7.2/    # HTTP
```

## 3.4 Connecting to Wi-Fi

The built-in Wi-Fi is 2.4 GHz with WPA2. Put the settings in `/etc/wpa_supplicant.conf`, in the same format as on Linux.

```
country=JP
network={
    ssid="your Wi-Fi name"
    psk="password"
    priority=1
}
```

- Set `country` to your own country code.
- You can write as many `network={ … }` blocks as you like. Among the visible networks, Monocs connects in order of larger `priority`, then stronger signal.
- For an open network, write `key_mgmt=NONE`. Non-ASCII SSIDs work too.
- When this file exists, **Monocs connects automatically about 10 s after boot** (the `wifid` service). If the connection drops, it reconnects after 3 s;
  if it cannot connect, it retries every 30 s.
- The address comes from DHCP. It can change, so it helps to give it a fixed address in your router. With mDNS you can also use the name `monocs.local`
  (change the name with `/etc/hostname`).

To operate Wi-Fi by hand, use the `wifi` command.

```
wifi status                    # whether it is connected, the address, the signal strength
wifi scan                      # list the visible networks
wifi connect                   # connect using the settings file
wifi connect SSID PASSWORD     # connect with a name and password given directly
wifi disconnect                # disconnect (no automatic reconnecting until the next wifi connect)
```

To write the file, connect over USB and run `nano /etc/wpa_supplicant.conf` (an editor), or send it from a Pi 5
(`python3 tools/uart/nos.py push wpa_supplicant.conf /etc/wpa_supplicant.conf`).
You can also put the SD card in a PC and write `etc/wpa_supplicant.conf` directly.

## 3.5 A password for connecting over Wi-Fi

**Connections that arrive over Wi-Fi are refused without a password or a key** (so that other machines on the same Wi-Fi cannot get in).

In the Monocs shell (over USB or serial):

```
passwd              # set a password (what you type is not shown). The user name is monocs
passwd NAME         # change the user name too (there is only one user)
passwd -d           # delete it (passwords over Wi-Fi for HTTP, telnet and SSH are refused from then on)
```

- What is saved is one line in `/etc/htdigest` (`NAME:Monocs:MD5(…)`); the password itself is not stored.
- telnet, HTTP and SSH use the same password.
- After 5 wrong attempts in a row, that service refuses connections over Wi-Fi for 30 s.

## 3.6 SSH (the everyday way)

Below, ADDRESS is Monocs's Wi-Fi address (shown by `wifi status`), or `monocs.local`.

```sh
ssh monocs@ADDRESS                                    # with the password
ssh -i ~/.ssh/id_ed25519_monocs monocs@ADDRESS        # with a key
```

If you add this to `~/.ssh/config` on your PC, `ssh monocs` is enough.

```
Host monocs
    HostName ADDRESS
    User monocs
    IdentityFile ~/.ssh/id_ed25519_monocs
```

What you can do:

| Use | Example |
|---|---|
| An interactive shell | `ssh monocs` |
| One command | `ssh monocs 'ls /root'` (the exit status is that command's) |
| Sending and fetching files | `scp FILE monocs:/tmp/`, `scp monocs:/var/log/dmesg .` |
| Working with files | `sftp monocs` |
| Monocs's files as a folder on your PC | `sshfs monocs:/ ~/monocs` (unmount with `fusermount -u ~/monocs`). You can open Monocs's files directly in your PC's editor |
| Windows | Windows's `ssh`, WinSCP or FileZilla (SFTP) |

- Up to 3 connections at once, of which only one can be an interactive shell (there is only one shell).
- If you log in while the interactive shell is used by another connection (one left over without closing, another PC, or telnet),
  Monocs asks "Take it over? … [y/N]". Answer y to take over the screen (like `tmux attach`). The old connection is
  told "another session took over the console" and closed. A running application (mi, Telescope and so on) keeps running and is
  redrawn on the new terminal. The terminal settings the application was using (mouse, bracketed paste, keys with Alt and so on) are sent again to the new terminal. When you reconnect normally after closing the old connection, a running application is redrawn in the same way. At the shell, a half-typed line comes back too. Answer N (or any other key) to refuse. telnet works the same way.
- The `ssh monocs 'COMMAND'` form runs when the shell is waiting at its prompt. If an application (such as `top`) is running in the interactive shell,
  the command waits until it ends (after 2 s you are told "waiting for 'top' …").
- To leave, type `exit` (or Ctrl-D at the start of a line).
- Algorithms: key exchange curve25519-sha256, host key ecdsa-sha2-nistp256, cipher aes128-ctr, hmac-sha2-256. OpenSSH connects with its default settings.
- This is Monocs's own implementation and has not been reviewed by security experts. Use it inside your home LAN, and do not expose it directly to the Internet.

## 3.7 Registering an SSH key

This lets you log in without typing a password. On the Pi 5 (or PC), create a key:

```sh
ssh-keygen -t ed25519 -f ~/.ssh/id_ed25519_monocs     # Ed25519. ECDSA (-t ecdsa -b 256) and RSA (2048 bits or more) also work
```

Add the public key (the one line in `~/.ssh/id_ed25519_monocs.pub`) to `/root/.ssh/authorized_keys` on Monocs.
Over USB you can do it like this:

```sh
scp ~/.ssh/id_ed25519_monocs.pub monocs@192.168.7.2:/tmp/key.pub
ssh monocs@192.168.7.2 'mkdir -p /root/.ssh; cat /tmp/key.pub >> /root/.ssh/authorized_keys'
```

The usable key types are Ed25519, ECDSA (nistp256) and RSA (2048 bits or more). When you log in with a public key, the user name is not checked.

## 3.8 telnet

```sh
telnet 192.168.7.2       # over USB (straight to the shell)
telnet ADDRESS           # over Wi-Fi (asks "Monocs login:" and "Password:")
```

- The window size is passed on (applications are told when you resize the window).
- **Nothing is encrypted.** Over Wi-Fi, the password and the screen travel through your home Wi-Fi as they are. Use SSH instead.
- With Windows's `telnet.exe`, screens such as mi's are garbled (a terminal program such as RLogin works correctly).

## 3.9 Reading and writing files over HTTP

The `httpd` service serves the files on the SD card over HTTP.

```sh
curl http://192.168.7.2/etc/services.txt                    # read (a folder gives an HTML listing; works in a web browser too)
curl -T hello.c http://192.168.7.2/root/apps/hello.c        # write (PUT; creates folders too)
curl -X DELETE http://192.168.7.2/tmp/old.txt               # delete
curl --digest -u monocs http://ADDRESS/etc/services.txt     # over Wi-Fi (digest authentication)
```

Special paths:

| Path | Contents |
|---|---|
| `/.status` | Whether an application is running (`app 0|1`), whether a telnet or ssh connection is open (`remote 0|1`), the last exit status |
| `/.log` | The kernel log (the same as `dmesg`) |
| `/.sdcard/fat.img` | The whole SD card partition (for diagnosing and repairing damage: [chapter 11](../../manual/11-troubleshooting.md), Japanese) |

## 3.10 About terminal programs

Monocs treats the terminal as xterm (`TERM=xterm-256color`) with UTF-8. Use an xterm-compatible terminal, such as a Linux terminal,
Windows Terminal or RLogin. Japanese and other non-ASCII text can be displayed and typed.
