# 10. Going online

[日本語](../../tutorial/10-network.md) | English

In this chapter you make the sensor readings from chapter 6 viewable in a web browser on a PC or smartphone. You write a small HTTP server (web server) in C.

Parts: the BME280 from chapter 6 (you can try without it using `--demo`).

## 10.1 A folder program

The program in this chapter is a folder program: three files and a Makefile (`samples/tutorial/weather/`).

| File | Contents |
|---|---|
| `bme280.h`, `bme280.c` | The BME280 reading code from chapter 6, gathered into the functions `bme280_open` and `bme280_read` |
| `main.c` | The HTTP server |
| `Makefile` | How to build it (which files to link, `-li2c -lm`) |

Copy it to `/root/tut` and run it by the folder's name.

```sh
cp -r /usr/share/samples/tutorial/weather /root/tut/
cd /root/tut
run weather --demo        # without a sensor (made-up values)
run weather               # with values from the BME280
```

`run FOLDER` reads the folder's Makefile, compiles the .c files listed there together and runs them. The Makefile is written the same way as for Linux's make, so if you copy the same folder to Linux, `make` builds it.

## 10.2 Viewing it in a browser

First find Monocs's address.

```
/root/tut> ip -br addr
usb0             DOWN           192.168.7.2/24
wlan0            UP             192.168.x.y/24
```

The `wlan0` address is the Wi-Fi address. With `run weather --demo` running, open `http://192.168.x.y:8080/` in a browser on a PC or smartphone on the same network (`http://monocs.local:8080/` also works where mDNS names can be looked up).

```
/root/tut> run weather --demo
open http://<address of this Monocs>:8080/ in a browser (Ctrl-C to stop)
request from 192.168.x.z
request from 192.168.x.z
```

The temperature, humidity and pressure appear in large type and are updated every 5 seconds. Opening `/data` returns the same values as JSON (for reading from other programs).

```
$ curl http://192.168.x.y:8080/data
{"temperature": 23.89, "humidity": 49.1, "pressure": 1010.46}
```

Stop it with Ctrl-C.

## 10.3 How the HTTP server works

Here is the important part of `main.c`. The socket functions (`socket`, `bind`, `listen`, `accept`) are the same as on Linux.

```c
int s = socket(AF_INET, SOCK_STREAM, 0);                 // a TCP socket
struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(PORT),
                        .sin_addr.s_addr = htonl(INADDR_ANY)};
bind(s, (struct sockaddr *)&a, sizeof a);                // on port 8080
listen(s, 4);                                            // wait for connections
for (;;) {
    int c = accept(s, ...);                              // wait until one connects
    handle(c);                                           // read the request, write the answer
    close(c);
}
```

The first line of the request a browser sends looks like `GET /data HTTP/1.1`. `handle` reads the path (such as `/data`) and writes the answer.

```c
char req[1024];
int n = read(c, req, sizeof req - 1);
req[n] = 0;
char path[256] = "/";
sscanf(req, "GET %255s", path);
...
write(c, "HTTP/1.0 200 OK\r\nContent-Type: text/html; ...\r\n\r\n", ...);   // the header
write(c, body, strlen(body));                                                // the body (HTML)
```

The `<meta http-equiv="refresh" content="5">` at the top of the HTML makes the browser reload every 5 seconds.

This server handles requests one at a time, in order. For a few people at home looking at it, that is enough (each answer takes a few milliseconds).

**Be careful**: this server has no password. Anyone on the same network can see it. Use it only on your home network, and do not make it reachable from the Internet.

## 10.4 How it relates to the services inside Monocs

Monocs already runs an HTTP server (port 80, for reading and writing files), ssh and telnet. These run in the background on core 3 as services. `weather` uses port 8080, so they do not clash. `ss -tln` lists the ports being listened on.

## 10.5 Try it

- Show the time of the measurement on the page (`time`, `localtime`, `strftime`).
- Remember 60 values, one per minute, and show them as a table on the page (hint: use an array as a ring; to measure even when `handle` is not called, wait for just 1 s with `poll` before waiting in `accept`).
- Make opening `/led/on` and `/led/off` turn the LED from chapter 3 on and off (add `-lgpio` to `LDLIBS` in the Makefile).

## Summary

- A folder program has a Makefile describing how to build it; run it with `run FOLDER`.
- The socket functions are the same as on Linux: wait with `accept`, read the request, write the answer.
- `ip -br addr` shows your address and `ss -tln` the ports being listened on.

Next is [11. Running all the time](11-service.md).
