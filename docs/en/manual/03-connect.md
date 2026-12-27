# 3. Connecting

[日本語](../../manual/03-connect.md) | English

Every way leads to the same single shell. Over USB there is no password; over Wi-Fi you need one.

| Way | Command |
|---|---|
| **SSH** (recommended) | `ssh monocs@monocs.local` (over USB, `ssh monocs@192.168.7.2`) |
| telnet | `telnet 192.168.7.2` (not encrypted) |
| USB serial | `picocom /dev/serial/by-id/usb-Monocs_Monocs_console-if00` (leave with Ctrl-A, Ctrl-X) |
| UART | `picocom -b 3000000 /dev/ttyAMA0` |
| HTTP | `http://192.168.7.2/` in a browser (read and write files) |
| Web terminal | `http://192.168.7.2:22888/` in a browser (postty, below) |

Leave with `exit`.

## Wi-Fi

Write `/etc/wpa_supplicant.conf` and reboot; Monocs then connects by itself (2.4 GHz, WPA2).

```
country=JP
network={
    ssid="NAME"
    psk="PASSWORD"
}
```

You can write several `network` blocks. The one with the larger `priority=NUMBER` comes first.

```sh
wifi status                 # state and address
wifi scan                   # visible networks
wifi connect [SSID PASS]    # connect
wifi disconnect             # disconnect
```

## Password and keys

To log in over Wi-Fi, first log in over USB and set up one of these.

```sh
passwd                      # on Monocs. The user name is monocs
```

```sh
# On the PC. With a key you log in without a password (Ed25519, ECDSA, RSA)
ssh-keygen -t ed25519
scp ~/.ssh/id_ed25519.pub monocs@192.168.7.2:/tmp/key.pub
ssh monocs@192.168.7.2 'mkdir -p /root/.ssh; cat /tmp/key.pub >> /root/.ssh/authorized_keys'
```

After 5 failures in a row, logins are refused for 30 seconds.

## What you can do over SSH

Once your key is registered, you can leave out `monocs@`.

```sh
ssh monocs.local 'ls /root'         # one command
ssh -t monocs.local 'mi FILE'       # a program that uses the screen
scp FILE monocs.local:/tmp/         # send
sftp monocs.local
sshfs monocs.local:/ ~/monocs       # open it like a folder on the PC
```

- Up to 3 connections. Only one of them can be the interactive shell; if it is in use you are asked "Take it over?". `y` takes it over together with the running application.
- A half-typed line survives a lost connection: it is shown again when you reconnect, and does not run until you press Enter.
- While an application runs on the console, `ssh … 'command'` waits.
- This SSH server was written for Monocs. Do not expose it directly to the internet.

## HTTP

```sh
curl http://192.168.7.2/etc/services.txt                      # read
curl -T hello.c http://192.168.7.2/root/hello.c               # write
curl -X DELETE http://192.168.7.2/tmp/old.txt                 # delete
curl --digest -u monocs http://monocs.local/                  # over Wi-Fi
```

## Web terminal (postty)

It is in the Release image, and does not run until you start it.

```sh
passwd                     # if you have not set one yet; needed over USB as well
svc start /root/postty     # start it (port 22888; add -p PORT to change it)
svc stop postty            # stop it
```

- To start it at boot, remove the `# ` from `# /root/postty` in `/etc/services.txt`.
- `,files` opens a panel for uploading and downloading files.
- There is no encryption. The PC that runs the browser needs an internet connection (parts of the page are loaded from there).

## Terminal

Use an xterm-compatible UTF-8 terminal (Linux terminals, Windows Terminal and so on).
