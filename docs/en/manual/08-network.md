# 8. Network

[日本語](../../manual/08-network.md) | English

## 8.1 Interfaces and addresses

| Interface | Monocs | Other side | Used for |
|---|---|---|---|
| USB Ethernet (CDC-ECM, usb0) | 192.168.7.2 (fixed) | 192.168.7.1 on the PC or Pi 5 | Development (no password) |
| Built-in Wi-Fi (wlan0) | From DHCP | Your home LAN and the Internet | Using it without a cable, going online |
| Loopback (lo) | 127.0.0.1/8 | Monocs itself | Programs talking to each other on the same machine |

- IPv4 and IPv6 both work. IPv6 is used both for connecting outward and for connections from inside the LAN (see "IPv6" below).
- Traffic to 127.0.0.1 (`localhost`), to any other 127.x.x.x address and to Monocs's own addresses is looped back inside Monocs (as on Linux). Applications can connect to their own services (`curl http://127.0.0.1/` reaches httpd, for example) or connect threads of the same application. Looped-back connections come from programs inside Monocs, so, as with USB, no password is asked.
- When both are connected, the outside world (the Internet) is reached through Wi-Fi.
- The TCP/IP stack is lwIP. Use `usb` (the USB side and the list of TCP connections) and `wifi status` to see its state.
- For interfaces, addresses and routes, use `ip addr`, `ip link` and `ip route` (the same format as Linux's iproute2; `-br` for a short form, `-s` for counters).
  To check whether a host is reachable, use `ping HOST` (the same as Linux's iputils: `-c`, `-i`, `-W`, `-w`, `-s`, `-t`, `-q`; stopping with Ctrl-C prints the statistics).

```sh
ip -br a                 # lo  UNKNOWN  127.0.0.1/8 / usb0  UP  192.168.7.2/24 / wlan0  UP  192.168.1.50/24
ip route                 # default via 192.168.1.1 dev wlan0 proto dhcp src 192.168.1.50
ping -c 3 example.com
```

  (The Wi-Fi addresses above are examples.) `ip` only shows things; addresses and routes cannot be changed (add and del give "Operation not supported"). Names are not
  reverse-resolved, so `ping` reply lines always show addresses.

**IPv6** (2026-12-22): if your Internet connection and router support IPv6, Monocs gets an address automatically when Wi-Fi connects (it is
built from the router's advertisements; there is nothing to configure). `curl`, `ping`, `nc`, `host` and the sockets of your own programs can use it, and
when the Internet is reachable over IPv6, IPv6 is tried first.

```
ip -6 addr                  # the addresses (those starting with fe80:: work only inside that LAN)
ping -6 -c 3 example.com
curl -6 https://example.com/
```

- The ssh, telnet and HTTP services accept both IPv4 and IPv6. The password rules are the same (none from USB, asked from Wi-Fi).
  `monocs.local` is the easiest way to connect; with an address, write `ssh fe80::…%wlan0` or `curl 'http://[address]/'`.
- Depending on the router's settings, an IPv6 address can be reached directly from the Internet. Monocs therefore drops, at the entrance, new
  TCP connections and UDP from hosts it has not sent to, when they arrive over Wi-Fi from outside the LAN (pings are answered). `usb`
  shows how many were dropped.
- The second half of the Wi-Fi address is random and changes at every boot, so that the MAC address is not shown to the hosts you talk to.
- DNS servers are taken from DHCP (IPv4), router advertisements (RDNSS) and DHCPv6. `wifi status` lists them in the order they are
  asked (IPv4 first). On a network without IPv4, name lookup, `curl` and time setting still work.
- `wifi ipv4 off` turns off IPv4 on Wi-Fi so that you can try an IPv6-only state (`wifi ipv4 on` or a reboot brings it back; ssh sessions
  over IPv4 are cut). DHCPv6 that hands out addresses (stateful) is not supported.

## 8.2 Names (DNS) and time (NTP)

- The DNS server comes from Wi-Fi's DHCP. Look up names with `host example.com` (the output matches Linux's host).
- The `sntp` service sets the clock. It asks the Pi 5 (chrony at 192.168.7.1) and `2.pool.ntp.org` at the same time and uses the first answer
  (within about 17 s of boot). Until then, the last remembered time (`/etc/fake-hwclock.data`) is used provisionally (`date` marks it as an estimate).
- The time zone is `-z +0900` (on the sntp line in `/etc/services.txt`). You can also change it with `date -z +0900`.
- HTTPS does not connect until the clock is set (certificate validity cannot be checked otherwise).
- **Running a command directly over ssh**: `ssh monocs.local 'ls /'` returns the output and the exit status. For programs that use the
  screen (mi, fd, top and so on), add `-t` as on Linux: `ssh -t monocs.local 'mi FILE'` (typing non-ASCII text, resizing and Ctrl-C work as in a login).
- **mDNS (2026-12-18)**: from a PC or Pi 5 you can reach Monocs by the name `monocs.local` (`ssh monocs.local`, `http://monocs.local/`).
  The name stays the same even when the Wi-Fi address changes through DHCP. Monocs answers on both the USB and the Wi-Fi interface with that interface's address.
  It also announces the ssh (`_ssh._tcp`) and HTTP (`_http._tcp`) services (they show up in avahi-browse and the like).
  - The name is the first line of `/etc/hostname` (as on Linux; letters, digits and `-`), or `monocs` if there is none. Reboot after changing it.
    `hostname`, `gethostname` and the name sent with DHCP are the same.
  - If another machine already has the name, Monocs switches to `NAME-2.local` or similar and writes this to `dmesg`.
  - Monocs can also look up `.local` names, as in `host pi-5.local`.
  - Windows 10 and later, macOS and Linux (avahi and nss-mdns) resolve `.local` names out of the box.

## 8.3 curl

This is the real curl 8.24.0 (since 2026-12-13; before that it was a small one of Monocs's own). Its options, output and exit status are the same as Linux's curl.
TLS is mbedTLS 3.6 (TLS 1.2 and 1.3), and certificates are checked against `/etc/ssl/certs/ca-certificates.crt`. Over https, HTTP/2 is used when the server supports it (nghttp2; `--http1.1` turns it off; the same as Linux).

```sh
curl https://example.com/                 # fetch
curl -o file.tar.gz -L https://…           # save to a file, follow redirects
curl -sL https://…/x.tar.gz | tar xz      # fetch and extract
curl -I URL                                # headers only
curl -X POST -H 'Content-Type: application/json' -d '{"a":1}' URL
curl --json '{"a":1}' URL                  # send JSON
curl -F file=@a.txt URL                    # send a file as a form
curl -s -o /dev/null -w '%{http_code}\n' URL   # just the status code
curl --compressed URL                     # receive gzip or deflate and decompress
curl -T hello.c ftp://…                    # FTP and others too
```

Supported: http, https, ftp, ftps, file, dict, gopher, gophers, imap, pop3, smtp (and their s variants), mqtt, rtsp, telnet, tftp, ws, wss.
Not supported: HTTP/3, brotli and zstd compression (gzip and deflate are decompressed with zlib), IDN (non-ASCII domain names), ssh (scp and sftp).
The very first run compiles libcurl, mbedTLS, nghttp2 and so on (about 370 files) and takes about a minute; after that, curl runs from the cache.

C programs can use libcurl (`-lcurl`, `#include <curl/curl.h>`; as on Linux).

```sh
run -lcurl get.c https://example.com/      # in a Makefile: LDLIBS = -lcurl
```

For compression and decompression there is zlib 1.4 (`-lz`, `#include <zlib.h>`; as on Linux). For TLS and cryptography alone there is mbedTLS (`-lmbedtls`; Linux's `-lmbedx509` and `-lmbedcrypto` are the same thing; `#include <mbedtls/ssl.h>`, `<psa/crypto.h>`).

## 8.4 Ports Monocs listens on

| Port | Service | Over Wi-Fi |
|---|---|---|
| 22 | sshd | Password or key |
| 23 | telnetd | Password |
| 80 | httpd | Digest authentication |
| 7 | A TCP echo for testing (in the kernel) | Refused (USB only) |

## 8.5 Using the network from programs

**Linux-compatible sockets** are available: `socket`, `bind`, `listen`, `accept`, `connect`, `send`, `recv`, `sendto`, `recvfrom`,
`sendmsg`, `recvmsg`, `select`, `poll`, `getaddrinfo`, `setsockopt` (`SO_RCVTIMEO` and others) and `fcntl(O_NONBLOCK)`. TCP and UDP
(AF_INET and AF_INET6), and ping sockets (`socket(AF_INET, SOCK_DGRAM, IPPROTO_ICMP)`, or `AF_INET6` with `IPPROTO_ICMPV6`; as on Linux, send ICMP echo requests and receive the
replies; `IP_RECVTTL` gives the TTL too). Named AF_UNIX stream sockets (`bind`, `listen`, `accept`, `connect` on a path) and `socketpair` also work.
`bind(INADDR_ANY)` accepts connections from USB, Wi-Fi and loopback (127.0.0.1) alike.
Listening on `::` with `AF_INET6` also accepts IPv4 (IPv6 only with `IPV6_V6ONLY`, as on Linux), but nothing from outside the LAN gets through (8.2).

**epoll and timerfd** (`<sys/epoll.h>`, `<sys/timerfd.h>`; 2026-12-04) work with the same layout and values as on Linux. epoll can watch sockets, pipes,
timerfds, other epolls and the terminal (ordinary files give EPERM, as on Linux), and `EPOLLET`, `EPOLLONESHOT` and `EPOLLRDHUP` are supported.
**SO_REUSEPORT** lets several sockets listen on the same port, but an incoming connection goes to whichever socket calls `accept` first (the kernel does not
distribute connections as Linux does). A Linux server that "creates one worker thread per core, each with its own SO_REUSEPORT listener and epoll"
runs as is (threads beyond the number of cores take turns; [chapter 6](06-programs.md), 6.6).
Waiting in epoll, poll or on sockets inside a thread puts the core to sleep.

**libevent** (2.1.12, `-levent`) is available too. It is the real libevent, included as source, and waits with `poll` and `select`
(the epoll backend is not included). evhttp's HTTP server, bufferevents, timers and so on work as on Linux.
`-levent_core`, `-levent_extra` and `-levent_pthreads` are the same as `-levent`.

There is also a simple Monocs-specific API where you pass the waiting time as an argument (`#include <monocs.h>`).

```c
int c = monocs_tcp_connect("example.com", 80, 5000);   // wait up to 5 s
monocs_tcp_send(c, req, len, 5000);
int n = monocs_tcp_recv(c, buf, sizeof buf, 5000);
monocs_tcp_close(c);
```

For HTTPS there is `monocs_tls_connect` and friends in `-ltls`. Examples: `/usr/share/samples/http_get.c`, `tcp_echo.c`.

Limits: 16 TCP connections including the services' ones, 8 UDP sockets, and 32 Linux-style sockets.

## 8.6 Speed guide

| Path | Speed |
|---|---|
| USB Ethernet | about 15 MB/s |
| Wi-Fi (same LAN, TCP) | 3.6–5 MB/s receiving, 2.3–3 MB/s sending (varies with the radio; `tools/perf/wifibench.py`). sftp gets 2–3 MB/s because of the encryption work |
| Wi-Fi ping | about 5 ms |

## 8.7 Wi-Fi power saving

`wifi pm` switches the chip's power saving (it goes back to 0 after a reboot).

| Setting | Meaning | Measured behavior (same LAN) |
|---|---|---|
| `wifi pm 0` | Off (Monocs's default) | ping 2.9 ms on average, one ssh round trip about 61 ms |
| `wifi pm 2` | Stays awake while there is traffic (Linux's default) | The first packet after an idle period is 0.1–0.2 s late. Transfer speed is about the same |
| `wifi pm 1` | Maximum power saving | One ssh round trip takes over 1 s, and transfers are slow |

How much power this saves has not been measured yet. Try `wifi pm 2` when running on batteries for a long time.

## 8.8 Known quirks

- With the developer's home router, the first ARP request right after connecting is sometimes not answered, so the first communication can be about 1 s late.
- After long use, Wi-Fi occasionally drops out. The cause appears to be the 2.4 GHz radio environment or the router: another Zero 2 W
  running Linux, with a different chip revision, stalled in the same periods on the same router (2 hours measured on 2026-12-25: two bad
  spells of about 30–90 s and a few short ones). Monocs cannot prevent the dropouts themselves. Moving closer to the access point or
  changing the 2.4 GHz channel may help (not tried). Monocs keeps its resend wait short so that traffic resumes soon after a dropout
  (`dmesg` records "no data received for … ms").

## 8.9 Inspecting traffic (tcpdump)

This is the real tcpdump 4.99.7 with libpcap 1.11.1 (since 2026-12-24). The syntax, output and filters are the same as on Linux.

```sh
tcpdump -D                              # list the interfaces (wlan0, usb0, lo, and any for all of them)
tcpdump -n -i wlan0 port 53             # watch DNS; Ctrl-C ends it
tcpdump -n -i wlan0 -c 20 'tcp[tcpflags] & tcp-syn != 0'    # only 20 connection starts
tcpdump -i any -w /root/a.pcap not port 22   # capture to a file (Wireshark on the Pi 5 can read it)
tcpdump -n -r /root/a.pcap              # read it later
```

- You see only the packets Monocs sent or received (not Wi-Fi traffic between other machines).
- When you run `tcpdump` over ssh, the lines it prints become traffic again. Add `not port 22`, or capture to a file with `-w`.
- Unlike Linux, `any` keeps the Ethernet format (it does not show which interface). `lo` packets have an empty Ethernet header.
- Only one capture runs at a time (a second one gets "another program is already capturing"). Sending packets (`pcap_inject`) is not supported.
- While nothing is capturing, network speed is not affected.
- The first run takes a while to compile (about 250 files).
