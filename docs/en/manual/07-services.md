# 7. Services

[日本語](../../manual/07-services.md) | English

Programs that keep running in the background. They run on core 3, so they do not disturb applications.

| Name | Job |
|---|---|
| sshd, telnetd, httpd | SSH, telnet, HTTP |
| wifid | Connects to Wi-Fi by itself |
| sntp | Sets the time |

```sh
svc                        # list
svc start FILE.c [ARGS]    # start (a folder works too)
svc stop NAME              # stop
```

What starts at boot is listed in `/etc/services.txt`, one per line. Lines that start with `#` are skipped.

```
/usr/sbin/sshd
/usr/sbin/sntp.c 192.168.7.1 2.pool.ntp.org -i 3600 -z +0900
```

## Writing one

Write three functions instead of `main`.

```c
int service_start(int argc, char **argv) { return 0; }   // at the start. 0 means success
int service_poll(void) { return 0; }                     // called again and again. Return nonzero if it did some work
void service_stop(void) { }                              // at the end
```

- **`service_poll` must return without waiting.** If one service waits, the others stop too.
- A service that does not return for 5 seconds, or causes an exception, is stopped alone, with a note in `dmesg`.
- For an example, see `/usr/sbin/sntp.c`.
