# 7. Services

[日本語](../../manual/07-services.md) | English

A service is **a program that keeps running in the background** (a daemon, in Linux terms). Each one is a C program outside the kernel and runs
on **core 3**. They therefore do not get in the way of applications (cores 0–2), and HTTP and SSH keep answering while an application runs.

## 7.1 The services that come with Monocs

| Name | Source | Role |
|---|---|---|
| httpd | `/usr/sbin/httpd.c` | HTTP (port 80). Reading and writing files, `/.status`, `/.log` |
| telnetd | `/usr/sbin/telnetd.c` | telnet (port 23) |
| sshd | `/usr/sbin/sshd/` (a folder) | SSH (port 22), including sftp and scp |
| wifid | `/usr/sbin/wifid.c` | Connects to Wi-Fi automatically |
| sntp | `/usr/sbin/sntp.c` | Sets the clock (every hour) |

## 7.2 What starts at boot

`/etc/services.txt` lists one service per line: the source (a file or a folder) and its arguments. Lines starting with `#` are skipped.

```
/usr/sbin/httpd.c
/usr/sbin/telnetd.c
/usr/sbin/sshd
/usr/sbin/wifid.c
/usr/sbin/sntp.c 192.168.7.1 2.pool.ntp.org -i 3600 -z +0900
```

At boot they are compiled from the top down (only loaded if cached) and started. To disable a service, put `#` at the start of its line.

## 7.3 Operating them

```sh
svc                          # list (and the number of cores applications can use)
svc start FILE.c [args]      # start one (a folder works too)
svc stop NAME                # stop one (the name is the file name without .c)
top                          # also shows each service's CPU use
```

- While at least one service exists, core 3 is kept for services, so applications see 3 cores. When all are stopped, they see 4 again.
- If an exception happens inside a service, or one of its functions (`service_start`, `service_poll`, `service_stop`) **has not returned after 5 s**, only that service is stopped. The other services (ssh, HTTP and so on) keep running. The fact and the place where it stopped are shown on the screen and in `dmesg`:
  ```
  svc: weather did not return for 5 seconds at service_poll+0xec (main.c:120); stopped it
  svc: weather stopped by an exception at handle+0x70 (main.c:58)
  ```
  However, a service cannot be stopped while it holds a kernel lock (inside file functions, `printf`, `malloc` and the like); it is stopped once it releases it.
- The `svc` list shows, for each service, its longest single call of `service_poll` (longest poll).

## 7.4 Writing a service

Instead of `main`, write these three functions.

```c
#include <monocs.h>

int service_start(int argc, char **argv)   // when starting. Return 0 for success (may be omitted)
{
    return 0;
}

int service_poll(void)                     // called again and again. Return without waiting. Non-zero if it did some work
{
    return 0;
}

void service_stop(void)                    // when stopping (may be omitted)
{
}
```

- Core 3 keeps calling every service's `service_poll` in turn (cooperative). **If one service waits, the others stop too.**
  Use sockets in non-blocking form (`O_NONBLOCK`, or `monocs_tcp_*` with timeout 0).
- When no service did any work, core 3 sleeps to save power (it wakes up about every 1 ms).
- The same functions as in applications (files, sockets and so on) are available. Whatever a service opened is closed when it is stopped.
- `_Thread_local` variables can be used in services too.
- Examples: `services/httpd.c`, `services/sntp.c` (small).
