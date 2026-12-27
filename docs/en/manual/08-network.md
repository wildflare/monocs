# 8. Network

[日本語](../../manual/08-network.md) | English

| Interface | Address |
|---|---|
| USB (usb0) | 192.168.7.2 (the other side is 192.168.7.1) |
| Wi-Fi (wlan0) | Given by the router. IPv6 is automatic too |
| Itself (lo) | 127.0.0.1 |

You can connect with the name `monocs.local`. Change the name in `/etc/hostname`.

## Looking around

```sh
ip -br a                       # addresses
ping -c 3 example.com
host example.com               # look up a name
ss -a                          # connections and listeners
nc HOST PORT                   # connect (-l to listen)
tcpdump -n -i wlan0 not port 22    # watch the traffic (-w FILE saves it)
wifi status                    # signal and DNS
```

## curl

This is the real curl (HTTPS, HTTP/2, FTP and more), used as on Linux. The first run takes about a minute to compile.

```sh
curl -LO https://example.com/file.tar.gz
curl -sL URL | tar xz
curl -s https://api.github.com/repos/jqlang/jq | jq .stargazers_count    # pick a value out of JSON
```

## Time

The service sntp sets it by itself. `date` shows it and `date -z +0900` changes the time zone. HTTPS does not connect until the time is set.

## Listening ports

22 (ssh), 23 (telnet), 80 (HTTP). Over Wi-Fi they need the password. IPv6 connections from outside the LAN are not accepted.

## From a program

The same sockets, `select`, `poll`, `epoll` and `getaddrinfo` as Linux: IPv4, IPv6 and AF_UNIX (SOCK_STREAM). There are simple functions too.

```c
#include <monocs.h>
int c = monocs_tcp_connect("example.com", 80, 5000);   // wait up to 5 seconds
monocs_tcp_send(c, req, len, 5000);
int n = monocs_tcp_recv(c, buf, sizeof buf, 5000);
monocs_tcp_close(c);
```

See `/usr/share/samples/http_get.c` and `tcp_echo.c`.

## Speed and power saving

USB carries about 15 MB/s, Wi-Fi 2 to 5 MB/s. `wifi pm 2` saves power, but the first response after an idle time comes 0.1 to 0.2 seconds later (it resets at a reboot).
Because of the 2.4 GHz radio, Wi-Fi occasionally stops for about a second.
