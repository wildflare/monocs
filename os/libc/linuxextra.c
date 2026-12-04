// Linux（glibc）の小さな関数: getrandom（sys/random.h）、if_nametoindex など（net/if.h）、syslog（syslog.h）。
// 2026-12-04（libevent をソースのまま動かすため）。ヘッダーは os/api/include（mkimg.sh が /usr/include に）
#include "../api/include/sys/random.h"
#include "../api/include/net/if.h"
#include "../api/include/syslog.h"
#include "../api/include/monocs_netinfo.h"
#include "../kernel/klog.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int net_netif_list(monocs_netif *out, int max);

// ---- getrandom ----

ssize_t getrandom(void *buf, size_t buflen, unsigned int flags)
{
    (void)flags;
    uint8_t *p = buf;
    size_t done = 0;
    while (done < buflen) {
        size_t n = buflen - done < 256 ? buflen - done : 256;     // getentropy は 1 回 256 バイトまで
        if (getentropy(p + done, n) != 0)
            return done ? (ssize_t)done : -1;
        done += n;
    }
    return (ssize_t)done;
}

// ---- 口の名前と番号（1 から。monocs_netif_list の順）----

unsigned int if_nametoindex(const char *ifname)
{
    monocs_netif l[MONOCS_NETIF_MAX];
    int n = net_netif_list(l, MONOCS_NETIF_MAX);
    for (int i = 0; i < n; i++)
        if (!strcmp(l[i].name, ifname))
            return (unsigned)i + 1;
    errno = ENODEV;
    return 0;
}

char *if_indextoname(unsigned int ifindex, char *ifname)
{
    monocs_netif l[MONOCS_NETIF_MAX];
    int n = net_netif_list(l, MONOCS_NETIF_MAX);
    if (ifindex < 1 || ifindex > (unsigned)n) {
        errno = ENXIO;
        return nullptr;
    }
    snprintf(ifname, IF_NAMESIZE, "%s", l[ifindex - 1].name);
    return ifname;
}

struct if_nameindex *if_nameindex(void)
{
    monocs_netif l[MONOCS_NETIF_MAX];
    int n = net_netif_list(l, MONOCS_NETIF_MAX);
    struct if_nameindex *r = calloc((size_t)n + 1, sizeof *r);
    if (!r)
        return nullptr;
    for (int i = 0; i < n; i++) {
        r[i].if_index = (unsigned)i + 1;
        size_t k = strlen(l[i].name) + 1;
        r[i].if_name = malloc(k);
        if (r[i].if_name)
            memcpy(r[i].if_name, l[i].name, k);
    }
    return r;
}

void if_freenameindex(struct if_nameindex *ptr)
{
    if (!ptr)
        return;
    for (struct if_nameindex *p = ptr; p->if_name; p++)
        free(p->if_name);
    free(ptr);
}

// ---- syslog: カーネルの記録（dmesg）に「名前[番号]: 文」で ----

static char log_ident[64];
static int log_option, log_mask = 0xff;

void openlog(const char *ident, int option, int facility)
{
    (void)facility;
    snprintf(log_ident, sizeof log_ident, "%s", ident ? ident : "");
    log_option = option;
}

void closelog(void)
{
    log_ident[0] = '\0';
    log_option = 0;
}

int setlogmask(int mask)
{
    int old = log_mask;
    if (mask)
        log_mask = mask;
    return old;
}

void vsyslog(int priority, const char *format, va_list ap)
{
    if (!(log_mask & LOG_MASK(LOG_PRI(priority))))
        return;
    char msg[512];
    vsnprintf(msg, sizeof msg, format, ap);
    size_t n = strlen(msg);
    while (n && msg[n - 1] == '\n')
        msg[--n] = '\0';
    const char *who = log_ident[0] ? log_ident : "app";
    if (log_option & LOG_PID)
        klog_printf("%s[%d]: %s", who, (int)getpid(), msg);
    else
        klog_printf("%s: %s", who, msg);
    if (log_option & LOG_PERROR)
        fprintf(stderr, "%s: %s\n", who, msg);
}

void syslog(int priority, const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    vsyslog(priority, format, ap);
    va_end(ap);
}
