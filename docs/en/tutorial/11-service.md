# 11. Running all the time

[日本語](../../tutorial/11-service.md) | English

The `weather` program from chapter 10 runs only while you have `run weather` typed in. In this chapter you turn it into "a device that starts at power-on and keeps showing the readings". This is the last chapter.

Parts: the BME280 from chapter 6 (you can try without it using `--demo`).

## 11.1 Where your own programs go

Put your own programs in `/root/apps`. Anything there can be run by name alone (because it is in the `PATH` environment variable; it corresponds to `/usr/local/bin` on Linux).

```
/root/tut> cp -r /usr/share/samples/tutorial/weather /root/apps/
/root/tut> cd /root/apps/weather
/root/apps/weather> make
make: compiling 'weather' (2 files)
make: 'weather' is ready (run it with ./weather)
/root/apps/weather> cd /
/> weather --demo
open http://<address of this Monocs>:8080/ in a browser (Ctrl-C to stop)
```

`make` reads the Makefile, compiles, and checks for mistakes in advance. The compile result is remembered, so from then on it starts right away (when you change the source, only the changed files are compiled again).

## 11.2 Making it a service

As it is, you cannot use the shell while `weather` runs (it uses core 0). To keep it running in the background, make it a **service**.

A service is a background program that runs on core 3. Monocs's HTTP, ssh and so on also run as services (`svc` lists them). Instead of `main`, a service has these three functions.

| Function | When it is called |
|---|---|
| `int service_start(int argc, char **argv)` | Once, when starting. Returning 0 means success |
| `int service_poll(void)` | Over and over. It must return right away, **without waiting**. Return non-zero if it did some work |
| `void service_stop(void)` | When stopping |

`weather/main.c` also contains these three. When you run it with `run`, `main` is used; when it runs as a service, these three are.

```c
static int server = -1;

int service_start(int argc, char **argv)
{
    server = open_server(argc, argv);          // the same setup as main (the sensor and port 8080)
    if (server < 0)
        return 1;
    fcntl(server, F_SETFL, O_NONBLOCK);        // do not wait in accept
    return 0;
}

int service_poll(void)
{
    int c = accept(server, NULL, NULL);        // -1 at once if nobody is connecting
    if (c < 0)
        return 0;                              // there was no work
    struct timeval limit = {1, 0};             // give up if no request arrives within 1 s
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit);
    handle(c);
    close(c);
    return 1;                                  // did some work
}

void service_stop(void)
{
    close(server);
    bme280_close();
}
```

The important thing is not to wait for long inside `service_poll`. Core 3 calls every service's `service_poll` in turn. If one waits, ssh and HTTP stop for that time too. That is why the `accept` that waited in `main` is made non-waiting here (`O_NONBLOCK`). A client that connects but sends no request is given up on after 1 s (during that second, the other services have to wait).

Try it.

```
/> svc start /root/apps/weather --demo
/> svc
  httpd        /usr/sbin/httpd.c
  telnetd      /usr/sbin/telnetd.c
  sshd         /usr/sbin/sshd
  wifid        /usr/sbin/wifid.c
  sntp         /usr/sbin/sntp.c
  weather      /root/apps/weather
app cores: 3 (core 3 runs the services)
```

The shell stays usable, and opening `http://(address):8080/` in a browser shows the readings. Stop it with `svc stop weather`. Services starting and stopping are also recorded in `dmesg`.

## 11.3 Starting at power-on

The services started at boot are listed one per line in `/etc/services.txt`. Add a line at the end (without `--demo` if you have the sensor).

```sh
nano /etc/services.txt
```

```
/usr/sbin/httpd.c
/usr/sbin/telnetd.c
/usr/sbin/sshd
/usr/sbin/wifid.c
/usr/sbin/sntp.c 192.168.7.1 pool.ntp.org -i 3600 -z +0900
/root/apps/weather
```

Save and `reboot`, and after it boots the readings should be visible in a browser. You now have a device that works just by turning on the power, without connecting over ssh.

> Starting at boot has not yet been checked on the real board (it starts through the same path as `svc start`). It will be checked with the sensor connected when the parts arrive.

When you no longer need it, delete the line or put `#` at its start.

**Be careful**: if a service fails to start at boot (no sensor, for example), `dmesg` shows "service_start failed".

If a service function has not returned after 5 seconds (it kept waiting in `service_poll`, for example), or if a service crashes, Monocs stops just that service and records where in `dmesg`. The other services (ssh and so on) keep running, so you can connect and fix it.

```
svc: weather did not return for 5 seconds at service_poll+0xec (main.c:120); stopped it
```

## 11.4 Try it

- Use `top` to see how much CPU the `weather` service uses (while it is open in a browser and after you close it).
- Inside the service, append the readings to a file (`/root/tut/log.csv`) once a minute (hint: look at the time in `service_poll` and write when a minute has passed).

## Summary

- Put your own programs in `/root/apps` and `make` them. They run by name alone.
- Things that keep running in the background become services (`service_start`, `service_poll`, `service_stop`). `service_poll` returns without waiting.
- What starts at boot is listed in `/etc/services.txt`.

## Closing

You have now written and run C, fixed it when it crashed, used pins, sensors, cores, the GPU, the screen and the network, and built a device that works when the power is turned on.

From here, make whatever you want to make, with these at hand:

- Available functions and quirks: the [programming guide](../../programming-guide.md) (Japanese)
- The whole of Monocs: the [reference manual](../manual/README.md)
- More examples: `/usr/share/samples`
